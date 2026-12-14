#include "winzero/net_lan.h"
#include "../modules/net_lan/src/policy.h"
#include <cstdio>

#define VERIFY(x) do { if (!(x)) { std::fprintf(stderr,"Firewall line %d\n",__LINE__);return 1; } } while (false)

int main(int argc,char** argv) {
    using namespace wz;
    const auto match=[](long active,long profiles,bool enabled= true,
                        NET_FW_RULE_DIRECTION dir=NET_FW_RULE_DIR_IN,
                        NET_FW_ACTION action=NET_FW_ACTION_ALLOW,long proto=NET_FW_IP_PROTOCOL_TCP,
                        const wchar_t* ports=L"12345",const wchar_t* file=L"test.exe") {
        return detail::MatchesPrivateRule(active,profiles,enabled,dir,action,proto,ports,file,12345,L"Test.EXE");
    };
    constexpr long priv=NET_FW_PROFILE2_PRIVATE,pub=NET_FW_PROFILE2_PUBLIC;
    VERIFY(match(priv,priv) && !match(pub,priv) && !match(priv,priv|pub));
    VERIFY(!match(priv,priv,false) && !match(priv,priv,true,NET_FW_RULE_DIR_OUT));
    VERIFY(!match(priv,priv,true,NET_FW_RULE_DIR_IN,NET_FW_ACTION_BLOCK));
    VERIFY(!match(priv,priv,true,NET_FW_RULE_DIR_IN,NET_FW_ACTION_ALLOW,NET_FW_IP_PROTOCOL_UDP));
    VERIFY(!match(priv,priv,true,NET_FW_RULE_DIR_IN,NET_FW_ACTION_ALLOW,6,L"12346"));
    VERIFY(!match(priv,priv,true,NET_FW_RULE_DIR_IN,NET_FW_ACTION_ALLOW,6,L"12345",L"different.exe"));
    VERIFY(!GetFirewallPortStatus("invalid/",1).error.empty() && !GetFirewallPortStatus("app",0).error.empty());
    if (argc==1) return 0;
    VERIFY(argc==2 && std::string_view(argv[1])=="--inspect");
    ScopedCom sta(COINIT_APARTMENTTHREADED);
    VERIFY(sta.Ok());
    HttpServer http;
    VERIFY(http.Start());
    int port=http.BoundPort();
    auto inspect=[&] {
        auto result=GetFirewallPortStatus("WinZeroReadOnlyTest",port);
        std::printf("status=%s open=%d diagnostic=%s\n",result.status_text.c_str(),result.open,result.error.c_str());
        return !result.open && result.error.empty() && result.status_text=="Rule absent";
    };
    VERIFY(inspect());
    auto legacy=OpenFirewallPortUac("WinZeroReadOnlyTest",port);
    VERIFY(!legacy.open && !legacy.error.empty());
    bool workerOk=false;
    std::jthread worker([&] { workerOk=inspect(); });
    worker.join();
    http.Stop();
    VERIFY(workerOk && inspect());
    std::puts("STA, MTA and after compatibility request: unchanged, no rule");
}
