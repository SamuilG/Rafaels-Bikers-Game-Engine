$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$out = Join-Path $root 'Intermediate/Diagnostics/badminton'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Install the Visual Studio C++ toolchain for x64.' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force -Path $out | Out-Null
foreach ($test in 'BadmintonFlightTests', 'BadmintonMatchTests', 'BadmintonDuelTests', 'BadmintonOnlineTests',
         'BadmintonRacketTests', 'BadmintonRacketOnlineTests') {
    $network = if ($test -like '*OnlineTests') { '"Source\Runtime\Network\Peer.cpp" ws2_32.lib' } else { '' }
    $commands = @"
@echo off
setlocal
call "$vcvars" > NUL
if errorlevel 1 exit /b 1
cd /d "$root"
cl /nologo /std:c++20 /EHsc /O2 /utf-8 /W3 /DNOMINMAX /I"Source" /I"ThirdParty\glm\include" "Tests\Gameplay\$test.cpp" $network /Fo"$out\\" /Fe"$out\$test.exe"
if errorlevel 1 exit /b 1
"$out\$test.exe"
exit /b %errorlevel%
"@
    $script = Join-Path $out "$test.cmd"
    [IO.File]::WriteAllText($script, $commands, [Text.UTF8Encoding]::new($false))
    & $script
    if ($LASTEXITCODE) { throw "$test failed with code $LASTEXITCODE" }
}
