/*
 * nvim-agentic-bridge.c
 *
 * Single native Win32 bridge compiled into two zero-console-flash executables:
 *   -DMODE_OPEN   -> neovide-open.exe   (non-blocking: reuse running nvim-agentic Neovide pipe,
 *                                        or launch Scoop Neovide listening on the pipe)
 *   -DMODE_VISUAL -> neovide-visual.exe (blocking: $VISUAL / $EDITOR popup Neovide window)
 *
 * Build (MinGW gcc, matching scripts/bootstrap.ps1):
 *   gcc -std=c11 -Wall -Wextra -Werror -O2 -s -static -municode -mwindows -DMODE_OPEN   nvim-agentic-bridge.c -o neovide-open.exe   -lshell32
 *   gcc -std=c11 -Wall -Wextra -Werror -O2 -s -static -municode -mwindows -DMODE_VISUAL nvim-agentic-bridge.c -o neovide-visual.exe -lshell32
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <shellapi.h>

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#if !defined(MODE_OPEN) && !defined(MODE_VISUAL)
#error "Compile with -DMODE_OPEN or -DMODE_VISUAL"
#endif

static const wchar_t *kAppName = L"nvim-agentic";
#ifdef MODE_OPEN
static const wchar_t *kPipeName = L"\\\\.\\pipe\\nvim-agentic-neovide";
static const wchar_t *kMutexName = L"Local\\nvim-agentic-open-lock";
#endif

/* ---------------- Dynamic byte & wide buffers ---------------- */

#ifdef MODE_OPEN
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} SBuf;

static void sb_init(SBuf *b, size_t cap) {
    b->len = 0;
    b->cap = cap > 64 ? cap : 64;
    b->data = (char *)malloc(b->cap);
    if (!b->data) ExitProcess(1);
    b->data[0] = '\0';
}

static void sb_free(SBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static void sb_reserve(SBuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t ncap = b->cap;
    while (b->len + extra + 1 > ncap) ncap *= 2;
    char *p = (char *)realloc(b->data, ncap);
    if (!p) ExitProcess(1);
    b->data = p;
    b->cap = ncap;
}

static void sb_push(SBuf *b, char c) {
    sb_reserve(b, 1);
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void sb_append_n(SBuf *b, const char *s, size_t n) {
    sb_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_append(SBuf *b, const char *s) {
    sb_append_n(b, s, strlen(s));
}
#endif

typedef struct {
    wchar_t *data;
    size_t len;
    size_t cap;
} WBuf;

static void wb_init(WBuf *b, size_t cap) {
    b->len = 0;
    b->cap = cap > 64 ? cap : 64;
    b->data = (wchar_t *)malloc(b->cap * sizeof(wchar_t));
    if (!b->data) ExitProcess(1);
    b->data[0] = L'\0';
}

static void wb_free(WBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static void wb_reserve(WBuf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t ncap = b->cap;
    while (b->len + extra + 1 > ncap) ncap *= 2;
    wchar_t *p = (wchar_t *)realloc(b->data, ncap * sizeof(wchar_t));
    if (!p) ExitProcess(1);
    b->data = p;
    b->cap = ncap;
}

static void wb_push(WBuf *b, wchar_t c) {
    wb_reserve(b, 1);
    b->data[b->len++] = c;
    b->data[b->len] = L'\0';
}

static void wb_append_n(WBuf *b, const wchar_t *s, size_t n) {
    wb_reserve(b, n);
    memcpy(b->data + b->len, s, n * sizeof(wchar_t));
    b->len += n;
    b->data[b->len] = L'\0';
}

static void wb_append(WBuf *b, const wchar_t *s) {
    wb_append_n(b, s, wcslen(s));
}

/* ---------------- UTF-8 / UTF-16 & std handle I/O ---------------- */

static char *wide_to_utf8(const wchar_t *ws) {
    if (!ws) return NULL;
    int need = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
    if (need <= 0) return NULL;
    char *out = (char *)malloc((size_t)need);
    if (!out) ExitProcess(1);
    WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, need, NULL, NULL);
    return out;
}

#ifdef MODE_OPEN
static wchar_t *utf8_to_wide(const char *s) {
    if (!s) return NULL;
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) return NULL;
    wchar_t *out = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!out) ExitProcess(1);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, out, need);
    return out;
}
#endif

static void write_std_utf8(DWORD std_handle_id, const char *msg) {
    HANDLE h = GetStdHandle(std_handle_id);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    size_t len = strlen(msg);
    if (len > 0) {
        WriteFile(h, msg, (DWORD)len, &written, NULL);
    }
}

static void log_err(const char *msg) {
    write_std_utf8(STD_ERROR_HANDLE, msg);
    write_std_utf8(STD_ERROR_HANDLE, "\n");
}

static wchar_t *get_env_w(const wchar_t *name) {
    DWORD need = GetEnvironmentVariableW(name, NULL, 0);
    if (need == 0) return NULL;
    wchar_t *buf = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!buf) ExitProcess(1);
    DWORD got = GetEnvironmentVariableW(name, buf, need);
    if (got == 0) {
        free(buf);
        return NULL;
    }
    return buf;
}

static bool resolve_scoop_bins(wchar_t **out_nvim, wchar_t **out_neovide) {
    wchar_t *home = get_env_w(L"USERPROFILE");
    if (!home) {
        log_err("nvim-agentic-bridge: USERPROFILE is not set");
        return false;
    }
    WBuf nb, vb;
    wb_init(&nb, 256);
    wb_init(&vb, 256);
    wb_append(&nb, home);
    wb_append(&nb, L"\\scoop\\apps\\neovim\\current\\bin\\nvim.exe");
    wb_append(&vb, home);
    wb_append(&vb, L"\\scoop\\apps\\neovide\\current\\neovide.exe");
    free(home);
    *out_nvim = nb.data;
    *out_neovide = vb.data;
    return true;
}

/* Windows CreateProcessW / CommandLineToArgvW argument quoting. */
static void wb_append_quoted_arg(WBuf *cmd, const wchar_t *arg) {
    if (cmd->len > 0) wb_push(cmd, L' ');
    bool need_quotes = (arg[0] == L'\0');
    for (const wchar_t *p = arg; *p && !need_quotes; ++p) {
        if (*p == L' ' || *p == L'\t' || *p == L'"') need_quotes = true;
    }
    if (!need_quotes) {
        wb_append(cmd, arg);
        return;
    }
    wb_push(cmd, L'"');
    size_t backslashes = 0;
    for (const wchar_t *p = arg; *p; ++p) {
        if (*p == L'\\') {
            ++backslashes;
        } else if (*p == L'"') {
            for (size_t i = 0; i < backslashes * 2 + 1; ++i) wb_push(cmd, L'\\');
            wb_push(cmd, L'"');
            backslashes = 0;
        } else {
            for (size_t i = 0; i < backslashes; ++i) wb_push(cmd, L'\\');
            wb_push(cmd, *p);
            backslashes = 0;
        }
    }
    for (size_t i = 0; i < backslashes * 2; ++i) wb_push(cmd, L'\\');
    wb_push(cmd, L'"');
}

#ifdef MODE_VISUAL

static bool option_takes_value(const wchar_t *arg) {
    return wcscmp(arg, L"-c") == 0 ||
           wcscmp(arg, L"--cmd") == 0 ||
           wcscmp(arg, L"-S") == 0 ||
           wcscmp(arg, L"-s") == 0 ||
           wcscmp(arg, L"-u") == 0 ||
           wcscmp(arg, L"-i") == 0 ||
           wcscmp(arg, L"-w") == 0 ||
           wcscmp(arg, L"-W") == 0;
}

static int run_visual(int argc, wchar_t **argv) {
    bool dry_run = false;
    int start = 1;
    if (argc > 1 && wcscmp(argv[1], L"--dry-run") == 0) {
        dry_run = true;
        start = 2;
    }

    wchar_t *nvim_bin = NULL;
    wchar_t *neovide_bin = NULL;
    if (!resolve_scoop_bins(&nvim_bin, &neovide_bin)) return 1;

    const wchar_t **file_args = (const wchar_t **)malloc((size_t)(argc + 1) * sizeof(wchar_t *));
    const wchar_t **nvim_args = (const wchar_t **)malloc((size_t)(argc + 1) * sizeof(wchar_t *));
    if (!file_args || !nvim_args) ExitProcess(1);
    int n_files = 0;
    int n_nvim = 0;

    bool after_dd = false;
    for (int i = start; i < argc; ++i) {
        const wchar_t *a = argv[i];
        if (!after_dd && wcscmp(a, L"--") == 0) {
            after_dd = true;
            continue;
        }
        if (!after_dd && (a[0] == L'+' || a[0] == L'-')) {
            nvim_args[n_nvim++] = a;
            if (option_takes_value(a) && i + 1 < argc) {
                nvim_args[n_nvim++] = argv[++i];
            }
        } else {
            file_args[n_files++] = a;
        }
    }

    WBuf cmd;
    wb_init(&cmd, 512);
    wb_append_quoted_arg(&cmd, neovide_bin);
    wb_append_quoted_arg(&cmd, L"--no-fork");
    wb_append_quoted_arg(&cmd, L"--neovim-bin");
    wb_append_quoted_arg(&cmd, nvim_bin);
    for (int i = 0; i < n_files; ++i) {
        wb_append_quoted_arg(&cmd, file_args[i]);
    }
    if (n_nvim > 0) {
        wb_append_quoted_arg(&cmd, L"--");
        for (int i = 0; i < n_nvim; ++i) {
            wb_append_quoted_arg(&cmd, nvim_args[i]);
        }
    }

    free(file_args);
    free(nvim_args);

    if (dry_run) {
        char *u8 = wide_to_utf8(cmd.data);
        if (u8) {
            write_std_utf8(STD_OUTPUT_HANDLE, u8);
            write_std_utf8(STD_OUTPUT_HANDLE, "\n");
            free(u8);
        }
        wb_free(&cmd);
        free(nvim_bin);
        free(neovide_bin);
        return 0;
    }

    SetEnvironmentVariableW(L"NVIM_APPNAME", kAppName);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    BOOL ok = CreateProcessW(neovide_bin, cmd.data, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    DWORD exit_code = 1;
    if (ok) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        log_err("neovide-visual: failed to launch Scoop neovide.exe");
    }

    wb_free(&cmd);
    free(nvim_bin);
    free(neovide_bin);
    return (int)exit_code;
}

#else /* MODE_OPEN */

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void sb_append_utf8_codepoint(SBuf *out, uint32_t cp) {
    if (cp <= 0x7F) {
        sb_push(out, (char)cp);
    } else if (cp <= 0x7FF) {
        sb_push(out, (char)(0xC0 | (cp >> 6)));
        sb_push(out, (char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        sb_push(out, (char)(0xE0 | (cp >> 12)));
        sb_push(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_push(out, (char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        sb_push(out, (char)(0xF0 | (cp >> 18)));
        sb_push(out, (char)(0x80 | ((cp >> 12) & 0x3F)));
        sb_push(out, (char)(0x80 | ((cp >> 6) & 0x3F)));
        sb_push(out, (char)(0x80 | (cp & 0x3F)));
    }
}

static bool parse_hex4(const char *p, uint32_t *out) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        int h = hex_val(p[i]);
        if (h < 0) return false;
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return true;
}

/* Decode a JSON string literal starting at *pp (pointing at opening '"'). */
static char *json_read_string(const char **pp) {
    const char *p = *pp;
    if (*p != '"') return NULL;
    ++p;
    SBuf out;
    sb_init(&out, 64);
    while (*p && *p != '"') {
        if (*p == '\\') {
            ++p;
            if (!*p) break;
            switch (*p) {
                case '"': sb_push(&out, '"'); ++p; break;
                case '\\': sb_push(&out, '\\'); ++p; break;
                case '/': sb_push(&out, '/'); ++p; break;
                case 'b': sb_push(&out, '\b'); ++p; break;
                case 'f': sb_push(&out, '\f'); ++p; break;
                case 'n': sb_push(&out, '\n'); ++p; break;
                case 'r': sb_push(&out, '\r'); ++p; break;
                case 't': sb_push(&out, '\t'); ++p; break;
                case 'u': {
                    uint32_t cp = 0;
                    if (p[1] && p[2] && p[3] && p[4] && parse_hex4(p + 1, &cp)) {
                        p += 5;
                        if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                            uint32_t low = 0;
                            if (p[2] && p[3] && p[4] && p[5] && parse_hex4(p + 2, &low) &&
                                low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                p += 6;
                            }
                        }
                        sb_append_utf8_codepoint(&out, cp);
                    } else {
                        ++p;
                    }
                    break;
                }
                default:
                    sb_push(&out, *p++);
                    break;
            }
        } else {
            sb_push(&out, *p++);
        }
    }
    if (*p == '"') ++p;
    *pp = p;
    return out.data;
}

/* Extract a top-level (or object-member) string property from a JSON payload. */
static char *json_extract_string_field(const char *json, const char *key) {
    if (!json || !key) return NULL;
    const char *p = json;
    while (*p) {
        if (*p == '"') {
            char *str = json_read_string(&p);
            const char *q = p;
            while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') ++q;
            if (*q == ':') {
                ++q;
                while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') ++q;
                if (str && strcmp(str, key) == 0 && *q == '"') {
                    free(str);
                    return json_read_string(&q);
                }
            }
            free(str);
        } else {
            ++p;
        }
    }
    return NULL;
}

static bool ascii_istarts_with(const char *s, const char *prefix) {
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
        ++s;
        ++prefix;
    }
    return true;
}

static char *percent_decode_n(const char *s, size_t len) {
    SBuf out;
    sb_init(&out, len + 1);
    for (size_t i = 0; i < len; ++i) {
        if (s[i] == '%' && i + 2 < len) {
            int hi = hex_val(s[i + 1]);
            int lo = hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                sb_push(&out, (char)((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        sb_push(&out, s[i]);
    }
    return out.data;
}

static int parse_positive_int(const char *s, size_t len) {
    if (len == 0) return 0;
    long v = 0;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10 + (s[i] - '0');
        if (v > 10000000L) return 10000000;
    }
    return (int)v;
}

static void parse_query_pos(const char *query, size_t qlen, int *line, int *col) {
    size_t i = 0;
    while (i < qlen) {
        size_t start = i;
        while (i < qlen && query[i] != '&') ++i;
        size_t plen = i - start;
        if (i < qlen && query[i] == '&') ++i;

        const char *eq = (const char *)memchr(query + start, '=', plen);
        if (!eq) continue;
        size_t klen = (size_t)(eq - (query + start));
        const char *val = eq + 1;
        size_t vlen = plen - klen - 1;

        if (klen == 4 && _strnicmp(query + start, "line", 4) == 0) {
            int n = parse_positive_int(val, vlen);
            if (n > 0) *line = n;
        } else if ((klen == 3 && _strnicmp(query + start, "col", 3) == 0) ||
                   (klen == 6 && _strnicmp(query + start, "column", 6) == 0)) {
            int n = parse_positive_int(val, vlen);
            if (n > 0) *col = n;
        }
    }
}

/* Parse #L42, #L42-L50, #L42C7, #42 */
static void parse_fragment_pos(const char *frag, size_t flen, int *line, int *col) {
    if (flen == 0 || *line > 0) return;
    size_t i = 0;
    if (frag[i] == 'L' || frag[i] == 'l') ++i;
    size_t dstart = i;
    while (i < flen && frag[i] >= '0' && frag[i] <= '9') ++i;
    if (i == dstart) return;
    int l = parse_positive_int(frag + dstart, i - dstart);
    if (l <= 0) return;
    *line = l;
    if (i < flen && (frag[i] == 'C' || frag[i] == 'c' || frag[i] == ':')) {
        ++i;
        size_t cstart = i;
        while (i < flen && frag[i] >= '0' && frag[i] <= '9') ++i;
        int c = parse_positive_int(frag + cstart, i - cstart);
        if (c > 0 && *col == 0) *col = c;
    }
}

/* Strip trailing :line or :line:col in-place; never eats a Windows drive letter ("C:"). */
static void strip_colon_pos(char *path, int *line, int *col) {
    size_t len = strlen(path);
    if (len < 3) return;

    size_t i = len;
    while (i > 0 && path[i - 1] >= '0' && path[i - 1] <= '9') --i;
    if (i == len || i == 0 || path[i - 1] != ':') return;
    size_t last_colon = i - 1;
    if (last_colon == 1 && isalpha((unsigned char)path[0])) return; /* e.g. C:123 */

    int n2 = parse_positive_int(path + last_colon + 1, len - last_colon - 1);
    if (n2 <= 0) return;

    /* Check for preceding :line before :col */
    size_t j = last_colon;
    while (j > 0 && path[j - 1] >= '0' && path[j - 1] <= '9') --j;
    if (j < last_colon && j > 0 && path[j - 1] == ':') {
        size_t first_colon = j - 1;
        if (!(first_colon == 1 && isalpha((unsigned char)path[0]))) {
            int n1 = parse_positive_int(path + first_colon + 1, last_colon - first_colon - 1);
            if (n1 > 0) {
                if (*line == 0) *line = n1;
                if (*col == 0) *col = n2;
                path[first_colon] = '\0';
                return;
            }
        }
    }

    if (*line == 0) *line = n2;
    path[last_colon] = '\0';
}

static bool is_win_drive_path(const char *p) {
    return isalpha((unsigned char)p[0]) && p[1] == ':';
}

static bool is_abs_win_path(const char *p) {
    if (is_win_drive_path(p)) return true;
    if ((p[0] == '\\' && p[1] == '\\') || (p[0] == '/' && p[1] == '/')) return true;
    return false;
}

static wchar_t *normalize_win_path_w(const char *utf8_path) {
    SBuf norm;
    sb_init(&norm, strlen(utf8_path) + 8);
    size_t i = 0;
    bool unc = (utf8_path[0] == '\\' && utf8_path[1] == '\\') ||
               (utf8_path[0] == '/' && utf8_path[1] == '/');
    if (unc) {
        sb_append(&norm, "\\\\");
        i = 2;
        while (utf8_path[i] == '\\' || utf8_path[i] == '/') ++i;
    }
    bool prev_sep = false;
    for (; utf8_path[i]; ++i) {
        char c = (utf8_path[i] == '/') ? '\\' : utf8_path[i];
        if (c == '\\') {
            if (!prev_sep) sb_push(&norm, '\\');
            prev_sep = true;
        } else {
            sb_push(&norm, c);
            prev_sep = false;
        }
    }

    wchar_t *wraw = utf8_to_wide(norm.data);
    sb_free(&norm);
    if (!wraw) return NULL;

    DWORD need = GetFullPathNameW(wraw, 0, NULL, NULL);
    if (need == 0) return wraw;
    wchar_t *wfull = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!wfull) ExitProcess(1);
    if (GetFullPathNameW(wraw, need, wfull, NULL) == 0) {
        free(wfull);
        return wraw;
    }
    free(wraw);
    return wfull;
}

static wchar_t *join_base_and_rel(const char *base_utf8, const char *rel_utf8) {
    SBuf joined;
    sb_init(&joined, strlen(base_utf8) + strlen(rel_utf8) + 4);
    sb_append(&joined, base_utf8);
    if (joined.len > 0 && joined.data[joined.len - 1] != '\\' && joined.data[joined.len - 1] != '/') {
        sb_push(&joined, '\\');
    }
    sb_append(&joined, rel_utf8);
    wchar_t *res = normalize_win_path_w(joined.data);
    sb_free(&joined);
    return res;
}

static bool path_exists_w(const wchar_t *p) {
    return p && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES;
}

static bool parse_target(const char *raw_in, const char *cwd, const char *ws_cwd,
                         wchar_t **out_path, int *out_line, int *out_col) {
    *out_path = NULL;
    *out_line = 0;
    *out_col = 0;
    if (!raw_in) return false;

    /* Trim ASCII whitespace. */
    while (*raw_in && (*raw_in == ' ' || *raw_in == '\t' || *raw_in == '\r' || *raw_in == '\n')) {
        ++raw_in;
    }
    size_t len = strlen(raw_in);
    while (len > 0 && (raw_in[len - 1] == ' ' || raw_in[len - 1] == '\t' ||
                       raw_in[len - 1] == '\r' || raw_in[len - 1] == '\n')) {
        --len;
    }
    if (len == 0) return false;

    char *raw = (char *)malloc(len + 1);
    if (!raw) ExitProcess(1);
    memcpy(raw, raw_in, len);
    raw[len] = '\0';

    char *decoded = NULL;
    bool is_uri = false;

    if (ascii_istarts_with(raw, "ompfile://") ||
        ascii_istarts_with(raw, "file://") ||
        ascii_istarts_with(raw, "vscode://file/") ||
        ascii_istarts_with(raw, "vscode-insiders://file/")) {
        is_uri = true;

        /* Split #fragment and ?query. */
        const char *frag = NULL;
        size_t flen = 0;
        const char *query = NULL;
        size_t qlen = 0;
        size_t main_len = len;

        char *hash = strchr(raw, '#');
        if (hash) {
            frag = hash + 1;
            flen = (size_t)(raw + main_len - frag);
            main_len = (size_t)(hash - raw);
            *hash = '\0';
        }
        char *qmark = strchr(raw, '?');
        if (qmark) {
            query = qmark + 1;
            qlen = (size_t)(raw + main_len - query);
            main_len = (size_t)(qmark - raw);
            *qmark = '\0';
        }

        if (query) parse_query_pos(query, qlen, out_line, out_col);
        if (frag) parse_fragment_pos(frag, flen, out_line, out_col);

        if (ascii_istarts_with(raw, "ompfile://")) {
            const char *rest = raw + 10; /* after ompfile:// */
            const char *slash = strchr(rest, '/');
            if (!slash) {
                free(raw);
                return false;
            }
            decoded = percent_decode_n(slash, strlen(slash));
            if (decoded[0] == '/' && decoded[1] == '/') {
                /* UNC path: ompfile://host//server/share/a.ts -> //server/share/a.ts */
            } else if (decoded[0] == '/' && is_win_drive_path(decoded + 1)) {
                memmove(decoded, decoded + 1, strlen(decoded));
            }
        } else if (ascii_istarts_with(raw, "file://")) {
            const char *rest = raw + 7;
            if (rest[0] == '/') {
                decoded = percent_decode_n(rest, strlen(rest));
                if (decoded[0] == '/' && is_win_drive_path(decoded + 1)) {
                    memmove(decoded, decoded + 1, strlen(decoded));
                }
            } else if (ascii_istarts_with(rest, "localhost/")) {
                const char *p = rest + 9; /* starts at '/' */
                decoded = percent_decode_n(p, strlen(p));
                if (decoded[0] == '/' && is_win_drive_path(decoded + 1)) {
                    memmove(decoded, decoded + 1, strlen(decoded));
                }
            } else if (is_win_drive_path(rest)) {
                decoded = percent_decode_n(rest, strlen(rest));
            } else {
                /* file://server/share/path -> UNC //server/share/path */
                char *tmp = percent_decode_n(rest, strlen(rest));
                SBuf unc;
                sb_init(&unc, strlen(tmp) + 4);
                sb_append(&unc, "//");
                sb_append(&unc, tmp);
                free(tmp);
                decoded = unc.data;
            }
        } else {
            /* vscode://file/... or vscode-insiders://file/... */
            const char *prefix_end = strstr(raw, "://file/");
            const char *p = prefix_end ? prefix_end + 8 : raw;
            decoded = percent_decode_n(p, strlen(p));
            if (decoded[0] == '/' && is_win_drive_path(decoded + 1)) {
                memmove(decoded, decoded + 1, strlen(decoded));
            }
        }

        strip_colon_pos(decoded, out_line, out_col);
    } else {
        /* Any other scheme (http, ssh, ...) is not ours. */
        if (strstr(raw, "://")) {
            free(raw);
            return false;
        }
        /* Plain-text path (optional #L... or :line[:col]). */
        char *hash = strrchr(raw, '#');
        if (hash && hash > raw && (hash[1] == 'L' || hash[1] == 'l')) {
            int fl = 0, fc = 0;
            parse_fragment_pos(hash + 1, strlen(hash + 1), &fl, &fc);
            if (fl > 0) {
                *out_line = fl;
                *out_col = fc;
                *hash = '\0';
            }
        }
        strip_colon_pos(raw, out_line, out_col);

        /* Expand leading ~/ or ~\ */
        if (raw[0] == '~' && (raw[1] == '/' || raw[1] == '\\')) {
            wchar_t *whome = get_env_w(L"USERPROFILE");
            char *home_u8 = whome ? wide_to_utf8(whome) : NULL;
            free(whome);
            if (home_u8) {
                SBuf exp;
                sb_init(&exp, strlen(home_u8) + strlen(raw) + 2);
                sb_append(&exp, home_u8);
                sb_append(&exp, raw + 1);
                free(home_u8);
                decoded = exp.data;
            } else {
                decoded = _strdup(raw);
            }
        } else {
            decoded = _strdup(raw);
        }
    }

    free(raw);
    if (!decoded || decoded[0] == '\0') {
        free(decoded);
        return false;
    }

    wchar_t *final_path = NULL;
    if (is_abs_win_path(decoded) || is_uri) {
        final_path = normalize_win_path_w(decoded);
    } else {
        /* Relative plain-text path: resolve against pane cwd, falling back to workspace cwd. */
        wchar_t *cand_cwd = (cwd && cwd[0]) ? join_base_and_rel(cwd, decoded) : NULL;
        if (cand_cwd && path_exists_w(cand_cwd)) {
            final_path = cand_cwd;
        } else if (ws_cwd && ws_cwd[0] && (!cwd || strcmp(cwd, ws_cwd) != 0)) {
            wchar_t *cand_ws = join_base_and_rel(ws_cwd, decoded);
            if (cand_ws && path_exists_w(cand_ws)) {
                free(cand_cwd);
                final_path = cand_ws;
            } else {
                free(cand_ws);
                final_path = cand_cwd ? cand_cwd : normalize_win_path_w(decoded);
            }
        } else {
            final_path = cand_cwd ? cand_cwd : normalize_win_path_w(decoded);
        }
    }

    free(decoded);
    if (!final_path || final_path[0] == L'\0') {
        free(final_path);
        return false;
    }
    *out_path = final_path;
    return true;
}

static bool pipe_likely_alive(void) {
    if (WaitNamedPipeW(kPipeName, 50)) return true;
    DWORD err = GetLastError();
    return err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND;
}

static bool send_remote_open(const wchar_t *nvim_bin, const wchar_t *file_path, int line, int col) {
    WBuf expr;
    wb_init(&expr, wcslen(file_path) + 96);
    if (line > 0 && col > 0) wb_push(&expr, L'[');
    wb_append(&expr, L"v:lua.require'agentic.remote'.open('");
    for (const wchar_t *p = file_path; *p; ++p) {
        if (*p == L'\'') {
            wb_append(&expr, L"''");
        } else {
            wb_push(&expr, *p);
        }
    }
    wchar_t tail[64];
    if (line > 0 && col > 0) {
        swprintf(tail, 64, L"', %d), cursor(%d, %d)][0]", line, line, col);
    } else {
        swprintf(tail, 64, L"', %d)", line);
    }
    wb_append(&expr, tail);

    WBuf cmd;
    wb_init(&cmd, expr.len + 256);
    wb_append_quoted_arg(&cmd, nvim_bin);
    wb_append_quoted_arg(&cmd, L"--clean");
    wb_append_quoted_arg(&cmd, L"--headless");
    wb_append_quoted_arg(&cmd, L"--server");
    wb_append_quoted_arg(&cmd, kPipeName);
    wb_append_quoted_arg(&cmd, L"--remote-expr");
    wb_append_quoted_arg(&cmd, expr.data);
    wb_free(&expr);

    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hOutRead = NULL, hOutWrite = NULL;
    if (!CreatePipe(&hOutRead, &hOutWrite, &sa, 0)) {
        wb_free(&cmd);
        return false;
    }
    SetHandleInformation(hOutRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNull = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                               OPEN_EXISTING, 0, NULL);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = (hNull != INVALID_HANDLE_VALUE) ? hNull : NULL;
    si.hStdOutput = hOutWrite;
    si.hStdError = (hNull != INVALID_HANDLE_VALUE) ? hNull : NULL;

    BOOL ok = CreateProcessW(nvim_bin, cmd.data, NULL, NULL, TRUE,
                             CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(hOutWrite);
    if (hNull != INVALID_HANDLE_VALUE) CloseHandle(hNull);
    wb_free(&cmd);

    if (!ok) {
        CloseHandle(hOutRead);
        return false;
    }

    char outbuf[64];
    size_t total = 0;
    DWORD nread = 0;
    while (total + 1 < sizeof(outbuf) &&
           ReadFile(hOutRead, outbuf + total, (DWORD)(sizeof(outbuf) - 1 - total), &nread, NULL) &&
           nread > 0) {
        total += nread;
    }
    outbuf[total] = '\0';
    CloseHandle(hOutRead);

    DWORD wait_rc = WaitForSingleObject(pi.hProcess, 4000);
    DWORD exit_code = 1;
    if (wait_rc == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &exit_code);
    } else {
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    const char *p = outbuf;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    return exit_code == 0 && *p == '1';
}

static wchar_t *choose_workdir(const char *cwd_u8, const wchar_t *file_path) {
    if (cwd_u8 && cwd_u8[0]) {
        wchar_t *w = normalize_win_path_w(cwd_u8);
        if (w) {
            DWORD attr = GetFileAttributesW(w);
            if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
                return w;
            }
            free(w);
        }
    }
    DWORD attr = GetFileAttributesW(file_path);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
        return _wcsdup(file_path);
    }
    const wchar_t *sep = wcsrchr(file_path, L'\\');
    if (sep && sep > file_path) {
        size_t n = (size_t)(sep - file_path);
        if (n == 2 && file_path[1] == L':') n = 3; /* keep C:\ */
        wchar_t *dir = (wchar_t *)malloc((n + 1) * sizeof(wchar_t));
        if (!dir) ExitProcess(1);
        memcpy(dir, file_path, n * sizeof(wchar_t));
        dir[n] = L'\0';
        DWORD da = GetFileAttributesW(dir);
        if (da != INVALID_FILE_ATTRIBUTES && (da & FILE_ATTRIBUTE_DIRECTORY)) {
            return dir;
        }
        free(dir);
    }
    return NULL;
}

static bool launch_neovide_cold(const wchar_t *neovide_bin, const wchar_t *nvim_bin,
                                const wchar_t *file_path, int line, int col,
                                const char *cwd_u8) {
    /* Files must be Neovide's own args (before `--`); Neovim flags go after `--`. */
    WBuf cmd;
    wb_init(&cmd, wcslen(file_path) + 320);
    wb_append_quoted_arg(&cmd, neovide_bin);
    wb_append_quoted_arg(&cmd, L"--neovim-bin");
    wb_append_quoted_arg(&cmd, nvim_bin);
    wb_append_quoted_arg(&cmd, file_path);
    wb_append_quoted_arg(&cmd, L"--");
    wb_append_quoted_arg(&cmd, L"--listen");
    wb_append_quoted_arg(&cmd, kPipeName);
    if (line > 0) {
        wchar_t plus[32];
        swprintf(plus, 32, L"+%d", line);
        wb_append_quoted_arg(&cmd, plus);
        if (col > 0) {
            wchar_t ccmd[64];
            swprintf(ccmd, 64, L"call cursor(%d,%d)", line, col);
            wb_append_quoted_arg(&cmd, L"-c");
            wb_append_quoted_arg(&cmd, ccmd);
        }
    }

    SetEnvironmentVariableW(L"NVIM_APPNAME", kAppName);
    wchar_t *workdir = choose_workdir(cwd_u8, file_path);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    DWORD flags = CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB;
    BOOL ok = CreateProcessW(neovide_bin, cmd.data, NULL, NULL, FALSE,
                             flags, NULL, workdir, &si, &pi);
    if (!ok && GetLastError() == ERROR_ACCESS_DENIED) {
        ok = CreateProcessW(neovide_bin, cmd.data, NULL, NULL, FALSE,
                            CREATE_NEW_PROCESS_GROUP, NULL, workdir, &si, &pi);
    }

    free(workdir);
    wb_free(&cmd);

    if (!ok) {
        log_err("neovide-open: failed to launch Scoop neovide.exe");
        return false;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    /* Wait briefly for the named pipe to come up while holding the mutex so
     * duplicate clicks fired milliseconds apart reuse this instance. */
    for (int i = 0; i < 30; ++i) {
        if (pipe_likely_alive()) break;
        Sleep(50);
    }
    return true;
}

static int run_open(int argc, wchar_t **argv) {
    bool dry_run = false;
    const wchar_t *arg_cwd = NULL;
    const wchar_t *arg_target = NULL;

    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--dry-run") == 0) {
            dry_run = true;
        } else if (wcscmp(argv[i], L"--cwd") == 0 && i + 1 < argc) {
            arg_cwd = argv[++i];
        } else if (!arg_target) {
            arg_target = argv[i];
        }
    }

    wchar_t *wctx = get_env_w(L"HERDR_PLUGIN_CONTEXT_JSON");
    char *ctx_u8 = wctx ? wide_to_utf8(wctx) : NULL;
    free(wctx);

    char *target_u8 = NULL;
    if (arg_target) {
        target_u8 = wide_to_utf8(arg_target);
    } else {
        wchar_t *wurl = get_env_w(L"HERDR_PLUGIN_CLICKED_URL");
        if (wurl) {
            target_u8 = wide_to_utf8(wurl);
            free(wurl);
        } else if (ctx_u8) {
            target_u8 = json_extract_string_field(ctx_u8, "clicked_url");
        }
    }

    char *cwd_u8 = arg_cwd ? wide_to_utf8(arg_cwd)
                           : (ctx_u8 ? json_extract_string_field(ctx_u8, "focused_pane_cwd") : NULL);
    char *ws_cwd_u8 = ctx_u8 ? json_extract_string_field(ctx_u8, "workspace_cwd") : NULL;
    free(ctx_u8);

    if (!target_u8 || target_u8[0] == '\0') {
        log_err("neovide-open: no target URL or path supplied");
        free(target_u8);
        free(cwd_u8);
        free(ws_cwd_u8);
        return 1;
    }

    wchar_t *file_path = NULL;
    int line = 0;
    int col = 0;
    bool parsed = parse_target(target_u8, cwd_u8, ws_cwd_u8, &file_path, &line, &col);
    free(target_u8);
    free(ws_cwd_u8);

    if (!parsed) {
        log_err("neovide-open: could not parse target path");
        free(cwd_u8);
        return 1;
    }

    if (dry_run) {
        char *p_u8 = wide_to_utf8(file_path);
        SBuf out;
        sb_init(&out, 256);
        sb_append(&out, "path=");
        sb_append(&out, p_u8 ? p_u8 : "");
        char tail[64];
        snprintf(tail, sizeof(tail), "\nline=%d\ncol=%d\n", line, col);
        sb_append(&out, tail);
        write_std_utf8(STD_OUTPUT_HANDLE, out.data);
        sb_free(&out);
        free(p_u8);
        free(file_path);
        free(cwd_u8);
        return 0;
    }

    if (!path_exists_w(file_path)) {
        log_err("neovide-open: file does not exist");
        free(file_path);
        free(cwd_u8);
        return 1;
    }

    wchar_t *nvim_bin = NULL;
    wchar_t *neovide_bin = NULL;
    if (!resolve_scoop_bins(&nvim_bin, &neovide_bin)) {
        free(file_path);
        free(cwd_u8);
        return 1;
    }

    HANDLE hMutex = CreateMutexW(NULL, FALSE, kMutexName);
    if (hMutex) WaitForSingleObject(hMutex, 5000);

    bool ok = false;
    if (pipe_likely_alive()) {
        ok = send_remote_open(nvim_bin, file_path, line, col);
    }
    if (!ok) {
        ok = launch_neovide_cold(neovide_bin, nvim_bin, file_path, line, col, cwd_u8);
    }

    if (hMutex) {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }

    free(nvim_bin);
    free(neovide_bin);
    free(file_path);
    free(cwd_u8);
    return ok ? 0 : 1;
}

#endif /* MODE_OPEN */

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, PWSTR lpCmdLine, int nShowCmd) {
    (void)hInst;
    (void)hPrev;
    (void)lpCmdLine;
    (void)nShowCmd;

    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;

#ifdef MODE_VISUAL
    int rc = run_visual(argc, argv);
#else
    int rc = run_open(argc, argv);
#endif

    LocalFree(argv);
    return rc;
}
