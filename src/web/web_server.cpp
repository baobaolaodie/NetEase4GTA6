#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef WINVER
#define WINVER 0x0A00
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <iterator>
#include <memory>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"
#include "netease_api.h"
#include "qrcodegen.hpp"
#include "radio_engine.h"
#include "web_server.h"
#include "web_ui.h"

using json = nlohmann::json;
using qrcodegen::QrCode;

namespace radio {

namespace {

// Each worker waits for the listener event or handles one connection. The kernel
// backlog bounds queued connections without allocating tasks or a thread per poll.
struct ServerState {
    SOCKET listener = INVALID_SOCKET;
    WSAEVENT ready = WSA_INVALID_EVENT;
    std::thread workers[2];
    SOCKET clients[2] = {INVALID_SOCKET, INVALID_SOCKET};
    std::mutex lock;
    std::atomic<bool> stopping{false};
    bool wsaInited = false;

    void serve(size_t index);
    ~ServerState();
};

// Explicit ownership: DLL process teardown must not join threads or run their
// destructors under the loader lock. Normal stop/unload releases the whole pool.
std::mutex lifecycle;
ServerState* server = nullptr;
std::atomic<int> boundPort{0};

std::string urlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            char hex[3] = {s[i + 1], s[i + 2], 0};
            out.push_back(static_cast<char>(strtol(hex, nullptr, 16)));
            i += 2;
        } else if (s[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string queryParam(const std::string& query, const std::string& key) {
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        if (amp == std::string::npos) amp = query.size();
        size_t eq = query.find('=', pos);
        if (eq != std::string::npos && eq < amp) {
            if (query.substr(pos, eq - pos) == key) {
                return urlDecode(query.substr(eq + 1, amp - eq - 1));
            }
        }
        pos = amp + 1;
    }
    return {};
}

std::string buildQrSvg(const std::string& text) {
    const QrCode qr = QrCode::encodeText(text.c_str(), QrCode::Ecc::MEDIUM);
    const int border = 2;
    const int sz = qr.getSize() + border * 2;
    std::ostringstream sb;
    sb << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
       << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " << sz << " " << sz
       << "\" shape-rendering=\"crispEdges\">\n"
       << "<rect width=\"100%\" height=\"100%\" fill=\"#ffffff\"/>\n"
       << "<path d=\"";
    for (int y = 0; y < qr.getSize(); ++y) {
        for (int x = 0; x < qr.getSize(); ++x) {
            if (qr.getModule(x, y)) {
                sb << "M" << (x + border) << "," << (y + border) << "h1v1h-1z";
            }
        }
    }
    sb << "\" fill=\"#000000\"/>\n</svg>\n";
    return sb.str();
}

void sendResponse(SOCKET sock, int code, const char* statusText, const char* contentType, const std::string& body) {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << code << " " << statusText << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Cache-Control: no-store\r\n"
        << "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
        << "Connection: close\r\n\r\n";
    auto writeAll = [sock](const std::string& data) {
        for (size_t sent = 0; sent < data.size();) {
            int n = send(sock, data.data() + sent, static_cast<int>(std::min<size_t>(data.size() - sent, 65536)), 0);
            if (n <= 0) return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    };
    if (writeAll(hdr.str())) writeAll(body);
}

json trackToJson(const Track& t) {
    return json{
        {"id", t.id},
        {"title", t.title},
        {"artist", t.artist},
        {"album", t.album},
        {"coverUrl", t.coverUrl},
        {"durationMs", t.durationMs},
    };
}

}  // namespace

WebServer& WebServer::instance() {
    static WebServer inst;
    return inst;
}

int WebServer::start(int preferredPort) {
    std::lock_guard<std::mutex> guard(lifecycle);
    if (server) return boundPort.load();
    if (preferredPort < 1 || preferredPort > 65535) return 0;
    auto ws = std::make_unique<ServerState>();
    WSADATA wd{};
    if (WSAStartup(MAKEWORD(2, 2), &wd) != 0) return 0;
    ws->wsaInited = true;
    ws->ready = WSACreateEvent();
    if (ws->ready == WSA_INVALID_EVENT) return 0;

    int chosenPort = 0;
    for (int p = preferredPort; p < preferredPort + 10 && p <= 65535; ++p) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET) break;
        BOOL exclusive = TRUE;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(static_cast<u_short>(p));
        if (setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) == 0 &&
            bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && listen(s, 16) == 0) {
            ws->listener = s;
            chosenPort = p;
            break;
        }
        closesocket(s);
    }
    if (!chosenPort || WSAEventSelect(ws->listener, ws->ready, FD_ACCEPT) != 0) return 0;
    try {
        for (size_t i = 0; i < std::size(ws->workers); ++i)
            ws->workers[i] = std::thread(&ServerState::serve, ws.get(), i);
    } catch (const std::system_error&) {
        return 0;  // Unwind even if only the first worker started.
    }
    RadioEngine::instance().setActiveWebPort(chosenPort);
    RadioEngine::instance().log("Web console started at http://127.0.0.1:" + std::to_string(chosenPort));
    boundPort.store(chosenPort);
    server = ws.release();
    return chosenPort;
}

void WebServer::stop() {
    std::lock_guard<std::mutex> guard(lifecycle);
    boundPort.store(0);
    delete server;
    server = nullptr;
}

int WebServer::port() const {
    return boundPort.load();
}

namespace {

ServerState::~ServerState() {
    {
        std::lock_guard<std::mutex> guard(lock);
        stopping = true;
        if (ready != WSA_INVALID_EVENT) WSASetEvent(ready);
        for (SOCKET client : clients)
            if (client != INVALID_SOCKET) shutdown(client, SD_BOTH);
    }
    for (auto& worker : workers) if (worker.joinable()) worker.join();
    if (listener != INVALID_SOCKET) closesocket(listener);
    if (ready != WSA_INVALID_EVENT) WSACloseEvent(ready);
    if (wsaInited) WSACleanup();
}

void handleClient(SOCKET sock, const std::atomic<bool>& stopping);

void ServerState::serve(size_t index) {
    while (WSAWaitForMultipleEvents(1, &ready, FALSE, WSA_INFINITE, FALSE) == WSA_WAIT_EVENT_0) {
        SOCKET client;
        {
            std::lock_guard<std::mutex> guard(lock);
            if (stopping) return;
            WSANETWORKEVENTS events{};
            if (WSAEnumNetworkEvents(listener, ready, &events) != 0) return;
            if (!(events.lNetworkEvents & FD_ACCEPT)) continue;
            client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET) continue;
            clients[index] = client;
        }
        // Accepted sockets inherit event selection and nonblocking mode.
        u_long blocking = 0;
        if (WSAEventSelect(client, nullptr, 0) == 0 && ioctlsocket(client, FIONBIO, &blocking) == 0) {
            try {
                handleClient(client, stopping);
            } catch (...) {
                // A malformed request or failed serialization must not terminate the game.
            }
        }
        {
            std::lock_guard<std::mutex> guard(lock);
            clients[index] = INVALID_SOCKET;
        }
        closesocket(client);
    }
}

void handleClient(SOCKET sock, const std::atomic<bool>& stopping) {
    DWORD timeoutMs = 4000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    constexpr size_t maxRequest = 256 * 1024;
    const auto deadline = GetTickCount64() + timeoutMs;
    std::string req;
    char buf[4096];
    size_t headerEnd = std::string::npos;
    size_t contentLen = 0;
    // A Windows blocking recv may outlive shutdown(SD_BOTH) on an idle browser connection.
    while (!stopping && req.size() < maxRequest && GetTickCount64() < deadline) {
        fd_set reads; FD_ZERO(&reads); FD_SET(sock, &reads);
        timeval slice{0, 100000};
        const int ready = select(0, &reads, nullptr, nullptr, &slice);
        if (ready == SOCKET_ERROR || stopping) return;
        if (!ready) continue;
        int n = recv(sock, buf, static_cast<int>(std::min(sizeof buf, maxRequest - req.size())), 0);
        if (n <= 0) return;
        req.append(buf, static_cast<size_t>(n));
        if (headerEnd == std::string::npos) {
            headerEnd = req.find("\r\n\r\n");
            if (headerEnd == std::string::npos) continue;
            std::string headers = req.substr(0, headerEnd);
            for (auto& ch : headers) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (headers.find("\r\ntransfer-encoding:") != std::string::npos) return;
            const std::string field = "\r\ncontent-length:";
            const size_t pos = headers.find(field);
            if (pos != std::string::npos) {
                if (headers.find(field, pos + 1) != std::string::npos) return;
                size_t i = headers.find_first_not_of(" \t", pos + field.size());
                if (i == std::string::npos || headers[i] < '0' || headers[i] > '9') return;
                while (i < headers.size() && headers[i] >= '0' && headers[i] <= '9') {
                    contentLen = 10 * contentLen + (headers[i++] - '0');
                    if (contentLen > maxRequest - headerEnd - 4) return;
                }
                i = headers.find_first_not_of(" \t", i);
                if (i != std::string::npos && headers[i] != '\r') return;
            }
        }
        if (req.size() >= headerEnd + 4 + contentLen) break;
    }
    if (headerEnd == std::string::npos || req.size() < headerEnd + 4 + contentLen) return;

    size_t firstLineEnd = req.find("\r\n");
    std::string firstLine = req.substr(0, firstLineEnd);
    std::istringstream fls(firstLine);
    std::string method, target;
    fls >> method >> target;
    std::string path = target, query;
    size_t qpos = target.find('?');
    if (qpos != std::string::npos) {
        path = target.substr(0, qpos);
        query = target.substr(qpos + 1);
    }
    std::string body = req.substr(headerEnd + 4, contentLen);

    // Only the browser on our own loopback origin can change this profile.
    const std::string host = "127.0.0.1:" + std::to_string(boundPort.load());
    const std::string origin = "http://" + host;
    std::istringstream fields(req.substr(firstLineEnd+2, headerEnd-firstLineEnd-2));
    bool validHost = false, isJson = false;
    std::string field;
    while (std::getline(fields,field)) {
        if (!field.empty() && field.back() == '\r') field.pop_back();
        const auto colon = field.find(':');
        if (colon == std::string::npos) return;
        auto name = field.substr(0,colon);
        for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
        const auto pos = field.find_first_not_of(" \t",colon+1);
        auto value = pos == std::string::npos ? std::string{} : field.substr(pos);
        if (name == "host") { if (validHost || value != host) return; validHost = true; }
        if (name == "origin" && value != origin) return;
        if (name == "sec-fetch-site" && value == "cross-site") return;
        if (name == "content-type") isJson = value.substr(0,value.find(';')) == "application/json";
    }
    if (!validHost || (method == "POST" && !isJson)) return;
    auto reply = [&](const json& data) {
        sendResponse(sock,200,"OK","application/json; charset=utf-8",data.dump());
    };
    auto& eng = RadioEngine::instance();

    if (method == "GET" && (path == "/" || path == "/index.html")) {
        sendResponse(sock, 200, "OK", "text/html; charset=utf-8", kWebUiHtml);
    } else if (method == "GET" && path == "/api/qr/svg") {
        std::string text = queryParam(query, "text");
        if (text.empty()) {
            sendResponse(sock, 400, "Bad Request", "text/plain", "missing text");
        } else {
            sendResponse(sock, 200, "OK", "image/svg+xml; charset=utf-8", buildQrSvg(text));
        }
    } else if (method == "GET" && path == "/api/qr/create") {
        std::string key, url, err;
        bool ok = eng.qrCreate(key, url, err);
        json j = {{"ok", ok}, {"key", key}, {"url", url}, {"error", err}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "GET" && path == "/api/qr/check") {
        std::string key = queryParam(query, "key");
        QrCheckResult r = eng.qrCheck(key);
        json j = {{"code", r.code}, {"message", r.message}, {"nickname", r.nickname}, {"avatarUrl", r.avatarUrl}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "POST" && path == "/api/logout") {
        reply({{"ok",eng.logout()}});
    } else if (method == "POST" && path == "/api/account/refresh") {
        eng.refreshAccountAsync(); reply({{"ok",true}});
    } else if (method == "GET" && path == "/api/state") {
        const auto s = eng.getSnapshot();
        reply({{"authState",s.authState},{"statusHint",s.statusHint},{"loading",s.loading},
            {"account",{{"loggedIn",s.account.loggedIn},{"nickname",s.account.nickname}}},
            {"currentPlaylistId",s.currentPlaylistId},{"currentPlaylistName",s.currentPlaylistName},
            {"currentIndex",s.currentIndex},{"queueSize",s.queueSize},
            {"config",{{"playMode",s.config.playMode},{"quality",s.config.quality},
                       {"firstTrack",s.config.firstTrack},
                       {"stationLanguage",s.config.stationLanguage},{"pauseOnExit",s.config.pauseOnExit},
                       {"liveRadio",s.config.liveRadio},{"lastPlaylistId",s.config.lastPlaylistId}}}});
    } else if (method == "POST" && path == "/api/config") {
        const auto data = json::parse(body,nullptr,false);
        if (!data.is_object()) {reply({{"ok",false}});return;}
        try {
            auto cfg = eng.getConfig();
            cfg.playMode = data.value("playMode",cfg.playMode);
            cfg.quality = data.value("quality",cfg.quality);
            cfg.liveRadio = data.value("liveRadio",cfg.liveRadio);
            cfg.pauseOnExit = data.value("pauseOnExit",cfg.pauseOnExit);
            cfg.stationLanguage = data.value("stationLanguage",cfg.stationLanguage);
            const auto& lang = cfg.stationLanguage;
            const bool valid = (lang=="auto" || lang=="zh-CN" || lang=="zh-TW" || lang=="en") &&
                cfg.playMode>=0 && cfg.playMode<=2 && cfg.quality>=0 && cfg.quality<=2;
            reply({{"ok",valid && eng.updateConfig(cfg)}});
        } catch (...) {reply({{"ok",false}});}
    } else if (!eng.getSnapshot().account.loggedIn) {
        reply({{"ok",false},{"error","请先登录"}});
    } else if (method == "GET" && path == "/api/playlists") {
        auto pls = eng.getPlaylists();
        json arr = json::array();
        for (const auto& p : pls) {
            arr.push_back({{"id", p.id}, {"name", p.name}, {"coverUrl", p.coverUrl}, {"trackCount", p.trackCount}, {"isSpecial", p.isSpecial}});
        }
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", arr.dump());
    } else if (method == "GET" && path == "/api/queue") {
        auto q = eng.getQueue();
        auto s = eng.getSnapshot();
        json arr = json::array();
        for (const auto& t : q) arr.push_back(trackToJson(t));
        json j = {{"currentIndex", s.currentIndex}, {"tracks", arr}};
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", j.dump());
    } else if (method == "POST" && path == "/api/playlist/load") {
        const auto data = json::parse(body,nullptr,false);
        if (!data.contains("id") || !data["id"].is_string()) { reply({{"ok",false}}); return; }
        const auto id = data["id"].get<std::string>();
        const auto lists = eng.getPlaylists();
        const bool valid = std::any_of(lists.begin(),lists.end(),[&](const Playlist& p){return p.id==id;});
        if (valid) eng.loadPlaylistAsync(id,false);
        reply({{"ok",valid}});
    } else if (method == "GET" && path == "/api/search") {
        std::string q = queryParam(query, "q");
        std::string err;
        auto tracks = eng.searchSongs(q, err);
        json arr = json::array();
        for (const auto& t : tracks) arr.push_back(trackToJson(t));
        sendResponse(sock, 200, "OK", "application/json; charset=utf-8", json{{"ok", err.empty()}, {"error", err}, {"tracks", arr}}.dump());
    } else if (method == "POST" && path == "/api/track/random") {
        reply({{"ok",eng.clearFirstTrack()}});
    } else if (method == "POST" && path == "/api/track/select") {
        const auto data = json::parse(body,nullptr,false);
        reply({{"ok",data.contains("index") && data["index"].is_number_integer() && eng.playTrackAt(data["index"].get<int>())}});
    } else if (method == "POST" && path == "/api/track/select-single") {
        try {
            const auto data = json::parse(body);
            Track t; t.id = data.at("id").get<int64_t>();
            t.title = data.at("title").get<std::string>();
            t.artist = data.value("artist",std::string{});
            reply({{"ok",eng.playSingleTrack(t)}});
        } catch (...) { reply({{"ok",false}}); }
    } else {
        sendResponse(sock, 404, "Not Found", "text/plain; charset=utf-8", "Not Found");
    }
}

}  // namespace
}  // namespace radio
