param([string] $Destination)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$projectRoot = Join-Path $repoRoot 'Projects/Bikers'
$manifestPath = Join-Path $projectRoot 'Bikers.steerproj'
if (-not $Destination) { $Destination = Join-Path $repoRoot 'Intermediate/Packages/Bikers' }
$outputRoot = [IO.Path]::GetFullPath($Destination).TrimEnd('\', '/')
if (Test-Path -LiteralPath $outputRoot) {
    throw "Package destination already exists: $outputRoot. Choose a new directory; existing files will not be deleted or overwritten."
}

$sourceDirectories = @('Assets', 'Source/Projects/Bikers')
$sourceFiles = @(
    'gamecontrollerdb.txt',
    'Source/Runtime/Scene/level1.cpp', 'Source/Runtime/Scene/level1.hpp',
    'Source/Runtime/Scene/TestScene.cpp', 'Source/Runtime/Scene/TestScene.hpp',
    'Source/Runtime/Physics/bikeController.cpp', 'Source/Runtime/Physics/bikeController.hpp',
    'Source/Runtime/UI/GameUi.cpp', 'Source/Runtime/UI/GameUi.hpp'
)
foreach ($relative in $sourceDirectories) {
    $source = [IO.Path]::GetFullPath((Join-Path $repoRoot $relative)).TrimEnd('\', '/')
    if (-not (Test-Path -LiteralPath $source -PathType Container)) {
        throw "Required project directory is missing: $source. Finish creating the Bikers module before packaging."
    }
    if ($outputRoot.Equals($source, [StringComparison]::OrdinalIgnoreCase) -or
        $outputRoot.StartsWith($source + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Package destination must be outside copied source directories: $outputRoot"
    }
}
foreach ($relative in ($sourceFiles + @('Projects/Bikers/Bikers.steerproj', 'Projects/Bikers/README.md'))) {
    $source = Join-Path $repoRoot $relative
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Required project file is missing: $source" }
}
if (-not (Test-Path -LiteralPath (Join-Path $repoRoot 'Assets/Shaders') -PathType Container)) {
    throw 'The project Assets directory must contain Shaders.'
}

$manifest = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
if ($manifest.contentModule -cne 'bikers' -or $manifest.schemaVersion -notin @(1, 2)) {
    throw 'Bikers.steerproj must describe a supported bikers project.'
}
if ($manifest.schemaVersion -eq 1) {
    $snapshot = if ($manifest.PSObject.Properties['sceneSnapshot']) { $manifest.sceneSnapshot } else { 'Scenes/Main.snapshot.json' }
    $scenes = @([pscustomobject]@{ kind = 'snapshot'; path = $snapshot })
} else {
    $scenes = $manifest.scenes
    if ($manifest.PSObject.Properties['sceneSnapshot'] -or $scenes -isnot [array] -or
        $scenes.Count -eq 0 -or $scenes.id -cnotcontains $manifest.startupScene) {
        throw 'Bikers.steerproj must list its startup scene.'
    }
}

$sceneFiles = @{}
foreach ($scene in $scenes) {
    $relative = [string]$scene.path
    $kind = if ($scene.PSObject.Properties['kind']) { $scene.kind } else { 'document' }
    $pattern = if ($kind -ceq 'snapshot') { '^Scenes/[^/\\:]+\.snapshot\.json$' } else { '^Scenes/[^/\\:]+\.scene\.json$' }
    if ($kind -cnotin @('snapshot', 'document') -or $relative -cnotmatch $pattern) {
        throw "Expected a snapshot or document inside the Bikers Scenes directory: $relative"
    }
    if ($sceneFiles.ContainsKey($relative)) { throw "Duplicate scene file: $relative" }
    $source = Join-Path $projectRoot $relative
    if ($kind -ceq 'snapshot' -and -not (Test-Path -LiteralPath $source)) { continue }
    if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing scene file: $source" }
    $sceneFiles[$relative] = $source
    if ($kind -ceq 'document') {
        # Stop before copying the package if Git LFS only checked out a pointer.
        $document = Get-Content -LiteralPath $source -Raw -Encoding UTF8 | ConvertFrom-Json
        foreach ($model in $document.models) {
            $asset = [string]$model.asset
            if ($asset -cnotmatch '^Assets/[^:\\]+$' -or $asset.Split('/') -contains '..') {
                throw "Invalid scene model path: $asset"
            }
            $modelPath = Join-Path $repoRoot $asset
            if (-not (Test-Path -LiteralPath $modelPath -PathType Leaf)) { throw "Missing scene model: $modelPath" }
            $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($modelPath))
            try {
                if ($reader.BaseStream.Length -lt 12 -or $reader.ReadUInt32() -ne 0x46546C67 -or
                    $reader.ReadUInt32() -ne 2 -or $reader.ReadUInt32() -ne $reader.BaseStream.Length) {
                    throw "Invalid GLB file: $modelPath. Run git lfs pull before packaging."
                }
            } finally { $reader.Dispose() }
        }
    }
}

# All inputs are validated before any package files are created. A copy failure
# deliberately leaves its new destination for inspection rather than deleting it.
New-Item -ItemType Directory -Path $outputRoot | Out-Null
foreach ($relative in $sourceDirectories) {
    $target = Join-Path $outputRoot $relative
    $parent = Split-Path -Parent $target
    New-Item -ItemType Directory -Force -Path $parent | Out-Null
    Copy-Item -LiteralPath (Join-Path $repoRoot $relative) -Destination $target -Recurse
}
foreach ($relative in $sourceFiles) {
    $target = Join-Path $outputRoot $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath (Join-Path $repoRoot $relative) -Destination $target
}
Copy-Item -LiteralPath (Join-Path $projectRoot 'README.md') -Destination (Join-Path $outputRoot 'README.md')
foreach ($relative in $sceneFiles.Keys) {
    $target = Join-Path $outputRoot $relative
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath $sceneFiles[$relative] -Destination $target
}
$manifest.assetRoot = 'Assets'
$json = $manifest | ConvertTo-Json -Depth 16
[IO.File]::WriteAllText((Join-Path $outputRoot 'Bikers.steerproj'), $json + [Environment]::NewLine, [Text.UTF8Encoding]::new($false))
Write-Host "Packaged Bikers resources and source: $outputRoot"
Write-Host "Open $(Join-Path $outputRoot 'Bikers.steerproj') with the current Editor."
Write-Host 'The bikers content module is compiled into Editor/Demo; this package is not a hot-loadable DLL.'
