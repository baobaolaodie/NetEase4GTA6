# 源码构建与维护

[索引](index.md) · [运行设计](integration.md) · [测试矩阵](verification.md) · [发布规范](release.md)

## 从源码构建

以下命令从仓库根目录执行，适用于源码检出，不适用于仅含两个程序的运行包。

| 目标 | 需要 | 产物 |
| --- | --- | --- |
| 桌面配置工具 | Windows x64、MSVC C++17、Windows SDK | `out/x64/NetEaseRadioWeb.exe` |
| 游戏插件 | 同上，另需 Rust、Cargo，目标 `x86_64-pc-windows-msvc` | `out/native/NetEaseRadio.dll` |
| 完整回归 | Python 3、支持 `lavfi`、FLAC 和 MP3 的 FFmpeg、Windows Media Foundation | `build/` 下隔离的合成夹具和测试程序 |

在 **x64 Developer PowerShell** 下执行。每条命令成功后再继续；`-Test` 会先构建再测试，去掉该参数则只构建。

```powershell
.\build.ps1 -Test
.\build-game.ps1 -Test
```

普通 PowerShell 可给两个脚本传 `-ToolchainRoot`，或设置 `NER_TOOLCHAIN_ROOT`。该目录应包含 `VC/bin`、`VC/include`、`SDK/include` 和 `SDK/lib`，不是任意 Visual Studio 安装根目录。

游戏脚本优先使用 `build/toolchain/bin` 内的 Rust，否则使用 PATH。采用 `src/hosts/game/Cargo.lock` 和仓库下独立的 `build/cargo` 缓存，第一次通常需联网。缓存就绪可运行 `.\build-game.ps1 -Offline -Test`。`-Offline` 只限制 Cargo 获取依赖；正式包不使用 Rust 的 `offline` 测试功能。

## 按改动选择检查

| 改动 | 至少运行 |
| --- | --- |
| 账号、网页、队列、缓存或解码 | `build.ps1 -Test`；游戏共用的代码还需 `build-game.ps1 -Test`。 |
| Rust、游戏接口或台位 | `build-game.ps1 -Test`；检查正式依赖和特性隔离，执行[单局验收](playtest.md)对应项。 |
| 曲终、预取或恢复性能 | 双端回归加 `-Timing`，记录场景与真实/模拟输入；[如何看数据](performance.md)。 |
| 仅文档 | 检查 Git 差异、链接与大小写、示例路径、版本、表格、程序包内引用。不要把文档检查写成程序测试。 |

独立测量脚本依赖当前终端已配置的 x64 MSVC 和 SDK 环境，不接受 `-ToolchainRoot`。`-Baseline` 需本地 Git 历史包含 `5440d55`；脚本导出旧源码到新目录，既不切换分支也不运行旧游戏程序。

```powershell
.\tests\offline\run.ps1 -Timing
.\tests\offline\benchmark.ps1
.\tests\offline\benchmark.ps1 -Baseline
```

运行时不得使用玩家配置、账号、存档或实际歌曲做自动化回归。若要评估游戏表现，按[单局验收](playtest.md)记录版本、模组组合和未覆盖场景。离线通过不等于实机通过。

## 源码责任边界

| 源码 | 负责 | 不应承担 |
| --- | --- | --- |
| `src/hosts/desktop`、`src/web` | 桌面入口、本机扫码、列表、设置保存 | 游戏运行时常驻、播放控制或音量混合 |
| `src/netease` | 账号和响应解析、元数据、音源请求与下载 | 轮盘绘制、时间推进 |
| `src/core/radio_engine.*`、`radio_policy.h` | 队列、状态迁移、离台时钟、首曲与预取 | 游戏音频回调中的文件或网络 I/O、跨次断点 |
| `src/audio/pcm_player.cpp` | 解码、定位、有限缓冲和补零 | 调整用户音量或直接向扬声器播放 |
| `src/hosts/source`、`include/netease_radio/source.h` | Rust / C++ 之间的进程内 C 接口 | 第二个播放器或第二套账号 |
| `src/hosts/game` | 版本检查、原生站点、台标、元数据、车辆状态和游戏混音接口 | 浏览器服务、额外菜单和按键监听 |

## 修改后的交接

- 保留测试条件、实际输出、未覆盖范围及可复现命令。说明一条断言能发现哪类错误，不用重复的断言堆数量。
- 接口变化同步检查 [字段和调用约定](reference.md)；原生与播放器边界变化同步 [设计](integration.md) 和 [验收](playtest.md)；运行记录变化同步 [诊断](diagnostics.md)。
- 版本号、包内文件和分支处理见[发布规范](release.md)。应用程序不依赖开发机上的 Python、Rust 或 FFmpeg 可执行文件。
