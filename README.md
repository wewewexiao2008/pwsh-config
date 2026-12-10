# pwsh-config
Personal PowerShell-centered terminal configuration for Windows.

## Structure
- `powershell/Microsoft.PowerShell_profile.ps1` - PowerShell profile
- `wezterm/` - WezTerm configuration (`wezterm.lua` + `config/` + `events/`)
- `herdr/config.toml` and `herdr/equalize-layout.c` - Windows herdr keys/theme and native pane-equalize helper (deployed to `%AppData%/herdr`)
- `omp/agent/` - OMP `config.yml`, `models.yml`, Codez key helper, and the Terra Fast hook
- `claude/` - Claude Code global settings (non-secret) + statusline script
- `omniroute/` - OmniRoute deploy notes + provider manifest (no API keys)
- `nvim/` - Neovim configuration (LazyVim)
- `yazi/config/` - Yazi configuration, plugins, and flavors
- `scripts/bootstrap.ps1` - installs dependencies and links live paths to this repo

## Bootstrap

Install Scoop (requires non-admin):

```powershell
Set-ExecutionPolicy -ExecutionPolicy RemoteSigned -Scope CurrentUser
Invoke-RestMethod -Uri https://get.scoop.sh | Invoke-Expression
```

Run from PowerShell:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
# in this directory
.\scripts\bootstrap.ps1
```

The bootstrap script installs `aria2` and enables Scoop multi-connection downloads, updates Scoop buckets, installs the required packages (including PowerShell 7 via `pwsh`, `zellij` from Scoop main, and `wezterm-nightly` from the Scoop `versions` bucket), then links:

- `~/Documents/WindowsPowerShell/Microsoft.PowerShell_profile.ps1`
- `~/Documents/PowerShell/Microsoft.PowerShell_profile.ps1` (PowerShell 7)
- `~/.config/wezterm` → `wezterm/` (modular config; removes legacy `~/.wezterm.lua` if it pointed at this repo)
- `%AppData%/herdr/config.toml` → `herdr/config.toml`, and compiles `herdr/equalize-layout.c` to `%AppData%/herdr/equalize-layout.exe` via `gcc` (session/log/sock stay unmanaged). File symlinks need Developer Mode or admin; otherwise bootstrap copies the file.
- `~/.omp/agent/{config.yml,models.yml,read-cc-switch-codex-key.py}` and `hooks/pre/terra-fast.ts` (sessions, DBs, and herdr-owned plugin files stay unmanaged). Same symlink-or-copy rule.
- installs the OMP plugin `omp-antigravity-acp-provider@0.3.6` when `omp` is on `PATH`, patches its Windows login detection, and seeds `~/.omp/agent/antigravity-acp-provider/config.json` with `permissions: yolo` when missing (see [OMP Antigravity provider](#omp-antigravity-provider))
- `~/.claude/settings.json` → `claude/settings.json`
- `~/.claude/statusline-command.sh` → `claude/statusline-command.sh`
- seeds `~/.omniroute/.env` from `omniroute/.env.example` only when missing; installs `omniroute` via npm if absent
- `%LocalAppData%/nvim`
- `%LocalAppData%/nvim-agentic` → `<github>/dotfile/nvim` via `chezmoi --source <github>/dotfile apply`, when the dotfile repo is cloned next to this one (needs Developer Mode for symlinks)
- `%AppData%/yazi/config`
- `%AppData%/Zellij/config/config.kdl`

back to this repository.

Tab opens fzf when a completion has several candidates. Without `fzf`, Tab keeps PSReadLine's normal completion.

If a package is already installed, bootstrap can:
- skip updates and print a reminder (default): `-InstalledPackageAction Prompt`
- force update all installed packages: `-InstalledPackageAction Update`
- force reinstall all installed packages: `-InstalledPackageAction Reinstall`

`extras` packages (`lazygit`, `neovide`) and `versions` package (`wezterm-nightly`) still use per-package Prompt / Update / Reinstall via `Ensure-ScoopPackage`.

Rust and Visual Studio Build Tools are optional because they are large downloads and the latter requires administrator access. Install them explicitly with `-InstallDevelopmentToolchain`.

Examples:
```powershell
E:\github\pwsh-config\scripts\bootstrap.ps1 -InstalledPackageAction Prompt
E:\github\pwsh-config\scripts\bootstrap.ps1 -InstalledPackageAction Update
E:\github\pwsh-config\scripts\bootstrap.ps1 -InstalledPackageAction Reinstall
E:\github\pwsh-config\scripts\bootstrap.ps1 -InstallDevelopmentToolchain
```

## OMP model routing

`default` uses Cursor Gemini 4 Carbon at `medium`; `advisor`, `memory`, and
`tiny` use it at `high`.
`plan` and `slow` use Codex GPT-6 Astra at `xhigh`; `task` and `smol` use Codex
GPT-6.1 Terra at `max`; `vision` uses Cursor Gemini 4 Argon at `high`; and
`commit` uses Zhipu GLM-5.3 Flash. Advisor is disabled.

The Anthropic model provider is enabled, but no Claude models are currently
assigned to roles or fallback chains.

`task` and `smol` fall back to Onliqiu Astra, Cursor Gemini 4 Carbon, then
DeepSeek Flash. `plan` falls back to Onliqiu Astra, Codez Astra, Codex Terra,
then DeepSeek Flash; `slow` falls back to Onliqiu Astra, then Codez Astra.
`default` falls back to Codex Astra, Onliqiu Astra, Codez Astra, Codex Terra,
then DeepSeek Flash. `tiny` falls back to DeepSeek Flash, then Zhipu GLM-5.3
Flash. The tested Onliqiu account rejected GPT-6.1 Terra, so only Astra is
configured there.

The Terra-only request hook pins `service_tier: priority`; the configured OpenAI
and Google family tiers are also `priority`. The config retains the Fireworks
priority preference.

Existing sessions do not switch their active model on reload; restart OMP and
start a new session to use the new default.

Cursor account selection is automatic. When more than one Cursor credential is
stored, disable the Free account if it rejects Gemini so requests use the paid
account.

The Windows Codez endpoint, model catalog, and CC Switch key helper remain
Windows-specific. Codez no longer has a forced Flex tier. Bootstrap archives the
previous managed `codez-flex-tier.ts` as
`~/.omp/agent/codez-flex-tier.<id>.bak`, outside extension discovery, before
installing the Terra hook. Restart existing OMP processes after deployment so
they unload the old extension and load the new hook.

The Onliqiu provider key is read from the user environment, not this repository.
A Bun command (installed by bootstrap) returns an empty credential when the
variable is missing instead of sending its name as the token. On Windows, enter
the key without echoing it to the terminal:

```powershell
$name = 'ONLIQIU_API_KEY'
$value = [System.Net.NetworkCredential]::new('', (Read-Host $name -AsSecureString)).Password
[Environment]::SetEnvironmentVariable($name, $value, 'User')
[Environment]::SetEnvironmentVariable($name, $value, 'Process')
Remove-Variable name, value
```

User environment variables are stored in the Windows user profile, not
encrypted by this repository. New OMP processes must inherit them; fully
restart the terminal if its parent process has an older environment. Other
authenticated providers use their existing OMP credentials.

## OMP Antigravity provider

Bootstrap installs the npm plugin `omp-antigravity-acp-provider`, pinned to
`0.3.6`. It serves Antigravity models through the `agy` CLI, which must be on
`PATH` and signed in (run `agy` once). No `/login` inside OMP is needed.

Restart OMP, then pick a model with `/model` or start with
`omp --model antigravity-acp-provider/gemini-4-hydrogen`. `/antigravity-acp
status` shows login and runtime state, `/antigravity-acp refresh` reloads the
model list, and `/usage` shows the Antigravity quota.

Bootstrap seeds `~/.omp/agent/antigravity-acp-provider/config.json` with
`"permissions": "yolo"` when missing (not symlinked, because the plugin
rewrites it atomically). OMP defaults `tools.approvalMode` to `yolo` without
writing it to `config.yml`, which the plugin's default `follow` mode otherwise
treats as `default` and prompts on every bridged OMP tool call. Run
`/antigravity-acp permissions follow` or `default` to re-enable prompts.

On Windows `agy` keeps its login in Credential Manager, which the plugin does not
check, so bootstrap patches `extension/auth-sync.ts` in the installed plugin.
`omp plugin upgrade` overwrites that patch; to move to another version, change
the pin in `scripts/bootstrap.ps1` and confirm the patch still applies.

OMP's built-in `antigravity-cli` provider does not work on Windows: `agy` needs
`nc` for its tool bridge, and Google answers OMP's default system prompt with
HTTP 429.

## Tools

<table>
  <thead>
    <tr>
      <th align="left">Tool</th>
      <th align="left">Purpose</th>
      <th align="left">Link</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td colspan="3" align="center"><strong>Shell / Navigation</strong></td>
    </tr>
    <tr>
      <td>zoxide</td>
      <td>Smarter <code>cd</code>, provides <code>z</code> and <code>zi</code>.</td>
      <td><a href="https://github.com/ajeetdsouza/zoxide">GitHub</a></td>
    </tr>
    <tr>
      <td>pixi</td>
      <td>Cross-platform package/workflow manager; PowerShell completion is loaded from profile.</td>
      <td><a href="https://github.com/prefix-dev/pixi">GitHub</a></td>
    </tr>
    <tr>
      <td>fzf</td>
      <td>Fuzzy finder for Tab completion, history, file insert, and directory jump.</td>
      <td><a href="https://github.com/junegunn/fzf">GitHub</a></td>
    </tr>
    <tr>
      <td>eza</td>
      <td>Modern <code>ls</code> replacement used by <code>l</code>, <code>ls</code>, <code>ll</code>, <code>la</code>, and <code>lt</code>.</td>
      <td><a href="https://github.com/eza-community/eza">GitHub</a></td>
    </tr>
    <tr>
      <td>PSReadLine</td>
      <td>Improved line editing, history search, and inline predictions for PowerShell.</td>
      <td><a href="https://github.com/PowerShell/PSReadLine">GitHub</a></td>
    </tr>
    <tr>
      <td colspan="3" align="center"><strong>Development Toolchains</strong></td>
    </tr>
    <tr>
      <td>rust</td>
      <td>Rust toolchain via <code>rustup</code>; provides <code>cargo</code>, <code>rustc</code>, and <code>rustup</code>.</td>
      <td><a href="https://rustup.rs/">rustup.rs</a></td>
    </tr>
    <tr>
      <td>uv</td>
      <td>Fast Python package manager and resolver.</td>
      <td><a href="https://github.com/astral-sh/uv">GitHub</a></td>
    </tr>
    <tr>
      <td>VS Build Tools 2022 (optional)</td>
      <td>C++ build tools via the Visual Studio installer; provides MSVC, Windows SDK, and CMake.</td>
      <td><a href="https://visualstudio.microsoft.com/visual-cpp-build-tools/">Microsoft</a></td>
    </tr>
    <tr>
      <td>mingw</td>
      <td>GCC toolchain; required by nvim-treesitter to compile parsers on Windows.</td>
      <td><a href="https://www.mingw-w64.org/">Website</a></td>
    </tr>
    <tr>
      <td colspan="3" align="center"><strong>File Manager / UI</strong></td>
    </tr>
    <tr>
      <td>yazi</td>
      <td>Terminal file manager launched with <code>y</code>.</td>
      <td><a href="https://github.com/sxyazi/yazi">GitHub</a></td>
    </tr>
    <tr>
      <td>smart-enter.yazi</td>
      <td>Makes <code>l</code> open files or enter directories in Yazi.</td>
      <td><a href="https://github.com/yazi-rs/plugins/tree/main/smart-enter.yazi">GitHub</a></td>
    </tr>
    <tr>
      <td>toggle-pane.yazi</td>
      <td>Makes <code>T</code> maximize or restore the Yazi preview pane.</td>
      <td><a href="https://github.com/yazi-rs/plugins/tree/main/toggle-pane.yazi">GitHub</a></td>
    </tr>
    <tr>
      <td>full-border.yazi</td>
      <td>Adds rounded full borders to the Yazi UI.</td>
      <td><a href="https://github.com/yazi-rs/plugins/tree/main/full-border.yazi">GitHub</a></td>
    </tr>
    <tr>
      <td>git.yazi</td>
      <td>Shows Git status inline inside Yazi.</td>
      <td><a href="https://github.com/yazi-rs/plugins/tree/main/git.yazi">GitHub</a></td>
    </tr>
    <tr>
      <td>catppuccin-mocha.yazi</td>
      <td>Dark Catppuccin flavor for Yazi.</td>
      <td><a href="https://github.com/yazi-rs/flavors/tree/main/catppuccin-mocha.yazi">GitHub</a></td>
    </tr>
    <tr>
      <td colspan="3" align="center"><strong>Search / View</strong></td>
    </tr>
    <tr>
      <td>aria2</td>
      <td>Multi-connection downloader used by Scoop to speed up package downloads.</td>
      <td><a href="https://github.com/aria2/aria2">GitHub</a></td>
    </tr>
    <tr>
      <td>bat</td>
      <td>Better <code>cat</code> with syntax highlighting, also used in previews.</td>
      <td><a href="https://github.com/sharkdp/bat">GitHub</a></td>
    </tr>
    <tr>
      <td>less</td>
      <td>Pager.</td>
      <td><a href="https://github.com/gwsw/less">GitHub</a></td>
    </tr>
    <tr>
      <td>ripgrep</td>
      <td>Fast recursive text search, used as <code>grep</code>.</td>
      <td><a href="https://github.com/BurntSushi/ripgrep">GitHub</a></td>
    </tr>
    <tr>
      <td>fd</td>
      <td>Fast file search, used as <code>find</code> and <code>ff</code>.</td>
      <td><a href="https://github.com/sharkdp/fd">GitHub</a></td>
    </tr>
    <tr>
      <td>jq</td>
      <td>JSON preview and processing.</td>
      <td><a href="https://github.com/jqlang/jq">GitHub</a></td>
    </tr>
    <tr>
      <td colspan="3" align="center"><strong>Safe Delete / Git / Editor</strong></td>
    </tr>
    <tr>
      <td>rip2</td>
      <td>Safe delete tool used as <code>rip</code>; <code>rm</code> only shows a reminder.</td>
      <td><a href="https://github.com/MilesCranmer/rip2">GitHub</a></td>
    </tr>
    <tr>
      <td>lazygit</td>
      <td>Terminal UI for Git.</td>
      <td><a href="https://github.com/jesseduffield/lazygit">GitHub</a></td>
    </tr>
    <tr>
      <td>Git for Windows</td>
      <td>Git client; also provides <code>file.exe</code> for Yazi MIME detection.</td>
      <td><a href="https://github.com/git-for-windows/git">GitHub</a></td>
    </tr>
    <tr>
      <td>Neovim</td>
      <td>Editor, used as <code>vi</code> and <code>vim</code>; LazyVim config is linked from this repo and plugins are pre-synced by bootstrap. <code>nva</code> runs the shared nvim-agentic config with the Scoop build (0.12).</td>
      <td><a href="https://github.com/neovim/neovim">GitHub</a></td>
    </tr>
    <tr>
      <td>Fresh</td>
      <td>Modern terminal editor with familiar keybindings, mouse support, command palette, LSP, and large-file support; used as <code>fe</code>.</td>
      <td><a href="https://github.com/sinelaw/fresh">GitHub</a></td>
    </tr>
    <tr>
      <td>Neovide</td>
      <td>GUI frontend for Neovim. The Scoop build runs nvim-agentic through <code>e</code>; an earlier manual install on PATH keeps serving LazyVim.</td>
      <td><a href="https://github.com/neovide/neovide">GitHub</a></td>
    </tr>
    <tr>
      <td colspan="3" align="center"><strong>Yazi Preview Dependencies</strong></td>
    </tr>
    <tr>
      <td>ffmpeg</td>
      <td>Video preview support for Yazi.</td>
      <td><a href="https://github.com/FFmpeg/FFmpeg">GitHub</a></td>
    </tr>
    <tr>
      <td>7-Zip</td>
      <td>Archive preview and extraction support for Yazi.</td>
      <td><a href="https://www.7-zip.org/">Website</a></td>
    </tr>
    <tr>
      <td>poppler</td>
      <td>PDF preview support for Yazi.</td>
      <td><a href="https://gitlab.freedesktop.org/poppler/poppler">Project</a></td>
    </tr>
    <tr>
      <td>resvg</td>
      <td>SVG preview support for Yazi.</td>
      <td><a href="https://github.com/RazrFalcon/resvg">GitHub</a></td>
    </tr>
    <tr>
      <td>ImageMagick</td>
      <td>Extra image and font preview support for Yazi.</td>
      <td><a href="https://github.com/ImageMagick/ImageMagick">GitHub</a></td>
    </tr>
  </tbody>
</table>

## Neovim: LazyVim and nvim-agentic

nvim-agentic (LazyVim + an agentic module, shared with macOS) lives in the dotfile repo under `nvim/`; see its `nvim/README.md` for the added keys. It runs next to the LazyVim config of this repo while it is tried out:

| | LazyVim | nvim-agentic |
|---|---|---|
| Config | `nvim/` → `%LocalAppData%/nvim` | `dotfile/nvim/` → `%LocalAppData%/nvim-agentic` (chezmoi symlink) |
| Data | `%LocalAppData%/nvim-data` | `%LocalAppData%/nvim-agentic-data` |
| Neovim / Neovide | first `nvim` / `neovide` on PATH (Program Files, D:) | Scoop `neovim` (0.12) / Scoop `neovide` |
| Start | `nvim`, `vi`, `vim` | `nva` (terminal), `e [file[:line]]` (opens in the running Neovide through `\\.\pipe\nvim-agentic-neovide`, or starts one) |

Rolling back nvim-agentic means deleting the `%LocalAppData%/nvim-agentic` link and `%LocalAppData%/nvim-agentic-data`; LazyVim is untouched.

### File links and the external editor in omp

Inside WezTerm and herdr, omp uses the nvim-agentic Neovide for both:

| Action | Result |
|---|---|
| `Ctrl`+click a file link or a `path:line` in a herdr pane | Opens code, Markdown, configs and plain text at that line in the running Neovide (starts one when none is running); opens Office, PDF, images, media and folders in the Windows default app (and reveals executables/build binaries in Explorer). Handled by the herdr plugin `pwsh-config.neovide-links`. |
| `Ctrl`+click a file link in a plain WezTerm pane | Same routing via `wezterm/events/open-uri.lua` → `neovide-open.exe`. |
| HTML / CSV links | HTML (`.html`, `.htm`, `.xhtml`) opens in the Windows default app (normally the browser); an explicit line opens the source in Neovide. CSV always opens in Neovide, with or without a line number. |
| `Ctrl+G` (edit the prompt) / `Alt+G` (open a `local://` file) in omp | Opens a separate Neovide window; omp continues when that window is closed (`:wq`). |

`powershell/nvim-agentic-bridge.c` is compiled by bootstrap into `%LocalAppData%/nvim-agentic-bin/neovide-open.exe` (links) and `neovide-visual.exe` (`$VISUAL`). The profile sets `VISUAL`, `PI_LINK_SCHEME=ompfile` (so omp links carry the line number) and `GIT_EDITOR` (commit messages stay in terminal nvim-agentic); none of them is set inside VS Code, and an existing value is kept. omp reads these at startup, so restart running omp sessions after a change.

## Shortcuts

<table>
  <thead>
    <tr>
      <th align="left">Scope</th>
      <th align="left">Shortcut</th>
      <th align="left">Action</th>
    </tr>
  </thead>
  <tbody>
    <tr>
      <td>WezTerm / herdr</td>
      <td><code>Alt+t</code> / <code>Alt+w</code></td>
      <td>New tab / close pane. WezTerm sends the chord into the pane when herdr is in the process tree; otherwise WezTerm opens / closes its own pane.</td>
    </tr>
    <tr>
      <td>WezTerm</td>
      <td><code>Alt+Shift+w</code></td>
      <td>Close current WezTerm tab</td>
    </tr>
    <tr>
      <td>WezTerm</td>
      <td><code>Alt+=</code> / <code>Alt+'</code></td>
      <td>WezTerm-only split: vertical (top/bottom) / horizontal (left/right)</td>
    </tr>
    <tr>
      <td>WezTerm / herdr</td>
      <td><code>Ctrl+Shift+Arrow</code></td>
      <td>herdr directional split when herdr is in the pane; otherwise WezTerm <code>SplitPane</code></td>
    </tr>
    <tr>
      <td>WezTerm / herdr</td>
      <td><code>Alt+LeftArrow</code> / <code>Alt+RightArrow</code></td>
      <td>Previous / next tab (herdr if present, otherwise WezTerm)</td>
    </tr>
    <tr>
      <td>WezTerm / herdr</td>
      <td><code>Alt+Shift+Arrow</code></td>
      <td>Focus pane by direction (herdr if present, otherwise WezTerm)</td>
    </tr>
    <tr>
      <td>herdr</td>
      <td><code>Ctrl+s</code> then <code>h/j/k/l</code>, <code>p/n</code>, <code>x</code>, <code>c</code></td>
      <td>Prefix: focus pane, prev/next tab, close pane, new tab</td>
    </tr>
    <tr>
      <td>herdr</td>
      <td><code>Ctrl+s</code> then <code>=</code></td>
      <td>Re-tile the current tab's panes into an equal adaptive grid; press again on an equal grid to switch to one row of columns (one column of rows on a portrait tab) and back. Preserves running processes</td>
    </tr>
    <tr>
      <td>herdr</td>
      <td><code>Alt+Up</code> / <code>Alt+Down</code></td>
      <td>Previous / next workspace</td>
    </tr>
    <tr>
      <td>WezTerm</td>
      <td><code>Alt+v</code></td>
      <td>Paste text from the Windows clipboard</td>
    </tr>
    <tr>
      <td>WezTerm</td>
      <td><code>Alt+Backspace</code></td>
      <td>Clear the current input using Ctrl+a then Ctrl+k</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Tab</code></td>
      <td>fzf completion</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Ctrl+r</code></td>
      <td>fzf history search</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Ctrl+t</code></td>
      <td>fzf file insert</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Alt+c</code></td>
      <td>fzf directory jump</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Ctrl+LeftArrow</code></td>
      <td>Move backward by word</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Ctrl+RightArrow</code></td>
      <td>Move forward by word</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Ctrl+Backspace</code></td>
      <td>Delete previous word</td>
    </tr>
    <tr>
      <td>Shell</td>
      <td><code>Ctrl+Delete</code></td>
      <td>Delete next word</td>
    </tr>
    <tr>
      <td>Yazi</td>
      <td><code>l</code></td>
      <td>Open file / enter directory (smart-enter)</td>
    </tr>
    <tr>
      <td>Yazi</td>
      <td><code>T</code></td>
      <td>Toggle preview pane maximize/restore</td>
    </tr>
  </tbody>
</table>

## Aliases

<table>
  <thead>
    <tr>
      <th align="left">Type</th>
      <th align="left">Name</th>
      <th align="left">Expands to</th>
    </tr>
  </thead>
  <tbody>
    <tr><td>Alias</td><td><code>vi</code></td><td><code>nvim</code></td></tr>
    <tr><td>Alias</td><td><code>vim</code></td><td><code>nvim</code></td></tr>
    <tr><td>Function</td><td><code>nva</code></td><td>terminal Neovim with nvim-agentic</td></tr>
    <tr><td>Function</td><td><code>e [file[:line]]</code></td><td>open in the running nvim-agentic Neovide (starts one if needed)</td></tr>
    <tr><td>Alias</td><td><code>fe</code></td><td><code>fresh</code></td></tr>
    <tr><td>Alias</td><td><code>py</code></td><td><code>python</code></td></tr>
    <tr><td>Alias</td><td><code>g</code></td><td><code>git</code></td></tr>
    <tr><td>Alias</td><td><code>c</code></td><td><code>zoxide</code></td></tr>
    <tr><td>Function</td><td><code>l</code></td><td><code>la</code></td></tr>
    <tr><td>Function</td><td><code>ls</code></td><td><code>eza --group-directories-first --icons=auto</code></td></tr>
    <tr><td>Function</td><td><code>ll</code></td><td><code>eza -lh --group-directories-first --icons=auto</code></td></tr>
    <tr><td>Function</td><td><code>la</code></td><td><code>eza -lah --group-directories-first --icons=auto</code></td></tr>
    <tr><td>Function</td><td><code>lt</code></td><td><code>eza --tree --level=2 --icons=auto</code></td></tr>
    <tr><td>Function</td><td><code>cat</code></td><td><code>bat --paging=never --style=plain</code></td></tr>
    <tr><td>Function</td><td><code>ccat</code></td><td><code>bat --paging=never</code></td></tr>
    <tr><td>Function</td><td><code>grep</code></td><td><code>rg</code></td></tr>
    <tr><td>Function</td><td><code>find</code></td><td><code>fd</code></td></tr>
    <tr><td>Function</td><td><code>ff</code></td><td><code>fd</code></td></tr>
    <tr><td>Function</td><td><code>y</code></td><td><code>yazi ... --cwd-file=...</code></td></tr>
    <tr><td>Function</td><td><code>rm</code></td><td>Reminder to use <code>rip</code></td></tr>
  </tbody>
</table>
