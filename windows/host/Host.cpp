#include <winsock2.h>
#include "Host.h"
#include "HostInternal.h"
#include "LanIdDiscovery.h"
#include "DisplayModes.h"
#include "Firewall.h"
#include "I18n.h"
#include "Service.h"
#include "SettingsStore.h"
#include "VirtualDisplay.h"
#include "WinFs.h"
#include <algorithm>
#include <charconv>
#include <objbase.h>
#include <roapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <userenv.h>
#include <wtsapi32.h>
#include <thread>
#include <vector>

namespace tv {
namespace host_detail {
void reply(Res& res, const MutJsonDoc& body, int status) {
    res.status = status;
    res.set_content(body.dump(), "application/json");
}
void replyError(Res& res, std::string_view msg, int status) {
    auto doc = MutJsonDoc::object();
    doc.root().set("error", msg);
    reply(res, doc, status);
}
JsonDoc parseBody(const std::string& text) {
    return JsonDoc::parse(text);
}
} // namespace host_detail
using namespace host_detail;

bool serve(bool test, std::atomic_bool& quitting, void* fixtureWindow, const char* testOutput,
           const HostTestOptions* options, std::string* errOut) {
    if (!test) options = nullptr;
    const bool physicalModes = !test || testOutput;
    int port = options ? options->port : (test ? 17582 : 17581);
    std::string localHost = "127.0.0.1:" + std::to_string(port);
    auto web = options && !options->webDirOverride.empty() ? options->webDirOverride : fs::join(executableDirectory(), L"Web");
    if (!fs::exists(fs::join(web, L"index.html"))) {
        if (errOut) *errOut = "Missing Web assets";
        return false;
    }
    http::Server server;
    if (!server.wsaOk()) {
        if (errOut) *errOut = "Winsock initialization failed";
        return false;
    }
    std::mutex mutex;
    std::mutex directServerMutex;
    Tailnet net;
    DirectConfig directCfg = test ? DirectConfig{} : loadDirectConfig();
    if (!test && directCfg.enabled && directCfg.token.empty()) {
        directCfg.token = generateDirectToken();
        if (!directCfg.token.empty()) saveDirectConfig(directCfg);
    }
    std::string directError;
    std::string lastSessionError;
    uint64_t lastSessionErrorAtMs = 0;
    uint16_t boundDirectPort = 0;
    std::atomic_bool directBindPending{false};
    std::unique_ptr<http::Server> directServer;
    std::thread directThread;
    AuthFailures authFailures;
    Rtc rtc;
    Transfer transfer(options ? options->transferDirectory : std::wstring{});
    SessionMap sessions;
    auto refresh = [&] {
        bool wasConnected = false;
        {
            std::lock_guard lock(mutex);
            wasConnected = !net.authority.empty();
        }
        auto attempt = [&]() -> TailnetResult {
            TailnetResult r;
            if (test) {
                r.net.ip = "127.0.0.1";
                return r;
            }
            r = readTailnet();
            if (!r.ok()) return r;
            if (!configureServe(r.net, r.error, &r.errKind)) {
                if (r.errKind == TailnetErrKind::None) r.errKind = TailnetErrKind::Fatal;
            }
            return r;
        };
        TailnetResult res = attempt();
        if (!res.ok() && res.errKind == TailnetErrKind::Transient && wasConnected) {
            for (int i = 0; i < 10 && !quitting; ++i) Sleep(200);
            if (quitting) return;
            res = attempt();
        }
        Tailnet current = std::move(res.net);
        if (!res.ok()) {
            current.authority.clear();
            current.error = res.error;
        }
        std::lock_guard lock(mutex);
        net = std::move(current);
    };
    const std::function<std::vector<Display>()> available = [&] {
        auto outputs = displays();
        if (test && testOutput)
            std::erase_if(outputs,[&](const auto& d){return d.primary || d.id!=testOutput;});
        if (test && fixtureWindow) {
            auto window = static_cast<HWND>(fixtureWindow);
            auto monitor = MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
            std::erase_if(outputs,[&](auto& d) {
                HMONITOR m = d.monitor;
                if (!m && d.output) { DXGI_OUTPUT_DESC info{}; d.output->GetDesc(&info); m = info.Monitor; }
                return m != monitor;
            });
            if (!outputs.empty()) {
                auto& d=outputs.front();
                d.id="fixture"; d.primary=true; d.window=window;
                GetClientRect(window,&d.bounds);
            }
        }
        return outputs;
    };
    auto restoreModes = [&] {
        bool complete=true;
        for (auto& d : available()) if (!modes::restore(d)) complete=false;
        return complete;
    };
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> idleSince;
    bool restorePending=physicalModes;
    const std::function<bool(const Req&)> local = [&](const Req& r){ return r.get_header_value("Host") == localHost && !r.has_header("X-Forwarded-For"); };
    registerTailnetAuth(server, test, port, local, mutex, net);
    updater::RemoteManager updaterMgr;
    updaterMgr.setOnStateChanged([&](const updater::RemoteSnapshot& snap) {
        if (quitting) return;
        auto msgDoc = MutJsonDoc::object();
        msgDoc.root().set("type", "host-update-state");
        host_detail::writeUpdateStatus(msgDoc.root().addObj("update"), snap);
        const std::string msg = msgDoc.dump();
        std::vector<std::shared_ptr<Session>> targets;
        {
            std::lock_guard lock(mutex);
            targets.reserve(sessions.size());
            for (const auto& [k, active] : sessions) targets.push_back(active.session);
        }
        for (const auto& s : targets) s->sendMessage(msg);
    });
    WanConfig wanCfg = test ? WanConfig{} : loadWanConfig();
    WanCallbacks wanCb;
    wanCb.availableDisplays = [&] { return available(); };
    wanCb.hostName = [&] { return deviceName(); };
    wanCb.hostVersion = [&] { return updater::currentVersion(); };
    wanCb.createSession = [&](const std::string& displayId, const std::string& sdpOffer,
                              int fps, int maxBitrateMbps, bool showCursor,
                              const std::string& stunHost, uint16_t stunPort,
                              std::string& srflxOut, std::string& errOut,
                              std::string& sessionKeyOut) -> std::string {
        if (!test) wakeDisplay();
        Display targetDisplay{};
        auto outputs = available();
        if (outputs.empty()) { errOut = "No displays available"; return {}; }
        auto it = std::find_if(outputs.begin(), outputs.end(), [&](const Display& d) { return d.id == displayId; });
        targetDisplay = (it != outputs.end()) ? *it : outputs.front();

        auto session = std::make_shared<Session>(rtc, targetDisplay, fps, maxBitrateMbps * 1000000, true);
        if (!session->valid()) { errOut = "MoonRTC initialization failed"; return {}; }

        auto ifaces = listDirectInterfaces();
        std::string hostIp = ifaces.empty() ? "127.0.0.1" : ifaces.front().address;
        std::string answerSdp;
        if (!session->answer(sdpOffer, hostIp, true, answerSdp, errOut, "auto", "H264", true,
                             0, 0, 0, stunHost, stunPort)) {
            return {};
        }
        srflxOut = session->srflxAddress();
        GUID g{};
        CoCreateGuid(&g);
        wchar_t gstr[40]{};
        StringFromGUID2(g, gstr, 40);
        std::string key = "wan-";
        for (auto ch : std::wstring_view(gstr).substr(1, 36)) key.push_back(static_cast<char>(ch));
        {
            std::lock_guard lock(mutex);
            if (sessions.size() >= 8) { errOut = "Host session limit reached"; return {}; }
            sessions[key] = Active{"wan-peer", targetDisplay.id, hostIp, true, session};
            idleSince.reset();
        }
        sessionKeyOut = key;
        return answerSdp;
    };
    wanCb.addIceCandidate = [&](const std::string& sessionKey, const std::string& candidateLine) {
        std::shared_ptr<Session> s;
        {
            std::lock_guard lock(mutex);
            if (auto it = sessions.find(sessionKey); it != sessions.end()) s = it->second.session;
        }
        if (s) s->addRemoteIceCandidate(candidateLine);
    };
    wanCb.closeSession = [&](const std::string& sessionKey) {
        std::shared_ptr<Session> removed;
        {
            std::lock_guard lock(mutex);
            if (auto it = sessions.find(sessionKey); it != sessions.end()) {
                removed = std::move(it->second.session);
                sessions.erase(it);
            }
        }
        (void)removed;
    };
    WanClient wanClient(wanCfg, std::move(wanCb), test);
    if (!test) {
        auto syncedPin = wanClient.config().accessPin;
        if (!syncedPin.empty() && directCfg.token != syncedPin) {
            directCfg.token = syncedPin;
            saveDirectConfig(directCfg);
        }
    }
    lan_id::Responder lanIdResponder([&](std::string& outId, std::string& outIp, uint16_t& outPort, std::string& outName) {
        std::lock_guard lock(mutex);
        if (!directCfg.enabled || directCfg.port == 0) return false;
        outId = wanClient.config().deviceId;
        if (outId.empty()) return false;
        auto ifaces = listDirectInterfaces();
        outIp = ifaces.empty() ? std::string() : ifaces.front().address;
        outPort = directCfg.port;
        outName = deviceName();
        return true;
    });
    auto registerCommonRoutes = [&](http::Server& srv, bool isDirect) {
        host_detail::registerCommonRoutes(srv, isDirect, test, physicalModes, web, local, available,
                                          mutex, net, rtc, transfer, updaterMgr, sessions, directCfg,
                                          directError, lastSessionError, lastSessionErrorAtMs,
                                          restorePending, idleSince, &wanClient);
    };

    auto stopDirectServer = [&] {
        std::lock_guard dlock(directServerMutex);
        if (directServer) {
            directServer->stop();
        }
        if (directThread.joinable()) directThread.join();
        directServer.reset();
        boundDirectPort = 0;
    };

    auto applyDirectConfigLocked = [&](const DirectConfig& next, bool persist, std::string* applyErr = nullptr) -> bool {
        if (!next.enabled) {
            if (persist && !saveDirectConfig(next, applyErr)) return false;
            if (directServer) directServer->stop();
            if (directThread.joinable()) directThread.join();
            directServer.reset();
            boundDirectPort = 0;
            directBindPending.store(false, std::memory_order_release);
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
            return true;
        }
        if (directServer && boundDirectPort == next.port) {
            if (persist && !saveDirectConfig(next, applyErr)) return false;
            directBindPending.store(false, std::memory_order_release);
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
            return true;
        }

        auto srv = std::make_unique<http::Server>();
        if (!srv->wsaOk()) {
            std::string err = "Winsock initialization failed";
            if (applyErr) *applyErr = err;
            std::lock_guard lock(mutex);
            directError = err;
            return false;
        }
        registerDirectAuth(*srv, mutex, directCfg, authFailures);
        registerCommonRoutes(*srv, true);

        if (!test && !options) ensureFirewallRules();
        if (!srv->bind_to_port(options ? "127.0.0.1" : "0.0.0.0", next.port)) {
            std::string err = "Could not bind Direct Network port " + std::to_string(next.port);
            if (applyErr) *applyErr = err;
            std::lock_guard lock(mutex);
            directError = err;
            return false;
        }
        // Persist configuration before stopping the previous listener.
        if (persist && !saveDirectConfig(next, applyErr)) {
            srv->stop();
            return false;
        }
        if (directServer) directServer->stop();
        if (directThread.joinable()) directThread.join();
        directServer.reset();
        boundDirectPort = 0;
        http::Server* raw = srv.get();
        std::thread nextThread([raw] { raw->listen_after_bind(); });
        {
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
        }
        directServer = std::move(srv);
        boundDirectPort = next.port;
        directBindPending.store(false, std::memory_order_release);
        directThread = std::move(nextThread);
        return true;
    };

    struct ProgressiveDiscovery {
        std::mutex mu;
        std::condition_variable cv;
        bool running = false;
        bool finished = false;
        std::vector<TailnetPeer> partial;
        std::thread worker;
    } progDisc;
    auto joinProgDisc = [&] {
        std::thread toJoin;
        {
            std::lock_guard lock(progDisc.mu);
            progDisc.cv.notify_all();
            if (progDisc.worker.joinable()) toJoin = std::move(progDisc.worker);
        }
        if (toJoin.joinable()) toJoin.join();
    };

    registerCommonRoutes(server, false);
    server.Get("/api/peers", [&](const Req& r, Res& res){
        if (!local(r)) return replyError(res, "Local settings required", 403);
        if (!test) updaterMgr.checkIfStale(resolvedLanguage(), skippedUpdateVersion());
        std::vector<TailnetPeer> peers;
        bool online = false;
        {std::lock_guard lock(mutex); online = !net.authority.empty(); peers = net.peers;}
        auto writePeers = [&](const std::vector<TailnetPeer>& list, bool complete) {
            auto outDoc = MutJsonDoc::array();
            for (const auto& p : list) {
                auto row = outDoc.root().pushObj();
                row.set("id", p.id)
                   .set("name", p.name)
                   .set("dns", p.dns)
                   .set("os", p.os)
                   .set("url", p.url.empty() ? (p.dns.empty() ? std::string() : ("https://" + p.dns + ":7443")) : p.url)
                   .set("deviceType", p.deviceType.empty() ? "laptop" : p.deviceType)
                   .set("available", p.available)
                   .set("canWake", !p.lan.empty())
                   .set("viewing", p.viewing);
                if (!p.lan.empty()) {
                    row.set("mac", p.lan.front().mac)
                       .set("broadcast", p.lan.front().broadcast)
                       .set("subnet", p.lan.front().subnet);
                }
                if (p.latencyMs) row.set("latencyMs", *p.latencyMs);
                if (!p.networkPath.empty()) row.set("networkPath", p.networkPath);
                if (!p.lastSeen.empty()) row.set("lastSeen", p.lastSeen);
            }
            res.set_header("X-Discovery-Complete", complete ? "1" : "0");
            reply(res, outDoc);
        };
        if (!online) return writePeers({}, true);

        const bool progressive = r.has_param("progressive") && r.get_param_value("progressive") == "1";
        if (!progressive) {
            auto found = availableDesktops(peers);
            return writePeers(found, true);
        }

        size_t seen = 0;
        if (r.has_param("seen")) {
            auto val = r.get_param_value("seen");
            uint64_t parsed = 0;
            auto [end, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
            if (ec == std::errc{} && end == val.data() + val.size()) seen = static_cast<size_t>(parsed);
        }
        std::thread prevWorker;
        std::vector<TailnetPeer> snapshot;
        bool complete = true;
        {
            std::unique_lock lock(progDisc.mu);
            if (!progDisc.running && (!progDisc.finished || seen == 0)) {
                if (progDisc.worker.joinable()) prevWorker = std::move(progDisc.worker);
                progDisc.running = true;
                progDisc.finished = false;
                progDisc.partial.clear();
                progDisc.worker = std::thread([&progDisc, peers = std::move(peers)]() {
                    auto finalList = availableDesktops(peers, [&](const std::vector<TailnetPeer>& partial) {
                        std::lock_guard lk(progDisc.mu);
                        progDisc.partial = partial;
                        progDisc.cv.notify_all();
                    });
                    std::lock_guard lk(progDisc.mu);
                    progDisc.partial = std::move(finalList);
                    progDisc.running = false;
                    progDisc.finished = true;
                    progDisc.cv.notify_all();
                });
            }
            if (prevWorker.joinable()) {
                lock.unlock();
                prevWorker.join();
                lock.lock();
            }
            progDisc.cv.wait_for(lock, std::chrono::seconds(15), [&] {
                return quitting.load() || !progDisc.running || progDisc.partial.size() > seen;
            });
            snapshot = progDisc.partial;
            complete = !progDisc.running || quitting.load();
        }
        writePeers(snapshot, complete);
    });
    server.Post("/api/settings", [&](const Req& r,Res& res){
        if (!local(r) || test) return replyError(res, "Local settings required", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc) return replyError(res, "Invalid JSON body", 400);
        auto body = bodyDoc.root();
        std::string saveErr;
        if (!saveSettings(body, &saveErr)) {
            return replyError(res, saveErr.empty() ? "Could not save settings" : saveErr, 400);
        }
        auto outDoc = MutJsonDoc::object();
        outDoc.root().set("ok", true);
        reply(res, outDoc);
    });
    server.Post("/api/direct", [&](const Req& r, Res& res){
        if (!local(r) || (test && !options)) return replyError(res, "Local access required.", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc) return replyError(res, "Invalid JSON body", 400);
        auto body = bodyDoc.root();
        if (!body.isObject()) return replyError(res, "Expected a JSON object", 400);
        std::vector<std::shared_ptr<Session>> revoked;
        {
            std::lock_guard dlock(directServerMutex);
            DirectConfig prev;
            {
                std::lock_guard lock(mutex);
                prev = directCfg;
            }
            DirectConfig next = prev;
            if (body["enabled"].isBool())
                next.enabled = body.boolean("enabled");
            if (auto pv = body["port"]; !pv.isNull()) {
                if (!pv.isInt())
                    return replyError(res, "Direct port must be between 1024 and 65535 (excluding 7443 and 17581).", 400);
                int p = pv.i32();
                if (!isValidDirectPort(p))
                    return replyError(res, "Direct port must be between 1024 and 65535 (excluding 7443 and 17581).", 400);
                next.port = static_cast<uint16_t>(p);
            }
            if (body.boolean("rotateToken", false) || (next.enabled && next.token.empty())) {
                std::string tokErr;
                next.token = generateDirectToken(&tokErr);
                if (next.token.empty()) return replyError(res, tokErr.empty() ? "Failed to generate random token" : tokErr, 500);
            }
            const bool revokeDirect = (!next.enabled && prev.enabled) || (next.token != prev.token);
            std::string applyErr;
            if (!applyDirectConfigLocked(next, !test, &applyErr)) {
                return replyError(res, applyErr.empty() ? "Could not apply Direct Network settings" : applyErr, 500);
            }
            if (revokeDirect) {
                std::lock_guard lock(mutex);
                for (auto it = sessions.begin(); it != sessions.end(); ) {
                    if (it->second.direct) {
                        revoked.push_back(std::move(it->second.session));
                        it = sessions.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            std::lock_guard lock(mutex);
            reply(res, directStatusDoc(directCfg, directError, true));
        }
        // Release revoked Direct sessions after both locks.
    });
    server.Post("/api/lan/resolve", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local access required.", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc || !bodyDoc.root().isObject()) return replyError(res, "Expected a JSON object", 400);
        const std::string targetId = bodyDoc.root().str("deviceId");
        auto found = lan_id::resolveOnLan(targetId, 1200u);
        auto out = MutJsonDoc::object();
        out.root().set("found", found.found)
                  .set("deviceId", found.deviceId)
                  .set("ip", found.ip)
                  .set("port", static_cast<int>(found.port))
                  .set("name", found.hostName)
                  .set("error", found.error);
        if (found.found) {
            out.root().set("url", directBaseURL(found.ip, found.port));
        }
        reply(res, out);
    });
    server.Post("/api/wan", [&](const Req& r, Res& res) {
        if (!local(r) || (test && !options)) return replyError(res, "Local access required.", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc || !bodyDoc.root().isObject()) return replyError(res, "Expected a JSON object", 400);
        auto body = bodyDoc.root();
        WanConfig next = wanClient.config();
        if (body["enabled"].isBool()) next.enabled = body.boolean("enabled");
        if (body["rendezvousUrl"].isString()) {
            auto u = body.str("rendezvousUrl");
            if (!u.empty()) next.rendezvousUrl = std::move(u);
        }
        if (body["accessPin"].isString()) {
            auto p = body.str("accessPin");
            while (!p.empty() && (p.front() == ' ' || p.front() == '\t' || p.front() == '\r' || p.front() == '\n')) p.erase(p.begin());
            while (!p.empty() && (p.back() == ' ' || p.back() == '\t' || p.back() == '\r' || p.back() == '\n')) p.pop_back();
            next.accessPin = std::move(p);
        }
        if (body["pinMode"].isString()) {
            auto pm = body.str("pinMode");
            if (pm == "keep" || pm == "custom" || pm == "rotate") next.pinMode = std::move(pm);
        }
        if (body.boolean("rotatePin", false)) {
            next.accessPin = generateDirectToken();
        }
        if (body["deviceId"].isString()) next.deviceId = body.str("deviceId");
        const bool regen = body.boolean("regenerateId", false);
        std::string err;
        if (!wanClient.applyConfig(next, !test, regen, &err)) {
            return replyError(res, err.empty() ? "Could not apply WAN settings" : err, 400);
        }
        // Keep LAN Direct token in sync with the unified 4-digit PIN when provided
        if (!next.accessPin.empty()) {
            std::lock_guard dlock(directServerMutex);
            DirectConfig dNext;
            {
                std::lock_guard lock(mutex);
                dNext = directCfg;
            }
            if (dNext.token != next.accessPin) {
                dNext.token = next.accessPin;
                applyDirectConfigLocked(dNext, !test);
            }
        }
        reply(res, wanClient.statusDoc(true));
    });
    server.Post("/api/sessions/disconnect-all", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local access required.", 403);
        int count = 0;
        std::vector<std::shared_ptr<Session>> kicked;
        {
            std::lock_guard lock(mutex);
            count = static_cast<int>(sessions.size());
            for (auto& [sid, active] : sessions) {
                if (active.session) kicked.push_back(std::move(active.session));
            }
            sessions.clear();
        }
        const std::string msg = R"({"type":"peer_disconnected","reason":"host_disconnect"})";
        for (const auto& s : kicked) {
            s->sendMessage(msg);
        }
        kicked.clear();
        const int tunnelCount = wanClient.activeTunnelCount();
        wanClient.disconnectAllSessions();
        auto doc = MutJsonDoc::object();
        doc.root().set("ok", true).set("disconnected", count + tunnelCount);
        reply(res, doc);
    });
    server.Post("/api/sessions/disconnect", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local access required.", 403);
        auto bodyDoc = parseBody(r.body);
        std::string targetId = (bodyDoc && bodyDoc.root().isObject()) ? bodyDoc.root().str("id") : std::string();
        if (targetId.empty()) return replyError(res, "Missing session id", 400);
        if (targetId == "__tunnel__") {
            wanClient.disconnectAllSessions();
            auto doc = MutJsonDoc::object();
            doc.root().set("ok", true);
            reply(res, doc);
            return;
        }
        std::shared_ptr<Session> kicked;
        {
            std::lock_guard lock(mutex);
            if (auto it = sessions.find(targetId); it != sessions.end()) {
                kicked = std::move(it->second.session);
                sessions.erase(it);
            }
        }
        if (kicked) {
            kicked->sendMessage(R"({"type":"peer_disconnected","reason":"host_disconnect"})");
            kicked.reset();
        }
        auto doc = MutJsonDoc::object();
        doc.root().set("ok", true);
        reply(res, doc);
    });
    auto resolveDefaultUserRecDir = [&]() -> std::wstring {
        auto tryToken = [](HANDLE tok) -> std::wstring {
            PWSTR docsPath = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, tok, &docsPath)) && docsPath) {
                std::wstring p(docsPath);
                CoTaskMemFree(docsPath);
                if (!p.empty() && p.find(L"systemprofile") == std::wstring::npos &&
                    p.find(L"\\Public\\") == std::wstring::npos) {
                    return fs::join(p, L"AnyMoon Recorder");
                }
            }
            if (tok) {
                wchar_t prof[MAX_PATH]{};
                DWORD len = ARRAYSIZE(prof);
                if (GetUserProfileDirectoryW(tok, prof, &len) && prof[0]) {
                    std::wstring p(prof);
                    if (p.find(L"systemprofile") == std::wstring::npos) {
                        return fs::join(fs::join(p, L"Documents"), L"AnyMoon Recorder");
                    }
                }
            }
            return {};
        };
        // 1) Active interactive user token (works cleanly even when Host runs as SYSTEM Service)
        DWORD sid = WTSGetActiveConsoleSessionId();
        if (sid == 0xFFFFFFFF) {
            PWTS_SESSION_INFOW sis = nullptr;
            DWORD cnt = 0;
            if (WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &sis, &cnt) && sis) {
                for (DWORD i = 0; i < cnt; ++i) {
                    if (sis[i].SessionId != 0 && sis[i].State == WTSActive) { sid = sis[i].SessionId; break; }
                }
                WTSFreeMemory(sis);
            }
        }
        if (sid != 0xFFFFFFFF) {
            HANDLE userTok = nullptr;
            if (WTSQueryUserToken(sid, &userTok) && userTok) {
                auto found = tryToken(userTok);
                CloseHandle(userTok);
                if (!found.empty()) return found;
            }
        }
        // 2) Current process user token / USERPROFILE
        if (auto found = tryToken(nullptr); !found.empty()) return found;
        wchar_t up[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"USERPROFILE", up, ARRAYSIZE(up)) > 0 && up[0]) {
            std::wstring p(up);
            if (p.find(L"systemprofile") == std::wstring::npos) {
                return fs::join(fs::join(p, L"Documents"), L"AnyMoon Recorder");
            }
        }
        return L"C:\\Users\\Public\\Documents\\AnyMoon Recorder";
    };
    auto resolveRecordingsDir = [&]() -> std::wstring {
        auto doc = settings::read();
        if (doc.isObject()) {
            std::string saved = doc.root().str("recordingsDir");
            while (!saved.empty() && (saved.front() == ' ' || saved.front() == '\t')) saved.erase(saved.begin());
            while (!saved.empty() && (saved.back() == ' ' || saved.back() == '\t')) saved.pop_back();
            if (!saved.empty() &&
                _stricmp(saved.c_str(), "C:\\Users\\Public\\Documents\\AnyMoon Recorder") != 0) {
                return i18n::toWide(saved);
            }
        }
        return resolveDefaultUserRecDir();
    };
    // Ensure Documents\AnyMoon Recorder exists right on startup (like Camtasia)
    if (!test) {
        auto initRecDir = resolveRecordingsDir();
        if (!initRecDir.empty()) {
            fs::createDirectories(initRecDir);
            auto curDoc = settings::read();
            std::string curSaved = curDoc.isObject() ? curDoc.root().str("recordingsDir") : std::string();
            if (curSaved.empty() || _stricmp(curSaved.c_str(), "C:\\Users\\Public\\Documents\\AnyMoon Recorder") == 0) {
                std::string u8 = i18n::toUtf8(initRecDir);
                settings::update([&](MutJsonVal root) { root.set("recordingsDir", u8); });
            }
        }
    }
    server.Post("/api/recordings/open", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local access required.", 403);
        std::wstring dirW = resolveRecordingsDir();
        fs::createDirectories(dirW);
        std::wstring target = dirW;
        if (auto bodyDoc = parseBody(r.body); bodyDoc && bodyDoc.root().isObject()) {
            std::string p = bodyDoc.root().str("path");
            if (!p.empty()) {
                std::wstring pw = i18n::toWide(p);
                if (fs::exists(pw)) target = pw;
            }
        }
        std::wstring args = fs::isRegularFile(target) ? (L"/select,\"" + target + L"\"") : (L"\"" + target + L"\"");
        HANDLE userTok = nullptr;
        DWORD sid = WTSGetActiveConsoleSessionId();
        bool launched = false;
        if (sid != 0xFFFFFFFF && WTSQueryUserToken(sid, &userTok) && userTok) {
            std::wstring cmd = L"explorer.exe " + args;
            STARTUPINFOW si{sizeof(si)};
            wchar_t desk[] = L"winsta0\\default";
            si.lpDesktop = desk;
            PROCESS_INFORMATION pi{};
            if (CreateProcessAsUserW(userTok, nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                     0, nullptr, dirW.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                launched = true;
            }
            CloseHandle(userTok);
        }
        if (!launched) {
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), dirW.c_str(), SW_SHOWNORMAL);
        }
        auto out = MutJsonDoc::object();
        out.root().set("ok", true).set("dir", i18n::toUtf8(dirW));
        reply(res, out);
    });
    server.Post("/api/recordings/config", [&](const Req& r, Res& res) {
        if (!local(r)) return replyError(res, "Local access required.", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc || !bodyDoc.root().isObject()) return replyError(res, "Expected a JSON object", 400);
        std::string dirUtf8 = bodyDoc.root().str("recordingsDir");
        while (!dirUtf8.empty() && (dirUtf8.front() == ' ' || dirUtf8.front() == '\t')) dirUtf8.erase(dirUtf8.begin());
        while (!dirUtf8.empty() && (dirUtf8.back() == ' ' || dirUtf8.back() == '\t')) dirUtf8.pop_back();
        if (dirUtf8.empty()) {
            dirUtf8 = i18n::toUtf8(resolveRecordingsDir());
        }
        std::wstring dirW = i18n::toWide(dirUtf8);
        fs::createDirectories(dirW);
        std::string err;
        if (!settings::update([&](MutJsonVal root) { root.set("recordingsDir", dirUtf8); }, &err)) {
            return replyError(res, err.empty() ? "Could not save recordings folder" : err, 500);
        }
        auto out = MutJsonDoc::object();
        out.root().set("ok", true).set("recordingsDir", dirUtf8);
        reply(res, out);
    });
    server.Post("/api/recordings/save", [&](const Req& r, Res& res, const http::ContentReader& reader) {
        if (!local(r)) return replyError(res, "Local access required.", 403);
        std::string rawName = r.get_header_value("X-Recording-Filename");
        std::string safeName;
        safeName.reserve(128);
        for (unsigned char ch : rawName) {
            if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-') {
                safeName.push_back(static_cast<char>(ch));
                if (safeName.size() >= 120) break;
            }
        }
        while (!safeName.empty() && safeName.front() == '.') safeName.erase(safeName.begin());
        auto endsWithCI = [](const std::string& s, const char* suf) {
            size_t sl = std::strlen(suf);
            if (s.size() < sl) return false;
            return _stricmp(s.c_str() + s.size() - sl, suf) == 0;
        };
        if (safeName.empty() || safeName.find("..") != std::string::npos ||
            (!endsWithCI(safeName, ".webm") && !endsWithCI(safeName, ".mp4") && !endsWithCI(safeName, ".png"))) {
            safeName = "anymoon-recording.webm";
        }
        std::wstring dirW = resolveRecordingsDir();
        fs::createDirectories(dirW);
        std::wstring fullPath = fs::join(dirW, i18n::toWide(safeName));
        HANDLE fh = CreateFileW(fullPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (fh == INVALID_HANDLE_VALUE) {
            return replyError(res, "Could not create recording file in target folder.", 500);
        }
        constexpr uint64_t kMaxRecordingBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
        uint64_t totalBytes = 0;
        bool writeFailed = false;
        reader([&](const char* data, size_t len) -> bool {
            if (len == 0) return true;
            if (totalBytes + len > kMaxRecordingBytes) { writeFailed = true; return false; }
            DWORD written = 0;
            if (!WriteFile(fh, data, static_cast<DWORD>(len), &written, nullptr) || written != len) {
                writeFailed = true;
                return false;
            }
            totalBytes += written;
            return true;
        });
        CloseHandle(fh);
        if (writeFailed || totalBytes == 0) {
            DeleteFileW(fullPath.c_str());
            return replyError(res, "Failed writing recording data to disk.", 500);
        }
        auto out = MutJsonDoc::object();
        out.root().set("ok", true)
                  .set("path", i18n::toUtf8(fullPath))
                  .set("bytes", static_cast<double>(totalBytes));
        reply(res, out);
    });
    if (port == 0) port = server.bind_to_any_port("127.0.0.1");
    else if (!server.bind_to_port("127.0.0.1", port)) port = -1;
    if (port <= 0) {
        if (errOut) *errOut = "AnyMoon port is already in use";
        return false;
    }
    localHost = "127.0.0.1:" + std::to_string(port);
    if (!test && directCfg.enabled) {
        std::lock_guard dlock(directServerMutex);
        if (!applyDirectConfigLocked(directCfg, false)) {
            directBindPending.store(true, std::memory_order_release);
        }
    }
    rtc.startHevcProbe();
    if (!test) {
        wanClient.start();
        lanIdResponder.start();
    }
    if (test) refresh();
    std::jthread maintenance([&](std::stop_token stop){
        if (!test && !stop.stop_requested() && !quitting) refresh();
        unsigned ticks = 0;
        bool powerActive = false;
        while (!stop.stop_requested() && !quitting) {
            Sleep(200);
            bool hasSessions = false;
            if (++ticks % 5 == 0) {
                std::vector<std::shared_ptr<Session>> expired;
                {
                    std::lock_guard lock(mutex);
                    for (const auto& [k, active] : sessions) {
                        auto d = active.session->diagnostics();
                        if (!d.error.empty()) {
                            lastSessionError = d.error;
                            lastSessionErrorAtMs = GetTickCount64();
                        } else if (d.connectedAtMs > lastSessionErrorAtMs) {
                            lastSessionError.clear();
                        }
                    }
                    for (auto it = sessions.begin(); it != sessions.end(); ) {
                        if (it->second.session->expired()) {
                            expired.push_back(std::move(it->second.session));
                            it = sessions.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    hasSessions = !sessions.empty();
                    if (restorePending && sessions.empty()) {
                        auto now=Clock::now();
                        if (!idleSince) idleSince=now;
                        if (now-*idleSince >= std::chrono::seconds(3)) {
                            restorePending=!restoreModes();
                            idleSince=now;
                        }
                    }
                }
                // Release expired sessions outside `mutex`.
            } else {
                std::lock_guard lock(mutex);
                hasSessions = !sessions.empty();
            }
            if (hasSessions != powerActive) {
                powerActive = hasSessions;
                if (powerActive) {
                    transfer.syncSequence();
                    if (!test) updaterMgr.checkIfStale(resolvedLanguage(), skippedUpdateVersion());
                }
                SetThreadExecutionState(powerActive
                    ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)
                    : ES_CONTINUOUS);
            }
            if (!test && directBindPending.load(std::memory_order_acquire) && ticks % 10 == 0) {
                std::lock_guard dlock(directServerMutex);
                DirectConfig retryCfg;
                {
                    std::lock_guard lock(mutex);
                    retryCfg = directCfg;
                }
                if (!retryCfg.enabled) {
                    directBindPending.store(false, std::memory_order_release);
                } else if (!directServer || boundDirectPort != retryCfg.port) {
                    applyDirectConfigLocked(retryCfg, false);
                } else {
                    directBindPending.store(false, std::memory_order_release);
                }
            }
            if (!test && ticks == 75 && !rtc.hevcSupported()) {
                HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                rtc.ensureHevcSupported();
                if (SUCCEEDED(hrCom)) CoUninitialize();
            }
            if (!test && (ticks == 40 || ticks % 720 == 0)) {
                updaterMgr.checkAsync(resolvedLanguage(), skippedUpdateVersion());
            }
            static std::string lastAutoUpdateAttemptVer;
            if (!test && !hasSessions && ticks % 40 == 0) {
                auto usnap = updaterMgr.snapshot();
                if (usnap.phase == updater::RemotePhase::Available &&
                    !usnap.available.empty() &&
                    usnap.available != lastAutoUpdateAttemptVer) {
                    lastAutoUpdateAttemptVer = usnap.available;
                    bool panelOpen = (FindWindowW(L"AnyMoon.NativePanel", nullptr) != nullptr);
                    updaterMgr.installAvailable(panelOpen, 0);
                }
            }
            if (hasSessions && ticks % 2 == 0) {
                if (auto event = transfer.pollClipboard()) {
                    std::vector<std::shared_ptr<Session>> targets;
                    {
                        std::lock_guard lock(mutex);
                        targets.reserve(sessions.size());
                        for (const auto& [k, active] : sessions) targets.push_back(active.session);
                    }
                    for (const auto& s : targets) s->sendMessage(*event);
                }
            }
            if (ticks % 100 == 0) expireAuthFailures(mutex, authFailures);
            bool online = false;
            {
                std::lock_guard lock(mutex);
                online = !net.authority.empty();
            }
            if ((online && ticks % 100 == 0) || (!online && ticks % 40 == 0)) refresh();
        }
        if (powerActive) SetThreadExecutionState(ES_CONTINUOUS);
        server.stop();
    });
    if (options && options->listening) options->listening(port);
    server.listen_after_bind();
    lanIdResponder.stop();
    wanClient.stop();
    stopDirectServer();
    maintenance.request_stop();
    maintenance.join();
    joinProgDisc();
    sessions.clear();
    if (physicalModes) restoreModes();
    return true;
}
}
