#pragma once

namespace radio {

// Lightweight local HTTP/1.1 server (127.0.0.1:16380..16389) serving the Chinese Web UI,
// offline Nayuki QR SVG endpoint, and JSON control API.
class WebServer {
public:
    static WebServer& instance();

    // Loopback only. Call stop() outside DllMain, before shutting down the engine.
    int start(int preferredPort = 16380);
    void stop();
    int port() const;

private:
    WebServer() = default;
};

}  // namespace radio
