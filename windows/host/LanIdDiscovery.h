#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

namespace tv::lan_id {

constexpr uint16_t kDiscoveryPort = 17585;

struct ResolvedHost {
    bool found = false;
    std::string deviceId; // 9 digits
    std::string ip;
    uint16_t port = 0;
    std::string hostName;
    std::string error;
};

// Strips spaces/hyphens and returns true iff result is exactly 9 ASCII digits.
bool normalizeId(const std::string& raw, std::string& out9);

// Formats 9 digits as "XXX-XXX-XXX".
std::string formatId(const std::string& raw);

// Generates a persistent random 9-digit LAN Device ID (no server needed).
std::string generateLocalId();

// Broadcasts a UDP lookup on the local subnet (no internet, no central server).
ResolvedHost resolveOnLan(const std::string& rawDeviceId, uint32_t timeoutMs = 1500);

// Tiny background UDP responder running on Host when LAN/Direct mode is enabled.
class Responder {
public:
    using InfoFn = std::function<bool(std::string& outId9, std::string& outIp, uint16_t& outPort, std::string& outName)>;

    explicit Responder(InfoFn infoFn);
    ~Responder();

    Responder(const Responder&) = delete;
    Responder& operator=(const Responder&) = delete;

    void start();
    void stop();

private:
    void loop();

    InfoFn infoFn_;
    std::atomic_bool running_{false};
    std::atomic<uintptr_t> sock_{~uintptr_t{0}};
    std::thread thread_;
};

} // namespace tv::lan_id
