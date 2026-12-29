# Contributing

English · [简体中文](CONTRIBUTING.md)

Thanks for helping improve NetEase Radio for GTA VI. Please read the [Code of Conduct](CODE_OF_CONDUCT-en.md) before participating. For security vulnerabilities, do not open a public issue; report them privately as described in the [Security Policy](SECURITY-en.md).

## Development setup

- Windows x64.
- MSVC C++ toolchain and Windows SDK (x64) from Visual Studio.
- Rust `1.100.1`, target `x86_64-pc-windows-msvc`; CI uses this version.
- Python 3 and FFmpeg with `lavfi` and FLAC encoding support for tests and fixtures.
- `build-game.ps1` prefers the repository-local `build/toolchain` (Rust) and `build/cargo` cache when present.

Run from an x64 Developer PowerShell at the repository root:

```powershell
.\build.ps1 -Test
.\build-game.ps1 -Test
```

If the toolchain is not on the default path, pass `-ToolchainRoot <directory>` (containing `VC` and `SDK` subdirectories) or set `NER_TOOLCHAIN_ROOT`. `build-game.ps1 -Offline` builds offline when the Cargo dependencies are already cached.

## Branches and pull requests

- Create a short-lived branch from `main` (for example `feat/...`, `fix/...`, `docs/...`) and merge it back through a pull request; delete the branch after merging. Do not push directly to `main`.
- Keep one pull request focused on one topic. Do not mix in unrelated cleanup, refactoring, or local artifacts. Open an issue to discuss larger behavior changes first.
- The PR title and the first line of every commit must follow [Conventional Commits](https://www.conventionalcommits.org/): `feat`, `fix`, `docs`, `chore`, `ci`, `test`, `refactor`, `perf`, `build`, `style`, `revert`, with an optional scope and `!`.
- Fill in the five sections of the PR template: Summary, Scope, Verification, Line additions, and Self-check. Keep the template headings and self-check items; write in Chinese or English, and leave inapplicable checkboxes as `[ ]` without deleting them.
- List added and removed lines by file or purpose under Line additions; the numbers must match the diff.
- All required checks must pass and the maintainer `@baobaolaodie` must approve before merging. Pull requests are squash-merged.
- When updating a branch to the latest `main`, rebase or merge; use `--force-with-lease` only on your own unmerged branch.

## Commit messages

Commit messages are public history. Describe what changed and why. Do not include internal task IDs, batch or stage names, research notes, personal machine paths, or private conversation content.

## Code, tests, and comments

- Add tests that demonstrate the change: regression cases for bug fixes, and coverage for new boundaries or failure paths. Do not delete or weaken assertions to hide a flaky test; if a test is intermittent, describe the symptom and reproduction in the PR.
- Reuse existing modules, scripts, and test fixtures. Do not refactor unrelated code or add unnecessary dependencies.
- Comments explain why: constraints, invariants, pitfalls, and trade-offs. Do not write personal history, research dates, references to files or tools that no longer exist, local paths, or internal code names. Update adjacent comments and log messages when behavior changes.
- Keep the source, version, and license header when adapting code from another project. New third-party code or assets must be compatible with MIT and identified with their source and license in the PR.

## Documentation, versioning, and CHANGELOG

- `README.md` (Chinese) and `README-en.md` (English) must have the same structure: matching section order, heading levels, lists, tables, code blocks, Mermaid flowcharts, images, and link targets, with only the text translated. Update both in the same PR.
- Documents under `docs/` are written in Chinese. Update affected documents and screenshots whenever behavior or usage changes.
- Record user-visible changes under `## [Unreleased]` in `CHANGELOG.md`, grouped as Added / Changed / Fixed. Do not edit released sections; publishing is done by the maintainer.
- The single source of version is `[package] version` in `src/hosts/game/Cargo.toml`. Keep `Cargo.lock`, the Git tag, and the CHANGELOG version section in sync; do not duplicate the version elsewhere.
- Public text should state facts only: what it is, why, how it was verified, and known limitations. Do not include internal plan IDs, stage names, run-by-run validation logs, or private discussions.

## Local checks

Before opening a pull request, run from an x64 Developer PowerShell at the repository root:

```powershell
git diff --check
python .github/scripts/check_docs.py
.\build.ps1 -Test
.\build-game.ps1 -Test
```

- `check_docs.py` checks local links and heading anchors across all Markdown files, and verifies that the Chinese and English READMEs share the same structure. It does not access the network.
- CI runs the Windows build tests and documentation check for code-related pull requests, and validates the PR title, commit messages, and template sections.
- For documentation-only or community-file changes, `check_docs.py` and `git diff --check` are the minimum local checks, but required CI checks must pass before merging.

## License

By contributing, you agree that your contributions are licensed under the [MIT License](LICENSE). If a PR introduces a new third-party component, update the third-party notices in README and confirm license compatibility.
