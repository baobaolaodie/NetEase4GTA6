<!-- readme-skill:begin hero -->
# GTA VI 网易云车载电台

中文 · [English](README-en.md)

[![MIT 许可证](https://img.shields.io/badge/license-MIT-blue?style=flat)](LICENSE) [![CI](https://github.com/baobaolaodie/NetEase4GTA6/actions/workflows/ci.yml/badge.svg)](https://github.com/baobaolaodie/NetEase4GTA6/actions/workflows/ci.yml) [![最新 Release](https://img.shields.io/github/v/release/baobaolaodie/NetEase4GTA6?style=flat)](https://github.com/baobaolaodie/NetEase4GTA6/releases/latest) ![Windows x64](https://img.shields.io/badge/platform-Windows%20x64-blue?style=flat)

在游戏外选歌，进游戏后用原版车载电台轮盘收听网易云音乐。适用于 Windows x64 上的 GTA VI 1.0.2.1 XBOX 与 VODKA 或者其他支持 mods 的启动器。

![GTA VI 电台轮盘中的网易云音乐台标、台名与当前曲目](docs/images/radio-wheel.png)
<!-- readme-skill:end hero -->

<!-- readme-skill:begin features -->
## 功能特点

- **原版电台体验**：网易云音乐作为独立电台加入原生轮盘，使用游戏的车载混音与电台音量，台名与方形台标跟随游戏界面。
- **游戏外配置**：桌面工具在本地提供扫码登录、歌单浏览、单曲搜索、固定起始曲目与四项播放设置，网页服务只监听本机回环地址。
- **按需播放与预取**：选中电台后按需获取音频地址、整曲下载并解码为 PCM 音频块；临近曲尾时后台预取下一首，让自然换曲更连贯。
- **可控的播放行为**：支持列表循环、整轮洗牌与单曲循环；切走或关台后可选择继续计时或冻结进度；同一电台的多个接收器共享同一时刻的节目。
<!-- readme-skill:end features -->

<!-- readme-skill:begin requirements -->
## 运行要求

- Windows x64。
- GTA VI 1.0.2.1 XBOX。
- VODKA 0.9.1 或者其他支持 mods 的启动器。
- 可用的网易云音乐账号与网络连接。
- 不需要 ViceHook 或 VISE。
<!-- readme-skill:end requirements -->

<!-- readme-skill:begin release-contents -->
## 发行包内容

| 文件 | 位置 | 说明 |
| --- | --- | --- |
| `NetEaseRadio.dll` | VODKA 或者其他启动器支持的 `mods\` 文件夹内 | 游戏内电台模组 |
| `NetEaseRadioWeb.exe` | `mods\NetEaseRadio\` | 游戏外配置工具，同时是默认数据目录 |
| `docs\`、`README.md`、`README-en.md`、`CHANGELOG.md`、`LICENSE` | 解压目录 | 文档、截图与许可 |
| `SHA256SUMS.txt` | 解压目录 | 文件校验值 |

在解压目录中可以核对两个程序文件：

```powershell
Get-FileHash -Algorithm SHA256 .\mods\NetEaseRadio.dll, .\mods\NetEaseRadio\NetEaseRadioWeb.exe
```
<!-- readme-skill:end release-contents -->

<!-- readme-skill:begin quick-start -->
## 快速开始

1. 退出游戏与旧版配置工具。
2. 从发行包中把 `mods\NetEaseRadio.dll` 复制到 VODKA 或者其他启动器支持的 `mods` 文件夹，把 `mods\NetEaseRadio\NetEaseRadioWeb.exe` 复制到 `mods\NetEaseRadio\`。
3. 运行 `mods\NetEaseRadio\NetEaseRadioWeb.exe`，在打开的本地网页中扫码登录、选择歌单并保存设置。完成后在控制台窗口按 Ctrl+C 退出，再启动游戏。
4. 进入游戏并上车，打开电台轮盘，手动选择「网易云音乐」（可按系统语言显示为「網易雲音樂」或 `NetEase Cloud Music`）。首次选择需要等待取音频地址、整曲下载与解码。
<!-- readme-skill:end quick-start -->

<!-- readme-skill:begin install-upgrade-removal -->
## 安装、升级与卸载

- 安装：按“快速开始”放入两个程序文件并完成首次配置；本模组没有安装程序。
- 升级：退出游戏与配置工具，成对替换 `NetEaseRadio.dll` 和 `NetEaseRadioWeb.exe`，保留 `mods\NetEaseRadio\` 中的 `config.ini` 与 `cookie.txt`；两个程序应保持同一版本。
- 卸载：删除 `mods\NetEaseRadio.dll` 与 `mods\NetEaseRadio\` 目录（可选删除 `mods\NetEaseRadio-native.log`）；不写入游戏存档。
<!-- readme-skill:end install-upgrade-removal -->

<!-- readme-skill:begin web-tool -->
## 网页配置工具

`NetEaseRadioWeb.exe` 启动后会在本机启动网页服务并默认打开浏览器；默认地址是 `http://127.0.0.1:16380`，端口被占用时会依次尝试后续端口，以控制台打印的地址为准。数据目录默认是 `NetEaseRadioWeb.exe` 所在目录（即 `mods\NetEaseRadio\`）；可用 `--dir <目录>` 指定其他数据目录，用 `--no-browser` 只启动服务而不自动打开浏览器。

- **登录**：用网易云音乐 App 扫描页面二维码并在手机上确认。凭据以明文保存在数据目录的 `cookie.txt`，不要分享给他人；退出账号会删除本地凭据。
- **歌单与曲目**：在「我的歌单」选择歌单；点击右侧曲目可以把该曲设为下次进入游戏时的起始曲，点击「恢复随机开局」取消固定；搜索单曲会把当前内容替换为单曲电台。
- **退出**：在控制台窗口按 Ctrl+C；只关闭浏览器标签页不会退出程序。游戏运行时不能打开配置工具，同一数据目录同一时间只允许一个实例。

四项播放设置保存在数据目录的 `config.ini`，点击「保存设置」后重新启动游戏生效：

| 设置 | 可选值 | 默认 | 说明 |
| --- | --- | --- | --- |
| 播放顺序 | 列表循环 / 整轮洗牌 / 单曲循环 | 列表循环 | 决定歌单内曲目的推进方式 |
| 音质 | 标准 / 极高 / 无损 | 极高 | 无损会下载更大的文件，首次播放可能更慢 |
| 切走或关台后 | 继续计时 / 冻结进度 | 继续计时 | 离开本台期间节目位置是否随真实时间推进 |
| 轮盘站名语言 | 跟随 Windows 系统语言 / 简体中文 / 繁體中文 / English | 跟随 Windows 系统语言 | 决定轮盘中的电台名称 |

游戏自身的暂停与加载始终冻结节目计时。

![网页配置工具界面，显示扫码登录、电台设置与歌单区域](docs/images/web-console.png)
<!-- readme-skill:end web-tool -->

<!-- readme-skill:begin how-it-works -->
## 工作方式

下图概括配置工具与游戏端的主要数据流：配置工具通过数据目录提供设置与登录凭据，游戏端引擎读取配置后按需获取音频、下载整曲、解码并把 PCM 交给游戏混音器。

```mermaid
flowchart LR
    B[浏览器] -->|本地网页| W[配置工具]
    W -->|保存设置与凭据| D[数据目录]
    V[启动器与游戏] -->|加载 DLL| R[Rust 与 C++ 引擎]
    D -->|读取配置与凭据| R
    R -->|获取音频地址并下载| N[网易云 API 与 CDN]
    N -->|音频地址与音频文件| R
    R -->|写入整曲缓存| D
    R -->|解码后的 PCM| G[游戏混音器]
    classDef client fill:#3B82F6,stroke:#2563EB,color:#fff
    classDef service fill:#10B981,stroke:#059669,color:#fff
    classDef data fill:#8B5CF6,stroke:#7C3AED,color:#fff
    classDef external fill:#F43F5E,stroke:#E11D48,color:#fff
    class B,W client
    class R,V,G service
    class D data
    class N external
```

- 游戏通过加载 `NetEaseRadio.dll` 后注册一个独立电台，不会替换原版电台。
- 桌面工具与游戏共用 `mods\NetEaseRadio\` 数据目录，通过其中的配置、登录凭据与会话缓存协作；两者不能同时运行。
- 选中电台后，游戏按混音器的取音需求驱动引擎：获取音频地址、把整曲下载到缓存、用 Media Foundation 解码为 48 kHz 立体声 PCM，再交给游戏混音。
- 节目时间按混音器实际取用的 PCM 推进；离开电台时按设置处理时间，自然换曲前预取下一首。缓存只保留当前曲与预取曲，切到缓存之外的歌曲时需要重新下载。
<!-- readme-skill:end how-it-works -->

<!-- readme-skill:begin files-logs -->
## 文件与日志

| 路径 | 内容 |
| --- | --- |
| `mods\NetEaseRadio\config.ini` | 四项设置、当前歌单与账号绑定信息 |
| `mods\NetEaseRadio\cookie.txt` | 明文登录凭据；请勿分享，退出账号时删除 |
| `mods\NetEaseRadio\cache\` | 本次会话的临时音频文件，启动时清理旧缓存，不是离线曲库 |
| `mods\NetEaseRadio\NetEaseRadio.log` | 配置工具日志 |
| `mods\NetEaseRadio-native.log` | 游戏端日志（与 DLL 同目录） |

分享日志前请删除账号、歌曲链接与本机用户名等隐私信息。
<!-- readme-skill:end files-logs -->

<!-- readme-skill:begin usage-limits -->
## 使用边界

- 轮盘中的本台由玩家手动选择；游戏内没有独立菜单、快捷键或播放控制，播放与音量由游戏接管。
- 只过滤已确认的随机自动选台入口；不保证覆盖所有剧情脚本或按名称直接指定电台的情况。
- 某辆车仍在使用本台时，玩家换到另一辆车选择其他电台不会让前一辆车停播；实际能否听见、距离衰减与对话混音由游戏决定。
- 普通歌单最多读取前 200 首，搜索每次最多返回 30 条且无分页；能否播放受账号权限、版权与网络状况影响。
- 播放位置只保留在本次游戏进程内，重启游戏不会从上次位置继续；登录、歌单选择和四项设置会跨次保留。
<!-- readme-skill:end usage-limits -->

<!-- readme-skill:begin known-issues -->
## 已知问题

- 首次选台要等待获取音频地址、整曲下载与解码，切台返回与暂停恢复也可能出现数秒等待；0.2.0 尚未改为边下边播。
- 只在 GTA VI 1.0.2.1 + VODKA 0.9.1 单人环境中完成过实机验证；其他游戏版本、加载器或多人环境未测试，不保证可用。
- 歌曲是否可播放取决于账号权限、版权、地区与网络；歌单中存在曲目不代表一定能播放。

延迟测量与后续改进、其他问题与建议在 [GitHub Issues](https://github.com/baobaolaodie/NetEase4GTA6/issues) 中单独跟踪，本版本不承诺具体时间或结果。
<!-- readme-skill:end known-issues -->

<!-- readme-skill:begin documentation -->
## 文档

当前文档与网页配置工具界面均为中文。

- [使用指南](docs/usage.md)：安装、首次使用、设置、数据目录、升级与卸载。
- [故障排查](docs/troubleshooting.md)：常见问题、日志位置与安全地反馈问题。
- [开发文档](docs/development.md)：架构、构建与测试、发布流程、第三方组件。
- [更新日志](CHANGELOG.md)：版本历史与已知问题。
<!-- readme-skill:end documentation -->

<!-- readme-skill:begin development-contributing -->
## 开发与贡献

开发环境、构建与测试命令见[开发文档](docs/development.md)。贡献流程与代码约定见[贡献指南](CONTRIBUTING.md)（[English](CONTRIBUTING-en.md)）；安全问题请按[安全策略](SECURITY.md)（[English](SECURITY-en.md)）私下报告；参与社区请遵守[行为准则](CODE_OF_CONDUCT.md)（[English](CODE_OF_CONDUCT-en.md)）。
<!-- readme-skill:end development-contributing -->

<!-- readme-skill:begin license-acknowledgements -->
## 许可证与致谢

本项目以 [MIT 许可证](LICENSE) 发布。登录、歌单、播放队列、网页与部分测试改编自 [VideoStarVox/gtavi-netease-radio](https://github.com/VideoStarVox/gtavi-netease-radio)（Portions Copyright (c) 2026 VideoStarVox）；游戏内电台、文字、图标与音频接入改编自 [c4k3ss/GTA-VI-Spotify-Radio v0.3.5](https://github.com/c4k3ss/GTA-VI-Spotify-Radio/tree/e4099d3ca79f3c9f603d2851c61df50b2a107985)（Portions Copyright (c) 2026 c4k3ss）。第三方组件的版权与许可如下：

- [JSON for Modern C++ 3.11.3](https://github.com/nlohmann/json)：Copyright (c) 2013-2023 Niels Lohmann，MIT。
- [QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library)：Copyright (c) Project Nayuki，MIT。
- Rust 依赖 `sha2`、`windows-sys` 及 `src/hosts/game/Cargo.lock` 中的传递依赖：以 MIT 或 Apache-2.0 许可分发，版权归各自作者所有。
- 网易云音乐与 GTA VI 的名称、商标及相关图形归各自权利人所有；本项目的 MIT 许可不授予音乐内容的使用权。

更多来源与参考资料见[开发文档](docs/development.md)。
<!-- readme-skill:end license-acknowledgements -->
