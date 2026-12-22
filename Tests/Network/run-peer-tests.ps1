$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$out = Join-Path $root 'Intermediate/Diagnostics/network'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Install the Visual Studio C++ toolchain for x64.' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$commands = @"
@echo off
setlocal
call "$vcvars" > NUL
if errorlevel 1 exit /b 1
cd /d "$out"
cl /nologo /std:c++20 /EHsc /O2 /utf-8 /W4 /DNOMINMAX /I"$root\Source" "$root\Source\Runtime\Network\Peer.cpp" "$PSScriptRoot\PeerTests.cpp" /FePeerTests.exe ws2_32.lib
if errorlevel 1 exit /b 1
PeerTests.exe
exit /b %errorlevel%
"@
$script = Join-Path $out 'PeerTests.cmd'
[IO.File]::WriteAllText($script, $commands, [Text.UTF8Encoding]::new($false))
& $script
if ($LASTEXITCODE) { throw "Peer tests failed with code $LASTEXITCODE" }
