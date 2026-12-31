# YukinoXNU-CHOPIN

[简体中文](README.md) | **English**

YukinoXNU porting source tree for CHOPIN (Redmi Note 10 Pro 5G / POCO X3 GT, MediaTek MT6893 / Dimensity 1100). This repository contains only source code, patches, and build scripts; it **does not** include stock partition backups, IMG/ELF/BIN artifacts, test archives, or device-private data.

> **Project Status**: Native App Store sign-in and app downloads on iOS 16 without SEP have reached a working milestone (verified downloads and launches of QQ, Xiaohongshu, Qishui Music, ChatGPT, etc.), alongside a major Wi-Fi throughput/stability overhaul, VideoToolbox playback fix, tightened CPU thermal hysteresis, 13 MHz RT audio clamping, and AMFI `@rpath` policy support. Baseband (cellular), Apple `MZAuth` rate-limit (`retry-after`) cooldown handling, and heavy-GPU app edge cases remain ongoing work. Contributions via forks and PRs are welcome!

## Current Status (Verified on Real Hardware)

- LK boot, GIC / PSCI / WDT / Entropy / UFS storage, and HFS+ root filesystem mount
- XNU kernel boot to iOS SpringBoard desktop
- Display output and touch input driver (full-panel zero-crop `lk_xnu_viewport` scaling with inverse HID touch mapping, configurable via `yukino-ui-fit`; Novatek `NT36672C` touch firmware RAM retention and runtime auto-recovery on WDT reset, consecutive bad checksums, screen-wake, and periodic `0x22D60` status checks, with DVFS-independent `cntpct_el0` SPI pacing and IRQ-guarded short transfers)
- Mali-G77 MC9 GPU driver bring-up and userland rendering bridge (roughly **40–60 FPS** in typical UI interactions, with room for further optimization under heavy workloads)
- Basic CarPlay pipeline brought up (further testing paused due to lack of working map/navigation app support; various details still need polish)
- MT6360 charging management and battery telemetry
- Persistent AKS keychain across reboots (retains Wi-Fi credentials, etc.)
- Simultaneous 2.4GHz / 5GHz Wi-Fi and Bluetooth coexistence, internet access, and auto-join on boot (MT6635 BT pre-Wi-Fi bring-up, WMT calibration, Wi-Fi `CMD 0x70` coex configuration, and local Apple/Broadcom VSC stubbing), plus a **Wi-Fi throughput & stability overhaul** (`connsys_probe.c` / `kernel_network.cpp` / `kernel_wifi_chopin.cpp` / `xnu_wifi.h`):
  - Expanded WFDMA0 DMA rings (`RX0=256`, `RX1=256`, `RX2=128`, `TX0=256`, BSD TX queue `256`), leaving `0x100000..0x1fffff` reserved for GPS EMI
  - Added `TX_FREE_DONE` (`RX2`) descriptor recycling with 256-slot `tx_busy` bitmap tracking
  - Enabled 802.11n/ac/ax capability negotiation (HT 2x2 40MHz / VHT 80MHz / HE Wi-Fi 6), peer IE parsing (`soc3_parse_peer_ies`), and WMM
  - Switched the worker loop to event-driven `IOLockWakeup` with 32-frame TX burst batching, `bss_absent_flag` backpressure, and removed hot-path software checksums and verbose logging
  - Fixed scan-cache matching (`scan_matches`) for network switching and added a WFDMA0 sleep/stall recovery watchdog (`soc3_rearm_wfdma0`)
- MT6635 Bluetooth stack, Skywalk audio pipe, AirPods auto-reconnect, and Bluetooth A2DP audio output
- On-device physical speaker and microphone hardware audio drivers, `PearlAudio` HAL, and `BlueTool` XPC shim
- Sandbox container path lookup (`__mac_syscall("Sandbox", 4, ...)`), fixing PlugInKit system extension crashes and Screen Time widget data display
- Sandbox `Application Support` mutation guard (`mpo_vnode_check_unlink` / `mpo_vnode_check_rename_from`), preventing `PosterBoard` boot cleanup from deleting `com.apple.remotemanagementd` and `videosubscriptionsd` and fixing post-reboot Settings → Screen Time crashes
- MT6359P PMIC hardware RTC write-back (`YukinoPlatformExpert::setGMTTimeOfDay` → `RTC_WRTGR`), persisting NTP-synced UTC time across reboots so `chronod` and Today View widgets render immediately on cold boot
- KTZ8866 LCD hardware backlight control (I2C6 `0x11`, 11-bit `0..2047`): wired `AppleARMBacklight` to the iOS Control Center brightness slider with smooth fading, plus synchronized lock/wake control that shuts off the backlight immediately on lock and defers wake-on until the first visible lock-screen frame flips
- Auto-lock and idle dimming support: lightweight `CommCenter` XPC stub (`yukino_commcenter_stub.c`) restores the `SpringBoard` idle auto-lock state pipeline
- **VideoToolbox video & livestream playback fix (`kernel_framebuffer.cpp`)**: removed the integer `DisplayPipePlaneBaseAlignment` property (VideoToolbox expects a `CFDictionary` and defaults cleanly to 64 when absent) and published `DefaultColorSpaceIsSRGB = true`, fixing black-screen video/livestream playback (e.g. Xiaohongshu)
- **XNU 13 MHz real-time audio quantum clamp (`0059-chopin-pearl5-366-rt-quantum-clamp.patch`)**: iOS 16 `libEmbeddedSystemAUs.dylib` (`AURemoteIO::IOThread`) hardcodes a 24 MHz 50 ms computation request (`1,200,000` ticks), exceeding MT6893's 13 MHz `max_rt_quantum` (`650,000` ticks) and triggering `KERN_INVALID_ARGUMENT` / `SIGABRT`. `osfmk/kern/thread_policy.c` now checks `constraint >= computation` first and clamps requests in `(max_rt_quantum, max_rt_quantum * 4]` down to `max_rt_quantum`, fixing audio-thread crashes (e.g. QQ)
- **XNU AMFI `dyld` `@rpath` policy (`0060-chopin-pearl5-367-amfi-dyld-rpath.patch`)**: registers the `"AMFI"` MAC policy in `bsd/kern/yukino_amfi.c` handling syscall `90` (`amfi_check_dyld_policy_self`), returning `AMFI_DYLD_OUTPUT_ALLOW_AT_PATH | AMFI_DYLD_OUTPUT_ALLOW_FALLBACK_PATHS` (`0x09`) and `ENOPOLICY` for other calls, fixing `security policy does not allow @ path expansion` launch crashes in apps embedding `@rpath/*.framework` (e.g. ChatGPT)
- **CoreImage & no-Metal SpriteKit shim (`userland/ci16_shim/`)**: `libyukino_ci16.dylib` forces `CIContext` onto CPU software rendering and performs a deadlock-free pure-C check against `YukinoMaliMetal.clients`. For processes **not** in the Metal allowlist (e.g. QQ), it redirects `+[SKView layerClass]` to `CALayer` and guards 18 render/`_ensureRenderer` selectors plus 4 texture/snapshot selectors (including late-loaded `SpriteKit` via `_dyld_register_func_for_add_image`). This prevents `SKView` OpenGL fallback `SIGSEGV` crashes without forcing QQ onto `panvk-metal` (eliminating mosaic/text corruption) while preserving hardware Metal for allowlisted apps (e.g. Xiaohongshu `discover`)
- Power management and thermal control: automatic Mali-G77 MC9 GPU sleep on screen-off with instant auto-wake on screen-on or GPU job submission (shader/tiler/L2 power-off, MFGPLL off, `VGPU` stepped down to `600 mV`), screen-off VSync/touch polling suspension with relaxed idle USB/Bluetooth polling, and 4-tier dynamic MT6893 CPU DVFS with tightened `BQ28Z610` battery-temperature hysteresis (`42.5°C` clamp / `40.5°C` release / `< 41.5°C` boost allowed, tightened from `45.5°C / 43.5°C / 44.5°C`) using three-phase safe voltage/PLL sequencing across `MT6315` (`VPROC1/2`) and `MT6359P` (`VSRAM_PROC1/2`), preventing thermal brownout reboots during sustained video/livestream playback and clearing `MT6360` thermal charge throttling
- `SpringBoard` preference persistence: `bsd_init.c` boot initialization preserves existing non-empty `com.apple.springboard.plist` instead of truncating and overwriting it on every boot, keeping settings such as Battery Percentage across reboots
- SCP sensor hub, Raise-to-Wake, and hardware auto-brightness (`chopin_scp_sensor.c` / `chopin_sensors.cpp` / `userland/als_sync/`): integrates the MT6893 SCP coprocessor (`BU27030` ambient light sensor, accelerometer, and pickup detection), drives `AppleARMBacklight` hardware auto-brightness with manual-override latching, and runs the GUI-session userland daemon `yukino-als-sync` to ramp `backboardd` at 30–40 Hz with `UIBacklightLevelChangedNotification` posts for smooth synchronized screen and Control Center brightness slider transitions
- iOS 16 LAN `.ipa` direct installer & AppSync toolchain (`tools/ios16-ipa-installer/`): embedded HTTP `:18080` drag-and-drop installer, `installd` + `SpringBoard` AppSync hooks, recursive pure-C ad-hoc resigner, and automatic `/usr/lib/swift/` framework symlinking for launching decrypted `.ipa` apps directly from SpringBoard
- Native App Store & major app verification: native App Store sign-in and downloads verified (QQ, Xiaohongshu, Qishui Music, ChatGPT); QQ (with repaired `com.apple.keyboard.preferences.plist`, patch `0059`, and `libyukino_ci16`), Xiaohongshu (with VideoToolbox fix), and ChatGPT (with patch `0060`) verified working on real hardware

## Known Limits & Work in Progress

- Rapid account switching or repeated App Store auth retries can trigger Apple `MZAuth` rate-limiting (HTTP `200`, `Content-Length=0`, `retry-after` countdown header), surfacing on-device as `AMSErrorDomain Code=100`; waiting until `retry-after` expires restores sign-in without rolling back the kernel
- Some heavy-GPU third-party apps still exhibit rendering or stability edge cases
- Baseband (cellular) bring-up has not yet started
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
