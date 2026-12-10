local wezterm = require 'wezterm'

local M = {}

local function pane_cwd_path(pane)
  if not pane then
    return nil
  end
  local ok, cwd = pcall(function()
    return pane:get_current_working_dir()
  end)
  if not ok or not cwd then
    return nil
  end
  local raw = type(cwd) == 'string' and cwd or cwd.file_path
  if not raw or raw == '' then
    return nil
  end
  raw = raw:gsub('^file://[^/]*', ''):gsub('^/([A-Za-z]:)', '%1'):gsub('/', '\\')
  return raw
end

local function opener_path()
  local localappdata = os.getenv 'LOCALAPPDATA'
  if not localappdata or localappdata == '' then
    return nil
  end
  local path = localappdata .. '\\nvim-agentic-bin\\neovide-open.exe'
  local f = io.open(path, 'rb')
  if not f then
    return nil
  end
  f:close()
  return path
end

function M.setup()
  wezterm.on('open-uri', function(_window, pane, uri)
    if type(uri) ~= 'string' or uri == '' then
      return nil
    end

    -- Route file-like URIs through neovide-open.exe, which sends code/docs/text
    -- to Neovide and non-code files (Office, PDF, images, media, folders) to the
    -- Windows default app (and reveals executables/build artifacts in Explorer).
    local lower = uri:lower()
    if not (
      lower:match '^ompfile://'
      or lower:match '^file://'
      or lower:match '^vscode://file/'
      or lower:match '^vscode%-insiders://file/'
    ) then
      return nil
    end

    local opener = opener_path()
    if not opener then
      wezterm.log_warn 'open-uri: neovide-open.exe not built; run scripts/bootstrap.ps1'
      return nil
    end

    local args = { opener }
    local cwd = pane_cwd_path(pane)
    if cwd then
      table.insert(args, '--cwd')
      table.insert(args, cwd)
    end
    table.insert(args, uri)

    wezterm.background_child_process(args)
    return false
  end)
end

return M
