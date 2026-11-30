param([string] $Directory)
$ErrorActionPreference = 'Stop'
if (-not $Directory) { $Directory = Join-Path $PSScriptRoot '../../Intermediate/Diagnostics/rendering-performance' }
$frames = Import-Csv -LiteralPath (Join-Path $Directory 'frames.csv')
$passes = Import-Csv -LiteralPath (Join-Path $Directory 'passes.csv')
$blocks = Import-Csv -LiteralPath (Join-Path $Directory 'summary.csv')
if ($frames.Count -ne 3600 -or $blocks.Count -ne 30) { throw 'Expected all 3600 measured frames and 30 completed blocks.' }
$conditions = @($frames | Group-Object scenario,width,height,lights,path,msaa | ForEach-Object {
    $first = $_.Group[0]
    $values = @($_.Group | ForEach-Object { [double] $_.gpu_ms } | Sort-Object)
    $matching = @($blocks | Where-Object { $_.scenario -eq $first.scenario -and $_.width -eq $first.width -and $_.height -eq $first.height -and $_.path -eq $first.path -and $_.msaa -eq $first.msaa })
    $blockMeans = @($matching | ForEach-Object { [double] $_.mean_ms })
    [pscustomobject]@{
        scenario = $first.scenario; width = [int] $first.width; height = [int] $first.height
        lights = [int] $first.lights; path = $first.path; msaa = [int] $first.msaa
        mean_ms = ($values | Measure-Object -Average).Average
        p95_ms = $values[[int][Math]::Ceiling($values.Count * .95) - 1]
        samples = $values.Count; block_mean_min_ms = ($blockMeans | Measure-Object -Minimum).Minimum
        block_mean_max_ms = ($blockMeans | Measure-Object -Maximum).Maximum
        active_rt_mib = [double] $first.active_rt_mib; device = $matching[0].device
    }
})
$categories = @($passes | Group-Object scenario,width,height,lights,path,msaa,category | ForEach-Object {
    $first = $_.Group[0]
    $sums = @($_.Group | Group-Object block | ForEach-Object { ($_.Group | ForEach-Object { [double] $_.mean_ms } | Measure-Object -Sum).Sum })
    [pscustomobject]@{
        scenario = $first.scenario; width = [int] $first.width; height = [int] $first.height
        path = $first.path; msaa = [int] $first.msaa; category = $first.category
        mean_ms = ($sums | Measure-Object -Average).Average
    }
})
$comparisons = @($conditions | Group-Object scenario,width,height | ForEach-Object {
    $forward = $_.Group | Where-Object { $_.path -eq 'Forward' -and $_.msaa -eq 1 }
    $deferred = $_.Group | Where-Object { $_.path -eq 'Deferred' -and $_.msaa -eq 1 }
    [pscustomobject]@{
        scenario = $forward.scenario; width = $forward.width; height = $forward.height
        forward_ms = $forward.mean_ms; deferred_ms = $deferred.mean_ms
        deferred_vs_forward_percent = ($deferred.mean_ms / $forward.mean_ms - 1) * 100
    }
})
$conditions | Export-Csv -LiteralPath (Join-Path $Directory 'conditions.csv') -NoTypeInformation -Encoding utf8
$categories | Export-Csv -LiteralPath (Join-Path $Directory 'categories.csv') -NoTypeInformation -Encoding utf8
$comparisons | Export-Csv -LiteralPath (Join-Path $Directory 'comparisons.csv') -NoTypeInformation -Encoding utf8
[pscustomobject]@{conditions=$conditions; categories=$categories; comparisons=$comparisons} |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $Directory 'analysis.json') -Encoding utf8
$comparisons | Format-Table -AutoSize
