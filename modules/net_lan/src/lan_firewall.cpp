#include "winzero/net_lan.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netfw.h>
#include "policy.h"
#include <oleauto.h>
#include <shellapi.h>

#include <algorithm>

namespace wz {

namespace {

int ScoreAdapter(const std::string& aliasUtf8, uint32_t ipHostOrder) {
    std::string low = ToLowerAscii(aliasUtf8);
    static const char* kSkip[] = {
        "tailscale", "wsl", "default switch", "ovpn", "openvpn", "xray", "v2ray",
        "nekoray", "amnezia", "wireguard", "zerotier", "hamachi", "radmin", "tun", "tap",
        "vmware", "virtualbox", "docker", "isolated", "loopback", "bluetooth", "teredo", "pseudo",
    };
    for (const char* s : kSkip) {
        if (low.find(s) != std::string::npos) return 99;
    }

    uint8_t a = (uint8_t)((ipHostOrder >> 24) & 0xff);
    uint8_t b = (uint8_t)((ipHostOrder >> 16) & 0xff);
    if (a == 127 || (a == 169 && b == 254)) return 99;
    if (a == 100 && b >= 64 && b <= 127) return 99;  // CGNAT / Tailscale
    if (a == 198 && (b == 18 || b == 19)) return 99;

    bool isPriv = (a == 10) || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
    if (!isPriv) return 99;
    if (a == 192 && b == 168) return 1;
    if (low.find("wi-fi") != std::string::npos || low.find("wifi") != std::string::npos ||
        low.find("ethernet") != std::string::npos || low.find("lan") != std::string::npos) {
        return 2;
    }
    if (a == 10) return 15;
    return 30;
}

std::string MakeRuleName(const std::string& appName, int port) {
    return appName + " (TCP " + std::to_string(port) + ")";
}

}  // namespace

std::vector<LanAddress> DetectLanAddresses(int port) {
    struct Cand { int prio; std::string alias; std::string ip; };
    std::vector<Cand> cands;
    std::vector<std::string> seen;

    ULONG bufLen = 32 * 1024;
    std::vector<uint8_t> buf(bufLen);
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG ret = GetAdaptersAddresses(AF_INET, flags, nullptr, (IP_ADAPTER_ADDRESSES*)buf.data(), &bufLen);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(bufLen);
        ret = GetAdaptersAddresses(AF_INET, flags, nullptr, (IP_ADAPTER_ADDRESSES*)buf.data(), &bufLen);
    }

    if (ret == NO_ERROR) {
        for (auto* aa = (IP_ADAPTER_ADDRESSES*)buf.data(); aa; aa = aa->Next) {
            if (aa->OperStatus != IfOperStatusUp) continue;
            if (aa->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            std::string alias = aa->FriendlyName ? WideToUtf8(aa->FriendlyName) : "";
            for (auto* ua = aa->FirstUnicastAddress; ua; ua = ua->Next) {
                if (!ua->Address.lpSockaddr || ua->Address.lpSockaddr->sa_family != AF_INET) continue;
                auto* sin = (sockaddr_in*)ua->Address.lpSockaddr;
                char ipStr[INET_ADDRSTRLEN]{};
                if (!inet_ntop(AF_INET, &sin->sin_addr, ipStr, sizeof(ipStr))) continue;
                std::string ip(ipStr);
                if (std::find(seen.begin(), seen.end(), ip) != seen.end()) continue;
                seen.push_back(ip);
                int prio = ScoreAdapter(alias, ntohl(sin->sin_addr.s_addr));
                if (prio < 90) cands.push_back({prio, alias, ip});
            }
        }
    }

    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.prio < b.prio; });
    std::vector<LanAddress> out;
    for (size_t i = 0; i < cands.size() && i < 2; i++) {
        std::string lbl = (cands[i].ip.rfind("192.168.", 0) == 0)
                              ? "Home Network (Wi-Fi / LAN)"
                              : ("Local Network (" + cands[i].alias + ")");
        out.push_back({lbl, cands[i].ip, "http://" + cands[i].ip + ":" + std::to_string(port), "lan"});
    }
    out.push_back({"This PC only", "127.0.0.1", "http://127.0.0.1:" + std::to_string(port), "local"});
    return out;
}

FirewallPortStatus GetFirewallPortStatus(const std::string& appName, int port) {
    FirewallPortStatus ps;
    ps.port = port;
    ps.status_text = "Firewall status unknown";
    if (port < 1 || port > 65535 || appName.empty() || appName.size() > 96 ||
        appName.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._- ") != appName.npos) {
        ps.error = "Invalid firewall rule parameters";
        return ps;
    }
    ps.rule_name = MakeRuleName(appName, port);
    ScopedCom com(COINIT_MULTITHREADED);
    INetFwPolicy2* policy = nullptr;
    if ((!com.Ok() && com.Result()!=RPC_E_CHANGED_MODE) || FAILED(CoCreateInstance(__uuidof(NetFwPolicy2),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&policy)))) {
        ps.error = "Firewall service unavailable";
        return ps;
    }
    INetFwRules* rules = nullptr;
    long active = 0;
    if (SUCCEEDED(policy->get_CurrentProfileTypes(&active)) && SUCCEEDED(policy->get_Rules(&rules))) {
        BSTR name = SysAllocString(Utf8ToWide(ps.rule_name).c_str());
        INetFwRule* rule = nullptr;
        HRESULT hr = rules->Item(name,&rule);
        SysFreeString(name);
        if (SUCCEEDED(hr) && rule) {
            VARIANT_BOOL enabled = VARIANT_FALSE;
            NET_FW_RULE_DIRECTION dir{};
            NET_FW_ACTION action{};
            long proto = 0, profiles = 0;
            BSTR ports = nullptr, program = nullptr;
            wchar_t path[32768]{};
            auto length = GetModuleFileNameW(nullptr,path,(DWORD)std::size(path));
            if (SUCCEEDED(rule->get_Enabled(&enabled)) && SUCCEEDED(rule->get_Direction(&dir)) &&
                SUCCEEDED(rule->get_Action(&action)) && SUCCEEDED(rule->get_Protocol(&proto)) &&
                SUCCEEDED(rule->get_Profiles(&profiles)) && SUCCEEDED(rule->get_LocalPorts(&ports)) &&
                SUCCEEDED(rule->get_ApplicationName(&program))) {
                ps.open = length && length<std::size(path) && detail::MatchesPrivateRule(
                    active,profiles,enabled==VARIANT_TRUE,dir,action,proto,ports,program,port,path);
                ps.status_text = ps.open ? "Matching private rule" : "Rule inactive or different";
            }
            SysFreeString(ports);
            SysFreeString(program);
            rule->Release();
        } else if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
            ps.status_text = "Rule absent";
        }
        rules->Release();
    }
    policy->Release();
    if (ps.status_text == "Firewall status unknown") ps.error = "Cannot inspect policy";
    ps.detail_text = "A local rule does not establish network reachability.";
    return ps;
}

FirewallPortStatus OpenFirewallPortUac(const std::string& appName, int port) {
    auto status = GetFirewallPortStatus(appName, port);
    if (!status.open && status.error.empty()) status.error = "Use Windows Firewall settings to review access";
    return status;
}

}  // namespace wz
