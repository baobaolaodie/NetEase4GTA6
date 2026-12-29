# 工程与验收手册

[首页](../README.md) · [源码历史](../CHANGELOG.md) · [来源与许可证](../NOTICE.md)

本册是唯一工程参考。按问题查找：功能实现 → 源码地图；延迟 → 实机证据与诊断边界；复测 → 验证矩阵；接手 → 构建/Git。代码和文档冲突时先定位差异，以实际代码和测试输入为准。

## 术语先对齐

| 文中术语 | 指什么 |
| --- | --- |
| mixer / 音频回调 | 游戏向某个电台声源取下一块音频的调用；它可能不连续到达。 |
| HITS / 取音计数 | `inject.rs` 看到游戏尝试消费本台wave的累计次数；不代表有非零PCM，也不带车辆ID。 |
| station / wheel slot | 游戏电台对象 / 原生轮盘中的一个选台位置。 |
| picker / 自动选择入口 | 游戏按类型、列表或“任意台”决定随机电台的函数；不包括玩家界面操作。 |
| generation / playGen | 当前播放任务的代次号。切台、冻结等操作会使旧代次失效，防止旧下载覆盖新选择。 |
| prefetch / 预取 | 后台提前下载下一首整曲；仍是有条件触发，不等于把整个歌单离线缓存。 |
| PCM | 解码后的逐采样音频。系统直接将其交给游戏混音器，不使用独立桌面扬声器。 |
| carrier / headroom | 克隆电台所借用的原生音频载体及其余量参数，用于游戏内部音量补偿。 |


## 1. 仓库和版本状态

- Windows x64 GTA VI 1.0.2.1 单人应用，目标加载器 Vodka。源码包含 C++、Rust/MSVC、PowerShell、Python。交付是游戏 DLL + 游戏外配置 EXE。
- 当前分支名 `release/0.2.0-rc7`；本地单人开发，没有已配置 remote、tag、GitHub Actions 或外部协作流程。不能由源码推断GitHub可见性，也未确认外部发布版本。
- 本机安装RC7。RC8.1候选还没实机测试；它加入250ms短回调缺失宽限，不预下载首曲，不做流式解码。日志观察标记以本次启动行为准，不以归档名称代替。
- `src/hosts/game/Cargo.toml`中的crate号`0.1.0`是静态库组件版本，不是用户程序版本。候选命名目前按`0.2.0-rcN`手工约定。

## 2. 功能契约

| 用户目标 | 实现 | 边界/尚未证实 |
| --- | --- | --- |
| 只让玩家手选网易云 | 过滤已研究的三个随机picker命中 | 外部脚本显式按名称指定无法与玩家手选区分；未证明游戏所有剧情入口都覆盖 |
| 不影响原台与车辆 | 新建独立station，过滤不是靠静音 | 具体空间效果和其他mod兼容性须实机验证 |
| A车仍播、B车另选台 | 音频供给按整个station的mixer请求而非当前玩家所在车 | 全局HITS不携带receiver identity；取音请求不等于玩家当前听见 |
| 登录、歌单和设置跨次保存 | Web保存profile文件；游戏启动后读取 | 播放位置和本局shuffle不跨进程保存 |
| 首播和曲尾尽量快 | 队列按需、整曲缓存、背景预取、共用PCM | 首次选台仍整曲下载；RC8.1宽限尚未实机测得益处 |
| 音量/声场 | 交给游戏电台mixing与车道逻辑 | clone自身submix effect会关闭；使用carrier headroom补偿，不等于Spotify/网易云响度标准化 |

### 不做的事

无游戏内设置UI、按键/手柄快捷键、悬浮卡片、独立音量或另一套扬声器输出。游戏不启用浏览器服务。不动游戏存档、角色服装或保存套装数据。不开跨次播放断点。不保证覆盖任意任务脚本、游戏版本、其他加载器或全部NPC picker。

## 3. 程序和文件流程

```text
浏览器 -> NetEaseRadioWeb.exe -> 回环HTTP -> 网易云登录/选歌单
                       | atomic-write cookie.txt / config.ini；Ctrl+C后退出
游戏启动器 -> NetEaseRadio.dll -> 验版本与注册电台 -> 玩家手选
                                      |
游戏mixer <- 按需拉取 <- 半秒PCM ring <- MF decoder <- 全曲cache
                        C++任务worker <- 取源URL/下载 ←→ 下一首prefetch
Rust控制线程 --- 接收状态/暂停/计时 ---> RadioEngine
```

图的边对应进程调用或文件交接。两进程不共享内存，以profile lock防止同时拥有同一cache/profile。
## 4. Web、配置与数据生命周期

桌面程序默认把数据目录放在自身旁边。--dir 仅用于隔离实例；--no-browser 不自动开网页；--selftest N 定时退出；默认端口16380，被占时最多继续尝试9个端口。Web只绑定127.0.0.1。

| 文件/状态 | 写入和读取规则 |
| --- | --- |
| cookie.txt | 新扫码先单独验证账号，成功后原子替换；登出才删除。失败扫码不覆盖已有凭据。它是明文敏感数据。 |
| config.ini | 页面保存四项设置；游戏启动读一次。owner和选歌单由程序维护。 |
| profile.lock | 以独占文件句柄互斥。空文件可留存，文件存在不能判断占用。 |
| cache/cur_0.*、cur_1.* | 启动时清旧slot；当前/轮换音频。不作为离线库。 |
| cache/cur_next.tmp | 下一首临时文件。核对代次、账号、歌曲、质量后才移入slot。已完成文件可跨暂停复用。 |
| 旧 playback.state | 不读、不写、不删除。升级时不用手动清理。 |

配置真相在 radio_engine.h::Config：

| 用户选项 | INI键 | 默认/取值 |
| --- | --- | --- |
| 播放顺序 | play_mode | 0列表、1整轮洗牌、2单曲循环 |
| 音质 | quality | 0标准、1极高、2无损 |
| 无接收器时进度 | live_radio | 1继续计时、0冻结 |
| 台名 | station_language | auto、zh-CN、zh-TW、en；auto读取Windows UI语言 |
| 歌单/首曲 | last_playlist_id、first_track | daily、fm、数字ID、song:ID；0为随机 |

owner用于绑定账号。网页仅能保存四项设置，队列/首曲由专用操作写入。网页约每2秒轮询本地state，与游戏的50 ms循环无关；二维码轮询约1.8秒。

## 5. 登录和歌单请求

RadioEngine::start获取profile lock、初始化解码线程/COM，读取配置与Cookie，启动C++单任务worker并投递首次refreshAccount。游戏端不读取用户全部歌单；桌面端会查询页面要显示的用户歌单。

- 账号状态区分missing、offline、invalid；暂时网络错误保留登录凭据。
- RC8.1对启动阶段暂时网络错误的账号验证/首个队列按需在1、3、9秒重试。仅仍有收听需求时继续。已加载的普通歌单不会因此刷新；账号失效、账号不符、明确空列表不重试。
- 普通歌单按trackIds最多取前200个。内嵌曲目按ID恢复索引顺序；缺失详情每批最多80个ID。重复ID只取一次详情再按每个索引输出。没有索引则按内嵌有效曲目顺序。部分详情失败可返回有效子集。
- 每日推荐、FM和用户列表走不同API。FM一批耗尽再取下一批；未返回的未来曲无法准确提前计算离台位置。普通歌单到下一局重新读取一次。
- 搜索每次最多30条，无分页。音源权限和版权可使特定曲目无效；列表中存在曲目不代表一定能播放。
- HTTP direct失败时尝试系统代理。取可播放地址与CDN下载是分开的请求；当前日志没有跨线程统一request ID。
## 6. 首次选台与音频状态

`automatic.rs`过滤三类已知随机picker命中的本台；手动指定台位不改。`setup.rs`新建独立station记录，经文字、轮盘行、mix hook就绪后发布。`icon.rs`的hook/texture ready另有诊断；station已发布不保证图标ready。

`netease.rs::run`在Game Running时读取radio/player vehicle。初次同车确认后等mixer HITS；手选完成后不再按“玩家目前坐在哪台车里”决定全station启停。A/B两车各自是否可听由游戏侧wave players决定，但Rust累计的是全station的HITS，不带receiver身份。

### RC8.1 receiver gap grace

- RC7一次约50ms采样发现HITS不增就edge-off。C++ false edge调用setAudible(false)、增加playGen；当前下载的cancelled检查据此退出。若下一轮又见HITS变更，会调用requestPlay；缓存曲可resume，未完成首曲可能重新开始准备。这条因果链从代码得出，但RC7旧日志未把短gap、取消和具体请求串起来。
- RC8.1累加相邻sampling elapsed。处于已确认receiving状态时，HITS增加立即清 quiet；静止小于250ms保持状态；累计达到250ms才变idle并发送inactiveMs。随后恢复时记录累计gap。
- SessionClock的Paused/Loading/Unavailable绕过grace，立即freeze且重置prior/HITS基线。短gap下 PCM consumer无取音期间不会凭墙钟自行快进；最终idle才armClock，start设为now-inactiveMs，之后settle补记离台窗口。
- 此机制允许最多一段grace的“实际停止后仍保持供音/算播放”余量；可能出现切到原台后尾音/最多250ms计时。目标是避免线程miss回调抖动，不是把听声硬延后250ms。最佳值未经实机证明。

### 发起与取消

`setReception`只在audible/frozen edge改变时处理状态，避免每50ms重复加锁；edge-off停止当前consumer但保留已完成的下一曲文件。`playGen`标记当前曲准备，播放选择/读档/禁播会更新generation；回调进度任务校验mediaGen。

workerLoop从任务队列取前台网络/切曲工作，并安排短期Prefetch future。预取准备内容若queue owner、目标曲或quality不一致就不能复用；切队列、换模式/音质会废弃预取。Future里的同步WinHTTP调用是协作取消，正在系统调用内无法保证立即退出。

## 7. 时间线与延迟路径

自然播放只根据混音实际消费PCM帧推进。当前session第一次普通队列载入时就随机选时间点，直到真实取音时才地址查询与下载。离台设live_radio=1时，只在状态edge上按排除系统睡眠的monotonic clock补算；跨曲时只准备最终目标曲。冻结模式不结算离台墙钟。FM未来未返回批次不在已知queue里。

| 情景 | 可重用条件 | 主要等待 |
| --- | --- | --- |
| 初次选台 | 通常无目标文件/decoder | station确认、URL请求、整曲download、MF open/seek、ring首块、GTA mixer取数 |
| 原曲短切回 | 同一queue/曲/decoder仍就绪且position未需跨区间 | 游戏新的mix回调、控制sample、可能的MF seek |
| 离台跨曲返回 | 计算出的目标曲已预取并身份匹配 | move staging + MF open/seek；没命中走URL+整曲download |
| 真Pause恢复 | game-state触发立即冻结，保留本局target | phase恢复、radio demand确认；ring/seek状态决定后续动作 |
| Natural EOF | 下一曲完整cache预取成功 | EOF callback→task worker→取已完成文件→open/seek→ring。game path无手动next的100ms debounce。 |

**不能把任一路径叫成固定延迟**。例如前台测试确认歌曲指针/节目位置正确，不等于decode ring已ready；PCM已从ring出队，不等于声卡扬声器已响。普通缓存文件没有TTL（启动时被清）；已缓存仅限会话切换/预取slot，不是下载库。

## 8. PCM、网页与错误语义

Mixer hook只处理station sound ID匹配的wave player。同一audio tick由首个receiver构建交错L/R/mono的256帧共享block，其它receiver复制同一块，避免双车把节目倍速。按carrier headroom补偿gain；歌曲切换overlap时暂时静音出站wave player，避免重叠双响。克隆台自身的一项stereo submix effect设为none；这不是网易云母带响度归一化。

Media Foundation输出48kHz float stereo；PCM ring容量24000帧/半秒。mixer锁忙或ring缺帧就补零。网络、文件I/O和MF解码不在游戏audio callback等待。

本机Web只监听127.0.0.1。检查Host和存在的Origin，拒绝cross-site标记，POST要求JSON；页面约每2秒读本机state，二维码约每1.8秒poll。这是内部loopback协议，不是承诺给其它程序调用的public API。

| Route | Purpose and success condition |
| --- | --- |
| GET `/api/qr/create` / `/api/qr/svg` / `/api/qr/check` | 建key、返回SVG、检查扫码；手机确认还不等于账号验证和凭据落盘成功。 |
| POST `/api/account/refresh` / `/api/logout` | 异步刷新；登出必须检查业务ok。 |
| GET `/api/state` | 读取authState/loading/statusHint/当前歌单和配置；不返回cookie。 |
| POST `/api/config` | 校验并原子保存四项设置。HTTP 200并不代表字段验证通过。 |
| GET `/api/playlists` / `/api/queue`；POST `/api/playlist/load` | 获取页面列表/当前队列/请求歌单。提交`ok`只表示受理，之后继续读loading和目标。 |
| GET `/api/search`；POST `/api/track/select` / `track/random` / `track/select-single` | 搜索、固定首曲、清固定首曲、保存搜索单曲。搜索上限30项。 |

## 错误与取消边界

账号`offline`保留cookie；`invalid`为凭据无效，`storage_error`为本机写失败。空歌单、账号owner不符、URL无版权、整曲下载失败和MF decode open失败是不同问题，不能都归为断网。

启动阶段临时账号/首次队列失败，仅当玩家仍在听时按1/3/9秒retry。普通队列一旦加载成功，切台不会刷新。短请求任务通过playGen取消；同步WinHTTP遇到正在执行的系统调用不能被其它线程瞬间杀掉。下载失败/取消会删除未完成目标。

业务log使用本地时分秒毫秒；native log的旧前缀只有整秒。RC8.1新增的`at +N ms`是game控制线程相对起点；C++ `Audio wait`和Rust时钟不是一个进程共享时钟，不可直接相减。字段能支持的推论见本册“RC7延迟证据与RC8.1可检验假设”；故障现象见本册“按最后成功标记定位”。

## 9. 自动化验证

x64 Developer PowerShell；源码仓库根目录：

```powershell
.\build.ps1 -Test
.\build-game.ps1 -Offline -Test
.\tests\offline\run.ps1 -Timing
```

完整测试还需Python 3、支持lavfi/FLAC的FFmpeg、Windows Media Foundation和Rust/Cargo缓存。普通PowerShell给build脚本传-ToolchainRoot（VC和Windows SDK组合目录），或设置NER_TOOLCHAIN_ROOT。`-Offline`只控制Cargo，第一次需要准备依赖。

### 测试覆盖和替代输入

| Test | 真实组件 | 模拟输入与边界 |
| --- | --- | --- |
| `build.ps1 -Test` | C++ RadioEngine、PCM、web EXE、消费者新进程；WinHTTP downloadToFile | 账号/歌单API为stub；文件下载实际只打localhost固定字节；不是网易服务延迟 |
| `tests/offline/run.ps1` normal | C++ worker、queue、Media Foundation、音频ring、cache/file与回调处理 | 音源方法为stub、本地合成FLAC、`setReception`人工调用；没有Rust轮询或GTA callbacks |
| `run.ps1 -Timing` | 同上，开启NER_GAME_HOST自然EOF分支 | 手动每10ms拉480 frames；测2s合成轨曲尾handoff缺块，不是游戏mixer、network首播或切台latency |
| `test_station_policy` | Rust Reception状态函数、picker函数 | car ID / HITS / elapsed固定注入；没有真DLL里的game.run采样线程 |
| `test_shared_audio` | 实际inject::build、mix_receiver和PCMC++ bridge | fake receivers / wave slots / tick，不构造GTA声学和环境 |
| `build-game.ps1 -Offline -Test` | Rust release staticlib、C++ linkage、正式DLL load-conflict保护、混音夹具 | synthetic registry和FLAC，不启动GTA；不测真实scene/Ped/车辆范围选择 |

**已知测试波动**：`test_shared_audio`曾有一次nonzero invariant失败；恢复原断言后重复运行通过。根因未定位，不能删除或弱化该断言掩盖现象。

### 250 ms grace目前到底测了什么

- Rust纯Reception测试直接喂请求计数和50ms增量：200ms静止仍receiving，累计250ms变idle，新HITS恢复。它不创建下载任务。
- `checkDebouncedAwayClock`启动真实C++ engine/解码器，但直接调用`setReception(false, inactiveMs=250)`，等待约300ms再恢复，检查同曲、播放位置上界和没有额外URL lookup。它没有经过Rust state sampler，也没有模拟实际network download。
- 真Pause路径测试经C++ frozen flag；游戏端暂停byte和loading判定是离线内存字段检查。不是游戏打开菜单与音频并行运行。
- 因而离线结果只证明这些局部分支，不证明RC8.1让玩家听声变快。短gap确实取消整曲下载的end-to-end场景尚未被自动夹具模拟。

## 10. 构建、诊断和Git交接

### 构建和测试

从仓库根目录，在Windows x64 Developer PowerShell运行：

```powershell
.\build.ps1 -Test
.\build-game.ps1 -Offline -Test
.\tests\offline\run.ps1 -Timing
```

测试还需Python 3、含lavfi/FLAC的FFmpeg和Windows Media Foundation。普通PowerShell给两个build脚本传-ToolchainRoot，或设NER_TOOLCHAIN_ROOT；目标目录需含VC和Windows SDK headers/libs。Cargo依赖首次需拉取；离线只适用于cache已具备。Timing使用合成文件，不连接网易云。

### 按最后成功标记定位

| 日志状态 | 优先检查 |
| --- | --- |
| 没有本次版本行 | loader路径、冲突文件、DLL是否加载；有些早期失败发生在日志启动前 |
| startup stopped或picker mismatch | PE build、prologue签名或别的hook占位；不能强行继续注入 |
| radio ready after很大 | 游戏radio/UI资源等待；不是setup分段耗时，也不等于主线程冻结 |
| native wheel有新slot但图标异常 | 分看UI row、icon hook、texture creation和show记录 |
| 账号和歌单已ready但首声慢 | 对齐手选、mixer请求、Audio wait/cancel和首次有效PCM；PCM记录仍不是扬声器时间 |
| idle/requesting反复 | RC8.1每条带control-loop at +N ms；检查quiet、resume gap和game phase |
| preparation superseded | 任务被play generation替换或engine停止。对齐匿名操作；该行不含请求ID，也不证明网络已重下 |

native旧行首是Unix秒取模，可能回绕；RC8.1的at +N ms以控制run start为0。引擎业务日志用另一进程本地HH:mm:ss.mmm，不能直接与Rust行首相减。分享前去掉本地用户名路径、账号/昵称、歌单与歌曲内容、签名URL。

### Git与候选发布

检查branch、remote、staged/unstaged/untracked。功能代码和对应断言同一次提交，纯文档另一次。用描述目的的Conventional Commit，例如fix(audio): debounce callback gaps 或docs: consolidate maintainer evidence。不能把未知更改随手一起git add。

当前是本地release/0.2.0-rc7分支，无Git remote、tag、CI配置和GitHub可见性信息。不推送、不设保护、不添加CoC/SECURITY/贡献模板或路线图，因为当前画像没有外部协作或远端发布依据。

运行包按白名单只含配套DLL/EXE、简短README、版本记录、当前文档、NOTICE/LICENSE/game-adapter LICENSE和生成SHA256SUMS。不得包括build/out其余产物、offline test exe、NER fixture、个人数据、缓存或原始log。解压逐文件核对；已留存ZIP不可覆盖，更新的文档包用新且明确的文件名。

## 后续验证清单

- RC8.1没在GTA实机跑，旧RC7日志时间粒度无法分析250ms以内的间隔。
- 对照本次候选重新启动，仅看安装确认哈希匹配的构建。记录短gap恢复、250ms后真正离台、暂停立即freeze、手动切台无长拖尾。
- 若长延迟仍在，按日志分首播/同曲seek/跨曲下载/暂停重启，不先扩大grace或重复调50ms。下载整曲仍是当前已知的数秒级风险。
- 双接收器离线断言曾有一轮失败，后续重复全套通过但根因未定；不能把它静默宣传为零不稳定。
- 从代码可确认没有GTA存档/衣物文件读写路径；这不是对所有外部mod竞争游戏内存的绝对保证。

### 日志与环境定位

| 最后看到 | 说明和下一步 |
| --- | --- |
| native版本行 | 当前DLL自报版本；没有这行可能加载器没加载，或在日志初始化前失败 |
| `startup stopped` / picker mismatch | 看游戏build / 签名 / 其它hook；不要忽略并继续发布station |
| `radio ready after` | 等待游戏站点/UI ready 的时间；和后面的setup调用耗时分开看 |
| `native wheel old -> new` | station已发布slot数；icon texture/show hook还要看icon子行 |
| `Account verified` / `Playlist loaded` | 分别标记用户身份与queue ready；不代表audio URL/download结束 |
| `first player station selection observed` | game loop确认真实玩家车辆选本台，不等于听见首声 |
| `mixer requesting/idle after...` | C# mixer counter在轮询样本间变化/静止；正在离台阶段累计quiet时间，不标识哪个接收器 |
| `mixer request resumed after ... callback gap` | 前一条逻辑状态达到250ms后又有HITS。普通短gap不切idle，因此不记录此行 |
| `Audio wait: url=A download+submit=B` | 成功取地址 + 成功下完文件并提交MF的分段。只记录≥250ms的cold-current path |
| `Audio preparation superseded after N` | 一条C++当前歌曲准备第一次发现playGen失效时总时长。原因可能切台、暂停、停机或generation替换，行本身不标阶段 |
| `first decoded PCM block observed after N` | `inject::BLOCKS`首次增加，按最后一次Rust requested edge计时；每局只log一次，不覆盖之后切回时刻 |

native日志旧prefix是Unix seconds mod100000会回绕；候选`at +N ms`从本次Rust run start算。C++ log `HH:mm:ss.mmm`是另一进程/时钟，**不能直接相减**。`Audio wait`无跨线程request ID，同时间附近的两条事件只能视为候选关联。

不提交/分享完整profile log、game save、cookie、JSON请求体或下载URL。分析只截必要的去标识状态行；network debug不能带song/account ID。

## 11. Git与发行

### Git工作流

`docs/`只维护本手册，player quick start在README。更新行为时先做源码/测试差异矩阵，再同步对应节。不要恢复旧版多文件目录或把Changelog重写成第二份架构说明。

本仓库当前是本地单人工程，没有remote/tag/CI/GitHub协作事实。改动只在分支中提交，不推送/建Release。代码+相应assert在一个Conventional Commit，纯文档另一个，例如：

```text
fix(audio): ...
docs: consolidate project reference
```

提交前`git status -sb`、`git diff`、`git diff --cached`及`git diff --check`。依路径stage；避免一次性添加所有输出、包或本机测试夹具。

### 构建与包

Runtime DLL/EXE由C++/Rust生产构建生成；桌面工具须保持配套。打包白名单只有两个运行程序、README、CHANGELOG、文档、LICENSE、NOTICE及游戏host LICENSE，加生成的SHA256SUMS。排除测试EXE、NER fixture、source/offline features、`build/`、`out/`非目标文件、cache、cookie、INI、save和logs。

RC8.1历史ZIP `CBBDE4...`在本轮重写前生成，包内docs是旧快照；不可就地覆盖已生成包。若要发行当前手册，新建可辨识包名、重建清单、解压并逐文件校验；确认同包DLL/native日志/README的版本一致。完整zip hash不能替代内部单文件hash。

安装路径按README quick-start，配对升级，只替换DLL及EXE。安装/回滚是独立用户操作，绝不与构建/提交自动捆绑。

## 12. 目前尚未证实

1. 250ms callback grace能否降低玩家感知的首声/暂停恢复延迟；旧RC7整秒日志不能测亚秒gap。
2. 真正“同一下载因短gap而被取消并重下载”的end-to-end复现；当前日志没有request ID，synthetic C++ test直接注入状态。
3. 首次延迟里地址请求、下载带宽、写盘、MF open/seek、ring首块、GTA取音各占多少。两个成功`Audio wait`样本不对应全部操作。
4. 250ms对手动切台、任务切台和静音拖尾的体验是否过长；真Pause/Loading仍立即freeze。
5. `test_shared_audio`偶发失败根因、所有脚本Picker覆盖、其它mod干扰、长时网络中断以及别的车辆/剧情环境。
6. 帧率、RAM、播放器初始化的端到端性能；`setup wall time`只测几段调用，不能当全帧或游戏卡顿结论。
