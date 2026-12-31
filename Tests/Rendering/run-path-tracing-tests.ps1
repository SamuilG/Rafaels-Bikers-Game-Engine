param(
    [ValidateRange(1, 4096)][int] $TargetSamples = 256,
    [ValidateRange(1, 16384)][int] $Width = 1280,
    [ValidateRange(1, 16384)][int] $Height = 800,
    [switch] $FallbackOnly,
    [switch] $ReferenceOnly,
    [switch] $SceneMatch
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$output = Join-Path $root 'Intermediate/Diagnostics/path-tracing'
if (($ReferenceOnly -and $FallbackOnly) -or ($SceneMatch -and ($ReferenceOnly -or $FallbackOnly))) {
    throw 'Select only one of -ReferenceOnly, -FallbackOnly, or -SceneMatch.'
}
if ($ReferenceOnly) { $output = Join-Path $output 'reference-capture' }
if ($SceneMatch) {
    $output = Join-Path $output 'scene-match'
    if (-not $PSBoundParameters.ContainsKey('TargetSamples')) { $TargetSamples = 1024 }
}
$projectFile = Join-Path $root 'Intermediate/Projects/Editor.vcxproj'
if (-not (Test-Path -LiteralPath $projectFile)) { throw 'Generate Visual Studio projects and build Release x64 first.' }
New-Item -ItemType Directory -Force -Path $output | Out-Null

# Use the same preprocessor definitions, runtime and libraries as the editor.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $vs 'VC/Auxiliary/Build/vcvars64.bat'
[xml] $project = Get-Content -LiteralPath $projectFile -Raw
$defs = @($project.Project.ItemDefinitionGroup | Where-Object { $_.Condition -match 'Release\|x64' })[0]
if (-not $defs) { throw 'No Release x64 settings in Editor.vcxproj' }
$flags = @('/nologo', '/std:c++latest', '/EHsc', '/MD', '/O2', '/utf-8', '/bigobj', '/Z7')
foreach ($symbol in $defs.ClCompile.PreprocessorDefinitions.Split(';')) {
    if ($symbol -and -not $symbol.StartsWith('%(')) { $flags += '/D' + $symbol }
}
foreach ($inc in $defs.ClCompile.AdditionalIncludeDirectories.Split(';')) {
    if ($inc -and -not $inc.StartsWith('%(')) {
        $flags += '/I"' + [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $projectFile) $inc)) + '"'
    }
}
$exe = Join-Path $output 'PathTracingTests.exe'
$flags += '"' + (Join-Path $PSScriptRoot 'PathTracingTests.cpp') + '"'
$flags += '/Fo"' + (Join-Path $output 'PathTracingTests.obj') + '"'
$flags += '/Fe"' + $exe + '"'
foreach ($lib in @('BikersProject', 'Engine', 'GLFW', 'JoltPhysics', 'ImGui')) {
    $path = Join-Path $root "Intermediate/Bin/Release-x64/$lib/$lib.lib"
    if (-not (Test-Path -LiteralPath $path)) { throw "Build Release x64 first. Missing $path" }
    $flags += '"' + $path + '"'
}
$flags += '/link', '/INCREMENTAL:NO', '/MACHINE:X64', 'opengl32.lib', 'comdlg32.lib',
    'user32.lib', 'gdi32.lib', 'shell32.lib', 'ole32.lib', 'winmm.lib', 'advapi32.lib'
$build = Join-Path $output 'build.cmd'
$command = @"
@echo off
setlocal
call "$vcvars"
if errorlevel 1 exit /b %errorlevel%
cd /d "$root"
cl $($flags -join ' ')
exit /b %errorlevel%
"@
[IO.File]::WriteAllText($build, $command, [Text.UTF8Encoding]::new($false))
$log = Join-Path $output 'build.log'
& $env:ComSpec /d /c "`"$build`"" 2>&1 | Out-File -LiteralPath $log -Encoding utf8
if ($LASTEXITCODE) {
    Get-Content -LiteralPath $log -Tail 30
    throw "Path tracing test build failed. See $log"
}
$dlss = Join-Path $root 'Bin/Release-x64/nvngx_dlss.dll'
if (Test-Path -LiteralPath $dlss) { Copy-Item -LiteralPath $dlss -Destination $output -Force }

# Ray-query support is selected before device creation, so use separate processes.
$previous = $env:STEER_DISABLE_RAY_QUERY
$previousReference = $env:STEER_PT_REFERENCE_TEST
$previousSceneMatch = $env:STEER_PT_SCENE_MATCH_TEST
try {
    $env:STEER_PT_REFERENCE_TEST = if ($ReferenceOnly) { '1' } else { $null }
    $env:STEER_PT_SCENE_MATCH_TEST = if ($SceneMatch) { '1' } else { $null }
    $modes = if ($ReferenceOnly -or $SceneMatch) { @('hardware') } elseif ($FallbackOnly) { @('fallback') } else { @('hardware', 'fallback') }
    foreach ($mode in $modes) {
        $env:STEER_DISABLE_RAY_QUERY = if ($mode -eq 'fallback') { '1' } else { $null }
        $dir = if ($SceneMatch) { $output } else { Join-Path $output $mode }
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $stdout = Join-Path $dir 'results.txt'
        $stderr = Join-Path $dir 'errors.txt'
        $process = Start-Process -FilePath $exe -ArgumentList @(('"' + $dir + '"'), $TargetSamples, $Width, $Height) `
            -WorkingDirectory $root -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $null = $process.Handle
        $process.WaitForExit()
        Get-Content -LiteralPath $stdout -Tail 20
        if ($process.ExitCode -ne 0) {
            Get-Content -LiteralPath $stderr -Tail 12
            throw "Path tracing test failed ($mode). See $dir"
        }
    }
}
finally {
    $env:STEER_DISABLE_RAY_QUERY = $previous
    $env:STEER_PT_REFERENCE_TEST = $previousReference
    $env:STEER_PT_SCENE_MATCH_TEST = $previousSceneMatch
}
if ($SceneMatch -and (Get-Command node -ErrorAction SilentlyContinue)) {
    & node (Join-Path $PSScriptRoot 'scene-match-report.cjs') $output
    if ($LASTEXITCODE) { throw 'Could not generate the Scene Match comparison report.' }
} elseif (-not $ReferenceOnly -and -not $FallbackOnly -and (Get-Command node -ErrorAction SilentlyContinue)) {
    & node (Join-Path $PSScriptRoot 'path-tracing-report.cjs') (Join-Path $output 'hardware')
    if ($LASTEXITCODE) { throw 'Could not generate the path tracing comparison report.' }
}
