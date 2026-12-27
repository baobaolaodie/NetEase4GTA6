$ErrorActionPreference = 'Stop'
$dir = Join-Path 'build/source' ([guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Set-Content -Encoding Ascii -LiteralPath ($dir+'/config.ini') -Value @(
    'trigger_mode=1','live_radio=1','volume=50','last_playlist_id=900029','web_port=49538'
)
foreach ($s in @('short.flac', 'mono.wav', 'stereo.mp3', 'long.flac')) {
    $rate = if ($s -like '*.flac') {44100} else {48000}
    $layout = if ($s -eq 'mono.wav') {'mono'} else {'stereo'}
    $seconds = if ($s -eq 'long.flac') {20} else {2}
    & ffmpeg.exe -nostdin -loglevel error -f lavfi -i "anullsrc=r=${rate}:cl=$layout" -t $seconds -n "$dir/$s"
    if ($LASTEXITCODE) { throw "Silence generation failed for $s" }
}
& ffmpeg.exe -nostdin -loglevel error -f lavfi -i "aevalsrc=0.25|-0.5:s=48000:d=1" -c:a pcm_f32le -n "$dir/levels.wav"
if ($LASTEXITCODE) { throw "Level fixture generation failed" }
& ./build/x64/pcm.exe "$dir/short.flac" "$dir/mono.wav" "$dir/stereo.mp3" "$dir/levels.wav"
if ($LASTEXITCODE) { throw "PCM test failed: $LASTEXITCODE" }
& ./build/x64/source_test.exe (Resolve-Path -LiteralPath $dir).Path
if ($LASTEXITCODE) { throw "DLL integration failed: $LASTEXITCODE" }
