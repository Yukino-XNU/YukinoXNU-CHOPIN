#pragma once
#include <IOKit/IOService.h>
/* Our BSD-backed registry adapters, not Apple's private kernel C++ ABI.
 * SystemConfiguration matches IONetworkInterface, identifies a Wi-Fi parent
 * by IO80211Controller, then reads IOMACAddress from that parent. */
class IONetworkInterface:public IOService {
    OSDeclareDefaultStructors(IONetworkInterface);
};
class IO80211Interface:public IONetworkInterface {
    OSDeclareDefaultStructors(IO80211Interface);
};
class IO80211Controller:public IOService {
    OSDeclareDefaultStructors(IO80211Controller);
};
