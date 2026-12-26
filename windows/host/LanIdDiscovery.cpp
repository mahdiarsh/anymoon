#include <winsock2.h>
#include <ws2tcpip.h>
#include "LanIdDiscovery.h"
#include "DirectNetwork.h"
#include <bcrypt.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace tv::lan_id {
namespace {

constexpr const char* kQueryPrefix = "TRID1?";
constexpr const char* kReplyPrefix = "TRID1!";

uint64_t nowMs() {
    return GetTickCount64();
}

} // namespace

bool normalizeId(const std::string& raw, std::string& out9) {
    out9.clear();
    out9.reserve(9);
    for (char ch : raw) {
        if (ch == '-' || ch == ' ' || ch == '\t') continue;
        if (ch < '0' || ch > '9' || out9.size() >= 9) return false;
        out9.push_back(ch);
    }
    return out9.size() == 9;
}

std::string formatId(const std::string& raw) {
    std::string d;
    if (!normalizeId(raw, d)) return raw;
    return d.substr(0, 3) + "-" + d.substr(3, 3) + "-" + d.substr(6, 3);
}

std::string generateLocalId() {
    uint32_t rnd = 0;
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&rnd), sizeof(rnd),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        rnd = static_cast<uint32_t>(GetTickCount64() ^ GetCurrentProcessId());
    }
    uint32_t num = 100000000u + (rnd % 900000000u);
    return std::to_string(num);
}

ResolvedHost resolveOnLan(const std::string& rawDeviceId, uint32_t timeoutMs) {
    ResolvedHost out;
    std::string id9;
    if (!normalizeId(rawDeviceId, id9)) {
        out.error = "Invalid 9-digit Device ID";
        return out;
    }

    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        out.error = "Could not create UDP socket";
        return out;
    }

    BOOL bcast = TRUE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    local.sin_port = 0;
    bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local));

    std::string query = std::string(kQueryPrefix) + id9;

    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(kDiscoveryPort);
    dest.sin_addr.s_addr = htonl(INADDR_BROADCAST);

    const uint64_t deadline = nowMs() + (timeoutMs ? timeoutMs : 1500u);
    uint64_t lastSend = 0;
    char rx[512]{};

    while (nowMs() < deadline) {
        uint64_t now = nowMs();
        if (lastSend == 0 || now - lastSend >= 350u) {
            sendto(s, query.data(), static_cast<int>(query.size()), 0,
                   reinterpret_cast<sockaddr*>(&dest), sizeof(dest));
            lastSend = now;
        }
        WSAPOLLFD pfd{};
        pfd.fd = s;
        pfd.events = POLLRDNORM;
        uint64_t rem = (deadline > now) ? (deadline - now) : 1u;
        int waitMs = static_cast<int>(std::min<uint64_t>(rem, 100u));
        if (WSAPoll(&pfd, 1, waitMs) <= 0 || !(pfd.revents & POLLRDNORM)) {
            continue;
        }
        sockaddr_in from{};
        int fromLen = sizeof(from);
        int n = recvfrom(s, rx, sizeof(rx) - 1, 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) continue;
        rx[n] = '\0';

        // Expected: TRID1!<id9>|<port>|<hostName>
        std::string_view msg(rx, static_cast<size_t>(n));
        if (msg.rfind(kReplyPrefix, 0) != 0) continue;
        msg.remove_prefix(std::strlen(kReplyPrefix));
        size_t p1 = msg.find('|');
        if (p1 == std::string_view::npos) continue;
        if (msg.substr(0, p1) != id9) continue;
        msg.remove_prefix(p1 + 1);
        size_t p2 = msg.find('|');
        std::string_view portStr = (p2 == std::string_view::npos) ? msg : msg.substr(0, p2);
        std::string_view nameStr = (p2 == std::string_view::npos) ? std::string_view{} : msg.substr(p2 + 1);
        unsigned long portVal = std::strtoul(std::string(portStr).c_str(), nullptr, 10);
        if (portVal == 0 || portVal > 65535) continue;

        char ipBuf[64]{};
        if (!inet_ntop(AF_INET, &from.sin_addr, ipBuf, sizeof(ipBuf))) continue;

        out.found = true;
        out.deviceId = id9;
        out.ip = ipBuf;
        out.port = static_cast<uint16_t>(portVal);
        out.hostName = std::string(nameStr);
        break;
    }

    closesocket(s);
    if (!out.found && out.error.empty()) {
        out.error = "Device ID not found on this LAN";
    }
    return out;
}

Responder::Responder(InfoFn infoFn) : infoFn_(std::move(infoFn)) {}

Responder::~Responder() {
    stop();
}

void Responder::start() {
    if (running_.exchange(true, std::memory_order_acq_rel)) return;
    thread_ = std::thread([this] { loop(); });
}

void Responder::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) return;
    uintptr_t raw = sock_.exchange(~uintptr_t{0}, std::memory_order_acq_rel);
    if (raw != ~uintptr_t{0}) {
        closesocket(static_cast<SOCKET>(raw));
    }
    if (thread_.joinable()) thread_.join();
}

void Responder::loop() {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        running_.store(false, std::memory_order_release);
        return;
    }
    BOOL reuse = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    bindAddr.sin_port = htons(kDiscoveryPort);
    if (bind(s, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr)) != 0) {
        closesocket(s);
        running_.store(false, std::memory_order_release);
        return;
    }
    sock_.store(static_cast<uintptr_t>(s), std::memory_order_release);

    char rx[256]{};
    while (running_.load(std::memory_order_acquire)) {
        WSAPOLLFD pfd{};
        pfd.fd = s;
        pfd.events = POLLRDNORM;
        int pr = WSAPoll(&pfd, 1, 250);
        if (pr <= 0 || !(pfd.revents & POLLRDNORM)) continue;

        sockaddr_in from{};
        int fromLen = sizeof(from);
        int n = recvfrom(s, rx, sizeof(rx) - 1, 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) continue;
        rx[n] = '\0';

        std::string_view msg(rx, static_cast<size_t>(n));
        if (msg.rfind(kQueryPrefix, 0) != 0) continue;
        std::string reqId;
        if (!normalizeId(std::string(msg.substr(std::strlen(kQueryPrefix))), reqId)) continue;

        std::string myId, myIp, myName;
        uint16_t myPort = 0;
        if (!infoFn_ || !infoFn_(myId, myIp, myPort, myName)) continue;
        std::string normMyId;
        if (!normalizeId(myId, normMyId) || normMyId != reqId || myPort == 0) continue;

        // Reply directly to requester via unicast UDP (no token leaked in broadcast/discovery)
        std::string reply = std::string(kReplyPrefix) + normMyId + "|" +
                            std::to_string(myPort) + "|" + myName;
        sendto(s, reply.data(), static_cast<int>(reply.size()), 0,
               reinterpret_cast<sockaddr*>(&from), fromLen);
    }

    uintptr_t raw = sock_.exchange(~uintptr_t{0}, std::memory_order_acq_rel);
    if (raw != ~uintptr_t{0}) {
        closesocket(static_cast<SOCKET>(raw));
    }
}

} // namespace tv::lan_id
