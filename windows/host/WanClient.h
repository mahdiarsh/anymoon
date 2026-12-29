#pragma once
#include "DefaultServer.h"
#include "Json.h"
#include "rtc/Session.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace tv {

struct WanConfig {
    static constexpr const char* kDefaultStunServer = "stun:stun.l.google.com:19302";

    bool enabled = true;
    std::string rendezvousUrl = defaults::defaultRendezvousUrlUtf8();
    std::string deviceId;           // 9 digits
    std::string deviceSecretCommit; // 64 lower-hex SHA-256(randomSecret)
    std::string accessPin;          // optional PIN
    std::string pinMode = "keep";   // "keep" | "custom" | "rotate"
    std::string stunServer = kDefaultStunServer;
};

WanConfig loadWanConfig();
bool saveWanConfig(const WanConfig& cfg, std::string* err = nullptr);

// Converts ws(s)://host:port/ws -> http(s)://host:port
std::string wanPortalBaseUrl(const std::string& rendezvousUrl);

struct WanCallbacks {
    std::function<std::vector<Display>()> availableDisplays;
    std::function<std::string()> hostName;
    std::function<std::string()> hostVersion;
    std::function<std::string(const std::string& displayId, const std::string& sdpOffer,
                              int fps, int maxBitrateMbps, bool showCursor,
                              const std::string& stunHost, uint16_t stunPort,
                              std::string& srflxOut, std::string& errOut,
                              std::string& sessionKeyOut)> createSession;
    std::function<void(const std::string& sessionKey, const std::string& candidateLine)> addIceCandidate;
    std::function<void(const std::string& sessionKey)> closeSession;
};

class WanClient {
public:
    WanClient(WanConfig initial, WanCallbacks callbacks, bool testMode = false);
    ~WanClient();

    WanClient(const WanClient&) = delete;
    WanClient& operator=(const WanClient&) = delete;

    void start();
    void stop();

    WanConfig config() const;
    bool applyConfig(const WanConfig& next, bool persist, bool regenerateId, std::string* err = nullptr);
    bool regenerateId(std::string* err = nullptr);
    int activeTunnelCount() const { return tunnelActive_.load(std::memory_order_acquire) ? 1 : 0; }
    std::string connectedCallerName() const;
    std::string callerNameForSession(const std::string& hostKey) const;
    void disconnectAllSessions();

    void writeStatus(MutJsonVal out, bool includePin = true) const;
    MutJsonDoc statusDoc(bool includePin = true) const;

private:
    void workerLoop();
    bool runSingleConnection();
    void setState(const std::string& state, const std::string& error = {});

    WanCallbacks cb_;
    bool testMode_ = false;

    mutable std::mutex mu_;
    WanConfig cfg_;
    std::string state_ = "disconnected";
    std::string formattedId_;
    std::string srflx_;
    std::string lastError_;
    std::string lastCallerName_;
    std::unordered_map<std::string, std::string> sessionCallers_;
    bool pendingRegenerate_ = false;
    uint64_t generation_ = 0;

    std::atomic_bool stopping_{false};
    std::atomic_bool reconnectNow_{false};
    std::atomic_bool tunnelActive_{false};
    std::atomic_bool tunnelStopReq_{false};
    std::atomic<void*> activeWs_{nullptr};
    std::thread worker_;
};

} // namespace tv
