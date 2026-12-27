param(
    [switch] $Quality,
    [switch] $Skinned,
    [switch] $Contacts,
    [switch] $LocalDdgi,
    [switch] $RigidOnly,
    [ValidateSet('all', 'sponza', 'bikers', 'chart', 'level1', 'level2')][string] $Scene = 'all'
)
$ErrorActionPreference = 'Stop'
if ($RigidOnly -and (-not $LocalDdgi -or $Scene -notin 'level1','level2')) {
    throw 'Use -RigidOnly with -LocalDdgi -Scene level1 or level2.'
}
if (-not $LocalDdgi -and $Scene -in 'level1','level2') { throw 'Single Bikers levels require -LocalDdgi.' }
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../..'))
$outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/ray-reflection-integration'
if ($Quality) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/reflection-quality' }
if ($Skinned) {
    if ($Quality -or $Scene -eq 'chart') { throw 'Use -Skinned independently with all, sponza or bikers.' }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/reflection-skinned'
}
if ($Contacts) {
    if ($Skinned -or $Quality) { throw 'Use -Contacts independently.' }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/contact-shadows'
}
if ($LocalDdgi) {
    if ($Skinned -or $Quality -or $Contacts) { throw 'Use -LocalDdgi independently.' }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/ddgi-scheduling'
    if ($RigidOnly) { $outputDirectory = Join-Path $outputDirectory 'fixed-720p' }
}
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
$arguments += '"' + (Join-Path $repoRoot 'Tests/Rendering/RayReflectionIntegrationTests.cpp') + '"'
$arguments += '/Fo"' + (Join-Path $outputDirectory 'RayReflectionIntegrationTests.obj') + '"'
$executable = Join-Path $outputDirectory 'RayReflectionIntegrationTests.exe'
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
    throw "Ray reflection integration test build failed. See $buildLog"
}

# Device extensions are selected at device creation. Exercise both paths with
# separate instances and keep the caller's environment unchanged.
$previousDisable = $env:STEER_DISABLE_RAY_QUERY
try {
    $modes = @('hardware', 'fallback')
    if ($Quality) {
        $modes = @()
        if ($Scene -in 'all', 'sponza') { $modes += 'sponza' }
        if ($Scene -in 'all', 'bikers') { $modes += @('bikers', 'bikers-fast', 'bikers-rt', 'bikers-legacy') }
        if ($Scene -eq 'chart') { $modes += 'chart' }
    }
    if ($Skinned) {
        $modes = @()
        if ($Scene -in 'all', 'sponza') { $modes += 'skinned-sponza' }
        if ($Scene -in 'all', 'bikers') { $modes += @('skinned-bikers', 'skinned-fallback') }
    }
    if ($Contacts) {
        $modes = @()
        if ($Scene -in 'all', 'sponza') { $modes += 'contact-sponza' }
        if ($Scene -in 'all', 'chart') { $modes += 'contact-chart' }
        if ($Scene -in 'all', 'bikers') { $modes += @('contact-bikers', 'contact-fallback') }
    }
    if ($LocalDdgi) {
        $modes = @()
        if ($Scene -in 'all', 'chart') { $modes += 'ddgi-chart' }
        if ($Scene -in 'all', 'sponza') { $modes += 'ddgi-sponza' }
        if ($Scene -in 'all', 'bikers') { $modes += @('ddgi-level1', 'ddgi-level2', 'ddgi-fallback') }
        if ($RigidOnly) { $modes += "ddgi-rigid-$Scene" }
        elseif ($Scene -in 'level1', 'level2') { $modes += "ddgi-$Scene" }
    }
    foreach ($mode in $modes) {
        $env:STEER_DISABLE_RAY_QUERY = if ($mode.EndsWith('fallback')) { '1' } else { $null }
        $output = Join-Path $outputDirectory $mode
        New-Item -ItemType Directory -Force -Path $output | Out-Null
        $stdout = Join-Path $output 'results.txt'
        $stderr = Join-Path $output 'errors.txt'
        $process = Start-Process -FilePath $executable -ArgumentList ('"' + $output + '" ' + $mode) `
            -WorkingDirectory $repoRoot -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $null = $process.Handle
        if (-not $process.WaitForExit(600000)) {
            Stop-Process -InputObject $process -ErrorAction SilentlyContinue
            throw "Timed out running $mode tests. See $output"
        }
        $process.WaitForExit()
        Get-Content -LiteralPath $stdout -Tail 30
        Get-Content -LiteralPath $stderr -Tail 30
        if ($process.ExitCode -ne 0) { throw "Ray reflection $mode failed with exit code $($process.ExitCode). See $output" }
    }
}
finally {
    $env:STEER_DISABLE_RAY_QUERY = $previousDisable
}

# Compare frame totals, never a sum of percentiles for independent passes.
if ($Skinned -and $Scene -in 'all', 'bikers') {
    $folder = Join-Path $outputDirectory 'skinned-bikers'
    $rows = Import-Csv -LiteralPath (Join-Path $folder 'replay.csv')
    $summary = foreach ($label in 'off', 'build', 'refit') {
        $samples = @($rows | Where-Object { $_.mode -eq $label })
        if ($samples.Count -ne 900) { throw "Incomplete $label replay. See $folder" }
        $stats = [ordered]@{ mode = $label; frames = $samples.Count }
        foreach ($key in 'skin_ms', 'dynamic_blas_ms', 'tlas_ms', 'total_ms', 'inclusive_ms', 'frame_ms') {
            [double[]] $values = $samples.$key
            [Array]::Sort($values)
            $mid = $values.Length / 2
            $stats[$key] = ($values[$mid-1] + $values[$mid]) / 2
            $stats["p95_$key"] = $values[[math]::Ceiling($values.Length * 0.95) - 1]
        }
        $stats['peak_dynamic_bytes'] = ($samples | Measure-Object -Property dynamic_bytes -Maximum).Maximum
        [pscustomobject] $stats
    }
    $summary | Export-Csv -LiteralPath (Join-Path $folder 'summary.csv') -NoTypeInformation -Encoding utf8
    $summary | Format-Table mode, frames, inclusive_ms, p95_inclusive_ms, frame_ms, p95_frame_ms, peak_dynamic_bytes
    # Timing targets guide tuning on each GPU. Functional tests above are hardware-independent.
    if ($summary[2].inclusive_ms - $summary[0].inclusive_ms -gt 0.30 -or
        $summary[2].p95_inclusive_ms - $summary[0].p95_inclusive_ms -gt 0.50) {
        Write-Warning 'Refit exceeded the +0.30 ms median or +0.50 ms P95 target. Compare summary.csv and replay.csv.'
    }
}

if ($Contacts -and $Scene -ne 'chart') {
    function Measure-ContactTiming([string] $Level, [string] $File, [string[]] $Modes, [int] $Expected) {
        $rows = Import-Csv -LiteralPath (Join-Path $outputDirectory $File)
        foreach ($mode in $Modes) {
            $samples = @($rows | Where-Object { $_.mode -eq $mode })
            if ($samples.Count -ne $Expected) { throw "Incomplete $Level $mode timing. See $File" }
            $stats = [ordered]@{ scene = $Level; mode = $mode; frames = $samples.Count }
            foreach ($key in 'contact_ms','lighting_ms','build_ms','skin_ms','dynamic_blas_ms','tlas_ms',
                    'reflection_ms','inclusive_ms','frame_ms') {
                [double[]] $values = $samples.$key
                [Array]::Sort($values)
                $mid = $values.Length / 2
                $stats[$key] = ($values[$mid-1] + $values[$mid]) / 2
                $stats["p95_$key"] = $values[[math]::Ceiling($values.Length * 0.95) - 1]
            }
            $stats['peak_dynamic_bytes'] = ($samples | Measure-Object -Property dynamic_bytes -Maximum).Maximum
            $stats['mask_bytes'] = ($samples | Measure-Object -Property mask_bytes -Maximum).Maximum
            [pscustomobject] $stats
        }
    }
    $summary = @()
    if ($Scene -in 'all','sponza') {
        foreach ($level in 'main','pbr-studio','color-room') {
            $summary += Measure-ContactTiming $level "contact-sponza/$level-timings.csv" @('csm','half','full') 480
        }
        $summary += Measure-ContactTiming 'main-1080p' 'contact-sponza/main-1080p.csv' @('csm','half','full') 240
    }
    if ($Scene -in 'all','bikers') {
        $summary += Measure-ContactTiming 'bikers' 'contact-bikers/replay.csv' @('csm','half','full','rigid','skin-csm','shared') 900
        $summary += Measure-ContactTiming 'bikers-1080p' 'contact-bikers/bikers-1080p.csv' @('csm','half','full') 240
    }
    $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "summary-$Scene.csv") -NoTypeInformation -Encoding utf8
    $summary | Format-Table scene,mode,frames,contact_ms,inclusive_ms,p95_inclusive_ms,frame_ms,p95_frame_ms
    foreach ($sample in $summary | Where-Object { $_.mode -in 'half','shared' }) {
        $mode = if ($sample.mode -eq 'shared') { 'skin-csm' } else { 'csm' }
        $base = $summary | Where-Object { $_.scene -eq $sample.scene -and $_.mode -eq $mode }
        if ($sample.inclusive_ms - $base.inclusive_ms -gt 0.30 -or $sample.frame_ms - $base.frame_ms -gt 0.50) {
            Write-Warning "$($sample.scene) $($sample.mode) crossed the local median target. Inspect summary-$Scene.csv."
        }
    }
}

if ($LocalDdgi -and $Scene -ne 'chart') {
    # Compare like-for-like motion, resolution and shared geometry settings.
    $pairs = @()
    if ($Scene -in 'all','sponza') {
        foreach ($id in 'main','pbr-studio','color-room') {
            foreach ($size in '720p','1080p') { $pairs += "ddgi-sponza/$id-$size" }
        }
    }
    foreach ($id in 'level1','level2') {
        if ($Scene -in 'all','bikers',$id) {
            foreach ($size in '720p','1080p','rigid') { $pairs += "ddgi-$id/$id-$size" }
        }
    }
    if ($RigidOnly) { $pairs = @("ddgi-rigid-$Scene/$Scene-rigid") }
    $summary = foreach ($pair in $pairs) {
        $rows = Import-Csv -LiteralPath (Join-Path $outputDirectory "$pair.csv")
        $expected = if ($RigidOnly) { 960 } elseif ($pair.EndsWith('-720p')) { 480 } else { 240 }
        foreach ($mode in 'cyclic','local') {
            $samples = @($rows | Where-Object { $_.mode -eq $mode })
            if ($samples.Count -ne $expected) { throw "Incomplete DDGI results in $pair, $mode" }
            $stats = [ordered]@{ scene = $pair.Split('/')[1]; mode = $mode; frames = $samples.Count }
            foreach ($key in 'frame_ms','ddgi_ms','placement_ms','trace_ms','integrate_ms','emitters_ms',
                'composite_ms','as_ms','skin_ms','schedule_us','updated','primary','placement','priority','local','pending','wait') {
                [double[]] $values = $samples.$key
                [array]::Sort($values)
                $mid = $values.Length / 2
                $stats[$key] = ($values[$mid-1] + $values[$mid]) / 2
                $stats["p95_$key"] = $values[[math]::Ceiling($values.Length * 0.95) - 1]
                if ($key -in 'primary','wait','priority') { $stats["max_$key"] = $values[-1] }
            }
            $stats['full_frames'] = ($samples | Measure-Object -Property full -Sum).Sum
            $stats['gpu_bytes'] = ($samples | Measure-Object -Property bytes -Maximum).Maximum
            $stats['dynamic_bytes'] = ($samples | Measure-Object -Property dynamic_bytes -Maximum).Maximum
            [pscustomobject] $stats
        }
    }
    $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "summary-$Scene.csv") -NoTypeInformation -Encoding utf8
    $summary | Format-Table scene,mode,frames,frame_ms,p95_frame_ms,ddgi_ms,schedule_us,placement,priority,max_wait
    foreach ($sample in $summary | Where-Object { $_.mode -eq 'local' }) {
        $base = $summary | Where-Object { $_.scene -eq $sample.scene -and $_.mode -eq 'cyclic' }
        if ($sample.max_primary -gt 16384 -or $sample.max_priority -gt 64 -or $sample.gpu_bytes -ne $base.gpu_bytes) {
            throw "Exceeded the matched GPU budget for $($sample.scene)"
        }
        if ($sample.frame_ms - $base.frame_ms -gt 0.30 -or $sample.p95_frame_ms - $base.p95_frame_ms -gt 0.50) {
            Write-Warning "$($sample.scene) exceeded the +0.30 ms median or +0.50 ms P95 target. Inspect the paired captures."
        }
    }
}
