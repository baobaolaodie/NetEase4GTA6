# From the repository root in x64 MSVC Developer PowerShell: ./tests/offline/run.ps1
# Requires ffmpeg with lavfi and the Windows Media Foundation FLAC decoder.
$ErrorActionPreference = "Stop"
if (!(Test-Path -LiteralPath 'tests/offline/offline.cpp')) { throw 'Run from the repository root' }
$dir = Join-Path 'build/offline' ([guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $dir -Force | Out-Null
Write-Output "Isolated test run: $dir"
$exe = Join-Path $dir 'check.exe'
& cl.exe /nologo /EHsc /std:c++17 /utf-8 /MT /O2 /DNER_PCM_SOURCE /Ithird_party /Isrc/core /Isrc/audio /Isrc/netease "/Fo$dir/" `
    tests/offline/offline.cpp src/core/radio_engine.cpp src/audio/pcm_player.cpp "/Fe$exe" `
    /link ole32.lib oleaut32.lib uuid.lib mfreadwrite.lib mfplat.lib mfuuid.lib
if ($LASTEXITCODE) { throw "Build failed: $LASTEXITCODE" }

foreach ($sample in @(@{name="short";sec=2}, @{name="long";sec=20})) {
    $target = Join-Path $dir ($sample.name + ".flac")
    & ffmpeg.exe -hide_banner -loglevel error -nostdin -n -f lavfi -i anullsrc=r=44100:cl=stereo:n=1024 -t $sample.sec -c:a flac -frame_size 1024 $target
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

$interrupted = New-TestProfile
Invoke-Scenario $interrupted noStop
Invoke-Scenario (New-TestProfile) pausedAway
Invoke-Scenario $interrupted restart

$cursor = New-TestProfile
Invoke-Scenario $cursor exercise
# Run independent cases while the first process is closed; ensure a measurable gap.
$closed = [Diagnostics.Stopwatch]::StartNew()
Invoke-Scenario (New-TestProfile) early
Invoke-Scenario (New-TestProfile 'NER1 52 900029 4 900104 1700') clean   # Truncated
Invoke-Scenario (New-TestProfile 'NER1 8 900029 4 900104 1700 0') clean  # Wrong account
Invoke-Scenario (New-TestProfile 'NER1 52 900029 4 999999 1700 0') clean # Removed track
$shuffle = New-TestProfile -mode 1
$settings = Join-Path $dir ($shuffle + '/config.ini')
$before = (Get-FileHash -LiteralPath $settings).Hash
Invoke-Scenario $shuffle saveShuffle
Invoke-Scenario $shuffle resumeShuffle
if ((Get-FileHash -LiteralPath $settings).Hash -ne $before) { throw 'Game changed desktop settings' }
if ($closed.ElapsedMilliseconds -lt 1700) { Start-Sleep -Milliseconds (1700 - $closed.ElapsedMilliseconds) }
Invoke-Scenario $cursor restart
