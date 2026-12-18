/* SPDX-License-Identifier: MIT
 * Publish IORegistry "bluetooth" IOService + IODeviceTree properties for iOS 16 bluetoothd.
 */
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <stdint.h>

extern "C" void chopin_bluetooth_registry_prepare(void)
{
    static IOService *bluetooth = NULL;
    if (bluetooth) return;
    const unsigned char bt_mac[6] = {0x00, 0x00, 0x46, 0x67, 0x61, 0x01};
    const uint32_t transport_encoding = 1U;
    const uint32_t transport_speed = 3000000U;
    const char device_type[] = "bluetooth";
    const char compatible[] = "mediatek,mt6635-bluetooth";

    IORegistryEntry *tree = IORegistryEntry::fromPath("/", gIODTPlane);
    IOService *parent = IOService::getServiceRoot();
    IOService *service = new IOService;
    OSData *address = OSData::withBytes(bt_mac, sizeof(bt_mac));
    OSData *encoding = OSData::withBytes(&transport_encoding, sizeof(transport_encoding));
    OSData *speed = OSData::withBytes(&transport_speed, sizeof(transport_speed));
    OSData *dtype = OSData::withBytes(device_type, sizeof(device_type));
    OSData *compat = OSData::withBytes(compatible, sizeof(compatible));
    if (!tree || !parent || !service || !address || !encoding || !speed || !dtype || !compat) {
        if (tree) tree->release();
        if (service) service->release();
        if (address) address->release();
        if (encoding) encoding->release();
        if (speed) speed->release();
        if (dtype) dtype->release();
        if (compat) compat->release();
        return;
    }
    if (!service->init()) {
        address->release(); encoding->release(); speed->release(); dtype->release(); compat->release();
        service->release(); tree->release();
        return;
    }
    service->setName("bluetooth");
    bool ok = service->setProperty("local-mac-address", address) &&
              service->setProperty("transport-encoding", encoding) &&
              service->setProperty("transport-speed", speed) &&
              service->setProperty("device_type", dtype) &&
              service->setProperty("compatible", compat);
    address->release(); encoding->release(); speed->release(); dtype->release(); compat->release();
    if (!ok || !service->attach(parent)) {
        service->release(); tree->release();
        return;
    }
    if (!service->attachToParent(tree, gIODTPlane)) {
        service->detach(parent); service->release(); tree->release();
        return;
    }
    service->setName("bluetooth", gIODTPlane);
    tree->release();
    bluetooth = service;
    service->registerService();
    IOLog("ChopinBT: IORegistry bluetooth service published\n");
}
