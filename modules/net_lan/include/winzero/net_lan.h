#pragma once

#include "winzero/canvas.h"
#include "winzero/platform.h"

#include <atomic>
#include <memory>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace wz {

// ==============================================================================
// Local LAN Discovery & Windows Firewall (read-only COM inspection)
// ==============================================================================

struct LanAddress {
    std::string label;
    std::string ip;
    std::string url;
    std::string kind;  // "lan" | "local"
};

struct FirewallPortStatus {
    int port = 0;
    bool open = false;
    std::string rule_name;
    std::string status_text;
    std::string detail_text;
    std::string error;
};

// Detects reachable private LAN IPv4 addresses (filters VPN, Tailscale/CGNAT, WSL, Docker, Hyper-V)
std::vector<LanAddress> DetectLanAddresses(int port);

// Checks Windows Firewall Private profile and rule status via INetFwPolicy2 COM (no PowerShell!)
FirewallPortStatus GetFirewallPortStatus(const std::string& appName, int port);

// Compatibility entry point. Returns status and instructions for manual review.
FirewallPortStatus OpenFirewallPortUac(const std::string& appName, int port);

// ==============================================================================
// Native QR Code Generator (wraps Project Nayuki MIT qrcodegen)
// ==============================================================================

QrMatrix GenerateQrMatrix(const std::string& text);
std::string GenerateQrSvg(const std::string& text);

// ==============================================================================
// Zero-Dependency WinSock2 HTTP/1.1 + RFC 6455 WebSocket Server
// ==============================================================================

struct HttpRequest {
    std::string method;
    std::string path;
    std::map<std::string, std::string> query;
    std::map<std::string, std::string> headers;  // lowercase keys
    std::string body;
};

struct HttpResponse {
    int status = 200;
    std::string status_text = "OK";
    std::string content_type = "text/plain; charset=utf-8";
    std::string body;
    std::string extra_headers;

    static HttpResponse Text(const std::string& text, int status = 200);
    static HttpResponse Json(const std::string& jsonBody, int status = 200);
    static HttpResponse Bytes(const void* data, size_t len, const std::string& contentType, int status = 200);
    static HttpResponse Error(int status, const std::string& message);
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;
    using WsConnectHandler = std::function<std::string()>;  // optional initial greeting message
    using WsMessageHandler = std::function<void(const std::string& message)>;

    HttpServer();
    ~HttpServer();
    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    void Get(const std::string& path, Handler handler);
    void Post(const std::string& path, Handler handler);
    void Route(const std::string& method, const std::string& path, Handler handler, bool prefixMatch = false);
    void ServeStatic(const std::string& urlPrefix, const std::filesystem::path& rootDir);

    // Configure before Start. Mutating requests and WS input require an explicit policy.
    using Authorize = std::function<bool(const HttpRequest&)>;
    void SetAccess(Authorize authorize, std::string httpOrigin = {}, std::string wsOrigin = {});
    void OnWsConnect(WsConnectHandler handler);
    void OnWsMessage(WsMessageHandler handler);
    void OnWsCountChanged(std::function<void(int)> handler);
    void BroadcastWs(const std::string& textPayload);
    int WsClientCount() const;

    // Pass port = 0 for an OS-assigned ephemeral port (query BoundPort() after Start).
    bool Start(const std::string& bindHost = "127.0.0.1", int port = 0, bool enableCors = false);
    void Stop();
    bool IsRunning() const { return running_.load(); }
    int BoundPort() const { return bound_port_.load(); }

private:
    struct RouteEntry {
        std::string method;
        std::string path;
        bool prefix = false;
        Handler handler;
    };
    struct StaticMount {
        std::string prefix;
        std::filesystem::path dir;
    };

    std::atomic<bool> running_{false};
    std::atomic<int> bound_port_{0};
    struct Connection;
    std::mutex lifecycle_mu_;
    mutable std::mutex clients_mu_;
    std::condition_variable work_;
    std::deque<std::shared_ptr<Connection>> pending_;
    std::vector<std::shared_ptr<Connection>> active_;
    std::vector<std::thread> pool_;
    Authorize authorize_;
    std::string http_origin_, ws_origin_;
    bool cors_ = false;
    uintptr_t listen_sock_ = (uintptr_t)(~0ull);
    std::thread accept_thread_;

    mutable std::mutex route_mu_;
    std::vector<RouteEntry> routes_;
    std::vector<StaticMount> mounts_;
    WsConnectHandler ws_connect_;
    WsMessageHandler ws_message_;
    std::function<void(int)> ws_count_cb_;

    void AcceptLoop();
    void Worker();
    void RequestStop();
    void Join();
    void HandleClient(Connection&);
    void HandleWebSocket(Connection&, const std::string& key, bool canWrite);
    HttpResponse DispatchHttp(const HttpRequest& req);
};

}  // namespace wz
