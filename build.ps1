# Run from an x64 MSVC Developer PowerShell, or pass -ToolchainRoot for a VC + SDK bundle.
[CmdletBinding()]
param([string]$ToolchainRoot = $env:NER_TOOLCHAIN_ROOT, [switch]$Test, [switch]$SourceOnly)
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
    $local = $common + @('mfplay.lib','windowscodecs.lib')
    $vh = '/Isrc/hosts/vicehook','/Ithird_party/vicehook/inc'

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
    Compile pcm src/audio/pcm_player.cpp /DNER_PCM_SOURCE
    Compile pcm_engine src/core/radio_engine.cpp /DNER_PCM_SOURCE
    Compile source src/hosts/source/source.cpp @('/DNER_PCM_SOURCE','/DNER_SOURCE_BUILD')
    $stream = 'pcm','pcm_engine','qr','web','source'
    LinkTarget "$bin/NetEaseRadioSource.dll" ($stream + "netease") ($pcm + @("winhttp.lib","/dll","/implib:$obj/source.lib"))

    if (!$SourceOnly) {
        Compile player src/audio/audio_player.cpp
        Compile engine src/core/radio_engine.cpp
        Compile desktop src/hosts/desktop/main.cpp
        $ui = 'netease','web','qr','player'
        LinkTarget "$bin/NetEaseRadioWeb.exe" ($ui + @("engine","desktop")) ($local + "winhttp.lib")
        & lib.exe /nologo /machine:x64 /def:third_party/vicehook/ViceHook.def "/out:$obj/vicehook.lib"
        if ($LASTEXITCODE) { throw "Failed to build ViceHook import library" }
        Compile asi_engine src/core/radio_engine.cpp /DNER_VICEHOOK_ASI
        Compile plugin src/hosts/vicehook/plugin.cpp $vh
        LinkTarget "$bin/NetEaseRadio.asi" ($ui + @("asi_engine","plugin")) ($local + @("/dll","winhttp.lib","$obj/vicehook.lib"))
    }
    if ($Test) {
        foreach ($testName in @('playlist','radio_policy','pcm')) {
            Compile "${testName}_test" "tests/unit/${testName}_test.cpp" /DNER_PCM_SOURCE
        }
        LinkTarget "$obj/policy.exe" @("radio_policy_test") $common
        LinkTarget "$obj/playlist.exe" @("playlist_test","netease") ($common + "winhttp.lib")
        RunTest "$obj/policy.exe"
        RunTest "$obj/playlist.exe"
        LinkTarget "$obj/pcm.exe" @("pcm_test","pcm") $pcm
        Compile mock tests/offline/offline.cpp @("/DNER_PCM_SOURCE","/DNER_TEST_SOURCE")
        LinkTarget "$obj/MockSource.dll" ($stream + "mock") ($pcm + @("/dll","/implib:$obj/mock.lib"))
        Compile source_test tests/offline/source_test.cpp
        LinkTarget "$obj/source_test.exe" @("source_test") ($common + @("winhttp.lib","$obj/mock.lib"))
        & ./tests/offline/source.ps1
        if (!$SourceOnly) {
            Compile icon tests/unit/radio_icon_test.cpp $vh
            LinkTarget "$obj/icon.exe" @("icon") $common
            RunTest "$obj/icon.exe"
            Compile host tests/host/host.cpp (@("/Itests/host") + $vh)
            LinkTarget "$obj/host.exe" ($ui + @("engine","host")) ($local + "winhttp.lib")
            RunTest "$obj/host.exe"
            & ./tests/offline/run.ps1
        }
    }
} finally {
    Pop-Location
    $env:PATH = $savedPath; $env:INCLUDE = $savedInclude; $env:LIB = $savedLib
}
