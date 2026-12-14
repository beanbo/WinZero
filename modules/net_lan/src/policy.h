#pragma once
#include <windows.h>
#include <netfw.h>
#include <string>

namespace wz::detail {
// Test the exact rule the application would advertise. This deliberately does
// not infer reachability from the effective policy or from a rule's name.
inline bool MatchesPrivateRule(long active, long profiles, bool enabled, NET_FW_RULE_DIRECTION direction,
                               NET_FW_ACTION action, long protocol, const wchar_t* ports,
                               const wchar_t* program,int port,const wchar_t* expected) {
    return enabled && direction==NET_FW_RULE_DIR_IN && action==NET_FW_ACTION_ALLOW &&
           protocol==NET_FW_IP_PROTOCOL_TCP && (active & NET_FW_PROFILE2_PRIVATE)!=0 &&
           profiles==NET_FW_PROFILE2_PRIVATE && ports && program && expected && *expected &&
           port>0 && port<=65535 && std::to_wstring(port)==ports && !_wcsicmp(program,expected);
}
}
