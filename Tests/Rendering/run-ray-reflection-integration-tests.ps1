param(
    [switch] $Quality,
    [switch] $Skinned,
    [switch] $Contacts,
    [switch] $LocalDdgi,
    [switch] $Phase10,
    [switch] $Phase11,
    [switch] $Phase111,
    [switch] $FunctionalOnly,
    [switch] $Continuous,
    [ValidateSet('720p','1080p')][string] $FixedResolution,
    [switch] $RigidOnly,
    [ValidateSet('all', 'sponza', 'bikers', 'chart', 'level1', 'level2', 'fallback')][string] $Scene = 'all',
    [switch] $RtgiMemory,
    [ValidateRange(1, 24)][int] $ColdStarts = 1
)
$ErrorActionPreference = 'Stop'
if ($FunctionalOnly -and -not $Phase10) { throw 'Use -FunctionalOnly with -Phase10.' }
if ($Continuous -and -not $FixedResolution) { throw 'Use -Continuous with -FixedResolution.' }
if ($FixedResolution -and -not $RtgiMemory -and (-not $Phase10 -or $FunctionalOnly -or $Scene -notin 'level1','level2')) {
    throw 'Use -FixedResolution with -RtgiMemory or with -Phase10 -Scene level1 or level2.'
}
if ($RigidOnly -and (-not $LocalDdgi -or $Scene -notin 'level1','level2')) {
    throw 'Use -RigidOnly with -LocalDdgi -Scene level1 or level2.'
}
if ($ColdStarts -gt 1 -and -not $RtgiMemory) { throw 'Use -ColdStarts with -RtgiMemory.' }
if ($RtgiMemory -and ($Continuous -or $Quality -or $Skinned -or $Contacts -or $LocalDdgi -or $Phase10 -or $Phase11 -or $Phase111 -or $Scene -notin 'all','level2')) {
    throw 'Use -RtgiMemory independently with -Scene level2.'
}
if (-not $Phase10 -and -not $Phase11 -and -not $Phase111 -and -not $RtgiMemory -and -not $LocalDdgi -and $Scene -in 'level1','level2') { throw 'Single Bikers levels require -LocalDdgi, -Phase10, -Phase11, -Phase111 or -RtgiMemory.' }
if ($Scene -eq 'fallback' -and -not $Phase111) { throw 'Use -Scene fallback with -Phase111.' }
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
if ($Phase10) {
    if ($Skinned -or $Quality -or $Contacts -or $LocalDdgi) { throw 'Use -Phase10 independently.' }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/ddgi-characters'
    if ($FunctionalOnly) { $outputDirectory = Join-Path $outputDirectory 'checks' }
    if ($Continuous) { $outputDirectory = Join-Path $outputDirectory "continuous-$FixedResolution" }
    elseif ($FixedResolution) { $outputDirectory = Join-Path $outputDirectory "fixed-$FixedResolution" }
}
if ($Phase11) {
    if ($Phase10 -or $Skinned -or $Quality -or $Contacts -or $LocalDdgi -or $Scene -eq 'chart') {
        throw 'Use -Phase11 independently with all, sponza, bikers, level1 or level2.'
    }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/gi-lighting'
}
if ($Phase111) {
    if ($Phase11 -or $Phase10 -or $Skinned -or $Quality -or $Contacts -or $LocalDdgi -or $Scene -eq 'chart') {
        throw 'Use -Phase111 independently with all, sponza, bikers, level1, level2 or fallback.'
    }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/rtgi'
}
if ($RtgiMemory) {
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/rtgi-memory'
    if ($FixedResolution) { $outputDirectory = Join-Path $outputDirectory $FixedResolution }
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
    if ($Phase10) {
        $modes = @()
        if ($Scene -in 'all', 'chart') { $modes += 'phase10-chart' }
        if ($Scene -in 'all', 'sponza') { $modes += 'phase10-sponza' }
        if ($Scene -in 'all', 'bikers') { $modes += @('phase10-level1', 'phase10-level2', 'phase10-fallback') }
        if ($Scene -in 'level1', 'level2') { $modes += "phase10-$Scene" }
        if ($FunctionalOnly -and $Scene -in 'all', 'bikers', 'level1') { $modes += 'ddgi-corners' }
    }
    if ($Phase11 -or $Phase111) {
        $prefix = if ($Phase111) { 'phase111' } else { 'phase11' }
        $modes = @()
        if ($Scene -in 'all','sponza') { $modes += "$prefix-sponza" }
        if ($Scene -in 'all','bikers') { $modes += @("$prefix-level1","$prefix-level2","$prefix-fallback") }
        if ($Scene -in 'level1','level2','fallback') { $modes += "$prefix-$Scene" }
    }
    if ($RtgiMemory) {
        $modes = @('rtgi-memory-level2') * $ColdStarts
        $launches = @()
    }
    foreach ($mode in $modes) {
        $env:STEER_DISABLE_RAY_QUERY = if ($mode.EndsWith('fallback')) { '1' } else { $null }
        $output = Join-Path $outputDirectory $mode
        if ($RtgiMemory) {
            $output = Join-Path $outputDirectory ('run-{0:D2}' -f ($launches.Count + 1))
            $launches += $output
        }
        New-Item -ItemType Directory -Force -Path $output | Out-Null
        $stdout = Join-Path $output 'results.txt'
        $stderr = Join-Path $output 'errors.txt'
        $testArguments = '"' + $output + '" ' + $mode
        if ($FunctionalOnly) { $testArguments += ' quick' }
        if ($FixedResolution) { $testArguments += " $FixedResolution" }
        if ($Continuous) { $testArguments += ' continuous' }
        $process = Start-Process -FilePath $executable -ArgumentList $testArguments `
            -WorkingDirectory $repoRoot -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $null = $process.Handle
        # The seven-lane city replay warms each 30-frame block and can
        # take much longer than a single chart on memory-limited devices.
        $timeoutMs = if ($Phase10 -and -not $FunctionalOnly) { 3600000 }
                     elseif ($mode -in 'phase11-level2','phase111-level2','rtgi-memory-level2') { 1800000 }
                     else { 600000 }
        if (-not $process.WaitForExit($timeoutMs)) {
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
if ($RtgiMemory) {
    $heapSummary = foreach ($launch in $launches) {
        $heaps = Import-Csv -LiteralPath (Join-Path $launch 'level2/heaps.csv') | Group-Object heap
        foreach ($heap in $heaps) {
            $rows = $heap.Group
            $stats = [ordered]@{ launch = Split-Path -Leaf $launch; heap = $heap.Name; device_local = $rows[0].device_local }
            foreach ($key in 'block_bytes','allocation_bytes','allocation_count') {
                $stats["peak_$key"] = ($rows | Measure-Object -Property $key -Maximum).Maximum
            }
            if ($rows[0].driver_budget_bytes) {
                $stats['peak_driver_usage_bytes'] = ($rows | Measure-Object -Property driver_usage_bytes -Maximum).Maximum
                $headroom = $rows | ForEach-Object { [long]$_.driver_budget_bytes - [long]$_.driver_usage_bytes }
                $stats['min_headroom_bytes'] = ($headroom | Measure-Object -Minimum).Minimum
                if ($stats.min_headroom_bytes -lt 0) { Write-Warning "$launch heap $($heap.Name) exceeded its driver budget." }
            }
            [pscustomobject] $stats
        }
    }
    $heapSummary | Export-Csv -LiteralPath (Join-Path $outputDirectory 'heaps-summary.csv') -NoTypeInformation -Encoding utf8
    $summary = foreach ($launch in $launches) {
        $folder = Join-Path $launch 'level2'
        $motion = @(Import-Csv -LiteralPath (Join-Path $folder 'motion.csv'))
        $still = @(Import-Csv -LiteralPath (Join-Path $folder 'frames.csv'))
        if ($motion.Count -ne 100 -or $still.Count -ne 80) { throw "Incomplete RTGI timings in $folder" }
        # Preserve the Phase 11.1 window and report the later motion independently.
        foreach ($window in 'live40-99','live110-139','still') {
            $samples = switch ($window) {
                'live40-99' { $motion[0..59] }
                'live110-139' { $motion[70..99] }
                'still' { $still }
            }
            $stats = [ordered]@{ launch = Split-Path -Leaf $launch; window = $window; frames = $samples.Count }
            foreach ($key in 'frame_ms','rtgi_ms','as_ms','tlas_ms','blas_ms','skin_blas_ms','skinning_ms','tlas_upload_bytes') {
                [double[]] $values = $samples.$key
                [Array]::Sort($values)
                $mid = $values.Length / 2
                $stats[$key] = ($values[$mid-1] + $values[$mid]) / 2
                $stats["p95_$key"] = $values[[math]::Ceiling($values.Length * 0.95) - 1]
                $stats["max_$key"] = $values[-1]
            }
            # Build counters are cumulative across submissions. Compare endpoints.
            foreach ($key in 'tlas_builds','tlas_updates','blas_builds','blas_updates','as_bytes') {
                $stats["delta_$key"] = [long]$samples[-1].$key - [long]$samples[0].$key
            }
            if ($window -eq 'still' -and ($stats.max_tlas_ms -or $stats.max_tlas_upload_bytes)) {
                throw "Unexpected TLAS activity with a stationary scene in $folder"
            }
            if ($window -ne 'still' -and $stats.delta_tlas_builds -gt $stats.delta_tlas_updates) {
                Write-Warning "Frequent TLAS rebuilds in $folder ($window). Inspect instance layout changes and refit support."
            }
            [pscustomobject] $stats
        }
    }
    $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory 'summary.csv') -NoTypeInformation -Encoding utf8
    $summary | Format-Table launch,window,frame_ms,p95_frame_ms,tlas_ms,p95_tlas_ms,max_tlas_ms,delta_tlas_builds
}
if ($Phase11 -or $Phase111) {
    $cases = @{
        "$prefix-sponza" = @('main', 'pbr-studio', 'color-room')
        "$prefix-level1" = @('level1', 'corner')
        "$prefix-level2" = @('level2')
        "$prefix-fallback" = @('level1')
    }
    $metrics = @('gi_ms', 'frame_ms', 'emitters_ms', 'as_ms', 'reflections_ms')
    if ($Phase111) { $metrics += @('trace_ms','temporal_ms','spatial_ms','composite_ms') }
    $summary = foreach ($run in $modes) {
        foreach ($id in $cases[$run]) {
            $folder = Join-Path $outputDirectory "$run/$id"
            $rows = Import-Csv -LiteralPath (Join-Path $folder 'frames.csv')
            $poses = @(Import-Csv -LiteralPath (Join-Path $folder 'poses.csv'))
            $expected = if ($run -eq 'phase111-fallback') { 1 } elseif ($Phase111) { 3 }
                        elseif ($run -eq 'phase11-fallback') { 2 } else { 4 }
            if ($poses.Count -ne $expected) { throw "Incomplete GI comparison in $folder" }
            foreach ($pose in $poses) {
                $samples = @($rows | Where-Object { $_.mode -eq $pose.mode })
                if ($samples.Count -ne 80) { throw "Incomplete $id $($pose.mode) timing" }
                $stats = [ordered]@{ scene = "$run/$id"; mode = $pose.mode; frames = $samples.Count }
                foreach ($key in $metrics) {
                    [double[]] $values = $samples.$key
                    [Array]::Sort($values)
                    $stats[$key] = ($values[39] + $values[40]) / 2
                    $stats["p95_$key"] = $values[75]
                }
                $stats['max_rays'] = ($samples | Measure-Object -Property rays -Maximum).Maximum
                if ($Phase111) { $stats['rtgi_primary_budget'] = $pose.ray_budget }
                $stats['active_frames'] = @($samples | Where-Object { [int]$_.updated -gt 0 }).Count
                if ($pose.mode -eq 'unified-ddgi' -and $stats.max_rays -gt 16384) {
                    throw "Unified probe budget exceeded in $folder"
                }
                [pscustomobject] $stats
            }
        }
    }
    $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "summary-$Scene.csv") -NoTypeInformation -Encoding utf8
    if ($Phase111) {
        $summary | Format-Table scene, mode, gi_ms, p95_gi_ms, frame_ms, p95_frame_ms, rtgi_primary_budget
    } else {
        $summary | Format-Table scene, mode, gi_ms, p95_gi_ms, frame_ms, p95_frame_ms, max_rays, active_frames
    }
}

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

if (($LocalDdgi -or $Phase10) -and -not $FunctionalOnly -and $Scene -ne 'chart') {
    # Compare like-for-like motion, resolution and shared geometry settings.
    $prefix = if ($Phase10) { 'phase10' } else { 'ddgi' }
    $lanes = @('cyclic','local')
    $sizes = @('720p','1080p')
    if ($FixedResolution) { $sizes = @($FixedResolution) }
    $metrics = @('frame_ms','ddgi_ms','placement_ms','trace_ms','integrate_ms','emitters_ms',
        'composite_ms','as_ms','skin_ms','schedule_us','updated','primary','placement','priority','local','pending','wait')
    if ($Phase10) {
        $lanes = @('rigid','shadow','surface','resident','reuse-shadow','reuse-surface','alpha')
        if ($Continuous) { $lanes += @('build-shadow','build-surface') }
        $metrics += @('blas_ms','tlas_ms','contact_ms','reflections_ms','rt_trace_ms','pose','checks','instance_upload_bytes','instances')
    }
    $pairs = @()
    if ($Scene -in 'all','sponza') {
        foreach ($id in 'main','pbr-studio','color-room') {
            foreach ($size in $sizes) { $pairs += "$prefix-sponza/$id-$size" }
        }
    }
    if ($LocalDdgi) { $sizes += 'rigid' }
    foreach ($id in 'level1','level2') {
        if ($Scene -in 'all','bikers',$id) {
            foreach ($size in $sizes) { $pairs += "$prefix-$id/$id-$size" }
        }
    }
    if ($RigidOnly) { $pairs = @("ddgi-rigid-$Scene/$Scene-rigid") }
    $summary = foreach ($pair in $pairs) {
        $rows = Import-Csv -LiteralPath (Join-Path $outputDirectory "$pair.csv")
        $expected = if ($RigidOnly) { 960 } elseif ($pair.EndsWith('-720p')) { 480 } else { 240 }
        if ($Continuous) { $expected *= 2 }
        foreach ($mode in $lanes) {
            $samples = @($rows | Where-Object { $_.mode -eq $mode })
            if ($samples.Count -ne $expected) { throw "Incomplete DDGI results in $pair, $mode" }
            $stats = [ordered]@{ scene = $pair.Split('/')[1]; mode = $mode; frames = $samples.Count }
            foreach ($key in $metrics) {
                [double[]] $values = $samples.$key
                [array]::Sort($values)
                $mid = $values.Length / 2
                $stats[$key] = ($values[$mid-1] + $values[$mid]) / 2
                $stats["p95_$key"] = $values[[math]::Ceiling($values.Length * 0.95) - 1]
                if ($key -in 'primary','wait','priority') { $stats["max_$key"] = $values[-1] }
            }
            $stats['full_frames'] = ($samples | Measure-Object -Property full -Sum).Sum
            if ($Phase10) {
                $stats['alpha_bytes'] = ($samples | Measure-Object -Property alpha_bytes -Maximum).Maximum
                $stats['triangles'] = ($samples | Measure-Object -Property triangles -Maximum).Maximum
                $stats['masked'] = ($samples | Measure-Object -Property masked -Maximum).Maximum
                if ($stats.max_primary -gt 16384 -or $stats.max_priority -gt 64 -or $stats.triangles -gt 64000) {
                    throw "Exceeded ray, scheduling or geometry budget in $pair, $mode"
                }
            }
            $stats['gpu_bytes'] = ($samples | Measure-Object -Property bytes -Maximum).Maximum
            $stats['dynamic_bytes'] = ($samples | Measure-Object -Property dynamic_bytes -Maximum).Maximum
            [pscustomobject] $stats
        }
    }
    $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "summary-$Scene.csv") -NoTypeInformation -Encoding utf8
    $summary | Format-Table scene,mode,frames,frame_ms,p95_frame_ms,ddgi_ms,schedule_us,placement,priority,max_wait
    if ($Phase10) {
        # DDGI as the first geometry user, as an additional user, and
        # the incremental price of alpha traversal are separate comparisons.
        $against = @{ shadow='rigid'; surface='rigid'; 'reuse-shadow'='resident';
            'reuse-surface'='resident'; alpha='reuse-surface'; 'build-shadow'='rigid'; 'build-surface'='rigid' }
        $comparison = foreach ($s in $summary) {
            if (-not $against.ContainsKey($s.mode)) { continue }
            $baseline = $against[$s.mode]
            $base = $summary | Where-Object { $_.scene -eq $s.scene -and $_.mode -eq $baseline }
            $median = $s.frame_ms - $base.frame_ms
            $tail = $s.p95_frame_ms - $base.p95_frame_ms
            if ($s.scene.EndsWith('-720p') -and ($median -gt 0.30 -or $tail -gt 0.50)) {
                Write-Warning "$($s.scene) $($s.mode) vs $baseline exceeded the +0.30 ms median or +0.50 ms P95 target."
            }
            [pscustomobject]@{ scene = $s.scene; mode = $s.mode; baseline = $baseline; frame_ms = $median
                p95_frame_ms = $tail; ddgi_ms = $s.ddgi_ms - $base.ddgi_ms; as_ms = $s.as_ms - $base.as_ms
                schedule_us = $s.schedule_us - $base.schedule_us; max_wait = $s.max_wait }
        }
        $comparison | Export-Csv -LiteralPath (Join-Path $outputDirectory "delta-$Scene.csv") -NoTypeInformation -Encoding utf8
        $comparison | Format-Table -AutoSize
    }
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
