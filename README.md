# GTA VI · 网易云车载电台

Windows x64 个人项目。网易云登录、歌单、队列和进度只有一份实现；音频输出在构建时选择，避免外放和 PCM 同时工作。

**尚无游戏原生混音接收端，不是可直接安装的原生电台。** 独立 DLL 提供可拉取的音频，不自行注册游戏槽位。不要把它与兼容 ASI 一起复制进 `mods`。

## 构建与离线测试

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
- `src/hosts`：`source`、`desktop`、`vicehook` 三个入口，SDK 只在兼容目标使用。
- `src/netease`、`src/web`：网易云服务和仅限回环地址的 Web 控制台。
- `tests/unit`、`tests/host`、`tests/offline`：策略与解析、模拟宿主、实际 Windows 解码与 HTTP 集成。
- [音源接入与验收](docs/integration.md) · [来源说明](NOTICE.md)
