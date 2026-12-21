$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/animation-editor'
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
$sources = @(
    'Tests/EditorUI/AnimationEditorTests.cpp', 'Source/Runtime/UI/SwitchLanguage.cpp',
    'Source/Runtime/Animation/AnimationSystem.cpp', 'Source/Runtime/Event/EventSystem.cpp',
    'ThirdParty/flecs-4.1.4/distr/flecs.c', 'ThirdParty/imgui/misc/cpp/imgui_stdlib.cpp',
    'ThirdParty/imgui/imgui.cpp', 'ThirdParty/imgui/imgui_draw.cpp',
    'ThirdParty/imgui/imgui_tables.cpp', 'ThirdParty/imgui/imgui_widgets.cpp'
)
$arguments = @('/nologo', '/std:c++latest', '/EHsc', '/MDd', '/Od', '/Gy', '/utf-8', '/MP3', '/bigobj',
    '/D_DEBUG=1', '/Dflecs_STATIC=', '/DIMGUI_ENABLE_TEST_ENGINE', '/DGLM_ENABLE_EXPERIMENTAL', '/DNOMINMAX')
foreach ($include in @('.', 'Source', 'ThirdParty/imgui', 'ThirdParty/imgui/ImGuizmo', 'ThirdParty/flecs-4.1.4/include',
                       'ThirdParty/glm/include', 'ThirdParty/vulkan/include', 'ThirdParty/volk/include', 'ThirdParty/GLFW/include')) {
    $arguments += '/I"' + (Join-Path $repoRoot $include) + '"'
}
$arguments += $sources | ForEach-Object { '"' + (Join-Path $repoRoot $_) + '"' }
$executable = Join-Path $outputDirectory 'AnimationEditorTests.exe'
$arguments += '/Fo"' + $outputDirectory + '\\"'
$arguments += '/Fe"' + $executable + '"'
$arguments += '/link', '/OPT:REF', '/INCREMENTAL:NO'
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
    throw "Animation editor test build failed. See $buildLog"
}
& $executable
if ($LASTEXITCODE -ne 0) { throw "Animation editor tests failed with exit code $LASTEXITCODE." }
