$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/animation-tests'
$projectFile = Join-Path $repoRoot 'Intermediate/Projects/Editor.vcxproj'
if (-not (Test-Path -LiteralPath $projectFile)) { throw 'Generate the Visual Studio projects first.' }
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'

# Use the Editor ABI so these tests run against the production ECS and loader.
[xml] $project = Get-Content -LiteralPath $projectFile -Raw
$definitions = @($project.Project.ItemDefinitionGroup | Where-Object { $_.Condition -match 'Release\|x64' })[0]
if (-not $definitions) { throw 'Editor.vcxproj has no Release|x64 compile definitions.' }
$arguments = @('/nologo', '/std:c++latest', '/EHsc', '/MD', '/Od', '/utf-8', '/bigobj')
foreach ($definition in $definitions.ClCompile.PreprocessorDefinitions.Split(';')) {
    if ($definition -and -not $definition.StartsWith('%(')) { $arguments += '/D' + $definition }
}
foreach ($include in $definitions.ClCompile.AdditionalIncludeDirectories.Split(';')) {
    if ($include -and -not $include.StartsWith('%(')) {
        $absolute = [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $projectFile) $include))
        $arguments += '/I"' + $absolute + '"'
    }
}
$unit = Join-Path $repoRoot 'Tests/Animation/AnimatorTests.cpp'
$runtime = Join-Path $repoRoot 'Tests/Animation/AnimationRuntimeTests.cpp'
$unitExe = Join-Path $outputDirectory 'AnimatorTests.exe'
$runtimeExe = Join-Path $outputDirectory 'AnimationRuntimeTests.exe'
$libs = @()
foreach ($library in @('BikersProject', 'Engine', 'GLFW', 'JoltPhysics', 'ImGui')) {
    $path = Join-Path $repoRoot "Intermediate/Bin/Release-x64/$library/$library.lib"
    if (-not (Test-Path -LiteralPath $path)) { throw "Build Release x64 first; missing $path" }
    $libs += '"' + $path + '"'
}
$libs += '/link', '/INCREMENTAL:NO', '/MACHINE:X64', 'opengl32.lib', 'comdlg32.lib',
    'user32.lib', 'gdi32.lib', 'shell32.lib', 'ole32.lib', 'winmm.lib', 'advapi32.lib'
$buildScript = Join-Path $outputDirectory 'build-tests.cmd'
$buildCommand = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$repoRoot"
cl $($arguments -join ' ') "$unit" /Fo"$outputDirectory\AnimatorTests.obj" /Fe"$unitExe"
if errorlevel 1 exit /b %errorlevel%
cl $($arguments -join ' ') "$runtime" /Fo"$outputDirectory\AnimationRuntimeTests.obj" /Fe"$runtimeExe" $($libs -join ' ')
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($buildScript, $buildCommand, [Text.UTF8Encoding]::new($false))
$buildLog = Join-Path $outputDirectory 'build.log'
& $env:ComSpec /d /c "`"$buildScript`"" 2>&1 | Out-File -LiteralPath $buildLog -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    Get-Content -LiteralPath $buildLog -Tail 50
    throw "Animation test build failed. See $buildLog"
}

Push-Location -LiteralPath $repoRoot
try {
    foreach ($exe in @($unitExe, $runtimeExe)) {
        & $exe
        if ($LASTEXITCODE -ne 0) { throw "$exe failed with exit code $LASTEXITCODE" }
    }
} finally { Pop-Location }
