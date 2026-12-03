$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/sponza-project'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio Installer/vswhere.exe was not found.' }
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

# Decode the actual sample GLBs with the production CPU loader. No Vulkan
# device, generated solution or prebuilt Engine library is required.
$arguments = @('/nologo', '/std:c++20', '/EHsc', '/MD', '/Od', '/Z7', '/utf-8', '/W3', '/bigobj',
    '/DGLM_ENABLE_EXPERIMENTAL', '/DGLM_FORCE_RADIANS', '/D_CRT_SECURE_NO_WARNINGS')
foreach ($include in @('.', 'Source', 'ThirdParty/glm/include')) {
    $arguments += '/I"' + (Join-Path $repoRoot $include) + '"'
}
foreach ($source in @('Tests/Project/SponzaProjectTests.cpp', 'Source/Runtime/Scene/model_loader/engine_model.cpp')) {
    $arguments += '"' + (Join-Path $repoRoot $source) + '"'
}
$arguments += '/Fo"' + $outputDirectory + '\\"'
$testExecutable = Join-Path $outputDirectory 'SponzaProjectTests.exe'
$arguments += '/Fe"' + $testExecutable + '"'
$arguments += '/link', '/INCREMENTAL:NO', '/DEBUG:NONE'
$buildScript = Join-Path $outputDirectory 'build-tests.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$repoRoot"
cl $($arguments -join ' ')
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$buildLog = Join-Path $outputDirectory 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $buildLog -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    Get-Content -LiteralPath $buildLog -Tail 45
    throw "Sponza project test build failed. See $buildLog"
}
Write-Host "Built CPU Sponza project tests. Compiler diagnostics: $buildLog"
& $env:ComSpec /d /c "`"$testExecutable`" `"$repoRoot`" `"$outputDirectory`" 2>&1" |
    Tee-Object -FilePath (Join-Path $outputDirectory 'results.txt')
if ($LASTEXITCODE -ne 0) { throw "Sponza project tests failed with exit code $LASTEXITCODE." }
