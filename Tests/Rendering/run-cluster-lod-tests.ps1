$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/cluster-lod'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
$test = Join-Path $PSScriptRoot 'ClusterLodTests.cpp'
$executable = Join-Path $outputDirectory 'ClusterLodTests.exe'
$builder = Join-Path $repoRoot 'Source/Runtime/Scene/ClusterLod.cpp'
$cache = Join-Path $repoRoot 'Source/Runtime/Scene/ClusterLodCache.cpp'
$xxhash = Join-Path $repoRoot 'ThirdParty/zstd/src/common/xxhash.c'
$simplifier = Join-Path $repoRoot 'ThirdParty/meshoptimizer/src/simplifier.cpp'
$buildScript = Join-Path $outputDirectory 'build-tests.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c++latest /EHsc /MD /O2 /utf-8 /W4 /DGLM_ENABLE_EXPERIMENTAL /I"$repoRoot" /I"$repoRoot/Source" /I"$repoRoot/ThirdParty/glm/include" "$test" "$builder" "$cache" "$xxhash" "$simplifier" /Fo"$outputDirectory\\" /Fe"$executable"
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$buildLog = Join-Path $outputDirectory 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $buildLog -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    Get-Content -LiteralPath $buildLog -Tail 35
    throw "Cluster LOD regression test build failed. See $buildLog"
}
& $executable | Tee-Object -FilePath (Join-Path $outputDirectory 'results.txt')
if ($LASTEXITCODE -ne 0) { throw 'Cluster LOD regression failed.' }
