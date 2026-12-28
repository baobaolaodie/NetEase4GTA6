# From the repository root in x64 MSVC Developer PowerShell: ./tests/offline/run.ps1
# Requires ffmpeg with lavfi and the Windows Media Foundation FLAC decoder.
param([switch]$Timing)
$ErrorActionPreference = "Stop"
if (!(Test-Path -LiteralPath 'tests/offline/offline.cpp')) { throw 'Run from the repository root' }
$dir = Join-Path 'build/offline' ([guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $dir -Force | Out-Null
Write-Output "Isolated test run: $dir"
$exe = Join-Path $dir 'check.exe'
$hostFlags = @()
if ($Timing) { $hostFlags += '/DNER_GAME_HOST' }
& cl.exe @hostFlags /nologo /EHsc /std:c++17 /utf-8 /MT /O2 /DNER_PCM_SOURCE /Ithird_party /Isrc/core /Isrc/audio /Isrc/netease "/Fo$dir/" `
    tests/offline/offline.cpp src/core/radio_engine.cpp src/audio/pcm_player.cpp "/Fe$exe" `
    /link ole32.lib oleaut32.lib uuid.lib mfreadwrite.lib mfplat.lib mfuuid.lib
if ($LASTEXITCODE) { throw "Build failed: $LASTEXITCODE" }

# Match the 48 kHz mixer for exact frame accounting; other tests still cover resampling.
$rate = if ($Timing) { 48000 } else { 44100 }
foreach ($sample in @(@{name="short";sec=2}, @{name="long";sec=20})) {
    $target = Join-Path $dir ($sample.name + ".flac")
    & ffmpeg.exe -hide_banner -loglevel error -nostdin -n -f lavfi -i "anullsrc=r=${rate}:cl=stereo:n=1024" -t $sample.sec -c:a flac -frame_size 1024 $target
    if ($LASTEXITCODE) { throw "Silent fixture generation failed: $LASTEXITCODE" }
}

function New-TestProfile([string]$state, [int]$mode=0) {
    $id = [guid]::NewGuid().ToString('N')
    $path = Join-Path $dir $id
    New-Item -ItemType Directory -Path $path | Out-Null
    Set-Content -Encoding Ascii -LiteralPath (Join-Path $path 'cookie.txt') -Value 'MUSIC_U=fixture'
    Set-Content -Encoding Ascii -LiteralPath (Join-Path $path 'config.ini') -Value @(
        '[netease_radio]', 'live_radio=1', "play_mode=$mode", 'last_playlist_id=900029', 'first_track=900100'
    )
    if ($state) { Set-Content -Encoding Ascii -LiteralPath (Join-Path $path 'playback.state') -Value $state }
    return $id
}

function Invoke-Scenario([string]$id, [string]$scenario) {
    & $exe $id $scenario
    if ($LASTEXITCODE) { throw "Scenario $scenario failed: $LASTEXITCODE" }
}

$cursor = New-TestProfile
if ($Timing) {
    Invoke-Scenario $cursor handoff
    Invoke-Scenario $cursor handoffPause
    $single = New-TestProfile '' 2
    Invoke-Scenario $single repeat
    return
}
Invoke-Scenario $cursor exercise
Invoke-Scenario $cursor pausedAway
Invoke-Scenario $cursor early
Invoke-Scenario $cursor accountRecovery
Invoke-Scenario $cursor listRecovery
if (Test-Path -Path (Join-Path $dir ($cursor+'/playback.state*'))) { throw 'unexpected checkpoint' }
$old = New-TestProfile 'NER2 0 52 900029 4 900104 1700 0' 1
$file = Join-Path $dir ($old+'/playback.state')
$before=Get-FileHash -LiteralPath $file
Invoke-Scenario $old session
Invoke-Scenario $old session
if ((Get-FileHash -LiteralPath $file).Hash -ne $before.Hash) {throw 'legacy checkpoint overwritten'}
if (Test-Path -LiteralPath ($file+'.tmp')) {throw 'checkpoint temporary file created'}
