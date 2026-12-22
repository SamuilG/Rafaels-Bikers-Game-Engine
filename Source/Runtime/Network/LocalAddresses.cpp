#include "LocalAddresses.hpp"

#include <algorithm>
#include <array>
#include <memory>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#pragma comment(lib, "iphlpapi.lib")
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#endif

namespace engine::net {

std::vector<std::string> localIPv4Addresses() {
    // A virtual adapter may have a private address too. Prefer a LAN with
    // a configured gateway when that information is available.
    std::array<std::vector<std::string>,3> groups;
    const auto add=[&](const sockaddr* address,bool gateway) {
        if (!address || address->sa_family!=AF_INET) return;
        const auto& ip=reinterpret_cast<const sockaddr_in*>(address)->sin_addr;
        const auto* b=reinterpret_cast<const unsigned char*>(&ip);
        if (!b[0] || b[0]==127 || b[0]>=224 || (b[0]==169 && b[1]==254)) return;
        const bool lan=b[0]==10 || (b[0]==172 && b[1]>=16 && b[1]<=31) ||
                       (b[0]==192 && b[1]==168);
        char text[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET,&ip,text,sizeof(text)))
            groups[lan ? (gateway ? 0 : 1) : 2].emplace_back(text);
    };

#ifdef _WIN32
    constexpr ULONG flags=GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                          GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_INCLUDE_GATEWAYS;
    ULONG bytes=15*1024;
    std::vector<BYTE> buffer;
    for (int attempt=0;attempt<3;++attempt) {
        buffer.resize(bytes);
        auto* adapter=reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        const auto status=GetAdaptersAddresses(AF_INET,flags,nullptr,adapter,&bytes);
        if (status==ERROR_BUFFER_OVERFLOW) continue;
        if (status!=NO_ERROR) return {};
        for (;adapter;adapter=adapter->Next) {
            if (adapter->OperStatus!=IfOperStatusUp || adapter->IfType==IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* a=adapter->FirstUnicastAddress;a;a=a->Next)
                if (a->DadState==IpDadStatePreferred)
                    add(a->Address.lpSockaddr,adapter->FirstGatewayAddress!=nullptr);
        }
        break;
    }
#else
    ifaddrs* list=nullptr;
    if (getifaddrs(&list)!=0) return {};
    std::unique_ptr<ifaddrs,decltype(&freeifaddrs)> owner(list,freeifaddrs);
    for (auto* a=list;a;a=a->ifa_next) {
        if (!(a->ifa_flags&IFF_UP) || !(a->ifa_flags&IFF_RUNNING) || (a->ifa_flags&IFF_LOOPBACK)) continue;
        add(a->ifa_addr,false);
    }
#endif

    std::vector<std::string> result;
    for (const auto& group:groups)
        for (const auto& ip:group)
            if (std::find(result.begin(),result.end(),ip)==result.end()) result.push_back(ip);
    return result;
}

} // namespace engine::net
