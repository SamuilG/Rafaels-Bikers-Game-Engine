param(
    [switch] $Quality,
    [switch] $HybridStability,
    [switch] $HybridOrbit,
    [switch] $Skinned,
    [switch] $Contacts,
    [switch] $LocalDdgi,
    [switch] $Phase10,
    [switch] $Phase11,
    [switch] $Phase111,
    [switch] $Phase114,
    [switch] $RtgiCache,
    [switch] $RtgiSweep,
    [switch] $RtgiCacheCheck,
    [switch] $RtgiLighting,
    [switch] $RestirGi,
    [switch] $HybridGi,
    [switch] $RestirDi,
    [switch] $IndependentEmitters,
    [switch] $UnifiedDi,
    [switch] $AdaptiveDi,
    [switch] $EnhancedDi,
    [switch] $StableDi,
    [switch] $LocalVisibility,
    [switch] $AdaptiveVisibility,
    [switch] $PenumbraBudget,
    [switch] $FunctionalOnly,
    [switch] $Continuous,
    [ValidateSet('720p','1080p')][string] $FixedResolution,
    [switch] $RigidOnly,
    [ValidateSet('all', 'sponza', 'bikers', 'chart', 'level1', 'level2', 'fallback')][string] $Scene = 'all',
    [switch] $RtgiMemory,
    [switch] $RtgiStability,
    [ValidateRange(1, 24)][int] $ColdStarts = 1
)
$ErrorActionPreference = 'Stop'
if ($HybridGi) { $RestirGi = $true }
if ($RtgiSweep -or $RtgiCacheCheck -or $RtgiLighting -or $RestirGi) {
    if ($PSBoundParameters.Count -ne 1) { throw 'Use -RtgiSweep, -RtgiCacheCheck, -RtgiLighting, -RestirGi or -HybridGi independently.' }
    if ($RtgiSweep -or $RestirGi) { $Phase114 = $true; $Scene = 'level2' }
    elseif ($RtgiLighting) { $Phase114 = $true; $Scene = 'sponza' }
    else { $RtgiCache = $true; $Scene = 'sponza' }
}
if ($HybridOrbit) {
    $HybridStability = $true
    if ($Scene -eq 'all') { $Scene = 'bikers' }
    if ($Scene -notin 'bikers','level1','level2') { throw 'Use -HybridOrbit with bikers, level1 or level2.' }
}
if ($PenumbraBudget) { $AdaptiveVisibility = $true }
if ($AdaptiveVisibility) { $LocalVisibility = $true }
if ($LocalVisibility) { $StableDi = $true }
if ($StableDi) { $EnhancedDi = $true }
if ($EnhancedDi) { $AdaptiveDi = $true }
if ($AdaptiveDi) { $UnifiedDi = $true }
if ($UnifiedDi) { $IndependentEmitters = $true }
if ($IndependentEmitters) { $RestirDi = $true }
if ($RestirDi) {
    if ($Phase111 -or $Phase114 -or $RtgiCache -or $RtgiMemory -or $RtgiStability -or $HybridStability) {
        throw 'Use -RestirDi independently.'
    }
    $Phase11 = $true
}
if ($RtgiCache) {
    if ($Phase111 -or $Phase114 -or $RtgiMemory -or $RtgiStability) { throw 'Use -RtgiCache independently.' }
    $Phase111 = $true
}
if ($Phase114) {
    if ($Phase111) { throw 'Choose either -Phase111 or -Phase114.' }
    if (-not $RtgiMemory -and -not $RtgiStability) { $Phase111 = $true }
}
if ($FunctionalOnly -and -not $Phase10) { throw 'Use -FunctionalOnly with -Phase10.' }
if ($Continuous -and -not $FixedResolution) { throw 'Use -Continuous with -FixedResolution.' }
if ($FixedResolution -and -not $RtgiMemory -and ((-not $Phase10 -and -not $HybridStability) -or $FunctionalOnly -or $Scene -notin 'level1','level2')) {
    throw 'Use -FixedResolution with -RtgiMemory or choose level1 or level2 with -Phase10 or -HybridStability.'
}
if ($RigidOnly -and (-not $LocalDdgi -or $Scene -notin 'level1','level2')) {
    throw 'Use -RigidOnly with -LocalDdgi -Scene level1 or level2.'
}
if ($ColdStarts -gt 1 -and -not $RtgiMemory) { throw 'Use -ColdStarts with -RtgiMemory.' }
if ($RtgiMemory -and ($Continuous -or $Quality -or $Skinned -or $Contacts -or $LocalDdgi -or $Phase10 -or $Phase11 -or $Phase111 -or $Scene -notin 'all','level2')) {
    throw 'Use -RtgiMemory independently with -Scene level2.'
}
if (-not $HybridStability -and -not $Phase10 -and -not $Phase11 -and -not $Phase111 -and -not $RtgiMemory -and -not $RtgiStability -and -not $LocalDdgi -and $Scene -in 'level1','level2') { throw 'Single Bikers levels require -HybridStability, -LocalDdgi, -Phase10, -Phase11, -Phase111, -RtgiStability or -RtgiMemory.' }
if ($Scene -eq 'fallback' -and -not ($Phase111 -or $HybridStability -or $RestirDi)) { throw 'Use -Scene fallback with -Phase111, -HybridStability or -RestirDi.' }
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
    if ($RestirDi) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/restir-di-v2' }
    if ($IndependentEmitters) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/independent-emitters' }
    if ($UnifiedDi) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/unified-di' }
    if ($AdaptiveDi) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/adaptive-di' }
    if ($EnhancedDi) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/enhanced-di' }
    if ($StableDi) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/stable-di' }
    if ($LocalVisibility) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/local-visibility' }
    if ($AdaptiveVisibility) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/adaptive-visibility' }
    if ($PenumbraBudget) { $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/penumbra-budget' }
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
if ($RtgiStability) {
    if ($Quality -or $Skinned -or $Contacts -or $LocalDdgi -or $Phase10 -or $Phase11 -or $Phase111 -or $RtgiMemory -or $Scene -notin 'all','sponza','level2') {
        throw 'Use -RtgiStability independently for Sponza or level2.'
    }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/rtgi-stability'
}
if ($Phase114) { $outputDirectory = Join-Path $outputDirectory 'guided' }
if ($RtgiCache) { $outputDirectory = Join-Path $outputDirectory 'cache' }
if ($RtgiSweep) { $outputDirectory = Join-Path $outputDirectory 'sweep' }
if ($RtgiCacheCheck) { $outputDirectory = Join-Path $outputDirectory 'response' }
if ($RtgiLighting) { $outputDirectory = Join-Path $outputDirectory 'lighting' }
if ($HybridGi) { $outputDirectory = Join-Path $outputDirectory 'hybrid-gi' }
elseif ($RestirGi) { $outputDirectory = Join-Path $outputDirectory 'restir-gi' }
if ($HybridStability) {
    if ($Quality -or $Skinned -or $Contacts -or $LocalDdgi -or $Phase10 -or $Phase11 -or $Phase111 -or $RtgiMemory -or $RtgiStability -or $Continuous) {
        throw 'Use -HybridStability independently.'
    }
    $outputDirectory = Join-Path $repoRoot 'Intermediate/Diagnostics/hybrid-reflections'
    if ($HybridOrbit) { $outputDirectory = Join-Path $outputDirectory 'orbit' }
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
if ($IndependentEmitters) { $arguments += '/DSTEER_TEST_INDEPENDENT_EMITTERS' }
if ($UnifiedDi) { $arguments += '/DSTEER_TEST_UNIFIED_DI' }
if ($AdaptiveDi) { $arguments += '/DSTEER_TEST_ADAPTIVE_DI' }
if ($EnhancedDi) { $arguments += '/DSTEER_TEST_ENHANCED_DI' }
if ($StableDi) { $arguments += '/DSTEER_TEST_STABLE_DI' }
if ($LocalVisibility) { $arguments += '/DSTEER_TEST_LOCAL_VISIBILITY' }
if ($AdaptiveVisibility) { $arguments += '/DSTEER_TEST_ADAPTIVE_VISIBILITY' }
if ($PenumbraBudget) { $arguments += '/DSTEER_TEST_PENUMBRA_BUDGET' }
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
$previousHybridGi = $env:STEER_HYBRID_GI_TEST
try {
    $env:STEER_HYBRID_GI_TEST = if ($HybridGi) { '1' } else { $null }
    $modes = @('hardware', 'fallback')
    if ($HybridStability) {
        $modes = @()
        if ($Scene -in 'all','chart') { $modes += 'hybrid-chart' }
        if ($Scene -in 'all','sponza') { $modes += 'hybrid-sponza' }
        if ($Scene -in 'all','bikers') { $modes += @('hybrid-level1','hybrid-level2','hybrid-fallback') }
        if ($Scene -in 'level1','level2','fallback') { $modes += "hybrid-$Scene" }
        if ($Scene -in 'all','bikers','level1') { $modes += 'hybrid-court' }
        if ($HybridOrbit) { $modes = @($modes | Where-Object { $_ -ne 'hybrid-fallback' }) }
    }
    if ($RtgiStability) {
        $modes = if ($Scene -eq 'level2') { @('rtgi-night') } else { @('rtgi-stability') }
    }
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
        if ($StableDi -and $Scene -eq 'all') {
            $modes = @("$prefix-level2","$prefix-sponza","$prefix-level1","$prefix-fallback")
        }
    }
    if ($RtgiMemory) {
        $modes = @('rtgi-memory-level2') * $ColdStarts
        $launches = @()
    }
    if ($RtgiCacheCheck) { $modes = @('rtgi-cache-check') }
    if ($RtgiLighting) { $modes = @('rtgi-local-hits','rtgi-tiny-emitters') }
    if ($RestirGi) { $modes = @('restir-gi-check','phase111-level2','phase111-fallback') }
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
        if ($HybridOrbit) { $testArguments += ' orbit' }
        if ($Continuous) { $testArguments += ' continuous' }
        if ($RestirGi) { $testArguments += ' restir-gi' }
        elseif ($RtgiSweep) { $testArguments += ' sweep' }
        elseif ($Phase114) { $testArguments += ' guided' }
        if ($RtgiCache) { $testArguments += ' cache' }
        if ($RestirDi) { $testArguments += ' restir' }
        $process = Start-Process -FilePath $executable -ArgumentList $testArguments `
            -WorkingDirectory $repoRoot -WindowStyle Hidden -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        $null = $process.Handle
        # The seven-lane city replay warms each 30-frame block and can
        # take much longer than a single chart on memory-limited devices.
        $timeoutMs = if ($Phase10 -and -not $FunctionalOnly) { 3600000 }
                     elseif ($HybridStability -or $mode -in 'phase11-level2','phase111-level2','rtgi-memory-level2') { 1800000 }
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
    $env:STEER_HYBRID_GI_TEST = $previousHybridGi
}

# Compare frame totals, never a sum of percentiles for independent passes.
if ($RtgiCacheCheck) { return }
if ($RestirGi) {
    $folder = Join-Path $outputDirectory 'phase111-level2/level2'
    $frames = @(Import-Csv -LiteralPath (Join-Path $folder 'restir-gi-frames.csv'))
    $pairs = @(Import-Csv -LiteralPath (Join-Path $folder 'restir-gi-pairs.csv'))
    $static = @(Import-Csv -LiteralPath (Join-Path $folder 'restir-gi-static.csv'))
    if ($HybridGi) {
        $summary = foreach ($name in 'single','cache','hybrid25','hybrid100') {
            $rows = @($frames | Where-Object mode -eq $name)
            $motion = @($pairs | Where-Object { $_.mode -eq $name -and $_.view -eq 'indirect' })
            $still = @($static | Where-Object { $_.mode -eq $name -and $_.view -eq 'indirect' })
            $cap = switch ($name) { hybrid25 {57600} hybrid100 {230400} default {0} }
            if ($rows.Count -ne 480 -or $motion.Count -ne 15 -or $still.Count -ne 1 -or
                $pairs.Count -ne 120 -or $static.Count -ne 8 -or $frames.Count -ne 1920 -or
                @($rows | Where-Object { [long]$_.second_budget -ne $cap -or [long]$_.second_rays -gt $cap -or
                    ($cap -and [int]$_.second_valid -ne 1) }).Count) {
                throw "Incomplete hybrid measurements or invalid ray counts in $folder ($name)"
            }
            $item = [ordered]@{ mode=$name }
            foreach ($field in 'frame_ms','gi_ms','rtgi_ms','trace_ms','ddgi_ms','second_filter_ms') {
                [double[]]$values = $rows.$field
                [array]::Sort($values)
                $item["median_$field"] = ($values[239] + $values[240]) * .5
                $item["p95_$field"] = $values[455]
            }
            $rays = $rows | Measure-Object second_rays -Average -Maximum
            $item['ray_budget'] = $cap
            $item['mean_second_rays'] = $rays.Average
            $item['max_second_rays'] = $rays.Maximum
            $item['indirect_pair_mae_rgb8'] = ($motion | Measure-Object mae_rgb8 -Average).Average
            $item['indirect_rms_rgb8'] = $still[0].temporal_rms_rgb8
            $item['indirect_mean_rgb8'] = $still[0].mean_rgb8
            [pscustomobject]$item
        }
        $summary | Export-Csv -NoTypeInformation -LiteralPath (Join-Path $folder 'hybrid-gi-summary.csv')
        $summary | Format-Table mode,median_frame_ms,median_gi_ms,p95_gi_ms,mean_second_rays,indirect_rms_rgb8
        $static | Format-Table mode,view,mean_rgb8,temporal_rms_rgb8,mean_image_mae_rgb8
        return
    }
    $summary = foreach ($name in 'classic','guided','restir') {
        $rows = @($frames | Where-Object mode -eq $name)
        $motion = @($pairs | Where-Object { $_.mode -eq $name -and $_.view -eq 'indirect' })
        if ($rows.Count -ne 360 -or $motion.Count -ne 15 -or $pairs.Count -ne 90 -or $static.Count -ne 6) {
            throw "Incomplete ReSTIR GI measurements in $folder"
        }
        $item = [ordered]@{ mode=$name }
        foreach ($field in 'frame_ms','gi_ms','trace_ms') {
            [double[]]$values = $rows.$field
            [array]::Sort($values)
            $item["median_$field"] = ($values[179] + $values[180]) * .5
            $item["p95_$field"] = $values[341]
        }
        $item['indirect_pair_mae_rgb8'] = ($motion | Measure-Object mae_rgb8 -Average).Average
        [pscustomobject]$item
    }
    $summary | Export-Csv -NoTypeInformation -LiteralPath (Join-Path $folder 'restir-gi-summary.csv')
    $summary | Format-Table
    $static | Format-Table mode,view,mean_rgb8,temporal_rms_rgb8,mean_image_mae_rgb8
    # The stationary cache comparison has its own no-cache control. Keep
    # its timings separate from the moving-camera track above.
    $cacheFrames = @(Import-Csv -LiteralPath (Join-Path $folder 'restir-cache-frames.csv'))
    $cacheImages = @(Import-Csv -LiteralPath (Join-Path $folder 'restir-cache-images.csv'))
    $cacheSummary = foreach ($name in 'off','gather','feedback') {
        $rows = @($cacheFrames | Where-Object mode -eq $name)
        $signal = @($cacheImages | Where-Object { $_.mode -eq $name -and $_.view -eq 'indirect' })
        if ($rows.Count -ne 24 -or $signal.Count -ne 1 -or $cacheImages.Count -ne 8) {
            throw "Incomplete ReSTIR GI cache measurements in $folder"
        }
        $item = [ordered]@{ mode=$name }
        foreach ($field in 'gi_ms','rtgi_ms','ddgi_ms') {
            [double[]]$values = $rows.$field
            [array]::Sort($values)
            $item["median_$field"] = ($values[11] + $values[12]) * .5
        }
        $item['cache_bytes'] = $rows[0].cache_bytes
        $item['indirect_mean_rgb8'] = $signal[0].mean_rgb8
        [pscustomobject]$item
    }
    $cacheSummary | Export-Csv -NoTypeInformation -LiteralPath (Join-Path $folder 'restir-cache-summary.csv')
    $cacheSummary | Format-Table
    return
}
if ($RtgiLighting) {
    $local = @(Import-Csv -LiteralPath (Join-Path $outputDirectory 'rtgi-local-hits/local-lights.csv'))
    $tiny = @(Import-Csv -LiteralPath (Join-Path $outputDirectory 'rtgi-tiny-emitters/tiny-emitters.csv'))
    if ($local.Count -ne 12 -or $tiny.Count -ne 5) { throw "Incomplete RTGI lighting measurements in $outputDirectory" }
    $local | Format-Table case,luma_rgb8,frame_mae_rgb8,trace_ms,p95_trace_ms
    $tiny | Format-Table mode,mean_linear,temporal_rms_linear,primary_rays,emitter_rays,trace_ms,p95_trace_ms
    return
}
if ($RtgiSweep) {
    $rideFolder = Join-Path $outputDirectory 'phase111-level2/level2'
    $times = @(Import-Csv -LiteralPath (Join-Path $rideFolder 'sweep-summary.csv'))
    $pairs = @(Import-Csv -LiteralPath (Join-Path $rideFolder 'sweep-stability.csv'))
    $frames = @(Import-Csv -LiteralPath (Join-Path $rideFolder 'sweep-frames.csv'))
    if ($times.Count -ne 12 -or $pairs.Count -ne 108 -or $frames.Count -ne 1440) {
        throw "Incomplete RTGI sweep in $rideFolder"
    }
    $means = foreach ($group in ($pairs | Group-Object spp,gain,pose_stride)) {
        $row = $group.Group[0]
        $expected = if ($row.pose_stride -eq '0') { 8 } else { 5 }
        if ($group.Count -ne $expected) { throw "Incomplete RTGI stability group $($group.Name)" }
        [pscustomobject]@{
            spp = $row.spp; gain = $row.gain; pose_stride = $row.pose_stride; pairs = $group.Count
            mae_rgb8 = ($group.Group | Measure-Object mae_rgb8 -Average).Average
            dark_mean_y8 = ($group.Group | Measure-Object dark_mean_y8 -Average).Average
            dark_mae_y8 = ($group.Group | Measure-Object dark_mae_y8 -Average).Average
        }
    }
    $means | Export-Csv -LiteralPath (Join-Path $rideFolder 'sweep-noise.csv') -NoTypeInformation -Encoding utf8
    $times | Format-Table spp,gain,hybrid,frame_ms,p95_frame_ms,gi_ms,trace_ms,reflections_ms,tlas_ms
    $means | Format-Table spp,gain,pose_stride,pairs,mae_rgb8,dark_mean_y8,dark_mae_y8
}
if ($IndependentEmitters) {
    $cases = @{
        'phase11-sponza' = @('main','pbr-studio','color-room')
        'phase11-level1' = @('level1')
        'phase11-level2' = @('level2','leeds-night')
    }
    $preset = $null
    $summary = foreach ($run in $modes) {
        if ($run.EndsWith('fallback')) { continue }
        foreach ($id in $cases[$run]) {
            $folder = Join-Path $outputDirectory "$run/$id"
            $rows = Import-Csv -LiteralPath (Join-Path $folder 'frames.csv')
            $images = Import-Csv -LiteralPath (Join-Path $folder 'images.csv')
            $fields = @('candidates','min_candidates','max_history','neighbors','radius','adaptive','correction','recovery','gain','sky_gain','di_gain','local_share','importance','stability','visibility_budget')
            if ($EnhancedDi) {
                # Check specular gain separately because the extra Leeds control deliberately sets it to zero.
                $fields += @('emitter_range','emitter_direction','emitter_roughness','emitter_calibration')
            }
            if ($StableDi) { $fields += @('specular_importance','specular_history','specular_response') }
            if ($LocalVisibility) { $fields += @('local_distance','local_budget','local_only') }
            if ($AdaptiveVisibility) { $fields += @('local_reuse','local_light_radius') }
            if ($PenumbraBudget) { $fields += @('local_penumbra_angle','local_penumbra_refine') }
            $settings = @($rows | Select-Object -Property $fields -Unique)
            if ($settings.Count -ne 1) { throw "Emitter preset changed during $id" }
            $key = $settings[0] | ConvertTo-Json -Compress
            if ($null -eq $preset) { $preset = $key }
            if ($key -ne $preset) { throw "Emitter preset changed across scenes at $id" }
            $lanes = @('off','legacy','restir','restir2','ddgi-original','ddgi','ssgi','rays','cascades','classic','guided','cache')
            if ($AdaptiveVisibility) {
                $visibilityModes = if ($PenumbraBudget) { @('soft','budget') } else { @('full','adaptive','soft') }
                $lanes = foreach ($lightPrefix in '','headlight-','rig-') {
                    if ($lightPrefix -eq 'headlight-' -and $id -ne 'level2') { continue }
                    foreach ($variant in $visibilityModes) { "$lightPrefix$variant" }
                    if ($id -in 'level2','leeds-night') {
                        foreach ($variant in $visibilityModes) { "$lightPrefix$variant-pan" }
                    }
                }
            } elseif ($LocalVisibility) {
                $lanes = @('stable','visibility','rig-stable','rig-visibility')
                if ($id -eq 'level2') { $lanes += @('headlight-stable','headlight-visibility','headlight-stable-pan','headlight-visibility-pan') }
                if ($id -in 'level2','leeds-night') { $lanes += @('stable-pan','visibility-pan','rig-stable-pan','rig-visibility-pan') }
            } elseif ($StableDi) {
                $lanes = @('enhanced','stable','ddgi-enhanced','ddgi-stable','ssgi-enhanced','ssgi-stable','guided-enhanced','guided-stable','rig-enhanced','rig-stable')
                if ($id -in 'level2','leeds-night') {
                    $lanes += @('stable-no-specular','enhanced-pan','stable-pan','stable-no-specular-pan','rig-enhanced-pan','rig-stable-pan')
                }
            } elseif ($EnhancedDi) {
                $lanes = @('adaptive','enhanced','ddgi-adaptive','ddgi-enhanced','ssgi-adaptive','ssgi-enhanced','guided-adaptive','guided-enhanced','rig-adaptive','rig-enhanced')
                if ($id -in 'level2','leeds-night') {
                    $lanes += @('enhanced-no-specular','adaptive-pan','enhanced-pan','enhanced-no-specular-pan','rig-adaptive-pan','rig-enhanced-pan')
                }
            } elseif ($AdaptiveDi) {
                $lanes = @('unified','adaptive','ddgi-unified','ddgi-adaptive','ssgi-unified','ssgi-adaptive','guided-unified','guided-adaptive','rig-unified','rig-adaptive')
                if ($id -eq 'leeds-night') { $lanes += @('unified-pan','adaptive-pan','rig-unified-pan','rig-adaptive-pan') }
            } elseif ($UnifiedDi) {
                $lanes = @('restir2','unified','ddgi','ddgi-unified','ssgi','ssgi-unified','guided','guided-unified','rig-restir2','rig-unified')
                if ($id -eq 'leeds-night') { $lanes += @('restir2-pan','unified-pan','rig-restir2-pan','rig-unified-pan') }
            }
            foreach ($mode in $lanes) {
                $samples = @($rows | Where-Object mode -eq $mode)
                $moving = $mode.EndsWith('-pan')
                $image = @($images | Where-Object mode -eq ($mode -replace '-pan$',''))
                $count = if ($AdaptiveDi) { 120 } elseif ($moving) { 48 } elseif ($id -in 'level2','leeds-night') { 80 } else { 20 }
                if ($samples.Count -ne $count -or $image.Count -ne 1) { throw "Missing $id $mode samples" }
                $stats = [ordered]@{ scene=$id; mode=$mode; lights=$samples[0].emitters; bytes=$samples[0].restir_bytes }
                if ($UnifiedDi) {
                    foreach ($field in 'points','spots','unified','local_share') { $stats[$field] = $samples[0].$field }
                    if ($moving -and (!$image[0].pan_mae_rgb8 -or !$image[0].settled_mae_rgb8)) {
                        throw "Missing Leeds camera results for $mode"
                    }
                }
                if ($AdaptiveDi) {
                    $expected = [int]($EnhancedDi -or $mode -match 'adaptive')
                    $candidate = if ($AdaptiveVisibility) {
                        $variant = $mode -replace '^(headlight|rig)-','' -replace '-pan$',''
                        $localMode = @{full=0; adaptive=1; soft=2; budget=3}[$variant]
                        $variant -ne $visibilityModes[0]
                    } elseif ($LocalVisibility) { $mode -match 'visibility' } elseif ($StableDi) { $mode -match 'stable' } elseif ($EnhancedDi) { $mode -match 'enhanced' } else { $expected }
                    if (($samples.adaptive_di -ne "$expected").Count -or ($candidate -and !$image[0].paired_mae_rgb8)) {
                        throw "Wrong DI mode or missing paired image for $id $mode"
                    }
                    $stats['samples'] = $count
                    foreach ($field in 'adaptive_di','importance','stability','visibility_budget') { $stats[$field] = $samples[0].$field }
                }
                if ($EnhancedDi) {
                    $muted = $mode -match 'no-specular'
                    $gain = if ($muted) { '0' } else { '0.7' }
                    if (($samples.enhanced_di -ne "$([int]($StableDi -or $candidate))").Count -or ($samples.emitter_specular -ne $gain).Count) {
                        throw "Unexpected enhanced mode or emitter specular gain in $id $mode"
                    }
                    foreach ($field in 'enhanced_di','emitter_range','emitter_direction','emitter_specular','emitter_roughness','emitter_calibration') {
                        $stats[$field] = $samples[0].$field
                    }
                    foreach ($field in 'road_mae_rgb8','road_gain_rgb8','road_brighter_fraction') {
                        if (($muted -or ($LocalVisibility -and $candidate -and $id -in 'level2','leeds-night')) -and !$image[0].$field) {
                            throw "Missing $field in $id $mode"
                        }
                        $stats[$field] = if (!$moving) { $image[0].$field }
                    }
                }
                if ($StableDi) {
                    if (($samples.stable_di -ne "$([int]($LocalVisibility -or $candidate))").Count) { throw "Wrong 12.5 flag in $id $mode" }
                    foreach ($field in 'stable_di','specular_importance','specular_history','specular_response') {
                        $stats[$field] = $samples[0].$field
                    }
                    foreach ($field in 'road_mean_rgb8','road_static_mae_rgb8','road_static_p99_rgb8','road_ggx_p99_rgb8',
                        'road_baseline_gain_rgb8','road_baseline_ggx_p99_rgb8','road_pan_mae_rgb8','road_settled_mae_rgb8') {
                        $panMetric = $field -match '^road_(pan|settled)_'
                        $signalMetric = $field -match '^road_(ggx|baseline)_'
                        $stats[$field] = if ($panMetric -eq $moving) { $image[0].$field }
                        if ($id -in 'level2','leeds-night' -and $panMetric -eq $moving -and
                            (!$signalMetric -or $muted) -and !$stats[$field]) { throw "Missing $field in $id $mode" }
                    }
                }
                if ($LocalVisibility) {
                    if (($samples.local_visibility -ne "$([int]($AdaptiveVisibility -or $candidate))").Count -or ($samples.local_only -ne '0').Count -or
                        ($samples.local_distance -ne '32').Count -or ($samples.local_budget -ne '2').Count) {
                        throw "Wrong local visibility settings in $id $mode"
                    }
                    foreach ($field in 'local_visibility','local_distance','local_budget','local_only','headlight','headlight_distance','local_slots') {
                        $stats[$field] = $samples[0].$field
                    }
                    if ($AdaptiveVisibility) {
                        if (($samples.local_mode -ne "$localMode").Count -or ($samples.local_reuse -ne '0.85').Count -or
                            ($samples.local_light_radius -ne '0.08').Count) {
                            throw "Wrong local visibility mode, reuse or radius in $id $mode"
                        }
                        foreach ($field in 'local_mode','local_reuse','local_light_radius') { $stats[$field] = $samples[0].$field }
                    }
                    if ($PenumbraBudget) {
                        if (($samples.local_penumbra_angle -ne '0.6').Count -or ($samples.local_penumbra_refine -ne '1').Count) {
                            throw "Wrong penumbra budget settings in $id $mode"
                        }
                        foreach ($field in 'local_penumbra_angle','local_penumbra_refine') { $stats[$field] = $samples[0].$field }
                    }
                }
                # Take the median and p95 of per-frame totals. The original DDGI
                # implementation includes the composite in gi_ms.
                $metrics = @('direct_ms','frame_ms','gi_ms','emitters_ms','composite_ms','deferred_ms','surface_ms')
                if ($LocalVisibility) { $metrics += @('geometry_ms','combined_ms') }
                foreach ($metric in $metrics) {
                    [double[]]$values = $samples.$metric
                    [array]::Sort($values)
                    $middle = [int]($count / 2)
                    $stats[$metric] = ($values[$middle - 1] + $values[$middle]) / 2
                    $stats["p95_$metric"] = $values[[int][Math]::Ceiling(.95 * $count) - 1]
                    if ($AdaptiveDi) {
                        $stats["p99_$metric"] = $values[[int][Math]::Ceiling(.99 * $count) - 1]
                        $stats["max_$metric"] = $values[-1]
                    }
                }
                foreach ($field in 'mean_rgb8','mae_rgb8','drift_rgb8','paired_mae_rgb8') {
                    $stats[$field] = if (!$moving) { $image[0].$field }
                }
                if ($UnifiedDi) {
                    foreach ($field in 'pan_mae_rgb8','settled_mae_rgb8') {
                        $stats[$field] = if ($moving) { $image[0].$field }
                    }
                }
                [pscustomobject]$stats
            }
        }
    }
    if ($summary) {
        $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "summary-$Scene.csv") -NoTypeInformation -Encoding utf8
        if ($AdaptiveVisibility) {
            $summary | Format-Table scene,mode,combined_ms,p95_combined_ms,frame_ms,p95_frame_ms,paired_mae_rgb8
        } elseif ($LocalVisibility) {
            $summary | Format-Table scene,mode,surface_ms,p95_surface_ms,frame_ms,p95_frame_ms,paired_mae_rgb8
        } else {
            $summary | Format-Table scene,mode,lights,direct_ms,p95_direct_ms,frame_ms,mae_rgb8
        }
    }
    return
}
if ($RestirDi) {
    $cases = @{
        'phase11-sponza' = @('main', 'pbr-studio', 'color-room')
        'phase11-level1' = @('level1')
        'phase11-level2' = @('level2','leeds-night')
    }
    $preset = $null
    $summary = foreach ($run in $modes) {
        if ($run.EndsWith('fallback')) { continue }
        foreach ($id in $cases[$run]) {
            $folder = Join-Path $outputDirectory "$run/$id"
            $rows = Import-Csv -LiteralPath (Join-Path $folder 'frames.csv')
            $images = Import-Csv -LiteralPath (Join-Path $folder 'images.csv')
            $settings = @($rows | Select-Object candidates,max_history,neighbors,radius,gain,sky_gain,probes,rays,min_candidates,correction,recovery -Unique)
            if ($settings.Count -ne 1) { throw "GI parameters changed during $id" }
            $key = $settings[0] | ConvertTo-Json -Compress
            if ($null -eq $preset) { $preset = $key }
            if ($key -ne $preset) { throw "GI parameters changed across scenes at $id" }
            foreach ($mode in 'legacy','restir','restir2-fixed','restir2') {
                $samples = @($rows | Where-Object mode -eq $mode)
                if ($samples.Count -ne 80) { throw "Missing $id $mode samples" }
                $first = $samples[0]
                $adaptive = [int]($mode -ne 'restir2-fixed')
                if (@($samples | Where-Object { [int]$_.adaptive -ne $adaptive }).Count) { throw "Wrong sampling budget in $id $mode" }
                $stats = [ordered]@{ scene=$id; mode=$mode; active=$first.active; lights=$first.emitters; bytes=$first.restir_bytes }
                foreach ($metric in 'gi_ms','emitters_ms','frame_ms','tlas_ms','reflections_ms') {
                    [double[]]$values = $samples.$metric
                    [array]::Sort($values)
                    $stats[$metric] = ($values[39]+$values[40])/2
                    $stats["p95_$metric"] = $values[75]
                }
                $stats['motion_emitters_ms'] = $null
                $stats['motion_p95_emitters_ms'] = $null
                if ($id -eq 'leeds-night') {
                    $motion = @(Import-Csv -LiteralPath (Join-Path $folder "$mode-motion.csv"))
                    if ($motion.Count -ne 48) { throw "Missing $mode motion samples" }
                    [double[]]$moving = $motion.emitters_ms
                    [array]::Sort($moving)
                    $stats['motion_emitters_ms'] = ($moving[23]+$moving[24])/2
                    $stats['motion_p95_emitters_ms'] = $moving[45]
                }
                foreach ($view in 'lit','gi') {
                    $image = @($images | Where-Object { $_.mode -eq $mode -and $_.view -eq $view })
                    if ($image.Count -ne 1) { throw "Missing $id $mode $view images" }
                    $stats["mean_$view"] = $image[0].mean_rgb8
                    $stats["mae_$view"] = $image[0].mae_rgb8
                }
                [pscustomobject]$stats
            }
        }
    }
    if ($summary) {
        $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "summary-$Scene.csv") -NoTypeInformation -Encoding utf8
        $summary | Format-Table scene,mode,active,lights,gi_ms,emitters_ms,frame_ms,mae_gi
    }
    return
}
if ($RtgiCache) {
    $cases = @{
        'phase111-sponza' = @('main', 'aisle', 'pbr-studio', 'color-room')
        'phase111-level1' = @('level1', 'corner')
        'phase111-level2' = @('level2', 'leeds-night')
    }
    $preset = $null
    $summary = foreach ($run in $modes) {
        if ($run.EndsWith('fallback')) { continue }
        foreach ($id in $cases[$run]) {
            $folder = Join-Path $outputDirectory "$run/$id"
            $fixed = Import-Csv -LiteralPath (Join-Path $folder 'frames.csv')
            $settings = @($fixed | Select-Object width,height,spp,gain,sky_gain,strength,budget,rays_per_probe,feedback -Unique)
            if ($settings.Count -ne 1) { throw "GI parameters changed during $id" }
            $json = $settings[0] | ConvertTo-Json -Compress
            if ($null -eq $preset) { $preset = $json }
            if ($preset -ne $json) { throw "GI parameters differ across scenes in $id" }
            $windows = @{ fixed = $fixed }
            $images = Import-Csv -LiteralPath (Join-Path $folder 'images.csv')
            if ($id -in 'level1','level2') {
                $windows.ride = Import-Csv -LiteralPath (Join-Path $folder 'ride.csv')
                $pairs = Import-Csv -LiteralPath (Join-Path $folder 'ride-delta.csv')
                $settledPairs = Import-Csv -LiteralPath (Join-Path $folder 'ride-settled.csv')
                if (@(Import-Csv -LiteralPath (Join-Path $folder 'motion.csv')).Count -ne 60) {
                    throw "Missing live gameplay in $id"
                }
            }
            foreach ($window in $windows.Keys) {
                $expected = if ($window -eq 'ride') { 240 } else { 128 }
                foreach ($lane in 'guided-rtgi','cached-rtgi') {
                    $samples = @($windows[$window] | Where-Object { $_.mode -eq $lane })
                    if ($samples.Count -ne $expected) { throw "Incomplete $id $lane $window comparison" }
                    $stats = [ordered]@{ scene=$id; window=$window; mode=$lane; samples=$samples.Count }
                    foreach ($key in 'gi_ms','cache_ms','trace_ms','frame_ms','tlas_ms') {
                        [double[]] $values = $samples.$key
                        [array]::Sort($values)
                        $stats[$key] = [math]::Round(($values[$expected/2 - 1] + $values[$expected/2]) / 2, 3)
                        $stats["p95_$key"] = [math]::Round($values[[math]::Ceiling($expected*.95) - 1], 3)
                    }
                    # Report consecutive frames separately from matching
                    # poses on a return trip. Only the latter includes motion.
                    $stats['cache_mib'] = $stats['peak_rays'] = $null
                    $stats['gi_mae'] = $stats['gi_delta16_p99'] = $null
                    $stats['lit_drift17'] = $stats['settled_drift17'] = $null
                    $stats['ride_mae'] = $stats['ride_settled_mae'] = $null
                    if ($window -eq 'fixed') {
                        $gi = @($images | Where-Object { $_.view -eq 'gi' -and $_.mode -eq $lane })
                        if ($gi.Count -ne 1 -or -not $gi[0].delta16_p99) { throw "Missing GI frames for $id $lane" }
                        $stats['gi_mae'] = [double]$gi[0].mae_rgb8
                        $stats['gi_delta16_p99'] = [double]$gi[0].delta16_p99
                        $lit = @($images | Where-Object { $_.view -eq 'lit' -and $_.mode -eq $lane })
                        if ($lit.Count -ne 1) { throw "Missing lit frames for $id $lane" }
                        $stats['lit_drift17'] = [double]$lit[0].drift17_rgb8
                        if ($id -eq 'corner') {
                            $stable = @($images | Where-Object { $_.view -eq 'settled' -and $_.mode -eq $lane })
                            if ($stable.Count -ne 1) { throw "Missing settled frames for $id $lane" }
                            $stats['settled_drift17'] = [double]$stable[0].drift17_rgb8
                        }
                        $stats['cache_mib'] = [math]::Round(($samples | Measure-Object cache_bytes -Maximum).Maximum / 1MB, 3)
                        $stats['peak_rays'] = ($samples | Measure-Object rays -Maximum).Maximum
                    } else {
                        $motion = @($pairs | Where-Object { $_.mode -eq $lane })
                        $steady = @($settledPairs | Where-Object { $_.mode -eq $lane })
                        if ($motion.Count -ne 15 -or $steady.Count -ne 15 -or
                            ($motion.pose -join ',') -ne ($steady.pose -join ',')) {
                            throw "Incomplete matching replay images for $id $lane"
                        }
                        $stats['ride_mae'] = [math]::Round(($motion | Measure-Object mae_rgb8 -Average).Average, 6)
                        $stats['ride_settled_mae'] = [math]::Round(($steady | Measure-Object mae_rgb8 -Average).Average, 6)
                    }
                    [pscustomobject] $stats
                }
            }
        }
    }
    if ($summary) {
        $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "summary-$Scene.csv") -NoTypeInformation -Encoding utf8
        $summary | Format-Table scene,window,mode,gi_ms,p95_gi_ms,cache_ms,trace_ms,frame_ms,tlas_ms
    }
    return
}
if ($HybridStability) {
    # ABBA + BAAB, with 120 frames per technique in each of the four pairs.
    $hybridRounds = 4
    $framesPerStage = $hybridRounds * 120
    # Include only lanes from this invocation. A chart-only run must not read stale captures.
    $profiles = @{}
    $summary = foreach ($mode in $modes) {
        if ($mode -in 'hybrid-chart','hybrid-fallback') { continue }
        $ids = switch ($mode) {
            'hybrid-sponza' { 'main','pbr-studio','color-room','color-floor' }
            'hybrid-court' { 'level1-court' }
            default { $mode.Substring(7) }
        }
        foreach ($id in $ids) {
            $folder = Join-Path $outputDirectory "$mode/$id"
            $samples = Import-Csv -LiteralPath (Join-Path $folder 'timings.csv')
            $static = Import-Csv -LiteralPath (Join-Path $folder 'static.csv')
            $motion = Import-Csv -LiteralPath (Join-Path $folder 'motion.csv')
            $settings = Import-Csv -LiteralPath (Join-Path $folder 'settings.csv')
            $memory = Import-Csv -LiteralPath (Join-Path $folder 'memory.csv')
            if ($memory.Count -ne 4*$hybridRounds -or $samples.Count -ne 4*$framesPerStage -or
                $static.Count -ne 5 -or $motion.Count -ne 60 -or $settings.Count -ne 2) {
                throw "Incomplete Hybrid comparison for $id"
            }
            foreach ($technique in 'ggx','stabilized') {
                $profile = $settings | Where-Object mode -eq $technique | ConvertTo-Json -Compress
                if (-not $profile -or ($profiles.ContainsKey($technique) -and $profiles[$technique] -ne $profile)) {
                    throw "Inconsistent $technique profile in $id"
                }
                $profiles[$technique] = $profile
                foreach ($stage in 'static','motion') {
                    $rows = @($samples | Where-Object { $_.mode -eq $technique -and $_.stage -eq $stage })
                    if ($rows.Count -ne $framesPerStage) { throw "Incorrect $stage sample count for $id/$technique" }
                    $result = [ordered]@{ scene=$id; mode=$technique; stage=$stage; frames=$rows.Count }
                    $heaps = @($memory | Where-Object { $_.mode -eq $technique -and $_.stage -eq $stage })
                    if ($heaps.Count -ne $hybridRounds) { throw "Missing $stage memory data for $id/$technique" }
                    foreach ($field in 'filter_bytes','local_allocated','local_reserved') {
                        $result["max_$field"] = ($heaps | Measure-Object -Property $field -Maximum).Maximum
                    }
                    foreach ($field in 'reflection_ms','frame_ms','filter_ms','trace_ms','ssr_ms','as_ms') {
                        [double[]] $values = $rows | ForEach-Object { [double]$_.$field }
                        [array]::Sort($values)
                        $n = $values.Count
                        $result["median_$field"] = [math]::Round(($values[$n/2-1]+$values[$n/2])/2,5)
                        $result["p95_$field"] = $values[[math]::Ceiling(.95*$n)-1]
                    }
                    foreach ($view in 'lit','combined') {
                        $data = if ($stage -eq 'static') { $static } else { $motion }
                        $metric = if ($stage -eq 'static') { 'adjacent_mae' } else { 'mae_rgb8' }
                        $subset = @($data | Where-Object { $_.mode -eq $technique -and $_.view -eq $view })
                        if ($subset.Count -ne $(if ($stage -eq 'static') { 1 } else { 15 })) {
                            throw "Incomplete $stage $view image comparison for $id/$technique"
                        }
                        $result["${view}_mae"] = ($subset | Measure-Object -Property $metric -Average).Average
                        foreach ($threshold in 64,128) {
                            $field = "flashes${threshold}_per_frame"
                            $result["${view}_$field"] = if ($stage -eq 'static') { $subset[0].$field } else { $null }
                        }
                    }
                    [pscustomobject]$result
                }
            }
        }
    }
    if ($summary) {
        $summary | Export-Csv -LiteralPath (Join-Path $outputDirectory "hybrid-$Scene-summary.csv") -NoTypeInformation -Encoding utf8
        $summary | Format-Table scene,mode,stage,median_reflection_ms,p95_reflection_ms,median_frame_ms,lit_mae,combined_mae -AutoSize
    }
    return
}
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
            $expected = if ($run -eq 'phase111-fallback') { 1 } elseif ($Phase114) { 2 } elseif ($Phase111) { 3 }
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
    if ($Phase114 -and $Scene -ne 'fallback') {
        # Compare the GI controls, leaving authored lights, exposure and camera per scene.
        $shared = @('gi_strength','sky_strength','trace_width','trace_height','samples','ray_budget',
                    'sun_shadows','max_distance','bias','clamp','history_weight','variance_strength',
                    'sample_emitters','emitter_candidates','emitter_rate','skin_occlusion','skin_bounce',
                    'pose_response','adaptive','stable_rate','noise_threshold')
        $reference = $null
        $stability = foreach ($run in $modes) {
            if ($run.EndsWith('fallback')) { continue }
            foreach ($id in $cases[$run]) {
                $folder = Join-Path $outputDirectory "$run/$id"
                $poses = @(Import-Csv -LiteralPath (Join-Path $folder 'poses.csv'))
                if (-not $reference) { $reference = $poses[0] }
                foreach ($key in $shared) {
                    if (-not $reference.$key -or $poses[0].$key -ne $reference.$key -or $poses[1].$key -ne $reference.$key) {
                        throw "Inconsistent RTGI control $key in $folder"
                    }
                }
                $pair = @(Import-Csv -LiteralPath (Join-Path $folder 'comparison.csv'))
                $work = @(Import-Csv -LiteralPath (Join-Path $folder 'work.csv'))
                $views = @('lit','indirect')
                if ($id -eq 'level1' -and $pair.view -contains 'no-reflections') { $views += 'no-reflections' }
                if ($pair.Count -ne (2 * $views.Count) -or $work.Count -ne 4) { throw "Missing guided RTGI data in $folder" }
                $timings = @($summary | Where-Object { $_.scene -eq "$run/$id" })
                $delta = $timings[1].gi_ms - $timings[0].gi_ms
                if ($delta -gt .5) { Write-Warning "$id guided RTGI exceeded the +0.50 ms median target" }
                foreach ($view in $views) {
                    $a,$b = @($pair | Where-Object { $_.view -eq $view })
                    if ($a.mode -ne 'unified-rtgi' -or $b.mode -ne 'guided-rtgi' -or
                        $a.frames -ne 18 -or $b.frames -ne 18) { throw "Invalid RTGI frame pair for $id $view" }
                    $reduction = if ([double]$a.mae_rgb8 -gt 0) {
                        100 * (1 - [double]$b.mae_rgb8 / [double]$a.mae_rgb8)
                    }
                    if ($view -eq 'indirect' -and $null -ne $reduction -and $reduction -lt 25) {
                        Write-Warning "$id indirect frame difference dropped by less than the 25% target"
                    }
                    [pscustomobject]@{
                        scene = $id; view = $view; before_mae = $a.mae_rgb8; after_mae = $b.mae_rgb8
                        reduction_percent = $reduction
                        before_mean = $a.mean_rgb8; after_mean = $b.mean_rgb8; delta_gi_ms = $delta
                        before_drift = $a.drift17_rgb8; after_drift = $b.drift17_rgb8
                        reused = ($work | Measure-Object -Property reused -Average).Average
                        primary = ($work | Measure-Object -Property primary -Average).Average
                        extra = ($work | Measure-Object -Property emitter -Average).Average
                        skinned_draws = $b.skins; emitters = $b.emitters
                    }
                }
            }
        }
        $stability | Export-Csv -LiteralPath (Join-Path $outputDirectory "stability-$Scene.csv") -NoTypeInformation -Encoding utf8
        $stability | Format-Table scene, view, before_mae, after_mae, reduction_percent, delta_gi_ms
        $ride = foreach ($level in 'level1','level2') {
            if ($modes -notcontains "phase111-$level") { continue }
            $folder = Join-Path $outputDirectory "phase111-$level/$level"
            $samples = Import-Csv -LiteralPath (Join-Path $folder 'ride.csv')
            $pairs = Import-Csv -LiteralPath (Join-Path $folder 'ride-delta.csv')
            foreach ($mode in 'unified-rtgi','guided-rtgi') {
                $run = @($samples | Where-Object { $_.mode -eq $mode })
                $poses = @($pairs | Where-Object { $_.mode -eq $mode })
                if ($run.Count -ne 240 -or $poses.Count -ne 15) { throw "Incomplete RTGI ride in $folder" }
                $stats = [ordered]@{ scene = $level; mode = $mode; frames = $run.Count
                    matched_mae = ($poses | Measure-Object -Property mae_rgb8 -Average).Average }
                foreach ($key in 'frame_ms','rtgi_ms','trace_ms','temporal_ms','spatial_ms','composite_ms',
                                 'as_ms','skinning_ms','reflections_ms','tlas_ms','skin_blas_ms') {
                    [double[]] $values = $run.$key
                    [Array]::Sort($values)
                    $stats[$key] = ($values[119] + $values[120]) / 2
                    $stats["p95_$key"] = $values[227]
                }
                if ($mode -eq 'unified-rtgi') { $classic = $stats.rtgi_ms }
                elseif ($stats.rtgi_ms - $classic -gt .5) { Write-Warning "$level riding exceeded the +0.50 ms median target" }
                [pscustomobject] $stats
            }
        }
        if ($ride) {
            $ride | Export-Csv -LiteralPath (Join-Path $outputDirectory "ride-$Scene.csv") -NoTypeInformation -Encoding utf8
            $ride | Format-Table scene, mode, matched_mae, rtgi_ms, p95_rtgi_ms, frame_ms, p95_frame_ms
        }
    }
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
