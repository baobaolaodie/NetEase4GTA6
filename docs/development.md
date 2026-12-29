# 开发文档

[首页](../README.md) · [使用指南](usage.md) · [故障排查](troubleshooting.md) · [贡献指南](../CONTRIBUTING.md) · [更新日志](../CHANGELOG.md)

本页面向维护者与贡献者，说明项目结构、构建与测试、CI、日志诊断、发布流程和第三方组件。当前发布版本为 0.2.0，实机验证组合为 Windows x64、GTA VI 1.0.2.1 单人模式与 VODKA 0.9.1。

## 组件与数据流

发行物由两个程序组成：游戏内模组 `NetEaseRadio.dll`（Rust 适配层 + C++ 引擎）与游戏外配置工具 `NetEaseRadioWeb.exe`（C++ 引擎 + 本地网页服务）。两者通过同一个数据目录协作，但不共享内存。下图概括主要数据流：

```mermaid
flowchart LR
    B[浏览器] -->|本地 HTTP 与 JSON| W[NetEaseRadioWeb.exe]
    W -->|保存设置与登录凭据| D[数据目录]
    V[VODKA 与游戏] -->|加载 NetEaseRadio.dll| R[Rust 适配层与 C++ RadioEngine]
    D -->|读取配置与凭据| R
    R -->|获取音频地址并下载整曲| N[网易云 API 与 CDN]
    N -->|音频地址与音频文件| R
    R -->|写入整曲缓存| D
    R -->|解码后的 PCM 块| G[游戏混音器]
    classDef client fill:#3B82F6,stroke:#2563EB,color:#fff
    classDef service fill:#10B981,stroke:#059669,color:#fff
    classDef data fill:#8B5CF6,stroke:#7C3AED,color:#fff
    classDef external fill:#F43F5E,stroke:#E11D48,color:#fff
    class B,W client
    class R,V,G service
    class D data
    class N external
```

- **Rust 适配层（`src/hosts/game`）**：查找游戏映像与签名，注册独立电台、台名、轮盘行和方形台标，过滤已知的随机自动选台入口，检测玩家选择与混音器取音需求，按游戏暂停/加载状态冻结时间，并把 C++ 引擎产出的 PCM 通过波表播放器 hook 交给游戏混音。
- **C++ 引擎（`src/core`、`src/netease`、`src/audio`）**：负责账号与歌单、播放队列、配置读写、取音频地址、整曲下载、下一首预取、Media Foundation 解码与 PCM 缓冲。游戏端与桌面端链接同一套引擎源码。
- **桌面宿主（`src/hosts/desktop`）**：启动树，解析 `--dir`、`--no-browser`、`--selftest`，启动引擎与本地网页服务，默认打开浏览器，等待 Ctrl+C 退出。
- **本地网页（`src/web`）**：只监听 `127.0.0.1`，提供内置页面与 JSON 接口；检查请求的 Host/Origin 并拒绝跨站请求。
- **游戏宿主（`src/hosts/source`）**：导出 C ABI 供 Rust 调用，启动游戏内引擎并桥接电台策略。

音频链路的几个固定事实：

- 解码输出为 48 kHz 浮点立体声 PCM，环形缓冲容量为 24000 帧（0.5 秒）。
- 游戏混音器每个音频刻钟最多生成一块 256 帧的共享 PCM 块，多个接收器复用同一块，避免双车重复推进节目。
- 模组的 PCM 会按载体电台的 headroom 提升后送出；源音频没有做响度归一化，源本身不在游戏目标响度时听感会有差异。
- 下载、解码与文件 I/O 不发生在游戏音频回调里；混音回调只读取 PCM 缓冲。

## 仓库结构

```text
.
├── assets/                电台图标源文件（SVG、PNG、RGBA）
├── docs/                  使用、故障排查与开发文档及截图
├── include/               游戏宿主与桌面端共享的 C++ 声明
├── src/
│   ├── audio/             Media Foundation 解码、PCM 环形缓冲与测试音源
│   ├── core/              RadioEngine、播放队列、配置与电台策略
│   ├── hosts/
│   │   ├── desktop/       桌面配置工具入口（NetEaseRadioWeb.exe）
│   │   ├── game/          Rust 游戏适配层与 Cargo 工程
│   │   └── source/        游戏宿主 C++ 桥接（ner_start 等）
│   ├── netease/           网易云接口（WinHTTP、JSON）
│   └── web/               本地 HTTP 服务与内嵌页面
├── tests/                 单元测试、离线集成测试与游戏混音夹具
├── third_party/           nlohmann/json 与 qrcodegen
├── build.ps1              构建桌面工具（-Test 运行相关测试）
└── build-game.ps1         构建游戏 DLL（-Test 运行相关测试）
```

## 构建

需要 Windows x64、Visual Studio 的 MSVC C++ 工具链与 Windows SDK（x64）。完整测试还需要：

- Rust `1.100.1`（`x86_64-pc-windows-msvc`，与 CI 一致；`build-game.ps1` 优先使用仓库内 `build/toolchain`）。
- Python 3（用于配置工具离线测试与 `check_docs.py`）。
- 带 `lavfi` 与 FLAC 编码支持的 FFmpeg。

在仓库根目录的 x64 Developer PowerShell 中运行：

```powershell
.\build.ps1
.\build.ps1 -Test
.\build-game.ps1
.\build-game.ps1 -Test
.\build-game.ps1 -Offline -Test
```

- 若工具链不在默认位置，给脚本传 `-ToolchainRoot <目录>`（包含 `VC` 与 `SDK` 子目录），或设置环境变量 `NER_TOOLCHAIN_ROOT`。
- `-Offline` 仅在 Cargo 依赖已缓存时使用；`build-game.ps1` 会把 `CARGO_HOME` 设为 `build/cargo`、`CARGO_TARGET_DIR` 设为 `build/rust`，并设置 `-C target-feature=+crt-static`。
- 构建输出：`out/x64/NetEaseRadioWeb.exe` 与 `out/native/NetEaseRadio.dll`。`build-game.ps1` 在链接后会检查 DLL 的系统依赖与导入表，禁止出现 ViceHook、VISE、MFPlay、VC 运行库、网络监听或全局按键类导入。
- `build.ps1 -Test` 需要能运行 `python.exe` 与 `ffmpeg.exe`；`build-game.ps1 -Test` 需要 `ffmpeg.exe`。

## 测试

| 命令 | 覆盖内容 | 不覆盖或替代输入 |
| --- | --- | --- |
| `build.ps1 -Test` | 单元测试（歌单、策略、PCM）、合成音频源夹具、配置工具离线流程（`tests/offline/profile_test.py`）、引擎/队列/解码/缓存离线场景（`tests/offline/run.ps1`） | 账号/歌单接口与下载使用本地桩或固定夹具，不代表真实网易服务延迟 |
| `build-game.ps1 -Test` | Rust 静态库、DLL 依赖与启动冲突保护、离线游戏宿主构建、共享 PCM/暂停/恢复/随机开局夹具（`tests/host/game_mix.cpp`） | 不启动 GTA VI，不模拟真实游戏场景、车辆模型或声学环境 |
| `tests/offline/run.ps1 -Timing` | 用 48 kHz 合成音频验证自然换曲的交接路径 | 不是游戏混音器或网络首播的实际延迟 |

- 测试夹具由 FFmpeg 在 `build/` 下临时生成；离线测试用本地 HTTP 桩与 `MUSIC_U=fixture` 之类的占位凭据，不访问真实账号。
- `tests/host/game_mix.cpp` 中的 `test_shared_audio` 曾出现偶发断言失败，重跑通过且根因尚未定位。不要删除或弱化该断言来掩盖波动；在 PR 中记录现象与重跑结果。
- `build-game.ps1 -Test` 会检查离线测试没有改动桌面配置、Cookie 与旧进度文件，并检查没有创建新的 `playback.state`。
- 回归要求：行为改动附带能在没有该改动时失败的测试；修改边界、失败路径或跨平台输入时补充覆盖。测试通过 CI 的 Windows 运行结果为准。

## CI

仓库使用 GitHub Actions，主要工作流在 `.github/workflows/`：

- `ci.yml`：`Detect changed paths` 按改动路径决定是否需要 `Windows x64 tests`（涉及 `src/`、`include/`、`third_party/`、`assets/`、`tests/`、`build.ps1`、`build-game.ps1`、`.github/workflows/` 时运行；无法判定时保守运行）。`Docs check` 运行 `.github/scripts/check_docs.py`；`Workflow lint` 运行 actionlint；`PR gate` 汇总这些结果，允许 `Windows x64 tests` 在不需要时跳过。
- `pr-policy.yml`：检查 PR 标题与每条提交首行是否符合 Conventional Commits，并检查 PR 正文是否保留 `.github/PULL_REQUEST_TEMPLATE.md` 的章节与自查项；模板从 base commit 读取。
- `release.yml`：由 tag `v*` 或在 `main` 上手动触发，校验版本、构建、打包并创建草稿 Release。
- 分支保护使用的必需检查是 `PR gate` 与 `PR policy`。`Windows x64 tests` 使用固定版本 Rust `1.100.1`、缓存 `build/cargo` 与 `build/rust`，并通过 Chocolatey 安装 FFmpeg。
- `check_docs.py` 只做离线静态检查：所有 Markdown 的本地链接与标题锚点，中英文 README 的结构一致性（标题层级、列表与表格形状、代码块与 Mermaid 结构、图片、链接、HTML 标签），成对双语文档的行数镜像、语言切换器与语言纯度，以及 README 的 managed-region 标记配对与 ID 一致性。它不检查外部 URL 是否可访问，也不替代渲染检查。

## 日志与诊断

| 标记 | 位置与含义 |
| --- | --- |
| `NetEaseRadio native <版本>: waiting for supported game (1.0.2.1)` | 游戏端日志 `mods\NetEaseRadio-native.log` 的版本行；缺失通常表示 DLL 未被加载或在日志初始化前失败 |
| `startup stopped: <原因>` | 启动检查或注册失败；不要越过该错误继续注入 |
| `radio ready after N s` | 等待游戏电台与界面就绪的时间 |
| `native wheel <旧> -> <新>; icon status ...` | 独立电台槽位注册完成；图标状态与后续 `icon:` 行说明台标安装 |
| `Account verified` / `Playlist loaded` | 账号验证成功 / 队列加载完成（配置工具日志） |
| `Audio wait: url=<N>ms download+submit=<N>ms` | 冷启动取源路径中，取音频地址与整曲下载并提交解码器的分段耗时；仅在取源成功且总耗时 ≥250 ms 时记录（配置工具日志） |
| `Audio preparation superseded after <N> ms` | 某次当前曲目准备被切台、暂停、退出或播放代次变化取代；行内不标阶段，也不代表已下载完成 |
| `first player station selection observed at +<N> ms` | 游戏侧首次观察到玩家选择本台 |
| `mixer requesting NetEase at +<N> ms` / `mixer idle after <N> ms without callback at +<N> ms` | 游戏混音器开始/停止向本台取音；离台判定有 250 ms 宽限 |
| `radio clock: <状态> at +<N> ms` | 游戏暂停/加载等状态的切换时间点 |
| `first decoded PCM block observed after <N> ms from latest request` | 本局首次有非零 PCM 被混音器取走；每局只记录一次 |

日志路径：配置工具日志在数据目录的 `NetEaseRadio.log`（本机时间前缀 `[时:分:秒.毫秒]`）；游戏端日志在 DLL 同目录的 `NetEaseRadio-native.log`，行中的 `at +N ms` 以模组本次控制线程启动为起点。两个进程的时钟不同，不能直接相减。日志不包含账号昵称、歌单名、曲名或音频 URL，但在反馈前仍应检查并删除本机路径等无关信息。

### 延迟现状与测量边界

以下记录来自一次 0.2.0 实机验证（GTA VI 1.0.2.1 + VODKA 0.9.1，无损 FLAC，约 31 MB / 246 秒），只用于定位问题，不代表普遍性能：

- 从首次观察到玩家选台到首个非零 PCM 被混音器取走约 8.5 秒。
- 其中观察选台到混音器开始取音约 1.4 秒；取音频地址约 0.28 秒；整曲下载并提交解码器约 3.5 秒。
- 提交解码器后到首个 PCM 被取走约 3.4 秒，现有日志还没有细分这一段中 Media Foundation 打开/定位、首帧解码、填缓冲与等待游戏取音各自的耗时。
- 离线使用同一解码器打开同文件测量时，打开与 seek 多数在 1 秒以内，无 seek 的暂停恢复为 0 毫秒；因此“同曲切回”若体感明显更慢，原因更可能在游戏侧取音节奏或等待混音回调，需要完整打点确认。
- 当前版本仍在选台后整曲下载，不支持边下边播。后续应先补日志与分段计时，再评估会话内缓存、预取策略与流式解码。

## 版本与发布

- 版本号唯一来源是 `src/hosts/game/Cargo.toml` 的 `[package] version`；`src/hosts/game/Cargo.lock` 保持同步。启动日志由 `env!("CARGO_PKG_VERSION")` 输出版本。
- `CHANGELOG.md` 遵循 Keep a Changelog 中文格式：开发中的改动写入 `## [Unreleased]`，发布时使用 `## [x.y.z] - 日期`。tag 必须为 `v` 加版本号（例如 `v0.2.0`）。
- `release.yml` 在 tag 推送时校验 tag、`Cargo.toml` 与 CHANGELOG 中第一个数字版本段一致，然后构建两个程序，按固定清单打包 `NetEaseRadio-<版本>-win64.zip`，内容为：

  - `mods/NetEaseRadio.dll`
  - `mods/NetEaseRadio/NetEaseRadioWeb.exe`
  - `README.md`、`README-en.md`
  - `CHANGELOG.md`、`LICENSE`
  - `docs/usage.md`、`docs/troubleshooting.md`、`docs/development.md`
  - `docs/images/radio-wheel.png`、`docs/images/web-console.png`
  - `SHA256SUMS.txt`

- 打包后先取 CHANGELOG 对应版本段（到下一个二级标题为止），再调用 GitHub 的 generate-notes 取得 `What's Changed / New Contributors / Full Changelog`，用 `---` 分隔拼成 Release 说明并写入草稿 Release；发布由维护者在 GitHub 上手动确认。`SHA256SUMS.txt` 由打包时计算，不包含它自身。
- 发布前确认：`README.md` 与 `README-en.md` 结构一致、`check_docs.py` 通过、`LICENSE` 与第三方声明完整、工作树与历史中没有凭据或隐私信息。

## 第三方组件与参考资料

第三方代码与素材：

- [nlohmann/json](https://github.com/nlohmann/json) 3.11.3（`third_party/nlohmann/json.hpp`）：MIT，Copyright (c) 2013-2023 Niels Lohmann，完整许可声明在源文件头部。
- [QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library)（`third_party/qrcodegen`）：MIT，Copyright (c) Project Nayuki，完整许可声明在源文件头部。
- Rust 直接依赖：`sha2` 0.10.9、`windows-sys` 0.59.0；传递依赖与精确版本见 `src/hosts/game/Cargo.lock`。各依赖以 MIT 或 Apache-2.0 许可分发，版权归各自作者所有。
- 红白台标的白色音符路径沿用原项目 `assets/logo.svg`。
- 登录、歌单、播放队列、网页与部分测试改编自 [VideoStarVox/gtavi-netease-radio](https://github.com/VideoStarVox/gtavi-netease-radio)；游戏内电台、文字、图标与音频接入改编自 [c4k3ss/GTA-VI-Spotify-Radio v0.3.5](https://github.com/c4k3ss/GTA-VI-Spotify-Radio/tree/e4099d3ca79f3c9f603d2851c61df50b2a107985)，版权声明见 [README](../README.md) 的「许可证与致谢」与根目录 [LICENSE](../LICENSE)。

接口资料（不是运行依赖，游戏端不加载 ViceHook 或 VISE）：

- [Custom Radio v2.0.4](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v2.0.4/src/world_mix.cpp#L196-L213)：自动选台入口、任意台与指定台的区别及重选规则。
- [ViceHook v0.35.0](https://github.com/0x000NULL/vicehook/blob/v0.35.0/src/gamestate.cpp#L45-L55) 与[版本记录](https://github.com/0x000NULL/vicehook/blob/v0.35.0/src/patterns.cpp#L608-L617)：暂停/加载状态的含义参考。

## 已知限制与未覆盖项

- 实机只验证过 GTA VI 1.0.2.1 + VODKA 0.9.1 单人环境；其他游戏版本、加载器、多人环境与任务脚本均未测试，不保证可用。
- 自动选台过滤基于已确认的随机选台入口，无法证明覆盖所有剧情脚本；显式按名称指定电台的情况也不能与玩家手选区分。
- 首次选台、同曲切回与暂停恢复的端到端计时仍不完整；`test_shared_audio` 的偶发失败根因未定位；长时网络中断与其它模组并存场景未系统测试。
- 本地网页接口是内部回环协议，不是面向其他程序调用的公共 API。
