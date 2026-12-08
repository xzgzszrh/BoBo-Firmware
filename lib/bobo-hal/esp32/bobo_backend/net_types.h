// bobo-hal ESP32 backend: <bobo/net.h> types are NetworkStartup's own (src/NetworkStartup.h): Lease IS
// NetworkStartup::WifiLease, Transfer / JobSlot / Exclusive / ConnectResult the classes and enum of the same
// name. Nothing is wrapped, so a converted declaration is the object it was. src/NetworkStartup.h is reached
// through the firmware's include path (src/), so only firmware sources include <bobo/net.h>.
#pragma once

#include <NetworkStartup.h>

namespace bobo::net {

using ConnectResult = ::NetworkStartup::ConnectResult;
using Lease = ::NetworkStartup::WifiLease;
using Transfer = ::NetworkStartup::Transfer;
using JobSlot = ::NetworkStartup::JobSlot;
using Exclusive = ::NetworkStartup::Exclusive;

}  // namespace bobo::net
