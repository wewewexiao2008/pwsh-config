#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- Dynamic byte buffer ---------------- */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_init(StrBuf *sb, size_t initial) {
    sb->len = 0;
    sb->cap = initial > 64 ? initial : 64;
    sb->data = (char *)malloc(sb->cap);
    if (!sb->data) exit(1);
    sb->data[0] = '\0';
}

static void sb_free(StrBuf *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = sb->cap = 0;
}

static void sb_reserve(StrBuf *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return;
    size_t ncap = sb->cap;
    while (sb->len + extra + 1 > ncap) ncap *= 2;
    char *p = (char *)realloc(sb->data, ncap);
    if (!p) exit(1);
    sb->data = p;
    sb->cap = ncap;
}

static void sb_append_n(StrBuf *sb, const char *s, size_t n) {
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_append(StrBuf *sb, const char *s) {
    sb_append_n(sb, s, strlen(s));
}

static void sb_append_json_str(StrBuf *sb, const char *s) {
    sb_append_n(sb, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            char esc[2] = {'\\', (char)c};
            sb_append_n(sb, esc, 2);
        } else if (c == '\n') {
            sb_append_n(sb, "\\n", 2);
        } else if (c == '\r') {
            sb_append_n(sb, "\\r", 2);
        } else if (c == '\t') {
            sb_append_n(sb, "\\t", 2);
        } else if (c < 0x20) {
            char esc[8];
            snprintf(esc, sizeof(esc), "\\u%04x", c);
            sb_append(sb, esc);
        } else {
            sb_append_n(sb, (const char *)p, 1);
        }
    }
    sb_append_n(sb, "\"", 1);
}

/* ---------------- Minimal JSON DOM ---------------- */

typedef enum {
    J_NULL,
    J_BOOL,
    J_NUM,
    J_STR,
    J_ARR,
    J_OBJ
} JType;

typedef struct JVal JVal;

typedef struct {
    char *key;
    JVal *val;
} JMember;

struct JVal {
    JType type;
    union {
        bool b;
        double num;
        char *str;
        struct {
            JVal **items;
            size_t count;
            size_t cap;
        } arr;
        struct {
            JMember *members;
            size_t count;
            size_t cap;
        } obj;
    } u;
};

static JVal *j_alloc(JType t) {
    JVal *v = (JVal *)calloc(1, sizeof(JVal));
    if (!v) exit(1);
    v->type = t;
    return v;
}

static void j_free(JVal *v) {
    if (!v) return;
    switch (v->type) {
        case J_STR:
            free(v->u.str);
            break;
        case J_ARR:
            for (size_t i = 0; i < v->u.arr.count; ++i) j_free(v->u.arr.items[i]);
            free(v->u.arr.items);
            break;
        case J_OBJ:
            for (size_t i = 0; i < v->u.obj.count; ++i) {
                free(v->u.obj.members[i].key);
                j_free(v->u.obj.members[i].val);
            }
            free(v->u.obj.members);
            break;
        default:
            break;
    }
    free(v);
}

static void skip_ws(const char **p) {
    while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') (*p)++;
}

static char *parse_jstr(const char **p) {
    if (**p != '"') return NULL;
    (*p)++;
    StrBuf sb;
    sb_init(&sb, 32);
    while (**p && **p != '"') {
        unsigned char c = (unsigned char)**p;
        if (c == '\\') {
            (*p)++;
            char e = **p;
            if (!e) {
                sb_free(&sb);
                return NULL;
            }
            if (e == '"' || e == '\\' || e == '/') {
                sb_append_n(&sb, &e, 1);
                (*p)++;
            } else if (e == 'b') {
                sb_append_n(&sb, "\b", 1);
                (*p)++;
            } else if (e == 'f') {
                sb_append_n(&sb, "\f", 1);
                (*p)++;
            } else if (e == 'n') {
                sb_append_n(&sb, "\n", 1);
                (*p)++;
            } else if (e == 'r') {
                sb_append_n(&sb, "\r", 1);
                (*p)++;
            } else if (e == 't') {
                sb_append_n(&sb, "\t", 1);
                (*p)++;
            } else if (e == 'u') {
                (*p)++;
                unsigned int cp = 0;
                for (int i = 0; i < 4; ++i) {
                    char h = (*p)[i];
                    if (!isxdigit((unsigned char)h)) {
                        sb_free(&sb);
                        return NULL;
                    }
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned int)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned int)(h - 'a' + 10);
                    else cp |= (unsigned int)(h - 'A' + 10);
                }
                (*p) += 4;
                if (cp < 0x80) {
                    char ch = (char)cp;
                    sb_append_n(&sb, &ch, 1);
                } else if (cp < 0x800) {
                    char buf[2] = {(char)(0xC0 | (cp >> 6)), (char)(0x80 | (cp & 0x3F))};
                    sb_append_n(&sb, buf, 2);
                } else {
                    char buf[3] = {(char)(0xE0 | (cp >> 12)), (char)(0x80 | ((cp >> 6) & 0x3F)), (char)(0x80 | (cp & 0x3F))};
                    sb_append_n(&sb, buf, 3);
                }
            } else {
                sb_append_n(&sb, &e, 1);
                (*p)++;
            }
        } else {
            sb_append_n(&sb, *p, 1);
            (*p)++;
        }
    }
    if (**p != '"') {
        sb_free(&sb);
        return NULL;
    }
    (*p)++;
    return sb.data;
}

static JVal *parse_jval(const char **p);

static JVal *parse_jarr(const char **p) {
    (*p)++; /* '[' */
    JVal *v = j_alloc(J_ARR);
    skip_ws(p);
    if (**p == ']') {
        (*p)++;
        return v;
    }
    for (;;) {
        JVal *item = parse_jval(p);
        if (!item) {
            j_free(v);
            return NULL;
        }
        if (v->u.arr.count == v->u.arr.cap) {
            size_t ncap = v->u.arr.cap ? v->u.arr.cap * 2 : 8;
            v->u.arr.items = (JVal **)realloc(v->u.arr.items, ncap * sizeof(JVal *));
            if (!v->u.arr.items) exit(1);
            v->u.arr.cap = ncap;
        }
        v->u.arr.items[v->u.arr.count++] = item;
        skip_ws(p);
        if (**p == ',') {
            (*p)++;
            continue;
        }
        if (**p == ']') {
            (*p)++;
            return v;
        }
        j_free(v);
        return NULL;
    }
}

static JVal *parse_jobj(const char **p) {
    (*p)++; /* '{' */
    JVal *v = j_alloc(J_OBJ);
    skip_ws(p);
    if (**p == '}') {
        (*p)++;
        return v;
    }
    for (;;) {
        skip_ws(p);
        char *key = parse_jstr(p);
        if (!key) {
            j_free(v);
            return NULL;
        }
        skip_ws(p);
        if (**p != ':') {
            free(key);
            j_free(v);
            return NULL;
        }
        (*p)++;
        JVal *val = parse_jval(p);
        if (!val) {
            free(key);
            j_free(v);
            return NULL;
        }
        if (v->u.obj.count == v->u.obj.cap) {
            size_t ncap = v->u.obj.cap ? v->u.obj.cap * 2 : 8;
            v->u.obj.members = (JMember *)realloc(v->u.obj.members, ncap * sizeof(JMember));
            if (!v->u.obj.members) exit(1);
            v->u.obj.cap = ncap;
        }
        v->u.obj.members[v->u.obj.count].key = key;
        v->u.obj.members[v->u.obj.count].val = val;
        v->u.obj.count++;
        skip_ws(p);
        if (**p == ',') {
            (*p)++;
            continue;
        }
        if (**p == '}') {
            (*p)++;
            return v;
        }
        j_free(v);
        return NULL;
    }
}

static JVal *parse_jval(const char **p) {
    skip_ws(p);
    char c = **p;
    if (!c) return NULL;
    if (c == '{') return parse_jobj(p);
    if (c == '[') return parse_jarr(p);
    if (c == '"') {
        char *s = parse_jstr(p);
        if (!s) return NULL;
        JVal *v = j_alloc(J_STR);
        v->u.str = s;
        return v;
    }
    if (strncmp(*p, "true", 4) == 0) {
        *p += 4;
        JVal *v = j_alloc(J_BOOL);
        v->u.b = true;
        return v;
    }
    if (strncmp(*p, "false", 5) == 0) {
        *p += 5;
        JVal *v = j_alloc(J_BOOL);
        v->u.b = false;
        return v;
    }
    if (strncmp(*p, "null", 4) == 0) {
        *p += 4;
        return j_alloc(J_NULL);
    }
    if (c == '-' || isdigit((unsigned char)c)) {
        char *end = NULL;
        double num = strtod(*p, &end);
        if (end == *p) return NULL;
        *p = end;
        JVal *v = j_alloc(J_NUM);
        v->u.num = num;
        return v;
    }
    return NULL;
}

static JVal *j_get(const JVal *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (size_t i = 0; i < obj->u.obj.count; ++i) {
        if (strcmp(obj->u.obj.members[i].key, key) == 0) {
            return obj->u.obj.members[i].val;
        }
    }
    return NULL;
}

static const char *j_str(const JVal *obj, const char *key) {
    JVal *v = j_get(obj, key);
    return (v && v->type == J_STR) ? v->u.str : NULL;
}

static double j_num(const JVal *obj, const char *key, double def) {
    JVal *v = j_get(obj, key);
    return (v && v->type == J_NUM) ? v->u.num : def;
}

static bool j_bool(const JVal *obj, const char *key, bool def) {
    JVal *v = j_get(obj, key);
    return (v && v->type == J_BOOL) ? v->u.b : def;
}

/* ---------------- Herdr Named Pipe RPC ---------------- */

static char g_pipe_path[MAX_PATH + 64];
static unsigned long g_req_seq = 0;

static bool init_pipe_path(void) {
    char sock_path[MAX_PATH + 32];
    DWORD n = GetEnvironmentVariableA("HERDR_SOCKET_PATH", sock_path, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        char appdata[MAX_PATH];
        DWORD a = GetEnvironmentVariableA("APPDATA", appdata, sizeof(appdata));
        if (a == 0 || a >= sizeof(appdata)) return false;
        int len = snprintf(sock_path, sizeof(sock_path), "%s\\herdr\\herdr.sock", appdata);
        if (len < 0 || (size_t)len >= sizeof(sock_path)) return false;
    }
    int plen = snprintf(g_pipe_path, sizeof(g_pipe_path), "\\\\.\\pipe\\%s", sock_path);
    return plen > 0 && (size_t)plen < sizeof(g_pipe_path);
}

static JVal *herdr_rpc(const char *method, const char *params_json) {
    HANDLE h = CreateFileA(
        g_pipe_path,
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        OPEN_EXISTING,
        0,
        NULL
    );
    if (h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_PIPE_BUSY) {
            if (!WaitNamedPipeA(g_pipe_path, 2000)) return NULL;
            h = CreateFileA(g_pipe_path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        }
        if (h == INVALID_HANDLE_VALUE) return NULL;
    }

    StrBuf req;
    sb_init(&req, 256);
    char idbuf[32];
    snprintf(idbuf, sizeof(idbuf), "eq_%lu", ++g_req_seq);
    sb_append(&req, "{\"id\":");
    sb_append_json_str(&req, idbuf);
    sb_append(&req, ",\"method\":");
    sb_append_json_str(&req, method);
    sb_append(&req, ",\"params\":");
    sb_append(&req, params_json ? params_json : "{}");
    sb_append(&req, "}\n");

    DWORD written = 0;
    BOOL ok = WriteFile(h, req.data, (DWORD)req.len, &written, NULL);
    sb_free(&req);
    if (!ok || written == 0) {
        CloseHandle(h);
        return NULL;
    }

    StrBuf resp;
    sb_init(&resp, 4096);
    char chunk[4096];
    for (;;) {
        DWORD got = 0;
        BOOL r = ReadFile(h, chunk, sizeof(chunk), &got, NULL);
        if (got > 0) {
            sb_append_n(&resp, chunk, got);
            if (memchr(chunk, '\n', got) != NULL) break;
        }
        if (!r) break;
    }
    CloseHandle(h);

    const char *p = resp.data;
    JVal *root = parse_jval(&p);
    sb_free(&resp);
    if (!root) return NULL;
    if (j_get(root, "error")) {
        j_free(root);
        return NULL;
    }
    return root;
}

/* ---------------- Layout & Adaptive Grid Planning ---------------- */

typedef struct {
    char id[64];
    int x, y, w, h;
} PaneInfo;

typedef enum {
    MODE_ROWS, /* outer splits: down, inner splits: right */
    MODE_COLS  /* outer splits: right, inner splits: down */
} GridMode;

typedef struct {
    GridMode mode;
    int groups;
    int counts[64];
} GridPlan;

static int cmp_row_major(const void *a, const void *b) {
    const PaneInfo *pa = (const PaneInfo *)a;
    const PaneInfo *pb = (const PaneInfo *)b;
    if (pa->y != pb->y) return (pa->y < pb->y) ? -1 : 1;
    if (pa->x != pb->x) return (pa->x < pb->x) ? -1 : 1;
    return strcmp(pa->id, pb->id);
}

static int cmp_col_major(const void *a, const void *b) {
    const PaneInfo *pa = (const PaneInfo *)a;
    const PaneInfo *pb = (const PaneInfo *)b;
    if (pa->x != pb->x) return (pa->x < pb->x) ? -1 : 1;
    if (pa->y != pb->y) return (pa->y < pb->y) ? -1 : 1;
    return strcmp(pa->id, pb->id);
}

static GridPlan choose_grid(int n, int w, int h) {
    GridPlan plan;
    memset(&plan, 0, sizeof(plan));

    /* Terminal characters are roughly 1:2 (height ~ 2 * width in pixels). */
    double px_w = (double)(w > 0 ? w : 1);
    double px_h = (double)(h > 0 ? h : 1) * 2.0;

    int best_c = n, best_r = 1;
    double best_score = 1e30;

    for (int c = 1; c <= n; ++c) {
        if (n % c != 0) continue;
        int r = n / c;
        double cw = px_w / c;
        double ch = px_h / r;
        double ratio = (cw > ch) ? (cw / ch) : (ch / cw);
        double strip_penalty = (n >= 4 && (c == 1 || r == 1)) ? 1.35 : 1.0;
        double size_penalty = 1.0;
        if (((double)w / c) < 40.0) size_penalty *= 2.0;
        if (((double)h / r) < 10.0) size_penalty *= 2.0;
        double score = ratio * strip_penalty * size_penalty;
        if (score < best_score) {
            best_score = score;
            best_c = c;
            best_r = r;
        }
    }

    if (n < 5 || (best_c > 1 && best_r > 1)) {
        if (best_r == 1) {
            /* Single row of best_c columns */
            plan.mode = MODE_ROWS;
            plan.groups = 1;
            plan.counts[0] = best_c;
        } else if (best_c == 1) {
            /* Single column of best_r rows */
            plan.mode = MODE_COLS;
            plan.groups = 1;
            plan.counts[0] = best_r;
        } else if (px_w >= px_h) {
            plan.mode = MODE_ROWS;
            plan.groups = best_r;
            for (int i = 0; i < best_r; ++i) plan.counts[i] = best_c;
        } else {
            plan.mode = MODE_COLS;
            plan.groups = best_c;
            for (int i = 0; i < best_c; ++i) plan.counts[i] = best_r;
        }
        return plan;
    }

    /* Prime n >= 5 (or no good 2D factor): balanced 2D rows (landscape) or cols (portrait). */
    if (px_w >= px_h) {
        int rows = (int)llround(sqrt((double)n * px_h / px_w));
        if (rows < 2) rows = 2;
        if (rows > n) rows = n;
        int base = n / rows;
        int rem = n % rows;
        plan.mode = MODE_ROWS;
        plan.groups = rows;
        for (int i = 0; i < rows; ++i) plan.counts[i] = base + (i < rem ? 1 : 0);
    } else {
        int cols = (int)llround(sqrt((double)n * px_w / px_h));
        if (cols < 2) cols = 2;
        if (cols > n) cols = n;
        int base = n / cols;
        int rem = n % cols;
        plan.mode = MODE_COLS;
        plan.groups = cols;
        for (int i = 0; i < cols; ++i) plan.counts[i] = base + (i < rem ? 1 : 0);
    }
    return plan;
}

static bool is_landscape(int w, int h) {
    /* Same aspect test as choose_grid: cells are about twice as tall as wide. */
    return (double)w >= 2.0 * (double)h;
}

/* One row of columns on a landscape tab, one column of rows on a portrait tab. */
static GridPlan strip_plan(int n, bool landscape) {
    GridPlan plan;
    memset(&plan, 0, sizeof(plan));
    plan.mode = landscape ? MODE_ROWS : MODE_COLS;
    plan.groups = 1;
    plan.counts[0] = n;
    return plan;
}

/* A strip is offered only when every pane keeps the size choose_grid treats as
   usable and Herdr's 0.1 minimum split ratio still allows equal shares. */
static bool strip_fits(int n, int w, int h, bool landscape) {
    if (n > 10) return false;
    return landscape ? (double)w / n >= 40.0 : (double)h / n >= 10.0;
}

/* ---------------- Tree Analysis & In-place Ratio Equalizer ---------------- */

static int count_leaves(const JVal *node) {
    const char *t = j_str(node, "type");
    if (!t) return 0;
    if (strcmp(t, "pane") == 0) return 1;
    if (strcmp(t, "split") == 0) {
        return count_leaves(j_get(node, "first")) + count_leaves(j_get(node, "second"));
    }
    return 0;
}

static bool tree_is_uniform_dir(const JVal *node, const char *dir) {
    const char *t = j_str(node, "type");
    if (!t) return false;
    if (strcmp(t, "pane") == 0) return true;
    if (strcmp(t, "split") != 0) return false;
    const char *d = j_str(node, "direction");
    if (!d || strcmp(d, dir) != 0) return false;
    return tree_is_uniform_dir(j_get(node, "first"), dir) &&
           tree_is_uniform_dir(j_get(node, "second"), dir);
}

static bool collect_spine_groups(
    const JVal *node,
    const char *outer_dir,
    const char *inner_dir,
    const JVal **out_groups,
    int *out_count,
    int max_groups
) {
    const char *t = j_str(node, "type");
    if (!t) return false;
    if (strcmp(t, "pane") == 0) {
        if (*out_count >= max_groups) return false;
        out_groups[(*out_count)++] = node;
        return true;
    }
    if (strcmp(t, "split") != 0) return false;
    const char *d = j_str(node, "direction");
    if (!d) return false;
    if (strcmp(d, inner_dir) == 0) {
        if (!tree_is_uniform_dir(node, inner_dir)) return false;
        if (*out_count >= max_groups) return false;
        out_groups[(*out_count)++] = node;
        return true;
    }
    if (strcmp(d, outer_dir) == 0) {
        return collect_spine_groups(j_get(node, "first"), outer_dir, inner_dir, out_groups, out_count, max_groups) &&
               collect_spine_groups(j_get(node, "second"), outer_dir, inner_dir, out_groups, out_count, max_groups);
    }
    return false;
}

static bool tree_matches_plan(const JVal *root, const GridPlan *plan) {
    const char *outer_dir = (plan->mode == MODE_ROWS) ? "down" : "right";
    const char *inner_dir = (plan->mode == MODE_ROWS) ? "right" : "down";
    if (plan->groups == 1) {
        return tree_is_uniform_dir(root, inner_dir) && count_leaves(root) == plan->counts[0];
    }
    const JVal *groups[64];
    int ng = 0;
    if (!collect_spine_groups(root, outer_dir, inner_dir, groups, &ng, 64)) return false;
    if (ng != plan->groups) return false;
    for (int i = 0; i < ng; ++i) {
        if (count_leaves(groups[i]) != plan->counts[i]) return false;
    }
    return true;
}

static bool plan_matches(const JVal *root, const GridPlan *plan) {
    if (tree_matches_plan(root, plan)) return true;
    if (plan->groups < 2) return false;
    for (int i = 0; i < plan->groups; ++i) {
        if (plan->counts[i] != plan->groups) return false;
    }
    /* A square grid also counts when its rows and columns are transposed. */
    GridPlan alt = *plan;
    alt.mode = (plan->mode == MODE_ROWS) ? MODE_COLS : MODE_ROWS;
    return tree_matches_plan(root, &alt);
}

static bool set_split_ratio(const char *pane_id, const bool *path, int depth, double ratio) {
    StrBuf p;
    sb_init(&p, 128);
    sb_append(&p, "{\"pane_id\":");
    sb_append_json_str(&p, pane_id);
    sb_append(&p, ",\"path\":[");
    for (int i = 0; i < depth; ++i) {
        if (i > 0) sb_append(&p, ",");
        sb_append(&p, path[i] ? "true" : "false");
    }
    char rbuf[48];
    snprintf(rbuf, sizeof(rbuf), "],\"ratio\":%.8f}", ratio);
    sb_append(&p, rbuf);
    JVal *res = herdr_rpc("layout.set_split_ratio", p.data);
    sb_free(&p);
    if (!res) return false;
    j_free(res);
    return true;
}

#define RATIO_TOLERANCE 1e-3

/* Herdr clamps stored split ratios to [0.1, 0.9]. */
static double split_target(int l, int r) {
    double t = (double)l / (double)(l + r);
    return t < 0.1 ? 0.1 : (t > 0.9 ? 0.9 : t);
}

static bool tree_is_equal(const JVal *node) {
    const char *t = j_str(node, "type");
    if (!t || strcmp(t, "split") != 0) return true;
    const JVal *first = j_get(node, "first");
    const JVal *second = j_get(node, "second");
    double target = split_target(count_leaves(first), count_leaves(second));
    return fabs(target - j_num(node, "ratio", -1.0)) <= RATIO_TOLERANCE &&
           tree_is_equal(first) && tree_is_equal(second);
}

static bool equalize_tree_in_place(const JVal *node, const char *pane_id, bool *path, int depth) {
    const char *t = j_str(node, "type");
    if (!t || strcmp(t, "split") != 0) return true;
    const JVal *first = j_get(node, "first");
    const JVal *second = j_get(node, "second");

    path[depth] = false;
    if (!equalize_tree_in_place(first, pane_id, path, depth + 1)) return false;
    path[depth] = true;
    if (!equalize_tree_in_place(second, pane_id, path, depth + 1)) return false;

    int l = count_leaves(first);
    int r = count_leaves(second);
    if (l <= 0 || r <= 0) return true;
    double target = split_target(l, r);
    double cur = j_num(node, "ratio", -1.0);
    if (fabs(target - cur) > RATIO_TOLERANCE) {
        if (!set_split_ratio(pane_id, path, depth, target)) return false;
    }
    return true;
}

/* ---------------- Move-based Adaptive Grid Builder ---------------- */

static bool move_to_new_tab(const char *pane_id, const char *workspace_id, char *out_tab, size_t out_tab_sz) {
    StrBuf p;
    sb_init(&p, 192);
    sb_append(&p, "{\"pane_id\":");
    sb_append_json_str(&p, pane_id);
    sb_append(&p, ",\"destination\":{\"type\":\"new_tab\",\"workspace_id\":");
    sb_append_json_str(&p, workspace_id);
    sb_append(&p, ",\"label\":\"_eq\"},\"focus\":false}");
    JVal *res = herdr_rpc("pane.move", p.data);
    sb_free(&p);
    if (!res) return false;
    const JVal *r = j_get(res, "result");
    const JVal *mr = j_get(r, "move_result");
    const JVal *pane = j_get(mr, "pane");
    const char *tid = j_str(pane, "tab_id");
    bool ok = false;
    if (tid && strlen(tid) < out_tab_sz) {
        strcpy(out_tab, tid);
        ok = true;
    }
    j_free(res);
    return ok;
}

static bool move_to_tab(
    const char *pane_id,
    const char *tab_id,
    const char *target_pane_id,
    const char *split_dir,
    double ratio
) {
    StrBuf p;
    sb_init(&p, 256);
    sb_append(&p, "{\"pane_id\":");
    sb_append_json_str(&p, pane_id);
    sb_append(&p, ",\"destination\":{\"type\":\"tab\",\"tab_id\":");
    sb_append_json_str(&p, tab_id);
    if (target_pane_id) {
        sb_append(&p, ",\"target_pane_id\":");
        sb_append_json_str(&p, target_pane_id);
    }
    sb_append(&p, ",\"split\":");
    sb_append_json_str(&p, split_dir);
    if (ratio > 0.0) {
        char rbuf[48];
        snprintf(rbuf, sizeof(rbuf), ",\"ratio\":%.8f", ratio);
        sb_append(&p, rbuf);
    }
    sb_append(&p, "},\"focus\":false}");
    JVal *res = herdr_rpc("pane.move", p.data);
    sb_free(&p);
    if (!res) return false;
    j_free(res);
    return true;
}

static bool focus_pane(const char *pane_id) {
    StrBuf p;
    sb_init(&p, 96);
    sb_append(&p, "{\"pane_id\":");
    sb_append_json_str(&p, pane_id);
    sb_append(&p, "}");
    JVal *res = herdr_rpc("pane.focus", p.data);
    sb_free(&p);
    if (!res) return false;
    j_free(res);
    return true;
}

static bool unzoom_pane(const char *pane_id) {
    StrBuf p;
    sb_init(&p, 96);
    sb_append(&p, "{\"pane_id\":");
    sb_append_json_str(&p, pane_id);
    sb_append(&p, ",\"mode\":\"off\"}");
    JVal *res = herdr_rpc("pane.zoom", p.data);
    sb_free(&p);
    if (!res) return false;
    j_free(res);
    return true;
}

/* Rebuild the tab as `plan`, filling panes in array order. panes[0] stays in its
   tab; the others pass through a staging tab, so their terminals keep running. */
static int reflow(
    const PaneInfo *panes,
    int n,
    const GridPlan *plan,
    const char *ws_id,
    const char *tab_id,
    const char *focus_id
) {
    char tmp_tab[64];
    if (!move_to_new_tab(panes[1].id, ws_id, tmp_tab, sizeof(tmp_tab))) return 1;
    for (int i = 2; i < n; ++i) {
        if (!move_to_tab(panes[i].id, tmp_tab, NULL, "right", -1.0)) return 1;
    }

    const char *outer_dir = (plan->mode == MODE_ROWS) ? "down" : "right";
    const char *inner_dir = (plan->mode == MODE_ROWS) ? "right" : "down";

    /* Map group offsets */
    int group_start[64];
    int offset = 0;
    for (int g = 0; g < plan->groups; ++g) {
        group_start[g] = offset;
        offset += plan->counts[g];
    }

    /* 1. Build outer spine using each group's first pane. */
    int remaining = n;
    for (int g = 1; g < plan->groups; ++g) {
        int prev_cnt = plan->counts[g - 1];
        double ratio = (double)prev_cnt / (double)remaining;
        if (!move_to_tab(
                panes[group_start[g]].id,
                tab_id,
                panes[group_start[g - 1]].id,
                outer_dir,
                ratio
            )) {
            return 1;
        }
        remaining -= prev_cnt;
    }

    /* 2. Fill panes inside each group. */
    for (int g = 0; g < plan->groups; ++g) {
        int cnt = plan->counts[g];
        int base = group_start[g];
        for (int j = 1; j < cnt; ++j) {
            double ratio = 1.0 / (double)(cnt - j + 1);
            if (!move_to_tab(
                    panes[base + j].id,
                    tab_id,
                    panes[base + j - 1].id,
                    inner_dir,
                    ratio
                )) {
                return 1;
            }
        }
    }

    focus_pane(focus_id);
    return 0;
}

static int run(int argc, char **argv) {
    const char *arg_pane = NULL;
    bool keep_tree = false;

    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--pane") == 0 || strcmp(argv[i], "-p") == 0) && i + 1 < argc) {
            arg_pane = argv[++i];
        } else if (strcmp(argv[i], "--keep-tree") == 0) {
            keep_tree = true;
        }
    }

    char env_pane[64];
    if (!arg_pane || !*arg_pane) {
        DWORD n = GetEnvironmentVariableA("HERDR_ACTIVE_PANE_ID", env_pane, sizeof(env_pane));
        if (n > 0 && n < sizeof(env_pane)) {
            arg_pane = env_pane;
        } else {
            n = GetEnvironmentVariableA("HERDR_PANE_ID", env_pane, sizeof(env_pane));
            if (n > 0 && n < sizeof(env_pane)) arg_pane = env_pane;
        }
    }

    if (!init_pipe_path()) return 1;

    StrBuf lp;
    sb_init(&lp, 96);
    if (arg_pane && *arg_pane) {
        sb_append(&lp, "{\"pane_id\":");
        sb_append_json_str(&lp, arg_pane);
        sb_append(&lp, "}");
    } else {
        sb_append(&lp, "{}");
    }

    JVal *layout_resp = herdr_rpc("pane.layout", lp.data);
    JVal *export_resp = herdr_rpc("layout.export", lp.data);
    sb_free(&lp);

    if (!layout_resp || !export_resp) {
        j_free(layout_resp);
        j_free(export_resp);
        return 1;
    }

    const JVal *layout = j_get(j_get(layout_resp, "result"), "layout");
    const JVal *exp = j_get(j_get(export_resp, "result"), "layout");
    if (!layout || !exp) {
        j_free(layout_resp);
        j_free(export_resp);
        return 1;
    }

    const char *ws_id = j_str(layout, "workspace_id");
    const char *tab_id = j_str(layout, "tab_id");
    const char *focused_id = j_str(layout, "focused_pane_id");
    bool zoomed = j_bool(layout, "zoomed", false);
    const JVal *area = j_get(layout, "area");
    int area_w = (int)j_num(area, "width", 0);
    int area_h = (int)j_num(area, "height", 0);
    const JVal *jpanes = j_get(layout, "panes");
    const JVal *tree_root = j_get(exp, "root");

    if (!ws_id || !tab_id || !focused_id || !jpanes || jpanes->type != J_ARR || !tree_root) {
        j_free(layout_resp);
        j_free(export_resp);
        return 1;
    }

    int n = (int)jpanes->u.arr.count;
    if (n <= 1 || n > 64) {
        j_free(layout_resp);
        j_free(export_resp);
        return 0;
    }

    if (zoomed) {
        unzoom_pane(focused_id);
    }

    if (keep_tree) {
        bool path[64];
        bool ok = equalize_tree_in_place(tree_root, focused_id, path, 0);
        j_free(layout_resp);
        j_free(export_resp);
        return ok ? 0 : 1;
    }

    GridPlan grid = choose_grid(n, area_w, area_h);
    bool landscape = is_landscape(area_w, area_h);
    GridPlan strip = strip_plan(n, landscape);
    /* Pressing again on an already equal grid switches to a single strip along the
       longer side, and pressing on an equal strip switches back. A zoomed tab only
       unzooms and equalizes, since its layout was not visible. */
    bool can_toggle = grid.groups > 1 && strip_fits(n, area_w, area_h, landscape);
    bool settled = !zoomed && tree_is_equal(tree_root);
    bool on_grid = plan_matches(tree_root, &grid);
    bool on_strip = can_toggle && tree_matches_plan(tree_root, &strip);

    if ((on_grid || on_strip) && !(can_toggle && settled)) {
        bool path[64];
        bool ok = equalize_tree_in_place(tree_root, focused_id, path, 0);
        j_free(layout_resp);
        j_free(export_resp);
        return ok ? 0 : 1;
    }

    const GridPlan *target = &grid;
    bool col_major = (grid.mode == MODE_COLS && grid.groups >= 2) ||
                     (grid.mode == MODE_ROWS && grid.groups == 1);
    if (on_grid) {
        target = &strip;
        /* Reading order along the strip, so toggling back rebuilds the same grid. */
        col_major = !landscape;
    }

    PaneInfo panes[64];
    for (int i = 0; i < n; ++i) {
        const JVal *pobj = jpanes->u.arr.items[i];
        const char *pid = j_str(pobj, "pane_id");
        const JVal *rect = j_get(pobj, "rect");
        if (!pid || !rect || strlen(pid) >= sizeof(panes[i].id)) {
            j_free(layout_resp);
            j_free(export_resp);
            return 1;
        }
        strcpy(panes[i].id, pid);
        panes[i].x = (int)j_num(rect, "x", 0);
        panes[i].y = (int)j_num(rect, "y", 0);
        panes[i].w = (int)j_num(rect, "width", 0);
        panes[i].h = (int)j_num(rect, "height", 0);
    }

    qsort(panes, (size_t)n, sizeof(PaneInfo), col_major ? cmp_col_major : cmp_row_major);

    /* Copy IDs before freeing JSON */
    char ws_copy[64], tab_copy[64], focus_copy[64];
    snprintf(ws_copy, sizeof(ws_copy), "%s", ws_id);
    snprintf(tab_copy, sizeof(tab_copy), "%s", tab_id);
    snprintf(focus_copy, sizeof(focus_copy), "%s", focused_id);
    j_free(layout_resp);
    j_free(export_resp);

    return reflow(panes, n, target, ws_copy, tab_copy, focus_copy);
}

int main(int argc, char **argv) {
    /* Herdr runs shell commands detached, so a quick double press starts two copies.
       Serialize them: the second press must see the first one's finished layout. */
    HANDLE lock = CreateMutexA(NULL, FALSE, "Local\\herdr-equalize-layout");
    if (!lock) return 1;
    DWORD wait = WaitForSingleObject(lock, 5000);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(lock);
        return 1;
    }
    int rc = run(argc, argv);
    ReleaseMutex(lock);
    CloseHandle(lock);
    return rc;
}
