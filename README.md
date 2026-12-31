# YukinoXNU-CHOPIN

**简体中文** | [English](README_EN.md)

CHOPIN（Redmi Note 10 Pro 5G / POCO X3 GT，MediaTek MT6893 / Dimensity 1100）上的 YukinoXNU 移植开发源码。仓库只包含源码、补丁与构建脚本；**不包含**原厂分区备份、IMG/ELF/BIN、实验归档或设备私有信息。

> **项目状态说明**：iOS 16 无 SEP 环境下的原生 App Store 登录与下载链路已跑通里程碑（已实测下载并运行 QQ、小红书、汽水音乐、ChatGPT 等第三方应用），同时完成 Wi-Fi 吞吐与稳定性重构、VideoToolbox 视频播放、温控降频保护、13 MHz 实时音频与 AMFI `@rpath` 策略等核心修复。基带（蜂窝网络）、App Store 服务端 `MZAuth` 限流冷却（`retry-after`）及部分重负载 GPU 场景仍在持续完善，欢迎 Fork 或提 PR 交流。

## 当前进展（真机已验证）

- LK 引导、GIC / PSCI / WDT / Entropy / UFS 存储与 HFS+ 根文件系统挂载
- XNU 内核启动至 iOS SpringBoard 桌面
- 显示输出与触控驱动（`lk_xnu_viewport` 满屏无裁切缩放与触控精确逆变换，支持 `yukino-ui-fit` 切换；Novatek `NT36672C` 触控固件常驻内存与运行时自愈，支持看门狗复位/连续坏校验/亮屏唤醒及周期性 `0x22D60` 状态检测自动重载固件，并采用基于 `cntpct_el0` 的 DVFS 无关 SPI 时序与短传输关中断保护）
- Mali-G77 MC9 GPU 驱动接入与用户态渲染桥接（常规交互约 **40–60 FPS**，部分重负载场景仍有进一步优化空间）
- CarPlay 基础链路已打通（因暂缺可用的地图导航应用支持，尚未继续完整测试，部分细节仍有待完善）
- MT6360 充电管理与电池状态上报
- AKS 钥匙串持久化（重启保留 Wi-Fi 配置等凭据）
- 2.4GHz / 5GHz Wi-Fi 与蓝牙并发共存、上网及开机自动回连（MT6635 蓝牙前置初始化 + WMT 校准 + Wi-Fi `CMD 0x70` 共存配置 + 屏蔽 Apple/Broadcom 私有 VSC）；并完成 **Wi-Fi 高吞吐与稳定性重构**（`connsys_probe.c` / `kernel_network.cpp` / `kernel_wifi_chopin.cpp` / `xnu_wifi.h`）：
  - 扩容 WFDMA0 DMA 队列（`RX0=256`、`RX1=256`、`RX2=128`、`TX0=256`，BSD TX 队列 `256`），避开 `0x100000..0x1fffff`（保留给 GPS EMI 分片）
  - 补齐 `TX_FREE_DONE`（`RX2`）描述符回收与 256 槽 `tx_busy` 位图跟踪
  - 支持 802.11n/ac/ax（HT 2x2 40MHz / VHT 80MHz / HE Wi-Fi 6）能力协商、对端 IE 解析（`soc3_parse_peer_ies`）与 WMM 参数
  - 改为 `IOLockWakeup` 事件驱动工作线程 + 单轮最多 32 帧 TX 突发批处理 + `bss_absent_flag` 暂停背压，并移除热路径软件校验和与冗余日志
  - 修复切网扫描缓存匹配（`scan_matches`），增加 WFDMA0 睡眠/卡死自动恢复看门狗（`soc3_rearm_wfdma0`）
- MT6635 蓝牙协议栈、Skywalk 音频管道、AirPods 自动回连与蓝牙 A2DP 音频输出
- 机身物理扬声器与麦克风硬件音频驱动、音频 HAL（`PearlAudio`）与 `BlueTool` XPC 适配层
- Sandbox 容器路径查询（`__mac_syscall("Sandbox", 4, ...)`），修复 PlugInKit 系统扩展崩溃及屏幕使用时间小组件数据显示
- Sandbox `Application Support` 目录删除保护（`mpo_vnode_check_unlink` / `mpo_vnode_check_rename_from`），拦截 `PosterBoard` 开机清理误删 `com.apple.remotemanagementd` 与 `videosubscriptionsd`，修复重启后「设置 → 屏幕使用时间」闪退
- MT6359P PMIC 硬件 RTC 写回支持（`YukinoPlatformExpert::setGMTTimeOfDay` → `RTC_WRTGR`），NTP 对时后持久化硬件时钟，修复冷启动时间回退导致 `chronod` 负一屏小组件卡加载
- KTZ8866 屏幕背光控制（I2C6 `0x11`，11-bit `0..2047`）：已通过 `AppleARMBacklight` 对接 iOS 控制中心亮度条实时调节与渐变，同时支持锁屏立即断背光及亮屏等待首帧有效画面翻页后再同步点亮背光，消除黑底背光抢亮
- 自动锁屏与息屏变暗支持：通过 `CommCenter` 轻量 XPC 桩（`yukino_commcenter_stub.c`）补齐 `SpringBoard` 空闲锁屏状态链路，修复亮屏不自动变暗与不自动息屏问题
- **VideoToolbox 视频与直播播放修复（`kernel_framebuffer.cpp`）**：移除整型 `DisplayPipePlaneBaseAlignment` 属性（VideoToolbox 期望 `CFDictionary`，缺省时自动回退至 64），并发布 `DefaultColorSpaceIsSRGB = true`，修复小红书等应用视频/直播黑屏无画面问题
- **XNU 13 MHz 实时音频线程算力夹紧（`0059-chopin-pearl5-366-rt-quantum-clamp.patch`）**：iOS 16 `libEmbeddedSystemAUs.dylib`（`AURemoteIO::IOThread`）硬编码按 24 MHz 申请 50 ms 算力（`1,200,000` ticks），超出 MT6893 13 MHz 下的 `max_rt_quantum`（`650,000` ticks）导致 `KERN_INVALID_ARGUMENT` / `SIGABRT`。在 `osfmk/kern/thread_policy.c` 先校验 `constraint >= computation`，再将 `(max_rt_quantum, max_rt_quantum * 4]` 范围内的请求夹紧至 `max_rt_quantum`，修复 QQ 等应用音频线程闪退
- **XNU AMFI `dyld` `@rpath` 策略支持（`0060-chopin-pearl5-367-amfi-dyld-rpath.patch`）**：在 `bsd/kern/yukino_amfi.c` 注册 `"AMFI"` MAC 策略并实现 syscall `90`（`amfi_check_dyld_policy_self`），返回 `AMFI_DYLD_OUTPUT_ALLOW_AT_PATH | AMFI_DYLD_OUTPUT_ALLOW_FALLBACK_PATHS`（`0x09`），其余 call 返回 `ENOPOLICY`，修复内嵌 `@rpath/*.framework` 的应用（如 ChatGPT）因 `security policy does not allow @ path expansion` 启动闪退
- **CoreImage 与无 Metal SpriteKit 适配库（`userland/ci16_shim/`）**：`libyukino_ci16.dylib` 将 `CIContext` 统一重定向至 CPU 软件渲染，并通过纯 C 读取 `YukinoMaliMetal.clients`（无锁防死锁）——仅对**未**加入 Metal 白名单的进程拦截 `SKView`（`layerClass` 改为 `CALayer` 并屏蔽 18 个渲染方法与 4 个纹理/截图方法，含 `_dyld_register_func_for_add_image` 延迟加载保护）。既消除 QQ 等应用 `SKView` OpenGL 回退 `SIGSEGV`，也避免强制加入 `panvk-metal` 导致的界面/文字马赛克，同时保留小红书（`discover`）的硬件 Metal 路径
- 功耗与温控优化：支持熄屏时 Mali-G77 MC9 GPU 自动休眠与亮屏/任务到达瞬时唤醒（Shader/Tiler/L2 断电、MFGPLL 停振、`VGPU` 降压至 `600 mV`），熄屏暂停高频 VSync/触控轮询并降低 USB/蓝牙空闲轮询开销；实现 MT6893 四档动态 CPU 调频调压与收紧后的 `BQ28Z610` 电池温度迟滞温控（`42.5°C` 降频 / `40.5°C` 恢复 / `< 41.5°C` 允许睿频，原 `45.5°C / 43.5°C / 44.5°C`），采用三阶段安全升降压（`MT6315` `VPROC1/2` + `MT6359P` `VSRAM_PROC1/2`），有效防止持续刷视频/直播时的高温断电重启并解除 `MT6360` 高温充电限流
- `SpringBoard` 偏好持久化修复：`bsd_init.c` 开机初始化不再覆写已存在的非空 `com.apple.springboard.plist`，修复电池百分比等 `SpringBoard` 设置重启后丢失的问题
- SCP 传感器中枢、抬起唤醒与硬件自动亮度（`chopin_scp_sensor.c` / `chopin_sensors.cpp` / `userland/als_sync/`）：接入 MT6893 SCP 协处理器（`BU27030` 环境光、加速度计与抬起检测），驱动 `AppleARMBacklight` 硬件自动亮度与手动锁存，并由用户态守护进程 `yukino-als-sync`（运行于 GUI 会话域）以 30–40 Hz 缓动步进同步至 `backboardd` 并推送 `UIBacklightLevelChangedNotification`，实现屏幕亮度与控制中心亮度条的平滑同步过渡及手动拖动自动让权
- iOS 16 局域网 `.ipa` 直装与 AppSync 工具链（`tools/ios16-ipa-installer/`）：内置端侧 HTTP `:18080` 拖拽直装服务、`installd` + `SpringBoard` 双侧 AppSync 放行、纯 C 递归 ad-hoc 重签与内嵌 Frameworks `/usr/lib/swift/` 自动软链，支持已砸壳 `.ipa` 直接安装至桌面并启动

- 原生 App Store 登录/下载与主流 App 实测：已完成原生 App Store 登录与下载验证（实测下载 QQ、小红书、汽水音乐、ChatGPT）；QQ（配合键盘偏好文件 `com.apple.keyboard.preferences.plist` 类型修复、`0059` 实时音频补丁与 `libyukino_ci16`）、小红书（配合 VideoToolbox 修复）与 ChatGPT（配合 `0060` `@rpath` 补丁）均已验证可正常打开使用

## 已知边界与待继续完善

- 短时间内频繁切换账号或重复发起 App Store 鉴权可能触发苹果服务端 `MZAuth` 限流冷却（返回 HTTP `200`、`Content-Length=0` 并附带 `retry-after` 倒计时头），端侧表现为 `AMSErrorDomain Code=100`；等待 `retry-after` 到期后即可自动恢复，无需回退内核
- 部分重负载 GPU 应用仍可能存在渲染或稳定性边缘问题
- 基带（蜂窝网络）适配尚未展开
- GPU 渲染流畅度与帧时间优化
- USB 通信与外设驱动完善

## 目录

- `application/`：LK 源码（菜单、XNU 装载、framebuffer、网络、电源、存储与平台服务）
- `platform/mediatek/MT6893/`：MT6893 / CHOPIN 平台适配（显示、触控、UFS、I2C、Mali、ConnSys Wi-Fi/蓝牙）
- `devices/mediatek/xiaomi-chopin/`：CHOPIN 设备配置、XNU 设备补丁与用户态适配源码（`userland/`）
- `platform/common/xnu/8796/`：XNU common 补丁系列（构建时叠加）
- `build/`：LK / XNU / 镜像打包脚本（不含工具链）

## 构建

需要自行准备 XNU upstream 与工具链；本仓库不包含 `xnu/upstream`、`build/tools` 或任何预编译产物。参考 `build/xnu-linux.py`、`build/pack-xnu.py` 执行构建。

## 验证边界

真机测试以真实硬件日志与屏幕/外设实测为准；禁止自动刷写或 force push。

## 维护者

- [@JIMXSL](https://github.com/JIMXSL) (YukinoXNU-CHOPIN)
