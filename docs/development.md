# 开发、验证与交付

[首页](../README.md) · [运行设计](integration.md) · [性能证据](performance.md) · [单局验收](playtest.md) · [版本记录](../CHANGELOG.md)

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

## 选择回归入口

| 改动 | 入口与关键判据 |
| --- | --- |
| 配置、登录、网易云解析 | `build.ps1 -Test`。正式 EXE 在空目录启动，模拟服务验证登录失败、凭据复用、目录互斥、选曲、搜索、分块下载及超限清理。不能替代真实账号权限验证。 |
| 队列、解码、缓存 | 同上，包含 `tests/offline/run.ps1`。检查手动操作与曲终竞争、计时、预取取消、断网后恢复、旧进度文件不变。未收听时不得请求歌曲音源。 |
| 选台、图标、游戏接口 | `build-game.ps1 -Test`。正式 DLL 验证依赖与冲突保护；合成台表、三条自动分配路径、指定查询、双接收器共享音频及随机起播由隔离测试覆盖。不会启动游戏。 |
| 游戏端换曲 | 下方 `-Timing`。以游戏编译选项验证曲终、暂停复用和单曲重播；不以一次计时抖动判断功能失败。 |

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

## 诊断：从最后成功的一步查起

相对 `vodka/mods/`，游戏接入日志为 `NetEaseRadio-native.log`，两端业务日志为 `NetEaseRadio/NetEaseRadio.log`。先按本次启动标记分段；前者使用截短的秒时间戳，后者使用本地时分秒及毫秒，不能直接相减。

| 现象 | 查看标记 | 判断 |
| --- | --- | --- |
| 没有新台 | `NetEaseRadio native`、`startup stopped` | 没有本次记录先检查加载路径。若有停止原因，优先检查冲突、版本、接口匹配及目录占用。 |
| 注册慢或图标异常 | `radio ready after`、`setup wall time`、`native wheel`、`icon:` | 依次区分等待游戏资源、执行注册、轮盘数量和实际纹理创建。 |
| 有台但无歌 | `Account verified`、`Playlist loaded` | 区分账号和歌单。加载失败时不要收集玩家 Cookie 或歌单内容。 |
| 选中但尚无声 | `first player station selection observed`、`mixer requesting`、`Audio wait`、`first decoded PCM block` | 区分选台、需求、取源和音频消费。未出现慢请求记录不能证明零耗时；判读见[性能证据](performance.md)。 |
| 离台后计时异常 | `radio clock:`、`mixer idle` | 区分真暂停、加载、没有接收器。先排除 A 车仍在播放。 |
| 疑似自动选中 | `auto picks: excluded`、`no alternative` | 是排除与重选耗尽的次数，不是车数，也不标识具体 NPC。 |

反馈仅附版本、操作顺序、时间和必要的脱敏片段。去掉本机路径、账号、歌曲或歌单标识、签名地址和登录凭据。

## Git 与发布

1. **确定范围。** 先看 `git status -sb`、`git diff` 和 `git diff --cached`。基于已确认的起点开短分支。产品行为及回归同提交；独立的文档整理另交。用 `类型(范围): 摘要`，例如 `docs(player): explain station selection and recovery`。
2. **审查暂存。** 按路径 `git add -- <文件>`，混合改动用 `git add -p`。提交前检查 `git diff --check`、`git diff --cached --check` 和完整暂存差异。尤其检查未跟踪的新模块、测试及文档，不要把 `build/`、`out/`、`dist/`、日志或账号资料带进提交。
3. **保证可复现。** 从干净检出或导出的暂存树运行受影响的构建和测试，核对 DLL 的启动版本、首页和版本记录。生成包用的版本号不是内部 Rust 包版本。验证 Markdown 链接、示例命令、默认值与界面一致。
4. **按白名单打包。** 仅将上表两个正式产物映射到[安装说明](first-drive.md)中的两个位置。排除 `NER_FIXTURE_HTTP`、`NER_TEST_SOURCE` 和 `offline` 测试产物。附 `README.md`、`CHANGELOG.md`、`docs/`、`NOTICE.md`、`LICENSE`、`src/hosts/game/LICENSE`，分发前核对第三方许可。
5. **验证包。** 为除清单自身之外的文件生成 `SHA256SUMS.txt`，解压到空目录复核路径、文件数、哈希和相对链接。另记 ZIP 的 SHA-256。已发包不覆盖，文档单独变更须另标版本。不要将构建、安装、打标签或推送视为同一个操作。
