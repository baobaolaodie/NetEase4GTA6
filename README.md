# GTA VI · 网易云车载电台

Windows x64 个人项目。网易云登录、歌单、队列和进度只有一份实现；音频输出在构建时选择，避免外放和 PCM 同时工作。

**游戏候选版：`out/native/NetEaseRadio.dll`，仅限 Windows x64 游戏 1.0.2.1。** 这是单 DLL，内置电台适配、PNG 的 RGBA 像素、网易云音源和 Web，无外部播放器。仅离线测试通过；不要和旧 ASI、测试探针、其他自定义电台或 `NetEaseRadioSource.dll` 混装。

## 原生版本

使用 MSVC x64 工具链和 Rust 1.100.1（x86_64-pc-windows-msvc），从项目根目录运行：

```powershell
.\build-game.ps1 -ToolchainRoot 'D:\Microsoft Visual Studio\18\Community\SDK\ScopeCppSDK\vc15' -Test
```

`build/toolchain/bin` 下已有便携 Rust 时优先用它，否则使用 PATH。首次 Cargo 构建需获取锁定的库；缓存就绪可增加 `-Offline`。FFmpeg 仅用于生成测试输入。原生构建不需要 `build.ps1` 的任何输出。

首次测试的备份、部署及回滚见[集中测试清单](docs/first-drive.md)。重新导出图标时，`assets/station.rgba` 应为对应 256×256 PNG 的原始 RGBA8 像素（无文件头）。

## 可选工具与兼容回归

在 x64 MSVC Developer PowerShell 中执行：

```powershell
.\build.ps1 -Test
```

也可传入包含 `VC` 和 `SDK` 两个子目录的工具链根：

```powershell
.\build.ps1 -ToolchainRoot 'D:\Microsoft Visual Studio\18\Community\SDK\ScopeCppSDK\vc15' -Test
```

`-SourceOnly` 只构建独立音源，不需要 ViceHook SDK。`-Test` 需要本机 FFmpeg 生成合成样本，测试不读真实账号、不向网易云发请求、不写游戏目录。运行时不依赖 FFmpeg。省略 `-Test` 只编译。

## 产物与边界

| `out/x64/` | 用途 |
| --- | --- |
| `NetEaseRadioSource.dll` | 游戏侧接收端的上游音源。48 kHz、双声道交错 float，半秒缓冲。无 ViceHook、MFPlay 或桌面播放器依赖。 |
| `NetEaseRadio.asi` | ViceHook 兼容基线。注册独立电台、读取选台、F5 和手柄、卡片、网页控制。声音走 MFPlay，原生台名可附加曲名，不能当作游戏混音或独立歌曲栏。 |
| `NetEaseRadioWeb.exe` | 可选本机控制台，运行即会尝试连接网易云。`--dir` 指定数据目录，`--no-browser` 禁止自动开页面。不是后台常驻依赖。 |

桌面端默认把数据放在程序所在目录。ASI 数据在 ViceHook 旁的 `NetEaseRadio/`。每个目录只允许一个实例；目录内登录信息、播放历史和缓存不得入库。`assets/station.svg` 与 PNG 是红白图标源文件，不是已注册的游戏纹理。

## 开发入口

- `src/core`：播控、离台计时、洗牌历史、断点保存和单曲预取。
- `src/audio`：`pcm_player.cpp` 为拉取式解码；`audio_player.cpp` 为桌面和兼容版的 MFPlay。
- `src/hosts`：`game` 为原生电台，`source` 负责 PCM 和控制接口，`desktop` 为桌面工具；`vicehook` 是独立兼容入口，也可编译为原生版可选界面。
- `src/netease`、`src/web`：网易云服务和仅限回环地址的 Web 控制台。
- `tests/unit`、`tests/host`、`tests/offline`：策略与解析、模拟宿主、实际 Windows 解码与 HTTP 集成。
- [音源接入与验收](docs/integration.md) · [来源说明](NOTICE.md)
