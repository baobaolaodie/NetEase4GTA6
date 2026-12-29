# GTA VI 网易云车载电台

在游戏外选好歌单，上车后用原版轮盘收听。网易云有自己的红白音符台标，显示歌名和歌手，音量跟随游戏。无需常驻播放器、游戏内菜单或额外快捷键。

**适用环境**：Windows 64 位、GTA VI 1.0.2.1 单人模式、Vodka。需要网络和能播放所选歌曲的网易云账号；不依赖 ViceHook 或 VISE。

> **版本状态**：0.2.0-rc7 已实测，首次播放、切回和暂停恢复仍有人感到慢。0.2.0-rc8.1 是未实机验证的候选版，不能保证解决这些延迟。[版本区别](CHANGELOG.md) · [实测依据](docs/performance.md)

<!-- readme-skill:begin quick-start -->
## 第一次收听

```mermaid
flowchart LR
    A[放置两个程序] --> B[在网页登录并选歌单]
    B --> C[退出配置程序]
    C --> D[进游戏，用轮盘选台]
```

1. 关闭游戏，按[安装说明](docs/first-drive.md)复制同一版本的两个程序。升级只换程序，保留原数据目录。
2. 运行 `NetEaseRadioWeb.exe`。按提示扫码，点歌单，等名称和曲数更新。只选歌单会随机切入，点具体歌曲会固定首曲。
3. 回到程序窗口按 **Ctrl+C** 退出。只关浏览器标签页不够。
4. 启动游戏，上车打开收音机，选择红白音符。首次选台才下载歌曲，可能需要等待。以后登录有效、不改设置时可以直接进游戏。
<!-- readme-skill:end quick-start -->

## 使用和维护

- [选歌、音质、切台和下车](docs/settings.md) · [无声排查、卸载与恢复](docs/first-drive.md) · [单局测试](docs/playtest.md)
- [需求与证据索引](docs/index.md) · [开发和构建](docs/development.md) · [版本与发行](docs/release.md) · [来源与授权](NOTICE.md) · [MIT 许可](LICENSE)
