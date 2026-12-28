# Developer PowerShell: run current launch microbench and optionally compare with pinned RC2.
param([switch]$Baseline)
$ErrorActionPreference='Stop'
$dir='build/bench-'+[guid]::NewGuid().ToString('N')
New-Item -ItemType Directory -Path $dir -Force | Out-Null
& cl.exe /nologo /O2 /MT /utf-8 /EHsc /std:c++17 /Isrc/core "/Fo$dir/" "/Fe$dir/random.exe" tests/offline/launch_bench.cpp
if ($LASTEXITCODE) {throw "Launch benchmark compilation failed"}
& "$dir/random.exe"
if ($LASTEXITCODE) {throw "Launch benchmark failed"}
if (!$Baseline) {return}

# Never run a legacy executable. Compile only the old checkpoint and its local test dependencies.
$rev='5440d5565a95da11b7fbef5f4934454df642ae81'
git archive --format=zip "--output=$dir/base.zip" $rev -- src/core src/netease src/audio tests/offline/offline.cpp
if ($LASTEXITCODE) {throw "Baseline commit missing"}
Expand-Archive -LiteralPath "$dir/base.zip" -DestinationPath "$dir/base"
Copy-Item -LiteralPath tests/offline/checkpoint_bench.cpp -Destination "$dir/base/tests/offline/"
Push-Location "$dir/base"
try {
    & cl.exe /nologo /O2 /MT /utf-8 /EHsc /std:c++17 /DNER_TEST_SOURCE /DNER_PCM_SOURCE `
        /Isrc/core /Isrc/netease /Isrc/audio /Febenchmark.exe tests/offline/checkpoint_bench.cpp `
        tests/offline/offline.cpp src/audio/pcm_player.cpp /link ole32.lib oleaut32.lib uuid.lib mfplat.lib mfreadwrite.lib mfuuid.lib
    if ($LASTEXITCODE) {throw "RC2 compilation failed"}
    & ./benchmark.exe profile
    if ($LASTEXITCODE) {throw "RC2 benchmark failed"}
} finally { Pop-Location }
