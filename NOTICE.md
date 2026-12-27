# 来源与授权

本项目为独立建立的本地工程，未继承旧仓库的 Git 历史。保留原作者的 [MIT 声明](LICENSE)。

- 登录、歌单、队列、Web、兼容入口与部分测试基于 [VideoStarVox/gtavi-netease-radio](https://github.com/VideoStarVox/gtavi-netease-radio) 的本机分支 `feat/native-radio-integration` 工作树（基线 `2071a9d`，含本地改动），已按模块拆分并修改。
- `third_party/nlohmann/json.hpp`：JSON for Modern C++ 3.11.3，Niels Lohmann，MIT。
- `third_party/qrcodegen`：Project Nayuki QR Code generator，MIT，声明保留于源文件。
- `third_party/vicehook`：沿用本机项目的构建用 SDK 子集与导入定义，不含宿主二进制。见 [LICENSE](third_party/vicehook/LICENSE) 和 [NOTICE](third_party/vicehook/NOTICE.md)。新接口在兼容版中按需检查，不能据此认定旧头文件就是 0.35 全量 SDK。
- 红白标志沿用旧项目 `assets/logo.svg` 的音符路径。网易云音乐和 GTA VI 的商标及图形归各自权利人所有。
- `src/hosts/game`：适配自 [c4k3ss/GTA-VI-Spotify-Radio v0.3.5](https://github.com/c4k3ss/GTA-VI-Spotify-Radio/tree/e4099d3ca79f3c9f603d2851c61df50b2a107985)，Copyright (c) 2026 c4k3ss，保留 [MIT 许可](src/hosts/game/LICENSE)。复用游戏端站点、文字、图标、声音流适配；改为静态链接本项目音源，未包含桌面音频捕获、Spotify 控制及自动更新。Rust 依赖版本见 `Cargo.lock`。
