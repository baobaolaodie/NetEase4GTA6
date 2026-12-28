# GTA VI · 网易云原生电台 0.2.0-rc1

**游戏前配置，游戏内只用原生轮盘和游戏音量。** Windows x64，目标为 GTA VI 1.0.2.1 / Vodka。无需 ViceHook、其他电台 Mod 或常驻桌面客户端。此版已做离线测试，实际游戏兼容性尚待验证。

## 运行文件

```text
mods/
├── NetEaseRadio.dll               游戏插件，内置图标和解码器
└── NetEaseRadio/
    └── NetEaseRadioWeb.exe       桌面配置工具，按需运行
```

1. 先退出游戏和原有控制台。更新前备份旧文件，保留 `mods/NetEaseRadio/` 中的数据；不要混装同名旧 ASI、探针或其他电台插件。
2. 单独启动 `NetEaseRadioWeb.exe`，使用它打开的本机页面。原有登录有效则直接选歌单，否则用网易云音乐 App 扫码。选歌单后等页面显示已选歌单；如需指定起始曲目，点击列表中的歌曲。搜索选曲会改为单曲电台。
3. 按需保存播放顺序、音质、切台计时、下车行为和站名语言。**关闭控制台程序**（不只是浏览器标签页），再启动游戏。以后不改设置不必先开控制台。
4. 从车载原生轮盘选择网易云。游戏不会启动本地网页服务，也没有 F5、手柄快捷键、卡片或额外音量。

## 构建

MSVC x64 C++17；游戏端另需 Rust 1.100.1 x86_64-pc-windows-msvc。可在 x64 开发者 PowerShell 中运行，或给两个脚本传入 `-ToolchainRoot` 指向含 VC、SDK 的工具链根。

```powershell
.\build.ps1 -Test        # out/x64/NetEaseRadioWeb.exe
.\build-game.ps1 -Test   # out/native/NetEaseRadio.dll
```

测试需本机 Python 3 和 FFmpeg；不属于运行时依赖。Cargo 首次解析需网络，已缓存可加 `-Offline`。发布包仅按上面列出的两个程序取文件，不要复制整个 `out`。

[数据交接与验证](docs/integration.md) · [安装、实测与回滚](docs/first-drive.md) · [来源与许可](NOTICE.md)
