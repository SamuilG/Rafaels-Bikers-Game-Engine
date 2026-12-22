#pragma once

#include <string>
#include <vector>

namespace engine::net {

// Snapshot addresses assigned to active interfaces without DNS or network
// traffic. Private LAN addresses come first. An empty list is not an error
// for a listener (for example, two instances on loopback can still play).
std::vector<std::string> localIPv4Addresses();

} // namespace engine::net
