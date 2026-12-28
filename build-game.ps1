# Native station: a Rust game adapter and C++ engine in one x64 DLL.
[CmdletBinding()]
param([string]$ToolchainRoot = $env:NER_TOOLCHAIN_ROOT, [switch]$Test, [switch]$Offline)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$vars = @("PATH","INCLUDE","LIB","CARGO_HOME","CARGO_TARGET_DIR","RUSTFLAGS")
$previous = @{}
foreach ($v in $vars) { $previous[$v] = [Environment]::GetEnvironmentVariable($v) }
Push-Location $PSScriptRoot
function Check([string]$what) { if ($LASTEXITCODE) { throw "$what failed ($LASTEXITCODE)" } }
try {
    if ($ToolchainRoot) {
        $vc = (Resolve-Path -LiteralPath $ToolchainRoot).Path
        $env:PATH = "$vc/VC/bin;$env:PATH"
        $env:INCLUDE = "$vc/VC/include;$vc/SDK/include/ucrt;$vc/SDK/include/shared;$vc/SDK/include/um;$vc/SDK/include/winrt"
        $env:LIB = "$vc/VC/lib;$vc/SDK/lib"
    }
    if (Test-Path build/toolchain/bin/rustc.exe) {
        $env:PATH = "$PWD/build/toolchain/bin;$env:PATH"
    }
    $env:CARGO_HOME = "$PWD/build/cargo"
    $env:CARGO_TARGET_DIR = "$PWD/build/rust"
    $env:RUSTFLAGS = "-C target-feature=+crt-static"
    Get-Command cl.exe, link.exe, cargo.exe, rustc.exe | Out-Null
    if ((rustc.exe -Vv) -notcontains "host: x86_64-pc-windows-msvc") { throw "Use x64 MSVC Rust" }
    New-Item -ItemType Directory -Force build/game,out/native | Out-Null
    $cargoArgs = @('build','--release','--locked','--manifest-path','src/hosts/game/Cargo.toml')
    if ($Offline) { $cargoArgs += '--offline' }
    & cargo.exe @cargoArgs; Check "Rust station"
    $winlib=(Get-Item -Path 'build/cargo/registry/src/*/windows_x86_64_msvc-0.52.6/lib/windows.0.52.0.lib'|Select-Object -First 1).FullName
    $flags = '/nologo /std:c++17 /utf-8 /EHsc /MT /O2 /Gy /Iinclude /Isrc/core /Isrc/audio /Isrc/netease /Ithird_party /DNER_GAME_HOST /DNER_PCM_SOURCE /Fobuild/game/' -split ' '
    $objects = @('build/game/pcm_player.obj','build/game/radio_engine.obj','build/game/source.obj')
    $system = 'ole32.lib oleaut32.lib uuid.lib winhttp.lib mfplat.lib mfreadwrite.lib mfuuid.lib ntdll.lib userenv.lib dbghelp.lib synchronization.lib advapi32.lib bcrypt.lib ws2_32.lib' -split ' '
    & cl.exe @flags /c src/netease/netease_api.cpp src/audio/pcm_player.cpp src/core/radio_engine.cpp src/hosts/source/source.cpp
    Check "C++ engine"
    & link.exe /nologo /machine:x64 /dll /OPT:REF /OPT:ICF /INCLUDE:DllMain /out:out/native/NetEaseRadio.dll `
        /implib:build/game/NetEaseRadio.lib @objects build/game/netease_api.obj build/rust/release/netease_station.lib $winlib @system
    Check "Game DLL"
    $deps = link.exe /dump /dependents out/native/NetEaseRadio.dll; Check "Imports"
    if ($deps -match 'ViceHook|VISE|MFPlay|NetEaseRadioSource|VCRUNTIME|MSVCP|WS2_32|USER32|XINPUT|SHELL32') { throw 'Unexpected game dependency' }
    $imports = link.exe /dump /imports out/native/NetEaseRadio.dll; Check 'Game imports'
    if ($imports -match ' (GetAsyncKeyState|RegisterHotKey|listen|accept|bind)$') { throw 'Unexpected game UI or server' }
    if ($Test) {
        & cl.exe @flags tests/host/load_game.cpp /Febuild/game/load_game.exe; Check "Build load check"
        $lab=Join-Path (Resolve-Path build/game).Path ([guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $lab|Out-Null
        Copy-Item -LiteralPath out/native/NetEaseRadio.dll -Destination $lab
        New-Item -ItemType File -Path ($lab+'/NetEaseStationProbe.asi')|Out-Null
        & ./build/game/load_game.exe ($lab+'/NetEaseRadio.dll') ($lab+'/NetEaseRadio-native.log')
        Check "DLL startup guard"
        & cargo.exe @cargoArgs --features offline --target-dir build/rust-test; Check "Offline station"
        & cl.exe @flags /DNER_TEST_SOURCE /c tests/offline/offline.cpp tests/host/game_mix.cpp; Check "Offline sources"
        & link.exe /nologo /machine:x64 /OPT:REF /OPT:ICF /out:build/game/game_mix.exe build/game/game_mix.obj `
            build/game/offline.obj @objects build/rust-test/release/netease_station.lib $winlib @system
        Check "Mixer test"
        $lab=Join-Path (Resolve-Path build/game).Path ([guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $lab|Out-Null
        Set-Content -LiteralPath ($lab+'/config.ini') -Value @('volume=3','live_radio=1','pause_on_exit=0','last_playlist_id=900029','station_language=zh-CN','first_track=900100') -Encoding ascii
        Set-Content -LiteralPath ($lab+'/cookie.txt') -Value 'MUSIC_U=fixture' -Encoding ascii
        Set-Content -LiteralPath ($lab+'/playback.state') -Value 'NER2 0 52 900029 1 900101 4500 0' -Encoding ascii
        $before = Get-FileHash -LiteralPath ($lab+'/config.ini'),($lab+'/cookie.txt'),($lab+'/playback.state')
        ffmpeg.exe -nostdin -loglevel error -f lavfi -i 'aevalsrc=0.25|-0.5:s=48000:d=2' -c:a flac -n ($lab+'/short.flac'); Check "Synthetic stereo data"
        ffmpeg.exe -nostdin -loglevel error -f lavfi -i 'aevalsrc=0.25|-0.5:s=48000:d=20' -c:a flac -n ($lab+'/long.flac'); Check "Synthetic stereo data"
        & ./build/game/game_mix.exe $lab; Check "Offline game mixer"
        foreach ($entry in $before) { if ($entry.Hash -ne (Get-FileHash -LiteralPath $entry.Path).Hash) { throw 'Game modified the desktop profile' } }
        $session = Join-Path $lab 'random'
        New-Item -ItemType Directory -Path $session | Out-Null
        Copy-Item -LiteralPath ($lab+'/cookie.txt'),($lab+'/short.flac'),($lab+'/long.flac') -Destination $session
        Set-Content -LiteralPath ($session+'/config.ini') -Value @('last_playlist_id=900029','live_radio=0','station_language=zh-CN') -Encoding ascii
        & ./build/game/game_mix.exe $session random; Check 'Random launch and retune'
        if (Test-Path -Path ($session+'/playback.state*')) { throw 'Unexpected playback progress file' }
    }
    Get-FileHash -Algorithm SHA256 out/native/NetEaseRadio.dll
} finally {
    Pop-Location
    foreach ($v in $vars) { [Environment]::SetEnvironmentVariable($v,$previous[$v]) }
}
