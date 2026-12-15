$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$output = Join-Path $repoRoot ('Intermediate/Diagnostics/hlod-disk/tests/' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $output | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'

# Compile the production builder and cache without any renderer or Vulkan dependencies.
$flags = @('/nologo', '/std:c++latest', '/EHsc', '/MD', '/O2', '/utf-8', '/DGLM_ENABLE_EXPERIMENTAL', '/DNOMINMAX')
foreach ($include in @('.', 'Source', 'ThirdParty/glm/include', 'ThirdParty/zstd/include')) {
    $flags += '/I"' + (Join-Path $repoRoot $include) + '"'
}
foreach ($file in @('Tests/Rendering/HlodCacheTests.cpp', 'Source/Runtime/Scene/HlodBuilder.cpp',
                    'Source/Runtime/Scene/HlodCache.cpp', 'ThirdParty/zstd/src/common/xxhash.c')) {
    $flags += '"' + (Join-Path $repoRoot $file) + '"'
}
$buildScript = Join-Path $output 'build.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$output"
cl $($flags -join ' ') /FeHlodCacheTests.exe
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$log = Join-Path $output 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $log -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    Get-Content -LiteralPath $log -Tail 35
    throw "HLOD disk cache tests failed to build. See $log"
}
Push-Location -LiteralPath $output
try {
    & (Join-Path $output 'HlodCacheTests.exe') | Tee-Object -FilePath (Join-Path $output 'results.txt')
    if ($LASTEXITCODE -ne 0) { throw "HLOD disk cache tests failed in $output." }
} finally {
    Pop-Location
}
