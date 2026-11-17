[CmdletBinding()]
param(
    [string]$PaneId
)

$ErrorActionPreference = 'Stop'
$herdr = $env:HERDR_BIN_PATH
if ([string]::IsNullOrWhiteSpace($herdr)) { $herdr = 'herdr' }

$layoutArgs = if ($PaneId) { @('pane', 'layout', '--pane', $PaneId) } else { @('pane', 'layout', '--current') }
$raw = & $herdr @layoutArgs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$layout = ($raw | ConvertFrom-Json).result.layout
if (-not $layout) { exit 0 }

$panes = @($layout.panes)
$splits = @($layout.splits)
if ($panes.Count -le 1 -or $splits.Count -eq 0) { exit 0 }

function Get-SplitDepth([string]$id) {
    if ($id -match '^split_(\d+)_') { return [int]$Matches[1] }
    return 0
}

# Deepest splits first: ancestor resizes preserve the ratios already set below them.
$orderedSplits = $splits | Sort-Object -Property @{ Expression = { Get-SplitDepth $_.id } } -Descending
$invariant = [Globalization.CultureInfo]::InvariantCulture

foreach ($split in $orderedSplits) {
    $rect = $split.rect
    $direction = [string]$split.direction
    $ratio = [double]$split.ratio

    # Only panes inside this split's rectangle belong to its two children.
    $left = [double]$rect.x
    $top = [double]$rect.y
    $rightEdge = $left + [double]$rect.width
    $bottomEdge = $top + [double]$rect.height
    $localPanes = @($panes | Where-Object {
        $cx = [double]$_.rect.x + [double]$_.rect.width / 2
        $cy = [double]$_.rect.y + [double]$_.rect.height / 2
        $cx -ge $left -and $cx -lt $rightEdge -and $cy -ge $top -and $cy -lt $bottomEdge
    })

    if ($direction -eq 'right') {
        $divider = $left + [double]$rect.width * $ratio
        $first = @($localPanes | Where-Object { ([double]$_.rect.x + [double]$_.rect.width / 2) -lt $divider })
        $second = @($localPanes | Where-Object { ([double]$_.rect.x + [double]$_.rect.width / 2) -ge $divider })
        $growDirection = 'right'
        $shrinkDirection = 'left'
    } elseif ($direction -eq 'down') {
        $divider = $top + [double]$rect.height * $ratio
        $first = @($localPanes | Where-Object { ([double]$_.rect.y + [double]$_.rect.height / 2) -lt $divider })
        $second = @($localPanes | Where-Object { ([double]$_.rect.y + [double]$_.rect.height / 2) -ge $divider })
        $growDirection = 'down'
        $shrinkDirection = 'up'
    } else {
        continue
    }

    if ($first.Count -eq 0 -or $second.Count -eq 0) { continue }

    # Equal leaf area: split in proportion to the number of panes on each side.
    $target = $first.Count / ($first.Count + $second.Count)
    if ([math]::Abs($target - $ratio) -lt 0.0001) { continue }

    if ($target -gt $ratio) {
        $pane = if ($direction -eq 'right') {
            $first | Sort-Object -Property @{ Expression = { [double]$_.rect.x + [double]$_.rect.width } } -Descending | Select-Object -First 1
        } else {
            $first | Sort-Object -Property @{ Expression = { [double]$_.rect.y + [double]$_.rect.height } } -Descending | Select-Object -First 1
        }
        $resizeDirection = $growDirection
        $amount = $target - $ratio
    } else {
        $pane = if ($direction -eq 'right') {
            $second | Sort-Object -Property @{ Expression = { [double]$_.rect.x } } | Select-Object -First 1
        } else {
            $second | Sort-Object -Property @{ Expression = { [double]$_.rect.y } } | Select-Object -First 1
        }
        $resizeDirection = $shrinkDirection
        $amount = $ratio - $target
    }

    if (-not $pane) { continue }

    $amountText = $amount.ToString('0.######', $invariant)
    & $herdr pane resize --pane $pane.pane_id --direction $resizeDirection --amount $amountText | Out-Null
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
