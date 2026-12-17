$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$output = Join-Path $repoRoot 'Intermediate/Diagnostics/skybox-source'
New-Item -ItemType Directory -Force -Path $output | Out-Null
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
$buildScript = Join-Path $output 'build.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$output"
cl /nologo /std:c++20 /EHsc /O2 /MD /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"$repoRoot/Source" /I"$repoRoot/ThirdParty/glm/include" /I"$repoRoot/ThirdParty/stb/include" "$PSScriptRoot/SkyboxSourceTests.cpp" "$repoRoot/Source/Runtime/Renderer/RenderUtilities/SkyboxSource.cpp" /FeSkyboxSourceTests.exe
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$log = Join-Path $output 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $log -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    Get-Content -LiteralPath $log -Tail 40
    throw "Skybox source test build failed. See $log"
}
Push-Location -LiteralPath $output
try {
    & (Join-Path $output 'SkyboxSourceTests.exe') | Tee-Object -FilePath (Join-Path $output 'results.txt')
    if ($LASTEXITCODE -ne 0) { throw 'Skybox source regression failed.' }
} finally {
    Pop-Location
}
