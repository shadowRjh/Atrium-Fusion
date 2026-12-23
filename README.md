# Atrium Fusion

Windows x64 桌面 Dock，集成音频切换、外设电量、鼠标 DPI 和电竞模式。基于 [Atrium Desktop v3.1.0](https://github.com/wynter-yaxley/atrium-desktop/tree/v3.1.0) 二次开发，属于非官方整合版。

[下载 Windows x64 便携版](https://github.com/shadowRjh/Atrium-Fusion/releases/latest) · [查看源码](https://github.com/shadowRjh/Atrium-Fusion) · [许可证](LICENSE)

## 启动与使用

1. 在发布页下载 `Atrium-Fusion-3.1.0-win-x64.zip`，完整解压到有写入权限的新文件夹。若已有 Atrium 在运行，先保存设置，关闭设置窗口，再从托盘退出旧版。
2. 双击 `Atrium.exe` 启动 Dock。再次双击打开设置中心。进入 **外设 → 运行模式** 选择日常和电竞模式，点击「保存」。
3. 日常模式下按 **Ctrl + Alt + S** 打开音频和外设面板。选择外设可查看电量、趋势和提醒，在支持的鼠标详情中可以查看、同步或修改 DPI。设备休眠、接收器型号及固件可能影响读数和可写性。
4. 配置与历史保存在解压目录的 `TestProfile`。初次启动保留 Windows 任务栏，默认关闭登录启动和自动更新。请勿用新包覆盖已有配置。要回到旧版，请退出当前版本，再启动原目录中的程序。
5. 在「系统」中打开「开机启动」，选择启动方式后点击「保存」。默认的注册表启动项在当前用户登录时运行。若 Windows 已禁用 Atrium，在任务管理器的「启动应用」中重新启用。移动文件夹前先关闭开机启动并保存，移动后再从新位置开启并保存。

## 运行模式

| 模式 | 行为 |
| --- | --- |
| 轻量 | 音频面板、外设和小组件优先复用同屏 Dock 的图形资源，需要时回退到软件渲染。 |
| 兼容 | 使用软件渲染面板和小组件，适合排查显卡兼容及闪烁问题。 |
| 电竞 · 自动 | 检测到匹配的全屏或无边框游戏时暂停 Dock，回到桌面后恢复。窗口模式、权限和启动器可能影响识别。 |
| 电竞 · 一直开启 | 手动暂停 Dock。再次双击主程序，选择「自动」或「关闭」恢复。 |
| 电竞 · 关闭 | 保持日常渲染和快捷键。 |

电竞模式会暂停背景采集、外设轮询和音频快捷键，暂时恢复 Windows 任务栏。切换模式本身不会调整音量或 DPI。设置中心按需启动，可以关闭。保护及短时设备读取进程仍可能出现。实际内存占用随显卡、分辨率、显示器数量和小组件变化。

## 从源码构建

在 Windows x64 上准备 PowerShell 7、Visual Studio C++ 桌面开发工具（含 MSVC、Windows SDK 10.0.26100、CMake 3.25 或更高版本及 Ninja）、Rust stable MSVC x64 与 .NET 10 SDK。将 `cargo` 和 `dotnet` 放入 PATH。首次还原 WinUI 依赖需要访问 NuGet 或指定已有的本地包源。

在仓库根目录执行下面的命令。

```powershell
pwsh -NoProfile -File .\build-release.ps1
```

脚本会编译 Rust 静态库和 C++ 核心，执行 Rust 测试与选定的原生回归测试，按锁定清单还原并发布 WinUI 设置中心，最后生成 `dist\Atrium-Fusion-3.1.0-win-x64.zip`。可用 `-Jobs 3` 限制编译并发，或用 `-NuGetSource <目录>` 指定本地源。图形测试需要可用的 Windows 图形会话。常规测试跳过需要指定真机的测试。

此包为未签名的开发构建，使用独立配置目录。请通过发布页更新，并用 `Get-FileHash -Algorithm SHA256` 核对下载文件与发布页的 `SHA256SUMS.txt`。

## 项目结构与来源

- `native/` 包含 C++20 核心、Dock、Direct3D 渲染、原生面板和测试。
- `src/` 包含 Rust 静态库，负责外设协议与音频等功能。
- `settings/Atrium.Settings/` 包含 C#、WinUI 设置中心与 NuGet 锁定清单。
- `assets/`、`locales/` 和 `tools/Update.ps1` 包含资源、语言文件及上游更新脚本。

上游基线为 [f54b69e](https://github.com/wynter-yaxley/atrium-desktop/commit/f54b69e8057c21434e0263be4ed64e1cf6e5d844)。代码保留 [MIT 许可与署名](LICENSE)。部分界面参考 [DawnUI](https://github.com/csuyincs-creator/dawnui)。MiSans 字体随应用原样提供，输入法轮廓来自 Noto Sans CJK SC。字体、图标和背景各自的来源与许可说明见 [字体](assets/fonts/README.md)、[图标](assets/apps/README.md) 和 [背景](assets/backgrounds/README.md)。
