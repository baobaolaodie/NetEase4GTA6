# 贡献指南

中文 · [English](CONTRIBUTING-en.md)

感谢你愿意改进 GTA VI 网易云车载电台。参与前请阅读[行为准则](CODE_OF_CONDUCT.md)；发现安全漏洞时不要开公开 issue，请按[安全策略](SECURITY.md)私下报告。

## 开发环境

- Windows x64。
- Visual Studio 的 MSVC C++ 工具链与 Windows SDK（x64）。
- Rust `1.100.1`，目标 `x86_64-pc-windows-msvc`；CI 使用这个版本。
- Python 3 与带 `lavfi`、FLAC 编码能力的 FFmpeg，用于测试与夹具生成。
- `build-game.ps1` 会优先使用仓库内的 `build/toolchain`（Rust）与 `build/cargo` 缓存（如果存在）。

在仓库根目录的 x64 Developer PowerShell 中运行：

```powershell
.\build.ps1 -Test
.\build-game.ps1 -Test
```

若工具链不在默认位置，用 `-ToolchainRoot <目录>`（包含 `VC` 与 `SDK` 子目录）或设置 `NER_TOOLCHAIN_ROOT`。`build-game.ps1 -Offline` 可在 Cargo 依赖已缓存时离线构建。

## 分支与拉取请求

- 从 `main` 创建短分支（如 `feat/...`、`fix/...`、`docs/...`），完成后通过 PR 合回 `main`，合并后删除功能分支。不要直接向 `main` 推送。
- 一个 PR 只处理一件事；不要夹带无关的清理、重构或本地产物。较大的行为改动先开 issue 讨论范围。
- PR 标题与每条提交的首行遵循 [Conventional Commits](https://www.conventionalcommits.org/)：`feat`、`fix`、`docs`、`chore`、`ci`、`test`、`refactor`、`perf`、`build`、`style`、`revert`，可选 scope 与 `!`。
- PR 正文使用模板的 5 个章节：摘要、改动范围、验证、行增构成、自查。保留模板中的标题与自查项；可用中文或英文填写，未涉及的复选框保留 `[ ]`，不要删除。
- 行增构成按文件或用途列出新增与删除行数，需与 diff 一致。
- 合并前必需检查必须通过，并由维护者 `@baobaolaodie` 确认；合并使用 squash。
- 需要把分支更新到最新的 `main` 时，可以用 rebase 或 merge；只有自己的未合并分支可以用 `--force-with-lease` 推送。

## 提交信息

提交信息是公开的长期记录。写清楚改了什么以及为什么；不要写内部任务编号、批次或阶段名称、研究过程、个人机器路径或未公开的会话内容。

## 代码、测试与注释

- 行为改动应附上能证明它的测试：修复缺陷时加回归用例，修改边界或失败路径时加覆盖。不要通过删除或弱化断言来掩盖不稳定的测试；如果某个测试偶发失败，请在 PR 中说明现象与复现情况。
- 复用现有模块、脚本与测试夹具；不要顺手重构无关代码，也不要引入不必要的依赖。
- 注释解释“为什么”：约束、不变量、容易踩的坑和权衡。不要写个人经历、研究日期、已不存在的文件或工具、本机路径或内部代号。行为变化后同步更新相邻注释与日志文案。
- 从其他项目改编的代码保留来源、版本与许可证头；新增第三方代码或素材须兼容 MIT，并在 PR 中说明来源与许可证。

## 文档、版本与 CHANGELOG

- `README.md`（中文）与 `README-en.md`（英文）必须结构一致：章节顺序、标题层级、列表与表格、代码块与 Mermaid 流程图、图片、链接目标一一对应，只翻译文字。两者在同一 PR 中同步修改。
- `docs/` 下的文档使用中文。行为或使用方式变化时，同步更新受影响的文档与截图。
- 用户可见的变化记入 `CHANGELOG.md` 的 `## [Unreleased]`，按“新增 / 变更 / 修复”归类；不要直接修改已发布版本段，发布由维护者完成。
- 版本号唯一来源是 `src/hosts/game/Cargo.toml` 的 `[package] version`；`Cargo.lock`、Git tag 与 CHANGELOG 版本段保持一致。不要在其他文件中重复写版本号。
- 对外文字只写事实：是什么、为什么、如何验证、已知限制。不要写内部计划编号、阶段名称、逐次验证记录或未公开的内部讨论。

## 本地检查

提交 PR 前，在仓库根目录运行：

```powershell
git diff --check
python .github/scripts/check_docs.py
.\build.ps1 -Test
.\build-game.ps1 -Test
```

- `check_docs.py` 检查所有 Markdown 的本地链接与标题锚点，并校验中英文 README 结构一致；它不访问网络。
- CI 对涉及代码的 PR 运行 Windows 构建测试与文档检查，并校验 PR 标题、提交信息与模板章节。
- 仅改动文档或治理文件时，`check_docs.py` 与 `git diff --check` 是最低限度的本地检查；合并前必需检查仍须通过。

## 许可

提交贡献即表示你同意以 [MIT 许可证](LICENSE) 授权你的贡献。若 PR 引入新的第三方组件，请同时更新 README 的第三方声明，并确认许可证兼容。
