$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$output = Join-Path $repoRoot 'Intermediate/Diagnostics/cluster-page-source'
New-Item -ItemType Directory -Force -Path $output | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
$test = Join-Path $PSScriptRoot 'ClusterPageSourceTests.cpp'
$source = Join-Path $repoRoot 'Source/Runtime/Scene/ClusterPageSource.cpp'
$xxhash = Join-Path $repoRoot 'ThirdParty/zstd/src/common/xxhash.c'
$buildScript = Join-Path $output 'build-tests.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$output"
cl /nologo /std:c++latest /EHsc /MD /O2 /utf-8 /W4 /I"$repoRoot" /I"$repoRoot/Source" "$test" "$source" "$xxhash" /FeClusterPageSourceTests.exe
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$log = Join-Path $output 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $log -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    Get-Content -LiteralPath $log -Tail 35
    throw "Cluster page source test build failed. See $log"
}
& (Join-Path $output 'ClusterPageSourceTests.exe') | Tee-Object -FilePath (Join-Path $output 'results.txt')
if ($LASTEXITCODE -ne 0) { throw 'Cluster page source regression failed.' }
