$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/sky-environment-integration'
$projectFile = Join-Path $repoRoot 'Intermediate/Projects/Editor.vcxproj'
if (-not (Test-Path -LiteralPath $projectFile)) { throw 'Generate the Visual Studio projects first.' }
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $visualStudio) { throw 'Visual Studio with x64 C++ build tools was not found.' }
$vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'

# Match the actual executable's compile contract and link the built production
# libraries. The test creates real Vulkan/GLFW systems with a hidden window.
[xml] $project = Get-Content -LiteralPath $projectFile -Raw
$definitions = @($project.Project.ItemDefinitionGroup | Where-Object { $_.Condition -match 'Release\|x64' })[0]
if (-not $definitions) { throw 'Editor.vcxproj has no Release|x64 compile definitions.' }
$arguments = @('/nologo', '/std:c++latest', '/EHsc', '/MD', '/O2', '/utf-8', '/bigobj', '/Z7')
foreach ($definition in $definitions.ClCompile.PreprocessorDefinitions.Split(';')) {
    if ($definition -and -not $definition.StartsWith('%(')) { $arguments += '/D' + $definition }
}
foreach ($include in $definitions.ClCompile.AdditionalIncludeDirectories.Split(';')) {
    if ($include -and -not $include.StartsWith('%(')) {
        $absolute = [IO.Path]::GetFullPath((Join-Path (Split-Path -Parent $projectFile) $include))
        $arguments += '/I"' + $absolute + '"'
    }
}
$arguments += '"' + (Join-Path $repoRoot 'Tests/Rendering/SkyEnvironmentIntegrationTests.cpp') + '"'
$arguments += '/Fo"' + (Join-Path $outputDirectory 'SkyEnvironmentIntegrationTests.obj') + '"'
$executable = Join-Path $outputDirectory 'SkyEnvironmentIntegrationTests.exe'
$dlssRuntime = Join-Path $repoRoot 'Bin/Release-x64/nvngx_dlss.dll'
if (Test-Path -LiteralPath $dlssRuntime) {
    Copy-Item -LiteralPath $dlssRuntime -Destination $outputDirectory -Force
}
$arguments += '/Fe"' + $executable + '"'
foreach ($library in @('BikersProject', 'Engine', 'GLFW', 'JoltPhysics', 'ImGui')) {
    $path = Join-Path $repoRoot "Intermediate/Bin/Release-x64/$library/$library.lib"
    if (-not (Test-Path -LiteralPath $path)) { throw "Build Release x64 first; missing $path" }
    $arguments += '"' + $path + '"'
}
$arguments += '/link', '/INCREMENTAL:NO', '/MACHINE:X64', 'opengl32.lib', 'comdlg32.lib',
    'user32.lib', 'gdi32.lib', 'shell32.lib', 'ole32.lib', 'winmm.lib', 'advapi32.lib'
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
    Get-Content -LiteralPath $buildLog -Tail 50
    throw "Sky environment integration test build failed. See $buildLog"
}

# Device extensions are selected at device creation. Exercise both paths with
# separate instances and keep the caller's environment unchanged.
$run = Join-Path $outputDirectory ([Guid]::NewGuid().ToString('N'))
$previousDisable = $env:STEER_DISABLE_RAY_QUERY
try {
    foreach ($mode in @('hardware', 'fallback', 'procedural', 'sponza')) {
        $env:STEER_DISABLE_RAY_QUERY = if ($mode -in @('fallback', 'procedural')) { '1' } else { $null }
        $output = Join-Path $run $mode
        New-Item -ItemType Directory -Force -Path $output | Out-Null
        $stdout = Join-Path $output 'results.txt'
        $stderr = Join-Path $output 'errors.txt'
        $process = Start-Process -FilePath $executable -ArgumentList ('"' + $output + '" ' + $mode) `
            -WorkingDirectory $repoRoot -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $null = $process.Handle
        if (-not $process.WaitForExit(240000)) {
            Stop-Process -InputObject $process -ErrorAction SilentlyContinue
            throw "Timed out running $mode tests. See $output"
        }
        $process.WaitForExit()
        Get-Content -LiteralPath $stdout -Tail 30
        Get-Content -LiteralPath $stderr -Tail 30
        if ($process.ExitCode -ne 0) { throw "Sky environment $mode failed with exit code $($process.ExitCode). See $output" }
        # Only the fresh per-run copy belongs to this fixture. Retain screenshots and logs.
        $assets = Join-Path $output 'Assets'
        $expected = [IO.Path]::GetFullPath($assets)
        if ((Resolve-Path -LiteralPath $assets).Path -eq $expected -and
            $expected.StartsWith([IO.Path]::GetFullPath($run) + [IO.Path]::DirectorySeparatorChar)) {
            Remove-Item -LiteralPath $expected -Recurse -Force
        }
        Write-Output "Captures and logs in $output"
    }
}
finally {
    $env:STEER_DISABLE_RAY_QUERY = $previousDisable
}
