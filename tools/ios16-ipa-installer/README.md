# Chopin iOS 16 局域网 IPA 直装与 AppSync 工具链 (`ios16-ipa-installer`)

针对 `xiaomi-chopin`（天玑 1100，无 PAC / 无 SEP）运行 YukinoXNU iOS 16.7.16（`20H392`）的**离线已砸壳 `.ipa` 局域网直装方案**，完整打通「局域网上传 → `installd` 免签安装 → 递归纯 C ad-hoc 重签 → 内嵌 Frameworks 软链 → `SpringBoard` 信任放行启动」闭环。

## 组件说明

| 文件 | 作用 |
| :--- | :--- |
| `yukino_ipad_server.h` | 嵌入端侧守护进程（`0.0.0.0:18080`）的轻量 HTTP 直装服务：提供网页拖拽 UI（`/`）、状态查询（`/status`）、上传安装（`POST /install`，自动解析 `.ipa` 内 `CFBundleIdentifier`、以 `Customer` 模式调用 `LSApplicationWorkspace` 安装）、自动调用 `redwood_fpdec --resign-only` 全包重签、自动软链 `Frameworks/*.{framework,dylib}` 到 `/usr/lib/swift/` 绕过 `dyld` `@rpath` 限制，以及 `/resign?bid=`、`/diag?bid=`、`/launch?bid=` 调试接口 |
| `yukino_ipad.entitlements` | iOS 16 所需权限清单（含 `com.apple.private.mobileinstall.allowedSPI` 数组 `InstallForLaunchServices` 及 `com.apple.frontboard.launchapplications`） |
| `sign_entitlements.py` | 纯 Python arm64 Mach-O ad-hoc 签名器，同时写入 **XML（slot 5）** 与 **iOS 16 ASN.1 DER（slot 7）** 权限块 |
| `patch_fp16_appsync_v2.py` | 为 `installd` 注入库（`libyukino_fp16.dylib`）添加 AppSync 钩子：放行 `MIExecutableBundle` / `MIInstallableBundle` 代码签名校验，置位 `_codeSignatureVerificationState=2`、`_codeSignerType=2`（App Store）并补齐 `application-identifier` |
| `libyukino_sb16.m` | `SpringBoard` 侧 **AppSync-FrontBoard** 动态库（`libyukino_sb16.dylib`），钩住 `FBSSignatureValidationService` / `FBSApplicationTrustFacade` 的 `trustStateForApplication:` 返回 `8`（`Trusted`） |
| `inject_dylib_macho.py` | 为 arm64 Mach-O 注入 `LC_LOAD_DYLIB` 并完整保留原版 XML + DER 权限重签 |
| `patch_fpdec_resign_only.py` | 为 `redwood_fpdec` 增加 `--resign-only <App.app>` 递归重签模式（保留原 entitlements/ident/teamid 并原子替换 inode） |
| `patch_anisetted_ipad.py` / `build_anisetted_ipad.sh` / `build_sb16.sh` | 自动化补丁与交叉编译脚本（WSL2 + `clang` / `ld64.lld-18`） |
| `install_ipa.bat` | Windows 拖拽 `.ipa` 一键局域网安装脚本 |

## 日常使用方法

1. 确保手机亮屏并与电脑处于同一局域网 Wi-Fi。
2. 电脑浏览器打开 `http://<手机IP>:18080/`（或直接将已砸壳 `.ipa` 拖到 `install_ipa.bat` 上）。
3. 拖入兼容 iOS 16 的已砸壳 `.ipa`，等待上传并提示 `✅ 安装并重签成功` 后即可在桌面点击打开。
