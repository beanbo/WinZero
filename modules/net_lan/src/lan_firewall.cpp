#include "winzero/net_lan.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netfw.h>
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
    ps.rule_name = MakeRuleName(appName, port);
    std::wstring ruleW = Utf8ToWide(ps.rule_name);
    std::string pStr = std::to_string(port);

    ScopedCom com(COINIT_MULTITHREADED);
    INetFwPolicy2* policy = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&policy))) && policy) {
        VARIANT_BOOL privEnabled = VARIANT_TRUE;
        policy->get_FirewallEnabled(NET_FW_PROFILE2_PRIVATE, &privEnabled);
        if (privEnabled == VARIANT_FALSE) {
            ps.open = true;
            ps.status_text = "Port " + pStr + " is reachable";
            ps.detail_text = "Windows Firewall for Private networks is off.";
            policy->Release();
            return ps;
        }

        INetFwRules* rules = nullptr;
        if (SUCCEEDED(policy->get_Rules(&rules)) && rules) {
            BSTR bName = SysAllocString(ruleW.c_str());
            INetFwRule* rule = nullptr;
            if (SUCCEEDED(rules->Item(bName, &rule)) && rule) {
                VARIANT_BOOL en = VARIANT_FALSE;
                NET_FW_RULE_DIRECTION dir = NET_FW_RULE_DIR_OUT;
                NET_FW_ACTION act = NET_FW_ACTION_BLOCK;
                rule->get_Enabled(&en);
                rule->get_Direction(&dir);
                rule->get_Action(&act);
                if (en == VARIANT_TRUE && dir == NET_FW_RULE_DIR_IN && act == NET_FW_ACTION_ALLOW) {
                    ps.open = true;
                    ps.status_text = "Port " + pStr + " is open for LAN";
                    ps.detail_text = "Rule \"" + ps.rule_name + "\" is active in Windows Firewall.";
                }
                rule->Release();
            }
            SysFreeString(bName);
            rules->Release();
        }
        policy->Release();
    }

    if (!ps.open) {
        ps.status_text = "Port " + pStr + " is blocked by Firewall";
        ps.detail_text = "Open port " + pStr + " to allow devices on your private Wi-Fi / LAN.";
    }
    return ps;
}

FirewallPortStatus OpenFirewallPortUac(const std::string& appName, int port) {
    std::string rn = MakeRuleName(appName, port);
    std::wstring rnW = Utf8ToWide(rn);
    std::wstring cmd =
        L"/c netsh advfirewall firewall delete rule name=\"" + rnW + L"\" >nul 2>&1 & "
        L"netsh advfirewall firewall add rule name=\"" + rnW +
        L"\" dir=in action=allow protocol=TCP localport=" + std::to_wstring(port) + L" profile=private,domain";

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = L"cmd.exe";
    sei.lpParameters = cmd.c_str();
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExW(&sei)) {
        auto st = GetFirewallPortStatus(appName, port);
        st.error = "Administrator permission prompt was cancelled.";
        return st;
    }
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 15000);
        CloseHandle(sei.hProcess);
    }
    return GetFirewallPortStatus(appName, port);
}

}  // namespace wz
