#include "winzero/net_lan.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <sstream>

namespace wz {

namespace {

std::string StatusTextFor(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        default: return "OK";
    }
}

std::string ContentTypeForExt(const std::string& ext) {
    std::string e = ToLowerAscii(ext);
    if (e == ".html" || e == ".htm") return "text/html; charset=utf-8";
    if (e == ".js" || e == ".mjs") return "application/javascript; charset=utf-8";
    if (e == ".css") return "text/css; charset=utf-8";
    if (e == ".json" || e == ".webmanifest") return "application/json; charset=utf-8";
    if (e == ".png") return "image/png";
    if (e == ".jpg" || e == ".jpeg") return "image/jpeg";
    if (e == ".webp") return "image/webp";
    if (e == ".svg") return "image/svg+xml";
    if (e == ".ico") return "image/x-icon";
    if (e == ".txt") return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

bool SendAll(SOCKET s, const void* buf, size_t len) {
    const char* p = (const char*)buf;
    size_t left = len;
    while (left > 0) {
        int n = send(s, p, (int)std::min<size_t>(left, 65536), 0);
        if (n <= 0) return false;
        p += n;
        left -= (size_t)n;
    }
    return true;
}

bool SendWsFrame(SOCKET s, const std::string& payload, uint8_t opcode = 0x1) {
    std::vector<uint8_t> frame;
    frame.reserve(payload.size() + 10);
    frame.push_back((uint8_t)(0x80 | (opcode & 0x0f)));
    size_t n = payload.size();
    if (n <= 125) {
        frame.push_back((uint8_t)n);
    } else if (n <= 65535) {
        frame.push_back(126);
        frame.push_back((uint8_t)((n >> 8) & 0xff));
        frame.push_back((uint8_t)(n & 0xff));
    } else {
        frame.push_back(127);
        for (int i = 7; i >= 0; i--) frame.push_back((uint8_t)((n >> (i * 8)) & 0xff));
    }
    frame.insert(frame.end(), payload.begin(), payload.end());
    return SendAll(s, frame.data(), frame.size());
}

std::map<std::string, std::string> ParseQueryString(const std::string& qs) {
    std::map<std::string, std::string> out;
    size_t pos = 0;
    while (pos < qs.size()) {
        size_t amp = qs.find('&', pos);
        std::string pair = qs.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        pos = (amp == std::string::npos) ? qs.size() : amp + 1;
        size_t eq = pair.find('=');
        if (eq == std::string::npos) out[UrlDecode(pair)] = "";
        else out[UrlDecode(pair.substr(0, eq))] = UrlDecode(pair.substr(eq + 1));
    }
    return out;
}

void EnsureWsaInit() {
    static const bool inited = []() {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    (void)inited;
}

}  // namespace

HttpResponse HttpResponse::Text(const std::string& text, int status) {
    return {status, StatusTextFor(status), "text/plain; charset=utf-8", text, ""};
}

HttpResponse HttpResponse::Json(const std::string& jsonBody, int status) {
    return {status, StatusTextFor(status), "application/json; charset=utf-8", jsonBody, ""};
}

HttpResponse HttpResponse::Bytes(const void* data, size_t len, const std::string& contentType, int status) {
    HttpResponse r;
    r.status = status;
    r.status_text = StatusTextFor(status);
    r.content_type = contentType;
    if (data && len > 0) r.body.assign((const char*)data, len);
    return r;
}

HttpResponse HttpResponse::Error(int status, const std::string& message) {
    std::string escaped;
    escaped.reserve(message.size());
    for (char c : message) {
        if (c == '"' || c == '\\') escaped.push_back('\\');
        if (c == '\n') { escaped += "\\n"; continue; }
        if (c == '\r') continue;
        escaped.push_back(c);
    }
    return Json("{\"error\":\"" + escaped + "\"}", status);
}

HttpServer::HttpServer() = default;
HttpServer::~HttpServer() { Stop(); }

void HttpServer::Get(const std::string& path, Handler handler) {
    Route("GET", path, std::move(handler), false);
}

void HttpServer::Post(const std::string& path, Handler handler) {
    Route("POST", path, std::move(handler), false);
}

void HttpServer::Route(const std::string& method, const std::string& path, Handler handler, bool prefixMatch) {
    std::lock_guard<std::mutex> lk(route_mu_);
    routes_.push_back({method, path, prefixMatch, std::move(handler)});
}

void HttpServer::ServeStatic(const std::string& urlPrefix, const std::filesystem::path& rootDir) {
    std::lock_guard<std::mutex> lk(route_mu_);
    mounts_.push_back({urlPrefix, rootDir});
}

void HttpServer::OnWsConnect(WsConnectHandler handler) {
    std::lock_guard<std::mutex> lk(route_mu_);
    ws_connect_ = std::move(handler);
}

void HttpServer::OnWsMessage(WsMessageHandler handler) {
    std::lock_guard<std::mutex> lk(route_mu_);
    ws_message_ = std::move(handler);
}

void HttpServer::OnWsCountChanged(std::function<void(int)> handler) {
    std::lock_guard<std::mutex> lk(route_mu_);
    ws_count_cb_ = std::move(handler);
}

int HttpServer::WsClientCount() const {
    std::lock_guard<std::mutex> lk(ws_mu_);
    return (int)ws_clients_.size();
}

void HttpServer::BroadcastWs(const std::string& textPayload) {
    std::vector<uintptr_t> clients;
    {
        std::lock_guard<std::mutex> lk(ws_mu_);
        clients = ws_clients_;
    }
    for (uintptr_t raw : clients) {
        SendWsFrame((SOCKET)raw, textPayload, 0x1);
    }
}

bool HttpServer::Start(const std::string& bindHost, int port, bool enableCors) {
    if (running_.load()) return true;
    EnsureWsaInit();
    cors_ = enableCors;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;

    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (bindHost.empty() || bindHost == "0.0.0.0") {
        addr.sin_addr.s_addr = INADDR_ANY;
    } else if (inet_pton(AF_INET, bindHost.c_str(), &addr.sin_addr) != 1) {
        closesocket(s);
        return false;
    }

    if (bind(s, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR || listen(s, SOMAXCONN) == SOCKET_ERROR) {
        closesocket(s);
        return false;
    }

    sockaddr_in bound{};
    int blen = sizeof(bound);
    if (getsockname(s, (sockaddr*)&bound, &blen) == 0) {
        bound_port_.store((int)ntohs(bound.sin_port));
    } else {
        bound_port_.store(port);
    }

    listen_sock_ = (uintptr_t)s;
    running_.store(true);
    accept_thread_ = std::thread(&HttpServer::AcceptLoop, this);
    return true;
}

void HttpServer::Stop() {
    if (!running_.exchange(false)) return;

    if (listen_sock_ != (uintptr_t)INVALID_SOCKET) {
        closesocket((SOCKET)listen_sock_);
        listen_sock_ = (uintptr_t)INVALID_SOCKET;
    }
    {
        std::lock_guard<std::mutex> lk(ws_mu_);
        for (uintptr_t raw : ws_clients_) {
            shutdown((SOCKET)raw, SD_BOTH);
            closesocket((SOCKET)raw);
        }
        ws_clients_.clear();
    }
    if (accept_thread_.joinable()) accept_thread_.join();
    bound_port_.store(0);
}

void HttpServer::AcceptLoop() {
    while (running_.load()) {
        SOCKET client = accept((SOCKET)listen_sock_, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            if (!running_.load()) break;
            Sleep(10);
            continue;
        }
        std::thread([this, raw = (uintptr_t)client]() { HandleClient(raw); }).detach();
    }
}

void HttpServer::HandleClient(uintptr_t rawSock) {
    SOCKET s = (SOCKET)rawSock;
    DWORD tv = 8000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));

    std::string reqRaw;
    char buf[4096];
    size_t hdrEnd = std::string::npos;
    while (reqRaw.size() < (64u << 10)) {
        int n = recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        reqRaw.append(buf, (size_t)n);
        hdrEnd = reqRaw.find("\r\n\r\n");
        if (hdrEnd != std::string::npos) break;
    }
    if (hdrEnd == std::string::npos) {
        closesocket(s);
        return;
    }

    size_t firstLineEnd = reqRaw.find("\r\n");
    if (firstLineEnd == std::string::npos) {
        closesocket(s);
        return;
    }

    HttpRequest req;
    std::string rawTarget, ver;
    {
        std::istringstream rl(reqRaw.substr(0, firstLineEnd));
        rl >> req.method >> rawTarget >> ver;
    }

    size_t pos = firstLineEnd + 2;
    while (pos < hdrEnd) {
        size_t le = reqRaw.find("\r\n", pos);
        if (le == std::string::npos || le > hdrEnd) le = hdrEnd;
        size_t col = reqRaw.find(':', pos);
        if (col != std::string::npos && col < le) {
            std::string k = ToLowerAscii(Trim(reqRaw.substr(pos, col - pos)));
            std::string v = Trim(reqRaw.substr(col + 1, le - col - 1));
            req.headers[k] = v;
        }
        pos = le + 2;
    }

    // RFC 6455 WebSocket upgrade
    auto upIt = req.headers.find("upgrade");
    auto keyIt = req.headers.find("sec-websocket-key");
    if (upIt != req.headers.end() && ToLowerAscii(upIt->second) == "websocket" && keyIt != req.headers.end()) {
        HandleWebSocket(rawSock, keyIt->second);
        return;
    }

    auto qpos = rawTarget.find('?');
    if (qpos != std::string::npos) {
        req.path = rawTarget.substr(0, qpos);
        req.query = ParseQueryString(rawTarget.substr(qpos + 1));
    } else {
        req.path = rawTarget;
    }

    size_t contentLen = 0;
    auto clIt = req.headers.find("content-length");
    if (clIt != req.headers.end()) {
        try { contentLen = (size_t)std::stoull(clIt->second); } catch (...) {}
    }

    req.body = reqRaw.substr(hdrEnd + 4);
    HttpResponse resp;
    if (contentLen > (20u << 20)) {
        resp = HttpResponse::Error(413, "Payload too large");
    } else {
        while (req.body.size() < contentLen) {
            int n = recv(s, buf, (int)std::min<size_t>(sizeof(buf), contentLen - req.body.size()), 0);
            if (n <= 0) break;
            req.body.append(buf, (size_t)n);
        }
        try {
            resp = DispatchHttp(req);
        } catch (const std::exception& e) {
            resp = HttpResponse::Error(500, e.what());
        } catch (...) {
            resp = HttpResponse::Error(500, "Internal error");
        }
    }

    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << resp.status << " " << (resp.status_text.empty() ? StatusTextFor(resp.status) : resp.status_text) << "\r\n"
        << "Content-Type: " << resp.content_type << "\r\n"
        << "Content-Length: " << resp.body.size() << "\r\n";
    if (cors_) hdr << "Access-Control-Allow-Origin: *\r\n";
    hdr << "Connection: close\r\n" << resp.extra_headers << "\r\n";
    std::string h = hdr.str();
    SendAll(s, h.data(), h.size());
    if (!resp.body.empty()) SendAll(s, resp.body.data(), resp.body.size());
    closesocket(s);
}

HttpResponse HttpServer::DispatchHttp(const HttpRequest& req) {
    if (req.method == "OPTIONS" && cors_) {
        HttpResponse r;
        r.status = 204;
        r.status_text = "No Content";
        r.extra_headers = "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n"
                          "Access-Control-Allow-Headers: Content-Type, Authorization\r\n";
        return r;
    }

    Handler matched;
    std::vector<StaticMount> mounts;
    {
        std::lock_guard<std::mutex> lk(route_mu_);
        for (const auto& rt : routes_) {
            if (rt.method != req.method && rt.method != "*") continue;
            if (!rt.prefix && rt.path == req.path) { matched = rt.handler; break; }
            if (rt.prefix && req.path.rfind(rt.path, 0) == 0) { matched = rt.handler; break; }
        }
        if (!matched) mounts = mounts_;
    }

    if (matched) return matched(req);

    if (req.method == "GET") {
        for (const auto& m : mounts) {
            if (req.path.rfind(m.prefix, 0) != 0) continue;
            std::string rel = UrlDecode(req.path.substr(m.prefix.size()));
            while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
            if (rel.empty()) rel = "index.html";
            if (rel.find("..") != std::string::npos) return HttpResponse::Error(400, "Invalid path");
            auto fp = m.dir / Utf8ToWide(rel);
            std::vector<uint8_t> data;
            if (ReadFileBytes(fp, data)) {
                return HttpResponse::Bytes(data.data(), data.size(),
                                           ContentTypeForExt(WideToUtf8(fp.extension().wstring())), 200);
            }
        }
    }

    return HttpResponse::Error(404, "Not found");
}

void HttpServer::HandleWebSocket(uintptr_t rawSock, const std::string& wsKey) {
    SOCKET s = (SOCKET)rawSock;
    std::string acceptSrc = wsKey + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::string sha = Sha1Raw((const uint8_t*)acceptSrc.data(), acceptSrc.size());
    std::string acceptKey = Base64Encode((const uint8_t*)sha.data(), sha.size());

    std::string resp =
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: " + acceptKey + "\r\n\r\n";
    if (!SendAll(s, resp.data(), resp.size())) {
        closesocket(s);
        return;
    }

    DWORD tv = 60000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));

    int countAfterJoin = 0;
    {
        std::lock_guard<std::mutex> lk(ws_mu_);
        ws_clients_.push_back(rawSock);
        countAfterJoin = (int)ws_clients_.size();
    }

    WsConnectHandler onConn;
    WsMessageHandler onMsg;
    std::function<void(int)> onCount;
    {
        std::lock_guard<std::mutex> lk(route_mu_);
        onConn = ws_connect_;
        onMsg = ws_message_;
        onCount = ws_count_cb_;
    }
    if (onCount) onCount(countAfterJoin);
    if (onConn) {
        std::string greeting = onConn();
        if (!greeting.empty()) SendWsFrame(s, greeting, 0x1);
    }

    uint8_t hdr[2];
    while (running_.load()) {
        int r = recv(s, (char*)hdr, 2, MSG_WAITALL);
        if (r != 2) break;
        uint8_t op = hdr[0] & 0x0f;
        bool masked = (hdr[1] & 0x80) != 0;
        uint64_t plen = hdr[1] & 0x7f;
        if (plen == 126) {
            uint8_t ext[2];
            if (recv(s, (char*)ext, 2, MSG_WAITALL) != 2) break;
            plen = ((uint64_t)ext[0] << 8) | ext[1];
        } else if (plen == 127) {
            uint8_t ext[8];
            if (recv(s, (char*)ext, 8, MSG_WAITALL) != 8) break;
            plen = 0;
            for (int i = 0; i < 8; i++) plen = (plen << 8) | ext[i];
        }
        if (plen > (1u << 20)) break;
        uint8_t maskKey[4]{};
        if (masked && recv(s, (char*)maskKey, 4, MSG_WAITALL) != 4) break;
        std::string payload((size_t)plen, '\0');
        if (plen > 0 && recv(s, payload.data(), (int)plen, MSG_WAITALL) != (int)plen) break;
        if (masked) {
            for (size_t i = 0; i < payload.size(); i++) payload[i] ^= (char)maskKey[i & 3];
        }

        if (op == 0x8) break;  // Close
        if (op == 0x9) { SendWsFrame(s, payload, 0xA); continue; }  // Pong
        if (op == 0x1 && onMsg) onMsg(payload);
    }

    int countAfterLeave = 0;
    {
        std::lock_guard<std::mutex> lk(ws_mu_);
        ws_clients_.erase(std::remove(ws_clients_.begin(), ws_clients_.end(), rawSock), ws_clients_.end());
        countAfterLeave = (int)ws_clients_.size();
    }
    closesocket(s);
    if (onCount) onCount(countAfterLeave);
}

}  // namespace wz
