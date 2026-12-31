# `libyukino_ci16` — CoreImage 软件渲染与无 Metal SpriteKit 防护适配库

针对 `xiaomi-chopin` 运行 YukinoXNU iOS 16.7.16（`20H392`）的用户态兼容动态库，解决第三方 App 在未启用 `panvk-metal` 时的 OpenGL ES 回退崩溃，以及避免强制加入 Metal 白名单导致的花屏/马赛克问题。

## 功能说明

1. **CoreImage 强制软件渲染重定向**
   - Hook `CIContext` 的 `initWithOptions:`、`contextWithOptions:`、`contextWithEAGLContext:`、`contextWithEAGLContext:options:` 与 `internalContextWithEAGLContext:options:`。
   - 统一注入 `kCIContextUseSoftwareRenderer = @YES`（兜底键 `use_software_renderer`），避免调用 OpenGL ES / 缺失的硬件滤镜管线导致崩溃，同时使用 `_Thread_local` 计数器防止重入。

2. **无 Metal 进程 `SpriteKit`（`SKView`）防护**
   - 使用纯 C 实现 `yukino_prog_in_mali_clients()`，检查 `/System/Library/Extensions/YukinoMaliMetal.publish` 与 `/System/Library/Extensions/YukinoMaliMetal.clients`（无锁、避免启动期死锁）。
   - 若当前进程**在** Metal 白名单内（例如小红书 `discover`），完全保留原生 `SKView` 与 Mali Metal 硬件渲染路径。
   - 若当前进程**不在** Metal 白名单内（例如 `QQ`），在 `SpriteKit` 加载时（含 `_dyld_register_func_for_add_image` 延迟加载回调）将 `+[SKView layerClass]` 重定向为 `CALayer`，屏蔽 18 个渲染/`_ensureRenderer` 方法为空操作（no-op），并将 4 个纹理/截图方法返回 `nil`。
   - 这样既消除了 `SKView` OpenGL 回退引发的 `SIGSEGV`，也无需为了避免崩溃而把 `QQ` 强制放进 `YukinoMaliMetal.clients`，从而彻底避免 `panvk-metal` 下文字与界面马赛克/闪烁问题。

## 构建与部署

```bash
IOS_SDK=/path/to/iPhoneOS16.5.sdk ./build_ci16.sh
```

- 产物输出路径：`out/libyukino_ci16.dylib`（`install_name` 为 `/usr/lib/libyukino_ci16.dylib`，ad-hoc 签名）。
- 部署方式：推送到设备 `/usr/lib/libyukino_ci16.dylib`，通过 `LC_LOAD_DYLIB` 注入目标二进制（可配合 `tools/ios16-ipa-installer/inject_dylib_macho.py`），并保持原 entitlements 重签。
- 运行日志：最多记录前 32 条初始化信息至进程临时目录 `yukino_ci16.log`。
