#include "winzero/net_lan.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <charconv>
#include <array>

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
        default: return "Error";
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

bool EnsureWsaInit() {
    static const bool inited = []() {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    return inited;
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

namespace {
thread_local HttpServer* serving = nullptr;
constexpr size_t kBodyLimit = 1024*1024;
constexpr size_t kHeaderLimit = 16384;
constexpr DWORD kSocketTimeoutMs = 2500;

// A local shutdown may leave a Winsock select or recv asleep until the peer
// sends data. Keep socket ownership in the worker and bound its wait for Stop.
// Short waits share the original deadline, including the 30 s idle heartbeat.
int WaitReadable(SOCKET socket, const std::atomic<bool>& running, ULONGLONG deadline) {
    while (running.load()) {
        const auto now = GetTickCount64();
        if (now >= deadline) return 0;
        fd_set set{};
        FD_SET(socket,&set);
        timeval timeout{0, (long)std::min<ULONGLONG>(100,deadline-now)*1000};
        const int ready = select(0,&set,nullptr,nullptr,&timeout);
        if (ready != 0) return running.load() ? ready : -1;
    }
    return -1;
}

bool Receive(SOCKET s, const std::atomic<bool>& running, char* p, size_t count) {
    const auto until = GetTickCount64()+5000;
    while (count) {
        if (WaitReadable(s,running,std::min(until,GetTickCount64()+kSocketTimeoutMs)) <= 0) return false;
        int n = recv(s,p,(int)count,0);
        if (n <= 0) return false;
        p += n;
        count -= (size_t)n;
    }
    return count == 0;
}

bool CleanPath(const std::string& path) {
    if (!path.starts_with('/') || path.find_first_of("\\:#") != std::string::npos ||
        Utf8ToWide(path).empty()) return false;
    for (unsigned char c : path) if (c < 32 || c == 127) return false;
    size_t pos = 1;
    while (pos < path.size()) {
        auto end = path.find('/',pos);
        auto part = path.substr(pos,end-pos);
        if (part.empty() || part.ends_with('.') || part.ends_with(' ')) return false;
        if (end == path.npos) break;
        pos = end+1;
    }
    return true;
}

struct Opened {
    HANDLE value;
    ~Opened() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    std::wstring Final() const {
        std::wstring result(32768,0);
        auto n = GetFinalPathNameByHandleW(value,result.data(),(DWORD)result.size(),FILE_NAME_NORMALIZED);
        if (!n || n >= result.size()) return {};
        result.resize(n);
        return result;
    }
};

HttpResponse StaticFile(const std::filesystem::path& dir, const std::string& rel) {
    using R = HttpResponse;
    Opened root{CreateFileW(dir.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                          nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr)};
    if (root.value == INVALID_HANDLE_VALUE) return R::Error(500,"Root unavailable");
    auto base = root.Final();
    if (base.empty()) return R::Error(500,"Root unavailable");
    if (!base.ends_with(L'\\')) base += L'\\';
    std::filesystem::path file = base + Utf8ToWide(rel);
    file.make_preferred();
    Opened f{CreateFileW(file.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT,nullptr)};
    if (f.value == INVALID_HANDLE_VALUE) {
        auto e = GetLastError();
        return R::Error(e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? 404 : 403,"File unavailable");
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(f.value,&info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        info.nNumberOfLinks != 1 || !f.Final().starts_with(base)) return R::Error(403,"Outside root");
    if (info.nFileSizeHigh || info.nFileSizeLow > 16u*1024*1024) return R::Error(413,"File too large");
    R result;
    result.content_type = ContentTypeForExt(WideToUtf8(file.extension().wstring()));
    result.body.resize(info.nFileSizeLow);
    DWORD read = 0;
    if (!ReadFile(f.value,result.body.data(),info.nFileSizeLow,&read,nullptr) || read != info.nFileSizeLow)
        return R::Error(500,"Read failed");
    return result;
}

bool KeyValid(const std::string& key) {
    if (key.size()!=24 || !key.ends_with("==") || std::string("AQgw").find(key[21]) == std::string::npos)
        return false;
    return key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+/") == 22;
}
}  // namespace

struct HttpServer::Connection {
    SOCKET socket;
    std::mutex send_mu;
    std::atomic<bool> ws{false};
    explicit Connection(SOCKET s) : socket(s) {}
    ~Connection() { closesocket(socket); }
    bool Send(const std::string& text, uint8_t opcode = 1) {
        std::lock_guard lock(send_mu);
        if (!ws || text.size() > kBodyLimit) return false;
        if (opcode == 8) ws = false;
        if (SendWsFrame(socket,text,opcode)) {
            if (opcode==8) {
                // Sending FIN before a bounded drain lets the peer receive the close code
                // even when we rejected the header and left part of the frame unread.
                shutdown(socket,SD_SEND);
                const auto deadline=GetTickCount64()+200;
                char discard[1024];
                for (int i=0;i<8;++i) {
                    const auto now=GetTickCount64();
                    if (now>=deadline) break;
                    fd_set set{};
                    FD_SET(socket,&set);
                    timeval wait{0,(long)(deadline-now)*1000};
                    if (select(0,&set,nullptr,nullptr,&wait)<=0 || recv(socket,discard,sizeof(discard),0)<=0) break;
                }
            }
            return true;
        }
        shutdown(socket,SD_BOTH);
        return false;
    }
};

void HttpServer::SetAccess(Authorize authorize, std::string httpOrigin, std::string wsOrigin) {
    std::lock_guard lock(route_mu_);
    authorize_ = std::move(authorize);
    http_origin_ = std::move(httpOrigin);
    ws_origin_ = std::move(wsOrigin);
}

int HttpServer::WsClientCount() const {
    std::lock_guard lock(clients_mu_);
    return (int)std::count_if(active_.begin(),active_.end(),[](const auto& c) { return c->ws.load(); });
}

void HttpServer::BroadcastWs(const std::string& text) {
    if (text.size() > kBodyLimit || (!text.empty() && Utf8ToWide(text).empty())) return;
    std::vector<std::shared_ptr<Connection>> snapshot;
    {
        std::lock_guard lock(clients_mu_);
        for (auto& client : active_) if (client->ws) snapshot.push_back(client);
    }
    for (auto& c : snapshot) c->Send(text);
}

bool HttpServer::Start(const std::string& bindHost, int port, bool enableCors) {
    if (serving == this || !EnsureWsaInit() || port < 0 || port > 65535 ||
        bindHost.find('\0') != bindHost.npos) return false;
    std::lock_guard lock(lifecycle_mu_);
    if (running_) return false;
    Join();
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((u_short)port);
    if (inet_pton(AF_INET,bindHost.c_str(),&addr.sin_addr) != 1) return false;
    SOCKET s = socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    BOOL exclusive = TRUE;
    int len = sizeof(addr);
    if (setsockopt(s,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,(char*)&exclusive,sizeof(exclusive)) ||
        bind(s,(sockaddr*)&addr,sizeof(addr)) || listen(s,16) || getsockname(s,(sockaddr*)&addr,&len)) {
        closesocket(s);
        return false;
    }
    cors_ = enableCors;
    listen_sock_ = s;
    bound_port_ = ntohs(addr.sin_port);
    running_ = true;
    try {
        for (int i=0; i<8; ++i) pool_.emplace_back(&HttpServer::Worker,this);
        accept_thread_ = std::thread(&HttpServer::AcceptLoop,this);
    } catch (...) {
        RequestStop();
        Join();
        return false;
    }
    return true;
}

void HttpServer::RequestStop() {
    std::lock_guard lock(clients_mu_);
    if (!running_.exchange(false)) return;
    bound_port_ = 0;
    for (auto& c : active_) shutdown(c->socket,SD_BOTH);
    pending_.clear();
    work_.notify_all();
}

void HttpServer::Join() {
    if (accept_thread_.joinable()) accept_thread_.join();
    if (listen_sock_ != INVALID_SOCKET) closesocket(listen_sock_);
    listen_sock_ = INVALID_SOCKET;
    for (auto& thread : pool_) thread.join();
    pool_.clear();
}

void HttpServer::Stop() {
    if (serving == this) { RequestStop(); return; }
    std::lock_guard lock(lifecycle_mu_);
    RequestStop();
    Join();
}

void HttpServer::AcceptLoop() {
    const SOCKET listener = listen_sock_;
    while (running_) {
        fd_set set{};
        FD_SET(listener,&set);
        timeval timeout{0,50000};
        int ready = select(0,&set,nullptr,nullptr,&timeout);
        if (ready == 0) continue;
        if (ready < 0) { RequestStop(); return; }
        SOCKET s = accept(listener,nullptr,nullptr);
        if (s == INVALID_SOCKET) continue;
        DWORD ms = kSocketTimeoutMs;
        auto c = std::make_shared<Connection>(s);
        if (setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,(char*)&ms,sizeof(ms)) ||
            setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,(char*)&ms,sizeof(ms))) continue;
        std::lock_guard lock(clients_mu_);
        if (!running_ || pending_.size() >= 8) continue;
        pending_.push_back(c);
        work_.notify_one();
    }
}

void HttpServer::Worker() {
    serving = this;
    for (;;) {
        std::unique_lock lock(clients_mu_);
        work_.wait(lock,[this] { return !running_ || !pending_.empty(); });
        if (!running_) break;
        auto c = pending_.front();
        pending_.pop_front();
        active_.push_back(c);
        lock.unlock();
        try { HandleClient(*c); } catch (...) { /* isolate a failing application callback */ }
        c->ws = false;
        shutdown(c->socket, SD_BOTH);
        lock.lock();
        std::erase(active_,c);
    }
    serving = nullptr;
}

void HttpServer::HandleClient(Connection& c) {
    const SOCKET s = c.socket;
    auto reply = [&](const HttpResponse& r, const std::string& origin = {}) {
        std::string h = "HTTP/1.1 "+std::to_string(r.status)+" "+r.status_text+"\r\nContent-Type: "+
            r.content_type+"\r\nContent-Length: "+std::to_string(r.body.size())+"\r\nConnection: close\r\n";
        if (!origin.empty()) h += "Access-Control-Allow-Origin: "+origin+"\r\nVary: Origin\r\n";
        h += r.extra_headers+"\r\n";
        if (SendAll(s,h.data(),h.size())) SendAll(s,r.body.data(),r.body.size());
    };
    auto fail = [&](int status) { reply(HttpResponse::Error(status,StatusTextFor(status))); };
    std::string raw;
    auto deadline = GetTickCount64()+5000;
    size_t end = 0;
    while ((end=raw.find("\r\n\r\n")) == raw.npos) {
        if (raw.size() >= kHeaderLimit || GetTickCount64() >= deadline) return fail(400);
        char buf[2048];
        if (WaitReadable(s,running_,std::min(deadline,GetTickCount64()+kSocketTimeoutMs)) <= 0) return;
        int n = recv(s,buf,sizeof(buf),0);
        if (n <= 0) return;
        raw.append(buf,n);
    }
    if (end > kHeaderLimit || raw.find('\0') < end) return fail(400);
    HttpRequest req;
    auto line = raw.find("\r\n");
    auto method = raw.find(' ');
    auto target = raw.find(' ',method+1);
    if (method >= line || target >= line || raw.substr(target,line-target) != " HTTP/1.1") return fail(400);
    req.method = raw.substr(0,method);
    if (req.method != "GET" && req.method != "POST" && req.method != "OPTIONS") return fail(405);
    const auto url = raw.substr(method+1,target-method-1);
    auto q = url.find('?');
    auto path = url.substr(0,q);
    for (size_t pos=0; pos<path.size(); ++pos) {
        if (path[pos]=='%') {
            if (pos+2>=path.size() || !isxdigit((unsigned char)path[pos+1]) ||
                !isxdigit((unsigned char)path[pos+2])) return fail(400);
            pos += 2;
        }
    }
    req.path = UrlDecode(path);
    if (!CleanPath(req.path)) return fail(400);
    if (q != url.npos) req.query = ParseQueryString(url.substr(q+1));
    while (line < end) {
        auto start = line+2;
        line = raw.find("\r\n", start);
        auto colon = raw.find(':',start);
        if (colon >= line || colon == start) return fail(400);
        auto key = ToLowerAscii(raw.substr(start,colon-start));
        auto value = raw.substr(colon+1,line-colon-1);
        if (key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != key.npos ||
            value.find_first_of("\r\n") != value.npos || !req.headers.emplace(key,Trim(value)).second)
            return fail(400);
    }
    auto& h = req.headers;
    if (h.contains("transfer-encoding") || h.contains("expect")) return fail(400);
    sockaddr_in addr{};
    int len = sizeof(addr);
    char ip[INET_ADDRSTRLEN]{};
    if (getsockname(s,(sockaddr*)&addr,&len) || !inet_ntop(AF_INET,&addr.sin_addr,ip,sizeof(ip))) return;
    std::string port = ":"+std::to_string(ntohs(addr.sin_port));
    if (h["host"] != ip+port && !(std::string(ip)=="127.0.0.1" && h["host"]=="localhost"+port))
        return fail(403);
    bool upgrade = h.contains("upgrade");
    std::string allowed;
    Authorize authorize;
    {
        std::lock_guard lock(route_mu_);
        allowed = upgrade ? ws_origin_ : (cors_ ? http_origin_ : "");
        authorize = authorize_;
    }
    auto origin = h["origin"];
    if (h.contains("origin") && !origin.empty() && origin != "http://"+h["host"] && origin != allowed)
        return fail(403);
    size_t bytes = 0;
    if (h.contains("content-length")) {
        const auto& text = h["content-length"];
        auto last = text.data()+text.size();
        auto result = std::from_chars(text.data(),last,bytes);
        if (result.ec != std::errc{} || result.ptr != last) return fail(400);
    }
    if (bytes > kBodyLimit) return fail(413);
    req.body = raw.substr(end+4);
    if (req.body.size()>bytes || (req.method!="POST" && bytes)) return fail(400);
    size_t got = req.body.size();
    req.body.resize(bytes);
    if (!Receive(s,running_,req.body.data()+got,bytes-got)) return fail(400);
    if (upgrade) {
        if (req.method!="GET" || req.path!="/ws" || ToLowerAscii(h["upgrade"])!="websocket" ||
            h["sec-websocket-version"]!="13" || !KeyValid(h["sec-websocket-key"])) return fail(400);
        std::string connection = ToLowerAscii(h["connection"]);
        bool negotiated = false;
        for (size_t pos=0; pos<connection.size();) {
            auto comma = connection.find(',',pos);
            if (Trim(connection.substr(pos,comma-pos))=="upgrade") negotiated = true;
            if (comma==connection.npos) break;
            pos = comma+1;
        }
        if (!negotiated) return fail(400);
        return HandleWebSocket(c,h["sec-websocket-key"],authorize && authorize(req));
    }
    if (req.method=="POST" && (!authorize || !authorize(req))) return fail(403);
    if (req.method=="OPTIONS") {
        auto response = HttpResponse::Text("",204);
        response.extra_headers = "Allow: GET, POST, OPTIONS\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                                 "Access-Control-Allow-Headers: Content-Type, Authorization\r\n";
        return reply(response,cors_ ? origin : "");
    }
    reply(DispatchHttp(req),cors_ ? origin : "");
}

HttpResponse HttpServer::DispatchHttp(const HttpRequest& req) {
    Handler selected;
    std::vector<StaticMount> mounts;
    {
        std::lock_guard lock(route_mu_);
        for (auto& r : routes_) {
            if (r.method != req.method && r.method != "*") continue;
            if (req.path==r.path || (r.prefix && req.path.starts_with(r.path))) { selected=r.handler; break; }
        }
        if (!selected) mounts = mounts_;
    }
    if (selected) return selected(req);
    if (req.method=="GET") for (const auto& m : mounts) {
        if (!req.path.starts_with(m.prefix)) continue;
        auto rel = req.path.substr(m.prefix.size());
        if (!m.prefix.ends_with('/') && !rel.empty() && rel.front()!='/') continue;
        if (rel.starts_with('/')) rel.erase(0,1);
        return StaticFile(m.dir,rel.empty() ? "index.html" : rel);
    }
    return HttpResponse::Error(404,"Not found");
}

void HttpServer::HandleWebSocket(Connection& c, const std::string& key, bool canWrite) {
    WsConnectHandler greet;
    WsMessageHandler message;
    std::function<void(int)> changed;
    {
        std::lock_guard lock(route_mu_);
        greet = ws_connect_;
        message = ws_message_;
        changed = ws_count_cb_;
    }
    std::string src = key+"258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    auto sha = Sha1Raw((const uint8_t*)src.data(),src.size());
    if (sha.size()!=20) return;
    std::string response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                           "Sec-WebSocket-Accept: "+Base64Encode((const uint8_t*)sha.data(),sha.size())+"\r\n\r\n";
    if (!SendAll(c.socket,response.data(),response.size())) return;
    c.ws = true;
    if (changed) changed(WsClientCount());
    if (greet) c.Send(greet());
    std::string text;
    bool fragment = false, waiting = false;
    auto close = [&](unsigned code) { c.Send({(char)(code>>8),(char)code},8); };
    while (running_ && c.ws) {
        const int rc = WaitReadable(c.socket,running_,GetTickCount64()+(waiting ? 10000 : 30000));
        if (rc < 0) break;
        if (rc == 0) {
            if (waiting || !c.Send("wz",9)) break;
            waiting = true;
            continue;
        }
        uint8_t hdr[2], mask[4];
        if (!Receive(c.socket,running_,(char*)hdr,2)) break;
        const bool final = (hdr[0]&128)!=0;
        const int opcode = hdr[0]&15;
        uint64_t size = hdr[1]&127;
        if ((hdr[0]&112) || !(hdr[1]&128) || (opcode>=8 && (!final || size>125))) { close(1002); break; }
        if (size >= 126) {
            int n = size==126 ? 2 : 8;
            uint8_t ext[8];
            if (!Receive(c.socket,running_,(char*)ext,n)) break;
            size = 0;
            for (int i=0;i<n;++i) size=(size<<8)|ext[i];
            if (size<126 || (n==8 && (size<65536 || (ext[0]&128)))) { close(1002); break; }
        }
        if (size>kBodyLimit || (opcode<8 && size+text.size()>kBodyLimit)) { close(1009); break; }
        std::string part((size_t)size,0);
        if (!Receive(c.socket,running_,(char*)mask,4) || !Receive(c.socket,running_,part.data(),part.size())) break;
        for (size_t i=0;i<part.size();++i) part[i]^=mask[i%4];
        if (opcode==8) {
            unsigned code=part.size()>=2 ? ((uint8_t)part[0]<<8)|(uint8_t)part[1] : 1000;
            if (part.size()==1 || code<1000 || code==1004 || code==1005 || code==1006 ||
                (code>=1015 && code<3000) || code>=5000) close(1002);
            else if (part.size()>2 && Utf8ToWide(part.substr(2)).empty()) close(1007);
            else c.Send(part,8);
            break;
        }
        if (opcode==9) { c.Send(part,10); continue; }
        if (opcode==10) { if (part=="wz") waiting=false; continue; }
        if (opcode==2) { close(1003); break; }
        if (opcode!=(fragment ? 0 : 1)) { close(1002); break; }
        fragment = !final;
        text += part;
        if (final) {
            if (!text.empty() && Utf8ToWide(text).empty()) { close(1007); break; }
            if (!canWrite) { close(1008); break; }
            if (message) message(text);
            text.clear();
        }
    }
    c.ws = false;
    if (changed) changed(WsClientCount());
}

}  // namespace wz
