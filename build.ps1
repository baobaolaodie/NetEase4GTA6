# Run from an x64 MSVC Developer PowerShell, or pass -ToolchainRoot for a VC + SDK bundle.
[CmdletBinding()]
param([string]$ToolchainRoot = $env:NER_TOOLCHAIN_ROOT, [switch]$Test)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$savedPath = $env:PATH; $savedInclude = $env:INCLUDE; $savedLib = $env:LIB
Push-Location $PSScriptRoot
try {
    if ($ToolchainRoot) {
        $vc = (Resolve-Path -LiteralPath $ToolchainRoot).Path
        $env:PATH = "$vc/VC/bin;$env:PATH"
        $env:INCLUDE = "$vc/VC/include;$vc/SDK/include/ucrt;$vc/SDK/include/shared;$vc/SDK/include/um;$vc/SDK/include/winrt"
        $env:LIB = "$vc/VC/lib;$vc/SDK/lib"
    }
    Get-Command cl.exe, link.exe, lib.exe | Out-Null
    $obj = "build/x64"
    $bin = "out/x64"
    New-Item -ItemType Directory -Force $obj, $bin | Out-Null
    $flags = '/nologo','/std:c++17','/utf-8','/EHsc','/MT','/O2','/Gy','/Iinclude','/Isrc/core','/Isrc/audio',
             '/Isrc/netease','/Isrc/web','/Ithird_party','/Ithird_party/qrcodegen'
    $common = 'ole32.lib','oleaut32.lib','uuid.lib','ws2_32.lib','user32.lib','shell32.lib'
    $pcm = $common + @('mfplat.lib','mfreadwrite.lib','mfuuid.lib')

    function Compile([string]$name, [string]$src, [string[]]$options = @()) {
        & cl.exe @flags @options /c $src "/Fo$obj/$name.obj"
        if ($LASTEXITCODE) { throw "Compile failed: $src" }
    }
    function LinkTarget([string]$output, [string[]]$objects, [string[]]$options) {
        $inputs = @($objects | ForEach-Object { "$obj/$_.obj" })
        & link.exe /nologo /machine:x64 /OPT:REF "/out:$output" @inputs @options
        if ($LASTEXITCODE) { throw "Link failed: $output" }
    }
    function RunTest([string]$program, [string[]]$params = @()) {
        & $program @params
        if ($LASTEXITCODE) { throw "Test failed: $program ($LASTEXITCODE)" }
    }

    Compile netease src/netease/netease_api.cpp
    Compile qr third_party/qrcodegen/qrcodegen.cpp
    Compile web src/web/web_server.cpp
    Compile player src/audio/pcm_player.cpp /DNER_PCM_SOURCE
    Compile engine src/core/radio_engine.cpp /DNER_PCM_SOURCE
    Compile desktop src/hosts/desktop/main.cpp
    $console = @("engine","desktop","qr","web","player")
    LinkTarget "$bin/NetEaseRadioWeb.exe" ($console + "netease") ($pcm + "winhttp.lib")
    if ($Test) {
        Compile playlist_test tests/unit/playlist_test.cpp
        Compile policy_test tests/unit/radio_policy_test.cpp
        Compile pcm_test tests/unit/pcm_test.cpp
        LinkTarget "$obj/playlist.exe" @("playlist_test","netease") ($common + "winhttp.lib")
        LinkTarget "$obj/policy.exe" @("policy_test") $common
        LinkTarget "$obj/pcm.exe" @("pcm_test","player") $pcm
        RunTest "$obj/playlist.exe"
        RunTest "$obj/policy.exe"
        & ./tests/offline/source.ps1
        Compile local_api src/netease/netease_api.cpp /DNER_FIXTURE_HTTP
        LinkTarget "$obj/config_fixture.exe" ($console + "local_api") ($pcm + "winhttp.lib")
        Compile consumer tests/offline/profile_consumer.cpp /DNER_PCM_SOURCE
        LinkTarget "$obj/profile_consumer.exe" @("consumer","engine","player","local_api") ($pcm + "winhttp.lib")
        RunTest "python.exe" @("tests/offline/profile_test.py")
        & ./tests/offline/run.ps1
    }
} finally {
    Pop-Location
    $env:PATH = $savedPath; $env:INCLUDE = $savedInclude; $env:LIB = $savedLib
}
