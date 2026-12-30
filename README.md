# YukinoXNU-CHOPIN

**简体中文** | [English](README_EN.md)

CHOPIN（Redmi Note 10 Pro 5G / POCO X3 GT，MediaTek MT6893 / Dimensity 1100）上的 YukinoXNU 移植开发源码。仓库只包含源码、补丁与构建脚本；**不包含**原厂分区备份、IMG/ELF/BIN、实验归档或设备私有信息。

> **项目状态说明（暂停维护）**：由于目前暂时无法解决 iOS 16 无 SEP 环境下原生 App Store 商店下载的问题，因此暂未继续攻克基带（蜂窝网络）适配，本项目现已暂停维护。欢迎各位大佬 Fork 或提 PR 继续接力完善！

## 当前进展（真机已验证）

- LK 引导、GIC / PSCI / WDT / Entropy / UFS 存储与 HFS+ 根文件系统挂载
- XNU 内核启动至 iOS SpringBoard 桌面
- 显示输出与触控驱动（`lk_xnu_viewport` 满屏无裁切缩放与触控精确逆变换，支持 `yukino-ui-fit` 切换；Novatek `NT36672C` 触控固件常驻内存与运行时自愈，支持看门狗复位/连续坏校验/亮屏唤醒及周期性 `0x22D60` 状态检测自动重载固件，并采用基于 `cntpct_el0` 的 DVFS 无关 SPI 时序与短传输关中断保护）
- Mali-G77 MC9 GPU 驱动接入与用户态渲染桥接（常规交互约 **40–60 FPS**，部分重负载场景仍有进一步优化空间）
- CarPlay 基础链路已打通（因暂缺可用的地图导航应用支持，尚未继续完整测试，部分细节仍有待完善）
- MT6360 充电管理与电池状态上报
- AKS 钥匙串持久化（重启保留 Wi-Fi 配置等凭据）
- 2.4GHz / 5GHz Wi-Fi 与蓝牙并发共存、上网及开机自动回连（MT6635 蓝牙前置初始化 + WMT 校准 + Wi-Fi `CMD 0x70` 共存配置 + 屏蔽 Apple/Broadcom 私有 VSC）
- MT6635 蓝牙协议栈、Skywalk 音频管道、AirPods 自动回连与蓝牙 A2DP 音频输出
- 机身物理扬声器与麦克风硬件音频驱动、音频 HAL（`PearlAudio`）与 `BlueTool` XPC 适配层
- Sandbox 容器路径查询（`__mac_syscall("Sandbox", 4, ...)`），修复 PlugInKit 系统扩展崩溃及屏幕使用时间小组件数据显示
- Sandbox `Application Support` 目录删除保护（`mpo_vnode_check_unlink` / `mpo_vnode_check_rename_from`），拦截 `PosterBoard` 开机清理误删 `com.apple.remotemanagementd` 与 `videosubscriptionsd`，修复重启后「设置 → 屏幕使用时间」闪退
- MT6359P PMIC 硬件 RTC 写回支持（`YukinoPlatformExpert::setGMTTimeOfDay` → `RTC_WRTGR`），NTP 对时后持久化硬件时钟，修复冷启动时间回退导致 `chronod` 负一屏小组件卡加载
- KTZ8866 屏幕背光控制（I2C6 `0x11`，11-bit `0..2047`）：已通过 `AppleARMBacklight` 对接 iOS 控制中心亮度条实时调节与渐变，同时支持锁屏立即断背光及亮屏等待首帧有效画面翻页后再同步点亮背光，消除黑底背光抢亮
- 自动锁屏与息屏变暗支持：通过 `CommCenter` 轻量 XPC 桩（`yukino_commcenter_stub.c`）补齐 `SpringBoard` 空闲锁屏状态链路，修复亮屏不自动变暗与不自动息屏问题
- 功耗与温控优化：支持熄屏时 Mali-G77 MC9 GPU 自动休眠与亮屏/任务到达瞬时唤醒（Shader/Tiler/L2 断电、MFGPLL 停振、`VGPU` 降压至 `600 mV`），熄屏暂停高频 VSync/触控轮询并降低 USB/蓝牙空闲轮询开销；实现 MT6893 四档动态 CPU 调频调压与基于 `BQ28Z610` 电池温度的迟滞温控（熄屏 `728/520 MHz`、高温保护 `1248/988 MHz`、亮屏常规 `1404/1196 MHz`、触摸/重绘满血加速 `2200/1612 MHz`），采用三阶段安全升降压（`MT6315` `VPROC1/2` + `MT6359P` `VSRAM_PROC1/2`）显著降低机身发热并解除 `MT6360` 高温充电限流
- `SpringBoard` 偏好持久化修复：`bsd_init.c` 开机初始化不再覆写已存在的非空 `com.apple.springboard.plist`，修复电池百分比等 `SpringBoard` 设置重启后丢失的问题
- SCP 传感器中枢、抬起唤醒与硬件自动亮度（`chopin_scp_sensor.c` / `chopin_sensors.cpp` / `userland/als_sync/`）：接入 MT6893 SCP 协处理器（`BU27030` 环境光、加速度计与抬起检测），驱动 `AppleARMBacklight` 硬件自动亮度与手动锁存，并由用户态守护进程 `yukino-als-sync`（运行于 GUI 会话域）以 30–40 Hz 缓动步进同步至 `backboardd` 并推送 `UIBacklightLevelChangedNotification`，实现屏幕亮度与控制中心亮度条的平滑同步过渡及手动拖动自动让权
- iOS 16 局域网 `.ipa` 直装与 AppSync 工具链（`tools/ios16-ipa-installer/`）：内置端侧 HTTP `:18080` 拖拽直装服务、`installd` + `SpringBoard` 双侧 AppSync 放行、纯 C 递归 ad-hoc 重签与内嵌 Frameworks `/usr/lib/swift/` 自动软链，支持已砸壳 `.ipa` 直接安装至桌面并启动

## 待继续完善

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
