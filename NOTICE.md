# 来源与授权

[项目首页](README.md) · [MIT 许可](LICENSE)

## 代码与资源

- 登录、歌单、播放队列、网页和部分测试改编自 [VideoStarVox/gtavi-netease-radio](https://github.com/VideoStarVox/gtavi-netease-radio)。起点为 `feat/native-radio-integration` 工作树（基线 `2071a9d`，含本地改动），并非该提交的原样复制。保留原作者 [MIT 声明](LICENSE)。
- `src/hosts/game` 改编自 [GTA VI Spotify Radio v0.3.5](https://github.com/c4k3ss/GTA-VI-Spotify-Radio/tree/e4099d3ca79f3c9f603d2851c61df50b2a107985)。电台、文字、图标和音频接入沿用其实现，音源改为项目内引擎，不包含 Spotify 控制、桌面捕获或自动更新。保留 [c4k3ss 的 MIT 声明](src/hosts/game/LICENSE)。
- 红白台标沿用原项目 `assets/logo.svg` 的音符路径。网易云音乐和 GTA VI 的名称、商标及相关图形归各自权利人所有。项目许可不授予音乐内容的使用权。

## 第三方组件

- `third_party/nlohmann/json.hpp`：JSON for Modern C++ 3.11.3，Copyright © 2013–2023 Niels Lohmann，MIT。
- `third_party/qrcodegen`：QR Code generator library，Copyright © Project Nayuki，MIT，完整声明在源文件头部。
- Rust 直接依赖 `sha2` 和 `windows-sys`。精确版本与传递依赖以源码中的 `src/hosts/game/Cargo.lock` 为准；分发时保留各依赖适用的许可和声明。

## 接口资料（非运行依赖）

- `automatic.rs`：GTA VI 1.0.2.1 的自动选台入口、任意台与指定台的区别及重选规则，参考 [Custom Radio v2.0.4](https://github.com/kunaiss/GTA-6-Custom-Radio-Station/blob/v2.0.4/src/world_mix.cpp#L196-L213)。
- `session_clock.rs`：暂停和加载状态含义参考 ViceHook v0.35.0 的[状态说明](https://github.com/0x000NULL/vicehook/blob/v0.35.0/src/gamestate.cpp#L45-L55)和[版本记录](https://github.com/0x000NULL/vicehook/blob/v0.35.0/src/patterns.cpp#L608-L617)。游戏端不加载 ViceHook 或 VISE。
