$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/bike-scale'
$joltLibrary = Join-Path $repoRoot 'Intermediate/Bin/Debug-x64/JoltPhysics/JoltPhysics.lib'
if (-not (Test-Path -LiteralPath $joltLibrary)) {
    throw "Build the project's x64 Debug JoltPhysics target first: $joltLibrary"
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
$arguments = @('/nologo', '/std:c++latest', '/EHsc', '/MDd', '/Zi', '/utf-8', '/D_DEBUG=1', '/DDEBUG=1',
    '/DJPH_CROSS_PLATFORM_DETERMINISTIC', '/DGLM_ENABLE_EXPERIMENTAL', '/DGLM_FORCE_RADIANS', '/DNOMINMAX')
foreach ($include in @('Source/Runtime', 'ThirdParty/JoltPhysics', 'ThirdParty/glm/include', 'ThirdParty/glfw/include')) {
    $arguments += '/I"' + (Join-Path $repoRoot $include) + '"'
}
foreach ($source in @('Tests/Physics/BikeScaleTests.cpp', 'Source/Runtime/Physics/bikeController.cpp',
        'Source/Runtime/Physics/PhysicsSystem.cpp', 'Source/Runtime/Event/EventSystem.cpp', 'Source/Runtime/Input/InputSystem.cpp')) {
    $arguments += '"' + (Join-Path $repoRoot $source) + '"'
}
$arguments += '/FeBikeScaleTests.exe', '/link', ('"' + $joltLibrary + '"')
$buildScript = Join-Path $outputDirectory 'build-tests.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$outputDirectory"
cl $($arguments -join ' ')
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$buildLog = Join-Path $outputDirectory 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $buildLog -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    Get-Content -LiteralPath $buildLog -Tail 50
    throw "Bike scale test build failed. See $buildLog"
}

$testExecutable = Join-Path $outputDirectory 'BikeScaleTests.exe'
& $testExecutable 2>&1 | Tee-Object -FilePath (Join-Path $outputDirectory 'results.txt')
if ($LASTEXITCODE -ne 0) { throw "Bike scale tests failed with exit code $LASTEXITCODE." }
