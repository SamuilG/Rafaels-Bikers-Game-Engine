param([switch]$WithGames)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$out = Join-Path $root 'Intermediate/Diagnostics/badminton/LocalPair'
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
cl /nologo /std:c++20 /EHsc /utf-8 /W3 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I"$root" /I"$root\Source" "$PSScriptRoot\LocalPlayTests.cpp" /FeLocalPlayTests.exe user32.lib
"@
$script = Join-Path $out 'LocalPlayTests.cmd'
[IO.File]::WriteAllText($script, $commands, [Text.UTF8Encoding]::new($false))
& $script
if ($LASTEXITCODE) { throw 'Local play tests failed to compile' }
Push-Location $root
try {
    $params = @()
    if ($WithGames) { $params += (Join-Path $root 'Bin/Release-x64/Demo.exe') }
    & "$out/LocalPlayTests.exe" @params
    if ($LASTEXITCODE) { throw 'Local play tests failed' }
} finally { Pop-Location }
