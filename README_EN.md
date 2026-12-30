# YukinoXNU-CHOPIN

[简体中文](README.md) | **English**

YukinoXNU porting source tree for CHOPIN (Redmi Note 10 Pro 5G / POCO X3 GT, MediaTek MT6893 / Dimensity 1100). This repository contains only source code, patches, and build scripts; it **does not** include stock partition backups, IMG/ELF/BIN artifacts, test archives, or device-private data.

> **Project Status (Maintenance Paused)**: Because native App Store downloads on iOS 16 without SEP cannot currently be resolved, baseband (cellular) bring-up has not been pursued further and this project is now paused. Community contributors are welcome to fork or continue maintaining it!

## Current Status (Verified on Real Hardware)

- LK boot, GIC / PSCI / WDT / Entropy / UFS storage, and HFS+ root filesystem mount
- XNU kernel boot to iOS SpringBoard desktop
- Display output and touch input driver (full-panel zero-crop `lk_xnu_viewport` scaling with inverse HID touch mapping, configurable via `yukino-ui-fit`; Novatek `NT36672C` touch firmware RAM retention and runtime auto-recovery on WDT reset, consecutive bad checksums, screen-wake, and periodic `0x22D60` status checks, with DVFS-independent `cntpct_el0` SPI pacing and IRQ-guarded short transfers)
- Mali-G77 MC9 GPU driver bring-up and userland rendering bridge (roughly **40–60 FPS** in typical UI interactions, with room for further optimization under heavy workloads)
- Basic CarPlay pipeline brought up (further testing paused due to lack of working map/navigation app support; various details still need polish)
- MT6360 charging management and battery telemetry
- Persistent AKS keychain across reboots (retains Wi-Fi credentials, etc.)
- Simultaneous 2.4GHz / 5GHz Wi-Fi and Bluetooth coexistence, internet access, and auto-join on boot (MT6635 BT pre-Wi-Fi bring-up, WMT calibration, Wi-Fi `CMD 0x70` coex configuration, and local Apple/Broadcom VSC stubbing)
- MT6635 Bluetooth stack, Skywalk audio pipe, AirPods auto-reconnect, and Bluetooth A2DP audio output
- On-device physical speaker and microphone hardware audio drivers, `PearlAudio` HAL, and `BlueTool` XPC shim
- Sandbox container path lookup (`__mac_syscall("Sandbox", 4, ...)`), fixing PlugInKit system extension crashes and Screen Time widget data display
- Sandbox `Application Support` mutation guard (`mpo_vnode_check_unlink` / `mpo_vnode_check_rename_from`), preventing `PosterBoard` boot cleanup from deleting `com.apple.remotemanagementd` and `videosubscriptionsd` and fixing post-reboot Settings → Screen Time crashes
- MT6359P PMIC hardware RTC write-back (`YukinoPlatformExpert::setGMTTimeOfDay` → `RTC_WRTGR`), persisting NTP-synced UTC time across reboots so `chronod` and Today View widgets render immediately on cold boot
- KTZ8866 LCD hardware backlight control (I2C6 `0x11`, 11-bit `0..2047`): wired `AppleARMBacklight` to the iOS Control Center brightness slider with smooth fading, plus synchronized lock/wake control that shuts off the backlight immediately on lock and defers wake-on until the first visible lock-screen frame flips
- Auto-lock and idle dimming support: lightweight `CommCenter` XPC stub (`yukino_commcenter_stub.c`) restores the `SpringBoard` idle auto-lock state pipeline
- Power management and thermal control: automatic Mali-G77 MC9 GPU sleep on screen-off with instant auto-wake on screen-on or GPU job submission (shader/tiler/L2 power-off, MFGPLL off, `VGPU` stepped down to `600 mV`), screen-off VSync/touch polling suspension with relaxed idle USB/Bluetooth polling, and 4-tier dynamic MT6893 CPU DVFS with `BQ28Z610` battery-temperature hysteresis (`728/520 MHz` sleep, `1248/988 MHz` thermal clamp, `1404/1196 MHz` screen-on idle, `2200/1612 MHz` touch/redraw boost) using three-phase safe voltage/PLL sequencing across `MT6315` (`VPROC1/2`) and `MT6359P` (`VSRAM_PROC1/2`), lowering SoC temperatures and clearing `MT6360` thermal charge throttling
- `SpringBoard` preference persistence: `bsd_init.c` boot initialization preserves existing non-empty `com.apple.springboard.plist` instead of truncating and overwriting it on every boot, keeping settings such as Battery Percentage across reboots
- SCP sensor hub, Raise-to-Wake, and hardware auto-brightness (`chopin_scp_sensor.c` / `chopin_sensors.cpp` / `userland/als_sync/`): integrates the MT6893 SCP coprocessor (`BU27030` ambient light sensor, accelerometer, and pickup detection), drives `AppleARMBacklight` hardware auto-brightness with manual-override latching, and runs the GUI-session userland daemon `yukino-als-sync` to ramp `backboardd` at 30–40 Hz with `UIBacklightLevelChangedNotification` posts for smooth synchronized screen and Control Center brightness slider transitions
- iOS 16 LAN `.ipa` direct installer & AppSync toolchain (`tools/ios16-ipa-installer/`): embedded HTTP `:18080` drag-and-drop installer, `installd` + `SpringBoard` AppSync hooks, recursive pure-C ad-hoc resigner, and automatic `/usr/lib/swift/` framework symlinking for launching decrypted `.ipa` apps directly from SpringBoard

## Work in Progress

- GPU rendering smoothness and frame-time optimization
- USB communication and peripheral driver improvements

## Repository Layout

- `application/`: LK source (boot menu, XNU loader, framebuffer, networking, power, storage, and platform services)
- `platform/mediatek/MT6893/`: MT6893 / CHOPIN platform support (display, touch, UFS, I2C, Mali, ConnSys Wi-Fi/Bluetooth)
- `devices/mediatek/xiaomi-chopin/`: CHOPIN device configuration, XNU device patches, and userland shims (`userland/`)
- `platform/common/xnu/8796/`: Common XNU patch series applied during build
- `build/`: LK / XNU / boot image build scripts (toolchain excluded)

## Building

Provide XNU upstream and the required toolchain separately; this repository does not include `xnu/upstream`, `build/tools`, or any prebuilt binaries. Refer to `build/xnu-linux.py` and `build/pack-xnu.py` for the build flow.

## Verification Scope

Real-device status is grounded in live hardware logs and on-device verification. Automated flashing and unapproved force pushes are prohibited.

## Maintainer

- [@JIMXSL](https://github.com/JIMXSL) (YukinoXNU-CHOPIN)
