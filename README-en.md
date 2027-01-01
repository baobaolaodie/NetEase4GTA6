<!-- readme-skill:begin hero -->
# NetEase Radio for GTA VI

English · [中文](README.md)

[![MIT License](https://img.shields.io/badge/license-MIT-blue?style=flat)](LICENSE) [![CI](https://github.com/baobaolaodie/NetEase4GTA6/actions/workflows/ci.yml/badge.svg)](https://github.com/baobaolaodie/NetEase4GTA6/actions/workflows/ci.yml) [![Latest release](https://img.shields.io/github/v/release/baobaolaodie/NetEase4GTA6?style=flat)](https://github.com/baobaolaodie/NetEase4GTA6/releases/latest) ![Windows x64](https://img.shields.io/badge/platform-Windows%20x64-blue?style=flat)

Pick songs before you get in the car, then listen to NetEase Cloud Music from the game's own radio wheel. For GTA VI 1.0.2.1 XBOX with VODKA or other mods-supporting launcher, on Windows x64.

![The NetEase Cloud Music station tile, name, and current track in the GTA VI radio wheel](docs/images/radio-wheel.png)
<!-- readme-skill:end hero -->

<!-- readme-skill:begin features -->
## Features

- **Native radio experience**: NetEase Cloud Music is added as its own station on the native wheel, using the game's car mixing and radio volume; the station name and square tile follow the game UI.
- **Out-of-game setup**: The desktop tool provides local QR login, playlist browsing, track search, a pinned starting track, and four playback settings; its web service listens only on the loopback interface.
- **On-demand playback and prefetch**: After you select the station, it fetches the audio URL, downloads the whole track, and decodes it into PCM blocks; near the end of a track it prefetches the next one in the background for smoother natural transitions.
- **Configurable behavior**: Choose list loop, shuffled round, or single-track loop; after leaving or turning off the station, either keep counting time or freeze progress; multiple receivers of the same station share the program at the same position.
<!-- readme-skill:end features -->

<!-- readme-skill:begin requirements -->
## Requirements

- Windows x64.
- GTA VI 1.0.2.1 XBOX.
- VODKA or other mods-supporting launcher.
- A NetEase Cloud Music account and an internet connection.
- ViceHook and VISE are not required.
<!-- readme-skill:end requirements -->

<!-- readme-skill:begin release-contents -->
## Release contents

| File | Location | Purpose |
| --- | --- | --- |
| `NetEaseRadio.dll` | VODKA or other mods-supporting launcher's `mods\` folder inside | In-game radio mod |
| `NetEaseRadioWeb.exe` | `mods\NetEaseRadio\` | Out-of-game setup tool and default data directory |
| `docs\`, `README.md`, `README-en.md`, `CHANGELOG.md`, `LICENSE` | Extracted package root | Documentation, screenshots, and license |
| `SHA256SUMS.txt` | Extracted package root | File checksums |

From the extracted package root, you can verify the two program files:

```powershell
Get-FileHash -Algorithm SHA256 .\mods\NetEaseRadio.dll, .\mods\NetEaseRadio\NetEaseRadioWeb.exe
```
<!-- readme-skill:end release-contents -->

<!-- readme-skill:begin quick-start -->
## Quick start

1. Exit the game and any older setup tool.
2. From the release package, copy `mods\NetEaseRadio.dll` into VODKA or other mods-supporting launcher's `mods` folder, and copy `mods\NetEaseRadio\NetEaseRadioWeb.exe` into `mods\NetEaseRadio\`.
3. Run `mods\NetEaseRadio\NetEaseRadioWeb.exe`, sign in by scanning the QR code on the local page that opens, choose a playlist, and save your settings. Press Ctrl+C in the console window to exit when done, then start the game.
4. Get in a car in the game, open the radio wheel, and manually select "NetEase Cloud Music" (the name follows your system language and may appear as "网易云音乐" or "網易雲音樂"). The first selection waits for the audio URL lookup, whole-track download, and decoding.
<!-- readme-skill:end quick-start -->

<!-- readme-skill:begin install-upgrade-removal -->
## Install, upgrade, and removal

- Install: place the two program files as described in Quick start and complete the first setup; there is no installer.
- Upgrade: exit the game and the setup tool, replace `NetEaseRadio.dll` and `NetEaseRadioWeb.exe` together, and keep `config.ini` and `cookie.txt` in `mods\NetEaseRadio\`; keep both programs on the same version.
- Removal: delete `mods\NetEaseRadio.dll` and the `mods\NetEaseRadio\` directory (optionally also `mods\NetEaseRadio-native.log`). The mod does not write to game saves.
<!-- readme-skill:end install-upgrade-removal -->

<!-- readme-skill:begin web-tool -->
## Web configuration tool

`NetEaseRadioWeb.exe` starts a local web service and opens your browser by default. The default address is `http://127.0.0.1:16380`; if the port is taken, it tries the next ports in order, so use the address printed in the console. The data directory defaults to the folder containing `NetEaseRadioWeb.exe` (`mods\NetEaseRadio\`); use `--dir <directory>` for a different data directory, and `--no-browser` to start the service without opening a browser.

- **Sign-in**: Scan the QR code on the page with the NetEase Cloud Music app and confirm on your phone. Credentials are stored in plain text in `cookie.txt` in the data directory; do not share that file. Signing out removes the local credentials.
- **Playlists and tracks**: Choose a playlist under My Playlists; click a track on the right to pin it as the starting track for the next game session, or click Restore random start to clear the pin; searching a track replaces the current content with a single-track station.
- **Exit**: Press Ctrl+C in the console window; closing the browser tab alone does not stop the program. The setup tool cannot run while the game is running: one instance per data directory at a time.

The four playback settings are saved in `config.ini` in the data directory and take effect the next time the game starts after you click Save settings:

| Setting | Options | Default | Purpose |
| --- | --- | --- | --- |
| Play order | List loop / Shuffled round / Single-track loop | List loop | How tracks advance within a playlist |
| Audio quality | Standard / High / Lossless | High | Lossless downloads larger files and may take longer to start |
| After leaving or turning off | Keep counting / Freeze progress | Keep counting | Whether program time advances in real time while you are away from the station |
| Station name language | Follow Windows display language / Simplified Chinese / Traditional Chinese / English | Follow Windows display language | Language of the station name on the wheel |

Pausing or loading inside the game always freezes program time.

![The web setup tool showing QR sign-in, radio settings, and playlist areas](docs/images/web-console.png)
<!-- readme-skill:end web-tool -->

<!-- readme-skill:begin how-it-works -->
## How it works

The diagram below summarizes the main data flow: the setup tool provides settings and login credentials through the data directory; the game-side engine reads them, fetches and downloads a track on demand, decodes it, and hands PCM blocks to the game mixer.

```mermaid
flowchart LR
    B[Browser] -->|local web page| W[Setup tool]
    W -->|save settings and credentials| D[Data directory]
    V[Mods-supporting launcher] -->|load the DLL| R[Rust and C++ engine]
    D -->|read settings and credentials| R
    R -->|fetch audio URL and download| N[NetEase API and CDN]
    N -->|audio URL and audio file| R
    R -->|write track cache| D
    R -->|decoded PCM| G[Game mixer]
    classDef client fill:#3B82F6,stroke:#2563EB,color:#fff
    classDef service fill:#10B981,stroke:#059669,color:#fff
    classDef data fill:#8B5CF6,stroke:#7C3AED,color:#fff
    classDef external fill:#F43F5E,stroke:#E11D48,color:#fff
    class B,W client
    class R,V,G service
    class D data
    class N external
```

- When the game loads the `NetEaseRadio.dll`, the mod registers its own station without replacing any native station.
- The setup tool and the game share the `mods\NetEaseRadio\` data directory for configuration, login credentials, and session cache; they cannot run at the same time.
- After you select the station, the game's mixer demand drives the engine: it fetches the audio URL, downloads the whole track into the cache, decodes it with Media Foundation into 48 kHz stereo PCM, and supplies it to the game mixer.
- Program time advances with the PCM frames the mixer actually consumes; when you leave the station, time is handled according to your setting, and the next track is prefetched before a natural transition. Only the current and prefetched tracks are cached, so switching to tracks outside the cache downloads them again.
<!-- readme-skill:end how-it-works -->

<!-- readme-skill:begin files-logs -->
## Files and logs

| Path | Contents |
| --- | --- |
| `mods\NetEaseRadio\config.ini` | Four settings, current playlist, and account binding |
| `mods\NetEaseRadio\cookie.txt` | Plain-text login credentials; do not share, removed when signing out |
| `mods\NetEaseRadio\cache\` | Temporary audio files for this session; old cache is cleared at startup; not an offline library |
| `mods\NetEaseRadio\NetEaseRadio.log` | Setup tool log |
| `mods\NetEaseRadio-native.log` | Game-side log (next to the DLL) |

Remove account names, track URLs, and local user names before sharing logs.
<!-- readme-skill:end files-logs -->

<!-- readme-skill:begin usage-limits -->
## Usage notes and limits

- The station is enabled by the player's manual selection on the wheel; the game offers no separate menu, hotkeys, or playback controls, and playback and volume are handled by the game.
- Only confirmed random automatic station-selection entry points are filtered out; not every mission script or explicit station selection by name is guaranteed to be covered.
- When one car is still using this station, switching to another radio in a different car does not stop the first car; whether you can actually hear it, distance attenuation, and dialogue mixing are decided by the game.
- Normal playlists load at most the first 200 tracks, and each search returns at most 30 tracks without paging; playability depends on account permissions, copyright, and network conditions.
- The playback position is kept only for the current game process and does not continue across game restarts; sign-in, playlist selection, and the four settings persist across sessions.
<!-- readme-skill:end usage-limits -->

<!-- readme-skill:begin known-issues -->
## Known issues

- The first station selection waits for the audio URL, whole-track download, and decoding; switching back and resuming from pause can also take several seconds. Version 0.2.0 does not stream while downloading.
- In-game verification was done only with single-player GTA VI 1.0.2.1 and VODKA 0.9.1; other game versions, loaders, or multiplayer environments have not been tested and are not guaranteed to work.
- Whether a track can play depends on account permissions, copyright, region, and network connectivity; a track listed in a playlist is not guaranteed to be playable.

Latency measurements, future improvements, and other issues or suggestions are tracked in [GitHub Issues](https://github.com/baobaolaodie/NetEase4GTA6/issues); this release makes no promise about timing or outcome.
<!-- readme-skill:end known-issues -->

<!-- readme-skill:begin documentation -->
## Documentation

The guides under `docs/` and the web configuration UI are currently in Chinese.

- [Usage guide](docs/usage.md): installation, first use, settings, data directory, upgrade, and removal.
- [Troubleshooting](docs/troubleshooting.md): common problems, log locations, and how to report issues safely.
- [Development guide](docs/development.md): architecture, build and tests, release process, and third-party components.
- [Changelog](CHANGELOG.md): version history and known issues.
<!-- readme-skill:end documentation -->

<!-- readme-skill:begin development-contributing -->
## Development and contributing

Environment, build, and test commands are in the [development guide](docs/development.md) (Chinese). See the [contributing guide](CONTRIBUTING-en.md) ([中文](CONTRIBUTING.md)) for the contribution workflow and code conventions; report security issues privately as described in the [security policy](SECURITY-en.md) ([中文](SECURITY.md)); follow the [code of conduct](CODE_OF_CONDUCT-en.md) ([中文](CODE_OF_CONDUCT.md)) when participating.
<!-- readme-skill:end development-contributing -->

<!-- readme-skill:begin license-acknowledgements -->
## License and acknowledgements

This project is released under the [MIT License](LICENSE). Sign-in, playlists, the playback queue, the web UI, and part of the tests are adapted from [VideoStarVox/gtavi-netease-radio](https://github.com/VideoStarVox/gtavi-netease-radio) (Portions Copyright (c) 2026 VideoStarVox); the in-game station, text, icon, and audio integration are adapted from [c4k3ss/GTA-VI-Spotify-Radio v0.3.5](https://github.com/c4k3ss/GTA-VI-Spotify-Radio/tree/e4099d3ca79f3c9f603d2851c61df50b2a107985) (Portions Copyright (c) 2026 c4k3ss). Third-party copyrights and licenses:

- [JSON for Modern C++ 3.11.3](https://github.com/nlohmann/json): Copyright (c) 2013-2023 Niels Lohmann, MIT.
- [QR Code generator library](https://www.nayuki.io/page/qr-code-generator-library): Copyright (c) Project Nayuki, MIT.
- Rust dependencies `sha2`, `windows-sys`, and the transitive dependencies in `src/hosts/game/Cargo.lock`: distributed under the MIT or Apache-2.0 license, copyright by their respective authors.
- NetEase Cloud Music and GTA VI names, trademarks, and related graphics belong to their respective owners; this project's MIT license does not grant rights to music content.

More sources and references are listed in the [development guide](docs/development.md).
<!-- readme-skill:end license-acknowledgements -->
