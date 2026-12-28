# 工程与验证规范

[首页](../README.md) · [运行机制](integration.md) · [性能报告](performance.md)

## 责任边界

| 源码 | 负责 | 不应承担 |
| --- | --- | --- |
| `src/hosts/desktop`、`src/web` | 桌面入口、本机扫码、列表、设置保存 | 游戏运行时常驻、播放控制或音量混合 |
| `src/netease` | 账号和响应解析、元数据、音源请求与下载 | 轮盘绘制、时间推进 |
| `src/core/radio_engine.*`、`radio_policy.h` | 队列、状态迁移、离台时钟、首曲与预取 | 游戏音频回调中的文件或网络 I/O、跨次断点 |
| `src/audio/pcm_player.cpp` | 解码、定位、有限缓冲和补零 | 调整用户音量或直接向扬声器播放 |
| `src/hosts/source`、`include/netease_radio/source.h` | Rust / C++ 之间的进程内 C 接口 | 第二个播放器或第二套账号 |
| `src/hosts/game` | 版本检查、原生站点、台标、元数据、车辆状态和游戏混音接口 | 浏览器服务、额外菜单和按键监听 |

## 构建

要求：Windows x64 MSVC C++17 和 Windows SDK，游戏端 Rust MSVC x64（本机验证 1.100.1）。桌面完整测试另需 Python 3 和带 `lavfi` 的 FFmpeg；运行文件不需要 Python、FFmpeg 或 Rust 环境。以下从仓库根目录执行。

```powershell
# x64 Developer PowerShell；普通 PowerShell 可向前两个脚本传 -ToolchainRoot 或设置 NER_TOOLCHAIN_ROOT。
.\build.ps1 -Test
.\build-game.ps1 -Test
# Rust 依赖已在 build/cargo 缓存时可使用 .\build-game.ps1 -Offline -Test

# 基准需要 x64 MSVC 的 cl.exe、link.exe 和 SDK 环境变量。
.\tests\offline\benchmark.ps1
.\tests\offline\benchmark.ps1 -Baseline
```

`-ToolchainRoot` 指含 `VC/bin`、`VC/include`、`SDK/include`、`SDK/lib` 的组合工具链目录，不是任意 VS 根目录。游戏构建优先用 `build/toolchain/bin`，其次 PATH；使用 `Cargo.lock`，首次需要联网获取编译依赖。`-Baseline` 需本地含 `5440d55` 的 Git 历史；脚本只导出旧源文件到新的 `build/` 子目录，不切换工作树。

## 测试能证明什么

| 入口 | 覆盖与限制 |
| --- | --- |
| `build.ps1 -Test` | 策略、概率边界、云盘空字段、PCM 解码与跨环形缓冲、真实 EXE 空目录及配置锁。扫码、账号、歌单和查询通过专用回环替身；不证明实际会员权限。 |
| `tests/offline/profile_test.py` | 检查扫码失败不能假报已保存、二次打开、固定/取消首曲、断网、过期、登出。消费者独立进程检查普通完整清单的请求序列。 |
| `tests/offline/run.ps1` | 使用静音音频按实时节奏拉取 PCM，覆盖曲终、预取取消、计时、旧断点哈希不变。内部导航仅是引擎回归，不是游戏快捷键。 |
| `build-game.ps1 -Test` | 校验游戏 DLL 依赖；真正加载 DLL 检查旧插件冲突；在模拟台表上检查原记录保留，合成双声道检查混音与随机起播。不会启动游戏。 |
| `benchmark.ps1` | 抽样起点耗时；`-Baseline` 编译旧版真实断点函数，模拟 5 秒、30 秒间隔。方法和解释见性能报告。 |

## 变更与交付

- 修改设置同时检查 `Config` 默认值、读写、Web JSON、页面文案和 [settings.md](settings.md)。改线程、计时、容量或缓存，更新机制文档和性能测量。
- 所有验证用新建隔离目录。禁止测试构建访问真实配置；`NER_FIXTURE_HTTP`、`NER_TEST_SOURCE`、Rust `offline` 测试端不得进入正式包。
- 先看 `git status --short`、`git diff --check`，审查暂存范围。区分代码、离线验收和实机结论，记录基准条件，不能用函数微基准代替 FPS。
- 发布从 `out/native/NetEaseRadio.dll` 和 `out/x64/NetEaseRadioWeb.exe` 精确取文件，不打包其他 `out` 文件。附使用说明、许可与哈希，解压后核验。旧版本产物即便在构建目录内也不应安装。
- 安装是单独动作：用户确认后才操作游戏目录。不得自动替换宿主、其他模组、账号或存档。
