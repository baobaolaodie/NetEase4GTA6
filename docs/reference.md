# 配置、文件与程序接口

[索引](index.md) · [玩家设置](settings.md) · [运行设计](integration.md) · [开发入口](development.md)

## 文件归属

桌面工具只监听本机 `127.0.0.1`。它和游戏各有一份引擎实例，不共享内存。正常安装时数据目录为 `vodka/mods/NetEaseRadio/`。两端先独占打开 `profile.lock`，再读取配置；留下空文件不代表仍被占用。游戏不提供 Web 服务。

| 数据 | 写入者及生命周期 |
| --- | --- |
| `cookie.txt` | 桌面端先验证扫码会话，再替换本机明文凭据；登出时删除。游戏只读。临时网络错误不清除登录。 |
| `config.ini` | 由工具保存，游戏在初始化时读取。换账号后检查歌单归属，必要时要求重新选择。 |
| 当前节目、进度、洗牌顺序 | 仅本局内存。游戏内读档不重新抽取起点；进程关闭即失效。两端不使用或删除旧 `playback.state`。 |
| `cache/` | 游戏下载和解码使用。启动时清理 `cur_*`，不作为永久离线曲库。 |

网页与磁盘的字段名不同。默认值以 `src/core/radio_engine.h` 的 `Config` 为准，转换见 `src/web/web_server.cpp` 和 `src/core/radio_engine.cpp`。

| 页面 / 状态字段 | 配置文件 | 默认值与语义 |
| --- | --- | --- |
| `playMode` | `play_mode` | `0` 列表，`1` 洗牌，`2` 单曲；默认 `0`。 |
| `quality` | `quality` | `0` 标准，`1` 极高，`2` 无损；默认 `1`。 |
| `liveRadio` | `live_radio` | 默认 `1`，无接收器时继续计时；`0` 冻结。 |
| `stationLanguage` | `station_language` | 默认 `auto`，读取 Windows 用户界面语言；可选 `zh-CN`、`zh-TW`、`en`。 |
| `lastPlaylistId` / `firstTrack` | `last_playlist_id` / `first_track` | 默认 `daily` 和 `0`。支持 `fm`、数字歌单或 `song:歌曲ID`。`0` 不固定首曲。 |

`owner` 用于绑定账号，初始为 `0`。`web_port` 默认 `16380`，允许 `1024–65000`，被占用时最多再试后续 9 个端口。旧 `pause_on_exit` 和独立音量不再生效，不需要手工迁移。

`cache/cur_0.*`、`cache/cur_1.*` 轮换，`cur_next.tmp` 是下一首暂存。不同扩展名可并存。80 MiB 限制单次下载，不限制整个目录。两个日志的路径和字段见[诊断](diagnostics.md)。

## 桌面工具

默认打开浏览器并以 EXE 所在目录为数据目录。`--no-browser` 不自动开页，`--dir` 指定独立目录，`--selftest N` 在正整数秒数后退出。测试只可使用新建隔离目录。工具不要常驻游戏后台。

`src/web/web_server.cpp` 和 `src/web/web_ui.h` 共同定义本机页面协议，不是远程控制或第三方稳定 API。实际端口以程序窗口为准。服务检查 Host，若有 Origin 必须匹配；拒绝跨站标记，POST 使用 JSON。HTTP 200 不等于业务成功。

| 动作 | 方法与路径 | 输入和完成条件 |
| --- | --- | --- |
| 登录 | `GET /api/qr/create`、`GET /api/qr/svg`、`GET /api/qr/check` | 获取 key 与链接，按 `text` 生成二维码，按 `key` 等待状态。确认、验证和凭据保存都成功才算登录。 |
| 账号 | `POST /api/account/refresh`、`POST /api/logout` | 刷新为异步操作；登出检查 `ok`，不应把删除失败当成功。 |
| 状态 | `GET /api/state` | 查看 `authState`、`loading`、`statusHint`、当前歌单和 `config`。不返回登录凭据。 |
| 保存设置 | `POST /api/config` | 只接受四项设置的有效值；检查 `ok`。首曲和歌单另走选曲操作。 |
| 内容 | `GET /api/playlists`、`POST /api/playlist/load`、`GET /api/queue` | 提交列表中的字符串 `id`。`ok` 只表示请求被接受，待 `loading` 结束再核对目标歌单和队列。 |
| 首曲 | `POST /api/track/select`、`POST /api/track/random` | 选择队列的零基 `index` 或清除固定首曲。FM 不允许指定首曲。 |
| 搜索 | `GET /api/search`、`POST /api/track/select-single` | 搜索参数 `q`，选中结果提交 `id`、`title` 及可选的 `artist`，替换为单曲队列。 |

配置页刷新本机状态约每 2 秒一次，扫码等待约 1.8 秒再查。与游戏内控制线程无关。登录状态包括 `checking`、`missing`、`ready`、`offline`、`invalid`、`storage_error`，分别表示检查中、无凭据、可用、服务暂不可用、失效、保存失败。

## 游戏内音源接口

`include/netease_radio/source.h` 是 C++ 和 Rust 的进程内契约，实现在 `src/hosts/source/source.cpp`。不是玩家需单独安装的音源 DLL。

| 接口 | 调用条件 |
| --- | --- |
| `ner_start`、`ner_station_language` | 初始化一次，使用 UTF-8 配置目录，成功后取台名语言。 |
| `ner_reception` | 控制线程报告取音需求和冻结状态。RC7 为两参；RC8.1 新增第三参 `idle_ms`，单位毫秒，用于离台计时补偿。C 头文件、Rust 声明和调用者须配套构建。 |
| `ner_read` | 单一音频消费者写入交错立体声缓冲；返回实际帧数，剩余补零。 |
| `ner_track` | 控制线程读取正在播放的 UTF-8 标题和歌手，输出以零结尾。无播放时不应沿用旧标题。 |
| `ner_stop` | 先停止所有消费者后再关闭，不从 `DllMain` 等待工作线程。游戏内不支持热卸载。 |

## 兼容与数据保护

从旧版升级不要修改 `cookie.txt`，不要手工覆盖整份 INI。账号绑定不同，需要在工具重新选歌单。旧播放进度、按键、卡片、音量和下车设置都不应成为当前程序的输入。禁止将配置目录、登录凭据、歌曲缓存、二维码参数或签名 URL 放进 Git、发行包或公开反馈。
