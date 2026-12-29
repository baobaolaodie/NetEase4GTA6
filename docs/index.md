# 文档索引与需求对照

[首页](../README.md) · [版本变化](../CHANGELOG.md) · [来源与授权](../NOTICE.md)

## 按问题查找

| 目的 | 从这里开始 |
| --- | --- |
| 安装、换版本、卸载 | [安装与恢复](first-drive.md) · [发行包和校验值](release.md) |
| 选歌、调整四项设置、理解两车行为 | [设置和示例](settings.md) |
| 播放等待、无声、暂停后不恢复 | [按症状排查](diagnostics.md) · [延迟实测和可选方案](performance.md) |
| 判断是否真的测过 | [真实组件与模拟输入](verification.md) · [单次启动的 20 项验收](playtest.md) |
| 接手代码 | [从源码构建](development.md) · [运行设计与决策](integration.md) · [接口与数据](reference.md) |

## 需求在哪里实现，如何验收

源码路径相对仓库根目录；游戏模块相对 `src/hosts/game/src/`。编号对应[实机手册](playtest.md)。表中描述的是设计要求和检查方法，不能替代[版本证据](performance.md)。

| 要求 | 主要实现 | 自动化证据 / 实机检查 |
| --- | --- | --- |
| 游戏外登录；两个程序不同时占用配置 | `src/hosts/desktop/main.cpp`、`src/web/`、`RadioEngine::start` | `profile_test.py` 检查目录锁、登录失败和跨进程交接；01 |
| 个人歌单、榜单、推荐、搜索单曲与固定首曲 | `src/netease/netease_api.cpp`、`loadPlaylistSync`、`playSingleTrack` | `playlist_test.cpp`、`profile_consumer.cpp`；01、06 |
| 独立台位、红白台标、台名、歌曲与歌手 | `setup.rs`、`icon.rs`、`songs.rs` | `test_registry` 只检查插入及原记录保留；显示看 05～06、19 |
| 不让 NPC 或世界音响随机选中本台 | `automatic.rs`、`Reception::sample` | 合成三类选择与指定查询；04、17，注意未覆盖的脚本 |
| 不抢台、A 车与 B 车独立、同台不加速 | `netease.rs`、`inject.rs::mix_receiver` | `test_station_policy`、`test_shared_audio`；08、14～16 |
| 音量和位置交给游戏，不做桌面外放 | `inject.rs`、`src/audio/pcm_player.cpp` | `game_mix.cpp` 验证声道；游戏最终效果看 07、14、18 |
| 本局计时、随机开局、暂停和加载 | `session_clock.rs`、`src/core/radio_policy.h` | `checkSession`、`checkPausedAway`、`checkClockAndShuffle`；10～13、19 |
| 按需下载、预取、自然换曲、失败停止 | `RadioEngine::startTrackSync`、`Prefetch`、`stepTrack` | `checkRecovery`、`measureHandoff`；06、08～09 |
| 不引入额外框架、输入或游戏内网页 | `build-game.ps1`、`tests/host/load_game.cpp` | 依赖、导入和启动保护检查；01、03、20 |

## 如何区分进度

- **RC6**：一次本机完整流程反馈正常；不代表所有模组组合。
- **RC7**：已实测，主要功能可用，玩家仍报告首播、切回和暂停恢复慢。
- **RC8 / RC8.1**：已生成候选包。离线状态分支通过不等于已找到并解决真实延迟。
- 未实现的优化放在[性能分析](performance.md)，验证缺口放在[验证矩阵](verification.md)。版本记录只写实际变化。
