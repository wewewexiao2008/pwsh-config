# nvim-agentic: the shared LazyVim + agentic config from the dotfile repo (`nvim/`),
# linked to %LOCALAPPDATA%\nvim-agentic by chezmoi. While it is being tried out it runs
# next to the old LazyVim: `nvim` / `vi` / `vim` are unchanged.
#
#   nva [args]          terminal Neovim with nvim-agentic (Scoop Neovim 0.12)
#   e [file[:line]]     open in the running nvim-agentic Neovide, or start one

$script:AgenticNvim = Join-Path $HOME 'scoop\apps\neovim\current\bin\nvim.exe'
$script:AgenticNeovide = Join-Path $HOME 'scoop\apps\neovide\current\neovide.exe'
$script:AgenticPipe = '\\.\pipe\nvim-agentic-neovide'
$script:AgenticBinDir = Join-Path $env:LOCALAPPDATA 'nvim-agentic-bin'
$script:AgenticVisual = Join-Path $script:AgenticBinDir 'neovide-visual.exe'

if (-not $env:VSCODE_PID -and $env:TERM_PROGRAM -ne 'vscode') {
    if (-not $env:VISUAL -and (Test-Path -LiteralPath $script:AgenticVisual)) {
        $env:VISUAL = $script:AgenticVisual
        # $VISUAL is for omp (Ctrl+G / Alt+G). Git reads it too, and commit messages stay in the
        # terminal: GIT_EDITOR wins over VISUAL and is run by Git's sh.
        if (-not $env:GIT_EDITOR) {
            $env:GIT_EDITOR = "NVIM_APPNAME=nvim-agentic '$($script:AgenticNvim.Replace('\', '/'))'"
        }
    }
    if ($env:WEZTERM_PANE -or $env:HERDR_ENV -or $env:HERDR_PANE_ID -or
        $env:TERM_PROGRAM -eq 'WezTerm' -or $env:TERM_PROGRAM -eq 'herdr') {
        if (-not $env:PI_LINK_SCHEME) { $env:PI_LINK_SCHEME = 'ompfile' }
        if (-not $env:PI_LINK_HOST)   { $env:PI_LINK_HOST   = 'localhost' }
    }
}

function script:Invoke-WithAgenticAppName([scriptblock]$Block) {
    $previous = $env:NVIM_APPNAME
    try {
        $env:NVIM_APPNAME = 'nvim-agentic'
        & $Block
    } finally {
        if ($null -ne $previous) { $env:NVIM_APPNAME = $previous } else { Remove-Item Env:NVIM_APPNAME -ErrorAction SilentlyContinue }
    }
}

function nva {
    $nvimArgs = $args # `$args` inside the script block below would be the block's own (empty) list
    Invoke-WithAgenticAppName { & $script:AgenticNvim @nvimArgs }
}

function e {
    $file = $null
    $line = 0
    if ($args.Count -gt 0) {
        $target = $args -join ' '
        # `path:42` or `path:42:7`; a lone drive letter (`C:`) is not a line suffix.
        if ($target -match '^(.+?):(\d+)(?::\d+)?$' -and $Matches[1] -notmatch '^[A-Za-z]$') {
            $target = $Matches[1]
            $line = [int]$Matches[2]
        }
        $file = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($target)
    }

    # --headless: on Windows the client only writes --remote-expr results to a captured stdout when headless.
    $alive = (& $script:AgenticNvim --clean --headless --server $script:AgenticPipe --remote-expr '1' 2>$null) -eq '1'
    if ($alive) {
        $expr = if ($file) {
            "v:lua.require'agentic.remote'.open('$($file.Replace("'", "''"))', $line)"
        } else {
            "execute('silent! NeovideFocus')"
        }
        & $script:AgenticNvim --clean --headless --server $script:AgenticPipe --remote-expr $expr | Out-Null
        return
    }

    # Files must be Neovide's own arguments: Neovide appends `--embed -p` to the Neovim
    # arguments, and files placed after `--` end up loaded but not shown.
    $neovideArgs = @('--neovim-bin', $script:AgenticNvim)
    if ($file) { $neovideArgs += $file }
    $neovideArgs += @('--', '--listen', $script:AgenticPipe)
    if ($line -gt 0) { $neovideArgs += "+$line" }
    $argLine = ($neovideArgs | ForEach-Object { '"' + $_ + '"' }) -join ' '
    Invoke-WithAgenticAppName {
        Start-Process -FilePath $script:AgenticNeovide -ArgumentList $argLine -WorkingDirectory (Get-Location).ProviderPath
    }
}
