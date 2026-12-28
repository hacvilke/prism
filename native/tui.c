/* tui.c - PRISM's terminal user interface.

   Everything you see is drawn by hand into an off-screen cell buffer and then
   flushed as a minimal set of escape sequences, so frames never flicker and a
   resize costs nothing.  The console itself is abstracted in term.c; this file
   knows nothing about Win32 or termios.

   Views:  Editor | Render | Mesh | Passes | Stats | Help
   The pipeline is executed once up front, capturing a snapshot of the mesh and
   a thumbnail after every optimisation pass; the UI then replays that history
   with a scrubbable timeline so you can watch a sphere become a 476-triangle
   sphere and inspect any intermediate state. */
#include "prism.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* The newest release tag the background check has seen, or NULL.  Read once at
   startup from the cache directory: the UI thread never touches the network. */
static const char *g_upd;

/* ------------------------------------------------------------------ colour */
#define RGB(r, g, b) ((uint32_t)(((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))
enum { A_BOLD = 1, A_DIM = 2, A_REV = 4, A_UL = 8 };

static struct {
    uint32_t bg, panel, panel_hi, line, line_hi, text, dim, faint;
    uint32_t accent, accent2, ok, warn, err, violet, cyan;
} TH;

static void theme_init(void)
{
    TH.bg = RGB(0x0a, 0x0e, 0x14);
    TH.panel = RGB(0x0e, 0x15, 0x1e);
    TH.panel_hi = RGB(0x14, 0x1e, 0x2a);
    TH.line = RGB(0x22, 0x2f, 0x3f);
    TH.line_hi = RGB(0x38, 0x52, 0x6d);
    TH.text = RGB(0xc9, 0xd6, 0xe4);
    TH.dim = RGB(0x74, 0x86, 0x9c);
    TH.faint = RGB(0x45, 0x57, 0x6c);
    TH.accent = RGB(0x3f, 0xd0, 0xad);
    TH.accent2 = RGB(0x6e, 0xa8, 0xff);
    TH.ok = RGB(0x63, 0xc9, 0x8c);
    TH.warn = RGB(0xe6, 0xb3, 0x4a);
    TH.err = RGB(0xe2, 0x58, 0x5e);
    TH.violet = RGB(0xb9, 0x8c, 0xf0);
    TH.cyan = RGB(0x5f, 0xd4, 0xe0);
}

/* ------------------------------------------------------------------ screen */
typedef struct { uint32_t ch, fg, bg; unsigned char attr; } Cell;
typedef struct { int w, h; Cell *c; } Screen;

static Screen g_scr, g_prev;
static Screen *S;

static void scr_alloc(Screen *s, int w, int h)
{
    free(s->c);
    s->w = w;
    s->h = h;
    s->c = (Cell *)malloc(sizeof(Cell) * (size_t)(w * h));
    memset(s->c, 0, sizeof(Cell) * (size_t)(w * h));
}

static void scr_free(Screen *s) { free(s->c); s->c = NULL; s->w = s->h = 0; }

static void scr_clear(uint32_t bg)
{
    int n = S->w * S->h, i;
    Cell c;
    c.ch = ' ';
    c.fg = TH.text;
    c.bg = bg;
    c.attr = 0;
    for (i = 0; i < n; i++) S->c[i] = c;
}

static void px(int x, int y, uint32_t ch, uint32_t fg, uint32_t bg, int attr)
{
    if (x < 0 || y < 0 || x >= S->w || y >= S->h) return;
    Cell *c = &S->c[y * S->w + x];
    c->ch = ch;
    c->fg = fg;
    c->bg = bg;
    c->attr = (unsigned char)attr;
}

static void fill(int x, int y, int w, int h, uint32_t bg)
{
    int i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) px(x + i, y + j, ' ', TH.text, bg, 0);
}

/* --------------------------------------------------------------- charset */
typedef struct {
    const char *h, *v, *tl, *tr, *bl, *br;
    const char *td, *tu, *tl2, *tr2, *cross;
    const char *bullet, *dot, *arrow, *check;
    const char *full, *empty;
    const char *eighth[8];
    const char *spark[8];
} Charset;

static Charset CS_UTF8 = {
    "\xe2\x94\x80", "\xe2\x94\x82", "\xe2\x94\x8c", "\xe2\x94\x90", "\xe2\x94\x94", "\xe2\x94\x98",
    "\xe2\x94\xac", "\xe2\x94\xb4", "\xe2\x94\x9c", "\xe2\x94\xa4", "\xe2\x94\xbc",
    "\xe2\x80\xa2", "\xc2\xb7", "\xe2\x86\x92", "\xe2\x9c\x93",
    "\xe2\x96\x88", "\xe2\x96\x91",
    {"", "\xe2\x96\x8f", "\xe2\x96\x8e", "\xe2\x96\x8d", "\xe2\x96\x8c",
     "\xe2\x96\x8b", "\xe2\x96\x8a", "\xe2\x96\x89"},
    {"\xe2\x96\x81", "\xe2\x96\x82", "\xe2\x96\x83", "\xe2\x96\x84",
     "\xe2\x96\x85", "\xe2\x96\x86", "\xe2\x96\x87", "\xe2\x96\x88"}
};

static Charset CS_ASCII = {
    "-", "|", "+", "+", "+", "+",
    "+", "+", "+", "+", "+",
    "*", ".", ">", "v",
    "#", ".",
    {"", "#", "#", "#", "#", "#", "#", "#"},
    {".", ":", "-", "=", "+", "*", "#", "@"}
};

static Charset *CS = &CS_UTF8;

/* UTF-8 helpers ---------------------------------------------------------- */
static int u8len(unsigned char b)
{
    if (b < 0x80) return 1;
    if ((b & 0xE0) == 0xC0) return 2;
    if ((b & 0xF0) == 0xE0) return 3;
    if ((b & 0xF8) == 0xF0) return 4;
    return 1;
}

static unsigned u8dec(const char *s, int *consumed)
{
    const unsigned char *p = (const unsigned char *)s;
    int n = u8len(p[0]);
    unsigned cp = p[0];
    int i;
    if (n == 1) { *consumed = 1; return cp; }
    cp &= (unsigned)(0x7F >> n);
    for (i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) { *consumed = i; return cp; }
        cp = (cp << 6) | (unsigned)(p[i] & 0x3F);
    }
    *consumed = n;
    return cp;
}

static int cp_width(unsigned cp)
{
    if (cp == 0) return 0;
    if (cp < 32) return 0;
    if (cp < 0x1100) return 1;
    if (cp >= 0x2500 && cp <= 0x25FF) return 1;   /* box drawing + blocks */
    if (cp >= 0x2580 && cp <= 0x259F) return 1;
    if (cp >= 0x2800 && cp <= 0x28FF) return 1;   /* braille */
    if (cp >= 0x4E00 && cp <= 0xA4CF) return 2;
    if (cp >= 0xAC00 && cp <= 0xD7A3) return 2;
    if (cp >= 0xF900 && cp <= 0xFAFF) return 2;
    if (cp >= 0xFE30 && cp <= 0xFE6F) return 2;
    if (cp >= 0xFF00 && cp <= 0xFF60) return 2;
    if (cp >= 0x1F300 && cp <= 0x1FAFF) return 2;
    return 1;
}

static int strcols(const char *s)
{
    int w = 0;
    if (!s) return 0;
    while (*s) {
        int used;
        unsigned cp = u8dec(s, &used);
        w += cp_width(cp);
        s += used;
    }
    return w;
}

/* In ASCII mode any decorative punctuation in a literal is folded down to a
   plain character, so no UTF-8 byte ever reaches a non-UTF-8 console. */
static unsigned ascii_fold(unsigned cp)
{
    switch (cp) {
    case 0x2190: return '<';
    case 0x2191: return '^';
    case 0x2192: return '>';
    case 0x2193: return 'v';
    case 0x00B7: case 0x2022: case 0x2027: return '.';
    case 0x00B0: return ' ';
    case 0x2713: return '+';
    case 0x2588: return '#';
    }
    if (cp >= 0x2010 && cp <= 0x203A) return '-';
    if (cp >= 0x2500 && cp <= 0x257F) return '+';
    if (cp >= 0x2580 && cp <= 0x259F) return '#';
    return cp;
}

/* draws a UTF-8 string, returns the column just past it */
static int put_str(int x, int y, int maxw, const char *str, uint32_t fg, uint32_t bg, int attr)
{
    int col = x;
    while (*str && col < x + maxw) {
        int used;
        unsigned cp = u8dec(str, &used);
        if (CS == &CS_ASCII) cp = ascii_fold(cp);
        int w = cp_width(cp);
        if (col + w > x + maxw) break;
        px(col, y, cp, fg, bg, attr);
        if (w == 2) px(col + 1, y, 0, fg, bg, attr);   /* continuation marker */
        col += w;
        str += used;
    }
    return col;
}


static void put_right(int xr, int y, const char *str, uint32_t fg, uint32_t bg, int attr)
{
    put_str(xr - strcols(str), y, strcols(str) + 1, str, fg, bg, attr);
}

/* ------------------------------------------------------------- low level */
static void term_sgr(char *buf, size_t cap, uint32_t fg, uint32_t bg, int attr, int depth,
                     uint32_t *last_fg, uint32_t *last_bg, int *last_attr)
{
    size_t n = 0;
    if (depth == 0) {
        if (attr & A_BOLD) n += (size_t)snprintf(buf + n, cap - n, "\x1b[1m");
        *last_attr = attr;
        return;
    }
    if (fg != *last_fg || bg != *last_bg || attr != *last_attr) {
        n += (size_t)snprintf(buf + n, cap - n, "\x1b[0m");
        if (attr & A_BOLD) n += (size_t)snprintf(buf + n, cap - n, "\x1b[1m");
        if (attr & A_DIM) n += (size_t)snprintf(buf + n, cap - n, "\x1b[2m");
        if (attr & A_UL) n += (size_t)snprintf(buf + n, cap - n, "\x1b[4m");
        if (attr & A_REV) n += (size_t)snprintf(buf + n, cap - n, "\x1b[7m");
        if (depth >= 3) {
            n += (size_t)snprintf(buf + n, cap - n, "\x1b[38;2;%d;%d;%dm\x1b[48;2;%d;%d;%dm",
                                  (int)((fg >> 16) & 255), (int)((fg >> 8) & 255), (int)(fg & 255),
                                  (int)((bg >> 16) & 255), (int)((bg >> 8) & 255), (int)(bg & 255));
        } else if (depth == 2) {
            /* xterm-256: nearest entry of the 6x6x6 cube / grey ramp / system 16 */
            n += (size_t)snprintf(buf + n, cap - n, "\x1b[38;5;%d;48;5;%dm",
                                  prism_ansi256((int)((fg >> 16) & 255), (int)((fg >> 8) & 255),
                                                (int)(fg & 255)),
                                  prism_ansi256((int)((bg >> 16) & 255), (int)((bg >> 8) & 255),
                                                (int)(bg & 255)));
        } else {
            /* 16 colours.  30-37 / 40-47 for the dim half, 90-97 / 100-107 for
               the bright half - that is what a Windows console, an old xterm and
               the Linux console all understand. */
            int f = prism_ansi16((int)((fg >> 16) & 255), (int)((fg >> 8) & 255), (int)(fg & 255));
            int b = prism_ansi16((int)((bg >> 16) & 255), (int)((bg >> 8) & 255), (int)(bg & 255));
            n += (size_t)snprintf(buf + n, cap - n, "\x1b[%d;%dm",
                                  (prism_ansi_bright(f) ? 90 : 30) + (f & 7),
                                  (prism_ansi_bright(b) ? 100 : 40) + (b & 7));
        }
        *last_fg = fg;
        *last_bg = bg;
        *last_attr = attr;
    }
}

static void scr_flush(void)
{
    static char out[1 << 16];
    size_t n = 0;
    int x, y;
    int depth = term_colors();
    uint32_t last_fg = 0xFFFFFFFFu, last_bg = 0xFFFFFFFFu;
    int last_attr = -1;
    int cx = -1, cy = -1;

    if (g_prev.w != S->w || g_prev.h != S->h) {
        scr_alloc(&g_prev, S->w, S->h);
        memset(g_prev.c, 0, sizeof(Cell) * (size_t)(S->w * S->h));
        n += (size_t)snprintf(out + n, sizeof out - n, "\x1b[0m\x1b[2J");
    }

#define EMIT(s) do { size_t _l = strlen(s); if (n + _l + 64 > sizeof out) { term_write(out, n); n = 0; } memcpy(out + n, s, _l); n += _l; } while (0)

    for (y = 0; y < S->h; y++) {
        for (x = 0; x < S->w; x++) {
            Cell *c = &S->c[y * S->w + x];
            Cell *p = &g_prev.c[y * S->w + x];
            if (c->ch == p->ch && c->fg == p->fg && c->bg == p->bg && c->attr == p->attr) continue;
            if (x != cx || y != cy) {
                char seq[32];
                snprintf(seq, sizeof seq, "\x1b[%d;%dH", y + 1, x + 1);
                EMIT(seq);
                cx = x;
                cy = y;
            }
            char sgr[96];
            term_sgr(sgr, sizeof sgr, c->fg, c->bg, c->attr, depth, &last_fg, &last_bg, &last_attr);
            EMIT(sgr);
            /* encode the glyph */
            {
                unsigned cp = c->ch ? c->ch : ' ';
                char g[5];
                int gl;
                if (cp < 0x80) { g[0] = (char)cp; gl = 1; }
                else if (cp < 0x800) {
                    g[0] = (char)(0xC0 | (cp >> 6));
                    g[1] = (char)(0x80 | (cp & 0x3F));
                    gl = 2;
                } else if (cp < 0x10000) {
                    g[0] = (char)(0xE0 | (cp >> 12));
                    g[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    g[2] = (char)(0x80 | (cp & 0x3F));
                    gl = 3;
                } else {
                    g[0] = (char)(0xF0 | (cp >> 18));
                    g[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
                    g[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    g[3] = (char)(0x80 | (cp & 0x3F));
                    gl = 4;
                }
                if (n + (size_t)gl + 64 > sizeof out) { term_write(out, n); n = 0; }
                memcpy(out + n, g, (size_t)gl);
                n += (size_t)gl;
            }
            cx = x + cp_width(c->ch) > x ? x + cp_width(c->ch) : x + 1;
            *p = *c;
        }
    }
    if (n) term_write(out, n);
    term_flush();
#undef EMIT
}

/* --------------------------------------------------------------- widgets */
static void panel(int x, int y, int w, int h, const char *title, int focused)
{
    if (w < 4 || h < 3) {
        if (w > 0 && h > 0) fill(x, y, w, h, TH.panel);
        return;
    }
    uint32_t bc = focused ? TH.accent : TH.line;
    uint32_t bg = TH.panel;
    fill(x, y, w, h, bg);
    int i;
    for (i = 1; i < w - 1; i++) {
        put_str(x + i, y, 1, CS->h, bc, bg, 0);
        put_str(x + i, y + h - 1, 1, CS->h, bc, bg, 0);
    }
    for (i = 1; i < h - 1; i++) {
        put_str(x, y + i, 1, CS->v, bc, bg, 0);
        put_str(x + w - 1, y + i, 1, CS->v, bc, bg, 0);
    }
    put_str(x, y, 1, CS->tl, bc, bg, 0);
    put_str(x + w - 1, y, 1, CS->tr, bc, bg, 0);
    put_str(x, y + h - 1, 1, CS->bl, bc, bg, 0);
    put_str(x + w - 1, y + h - 1, 1, CS->br, bc, bg, 0);
    if (title && *title) {
        int tx = x + 2;
        px(tx - 1, y, ' ', title ? TH.text : bc, bg, 0);
        tx = put_str(tx, y, w - 4, title, focused ? TH.accent : TH.dim, bg, focused ? A_BOLD : 0);
        px(tx, y, ' ', TH.text, bg, 0);
    }
}

static void hsep(int x, int y, int w, uint32_t fg)
{
    int i;
    for (i = 0; i < w; i++) put_str(x + i, y, 1, CS->h, fg, TH.panel, 0);
}

static void bar(int x, int y, int w, double frac, uint32_t fg, uint32_t bg)
{
    if (w <= 0) return;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    double cells = frac * w;
    int whole = (int)cells;
    double rem = cells - whole;
    int i;
    uint32_t dim = fg == TH.accent ? RGB(0x1d, 0x4a, 0x42) : RGB(0x1c, 0x25, 0x30);
    for (i = 0; i < whole && i < w; i++) put_str(x + i, y, 1, CS->full, fg, bg, 0);
    if (whole < w) {
        int e = (int)(rem * 8.0);
        if (e > 0 && CS == &CS_UTF8) {
            if (e > 7) e = 7;
            put_str(x + whole, y, 1, CS->eighth[e], fg, bg, 0);
        } else if (whole < w) {
            put_str(x + whole, y, 1, CS->empty, dim, bg, 0);
        }
        for (i = whole + 1; i < w; i++) put_str(x + i, y, 1, CS->empty, dim, bg, 0);
    }
}

/* a bar with no empty track: for dense tables, where a full-width track in
   every row reads as a wall of noise. */
static void meter(int x, int y, int w, double frac, uint32_t fg, uint32_t bg)
{
    if (w <= 0) return;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    double cells = frac * w;
    int whole = (int)cells, i;
    for (i = 0; i < whole && i < w; i++) put_str(x + i, y, 1, CS->full, fg, bg, 0);
    if (whole < w) {
        int e = (int)((cells - whole) * 8.0);
        if (e > 0 && CS == &CS_UTF8) {
            if (e > 7) e = 7;
            put_str(x + whole, y, 1, CS->eighth[e], fg, bg, 0);
        }
    }
}

static void spark(int x, int y, int w, const double *v, int n, uint32_t fg, uint32_t bg)
{
    double mx = 0;
    int i;
    for (i = 0; i < n; i++) if (v[i] > mx) mx = v[i];
    if (mx <= 0) mx = 1;
    for (i = 0; i < w; i++) {
        int idx = n > 0 ? (int)((double)i * n / w) : 0;
        if (idx >= n) idx = n - 1;
        int lvl = (int)(v[idx] / mx * 7.99);
        if (lvl < 0) lvl = 0;
        if (lvl > 7) lvl = 7;
        uint32_t c = fg;
        if (i > w - 3) c = TH.accent;
        if (v[idx] < mx * 0.02) { put_str(x + i, y, 1, CS->empty, RGB(0x1a, 0x24, 0x31), bg, 0); continue; }
        if (lvl < 1) lvl = 1;
        put_str(x + i, y, 1, CS->spark[lvl], c, bg, 0);
    }
}

/* ------------------------------------------------------------------ state */
enum { TAB_EDITOR, TAB_RENDER, TAB_MESH, TAB_PASSES, TAB_STATS, TAB_HELP, TAB_COUNT };
static const char *TAB_NAMES[TAB_COUNT] = {"Editor", "Render", "Mesh", "Passes", "Stats", "Help"};

#define MAX_STEPS 128
#define MAX_LOGS  800
#define MAX_LINES 4000

typedef struct {
    char name[36];
    char detail[150];
    char mesh[64];
    int  kind;          /* 0 = as declared, 1 = pass */
    double secs;
    int  verts, tris, dverts, dtris;
    Image thumb;
    Mesh *snap;
    int  line;
} Step;

typedef struct {
    char text[220];
    int  step;
    int  line;
    int  level;         /* 0 plain, 1 pass, 2 place, 3 render, 4 warn, 5 mesh */
    double t;
} LogEnt;

static struct Tui {
    char   path[260];
    char   src[1 << 16];
    char  *lines[MAX_LINES];
    int    nlines;
    Arena *arena;
    Program *prog;
    Runtime rt;
    int    have_run;
    char   err[300];
    int    failed;

    Step   steps[MAX_STEPS];
    int    nsteps;
    LogEnt logs[MAX_LOGS];
    int    nlogs;
    double run_seconds;

    int    rev;
    double rev_t;
    int    playing;

    int    tab;
    int    ed_scroll;
    int    pass_sel;
    int    mesh_sel;
    int    log_scroll;      /* -1 = stick to the tail */
    int    diff_mode;

    Image  scene_img;
    Image  mesh_thumb;
    int    mesh_thumb_idx, mesh_thumb_ok;
    int    scene_ok, scene_w, scene_h, scene_aa;
    double yaw, pitch, dist;
    int    view, wire, quad, aa;
    Cell   last_key[4];

    double clock, fps, t_prev;
    char   msg[160];
    double msg_t;
    int    msg_level;

    int    cmd_active, cmd_len;
    char   cmd[220];
    int    want_quit;
    int    want_update;      /* U: quit, install the newer release, say so */
    int    mouse_down;
    int    drag_x, drag_y;
    int    follow;
    int    ed_caret;      /* -1 = follow the pipeline */
    int    stmt_line;
    int    orbit_auto;
    int    pane;          /* editor tab: 0 auto, 1 code only, 2 code + render */
    /* in-place editing of one source line */
    int    edit, edit_line, edit_col, edit_hscroll, editlen;
    char   editbuf[512];
    int    srclen;
} T;

static double now_s(void) { return now_seconds(); }

static void set_msg(int level, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(T.msg, sizeof T.msg, fmt, ap);
    va_end(ap);
    T.msg_level = level;
    T.msg_t = now_s();
}

/* --------------------------------------------------------------- demo src */
static const char *DEMO =
    "# PRISM -- optimise a sphere, then render it\n"
    "#\n"
    "# Press 4 to watch every optimisation pass replay with a live thumbnail of\n"
    "# the mesh, 2 to orbit the render, ? for the key map.\n"
    "\n"
    "canvas 800 450 aa 2 bg #0a0e14\n"
    "camera at (0, 1.15, 4.0) look (0, 0.05, 0) fov 38\n"
    "\n"
    "sun dir (-0.55, -1.0, -0.5) color #fff2dc intensity 1.0\n"
    "sun dir (0.8, -0.15, 0.45) color #5f7fd8 intensity 0.35 noshadow\n"
    "sun dir (-0.2, 0.55, 0.8) color #ff9f63 intensity 0.45\n"
    "light fill at (1.4, 1.1, 2.0) color #7fe6ff power 6\n"
    "\n"
    "material clay color #35c3a4 spec 0.6 shine 48\n"
    "material stage color #141c26 spec 0.08 shine 8\n"
    "\n"
    "mesh floor = plane(size: 12, segs: 1)\n"
    "mesh ball  = sphere(radius: 1, segs: 48, rings: 28)\n"
    "\n"
    "optimize ball\n"
    "  weld(1e-5)\n"
    "  dedupe()\n"
    "  orient()\n"
    "  simplify(0.18)\n"
    "  smooth(52)\n"
    "\n"
    "stats ball\n"
    "place floor material stage at (0, -1.02, 0)\n"
    "place ball  material clay  at (0, 0, 0)\n"
    "render \"out/tui.png\"\n";

/* ---------------------------------------------------------------- loading */
static void free_thumbs(void)
{
    int i;
    for (i = 0; i < T.nsteps; i++) {
        image_free(&T.steps[i].thumb);
        if (T.steps[i].snap) mesh_free(T.steps[i].snap);
        T.steps[i].snap = NULL;
    }
    T.nsteps = 0;
    T.nlogs = 0;
}

static char g_disp[1 << 16];

static void split_lines(void)
{
    int i = 0;
    char *p;
    memcpy(g_disp, T.src, sizeof g_disp - 1);
    g_disp[sizeof g_disp - 1] = 0;
    p = g_disp;
    T.nlines = 0;
    while (*p && T.nlines < MAX_LINES) {
        T.lines[T.nlines++] = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') { *p = 0; p++; }
        i++;
    }
    (void)i;
}

static void tu_run(void);
static int  highlight_line(void);

/* byte range of a source line inside T.src (end is the newline or the NUL) */
static void line_bounds(int li, int *start, int *end)
{
    int i, line = 0, s = 0;
    for (i = 0; i <= T.srclen; i++) {
        if (i == T.srclen || T.src[i] == '\n') {
            if (line == li) { *start = s; *end = i; return; }
            line++;
            s = i + 1;
        }
    }
    *start = *end = T.srclen;
}

static void edit_begin(void)
{
    int s0, e0;
    T.edit_line = highlight_line();
    if (T.edit_line < 0) T.edit_line = 0;
    if (T.edit_line >= T.nlines) return;
    line_bounds(T.edit_line, &s0, &e0);
    if (e0 - s0 > (int)sizeof T.editbuf - 2) e0 = s0 + (int)sizeof T.editbuf - 2;
    memcpy(T.editbuf, T.src + s0, (size_t)(e0 - s0));
    T.editlen = e0 - s0;
    T.editbuf[T.editlen] = 0;
    T.edit = 1;
    T.edit_col = T.editlen;
    T.edit_hscroll = 0;
    set_msg(0, "editing line %d - enter runs, esc cancels", T.edit_line + 1);
}

static void edit_cancel(void)
{
    T.edit = 0;
    set_msg(0, "edit cancelled");
}

static void edit_commit(void)
{
    int s0, e0;
    line_bounds(T.edit_line, &s0, &e0);
    int delta = T.editlen - (e0 - s0);
    if (T.srclen + delta >= (int)sizeof T.src - 1) {
        set_msg(2, "line too long to commit");
        T.edit = 0;
        return;
    }
    memmove(T.src + s0 + T.editlen, T.src + e0, (size_t)(T.srclen - e0 + 1));
    memcpy(T.src + s0, T.editbuf, (size_t)T.editlen);
    T.srclen += delta;
    T.edit = 0;
    split_lines();
    tu_run();
    set_msg(0, "line %d edited - re-ran the program", T.edit_line + 1);
}

static Material pick_material(void)
{
    int i;
    for (i = 0; i < T.rt.nmat; i++)
        if (T.rt.mats[i].valid && !strcmp(T.rt.mats[i].name, "clay")) return T.rt.mats[i].mat;
    if (T.rt.nmat > 0 && T.rt.mats[0].valid) return T.rt.mats[0].mat;
    Material m;
    m.rgb[0] = 0.21; m.rgb[1] = 0.76; m.rgb[2] = 0.64;
    m.spec = 0.55; m.shine = 40; m.emissive = 0;
    return m;
}

/* renders a single mesh framed on its own bounds into a thumbnail */
static void thumb_mesh(Mesh *m, int w, int h, Image *out)
{
    if (!m || m->nfaces == 0 || w < 8 || h < 8) return;
    Scene s = T.rt.scene;
    Mesh *mc = mesh_clone(m);
    v3 lo, hi;
    mesh_bounds(mc, &lo, &hi);
    v3 c = v3mul(v3add(lo, hi), 0.5);
    double r = v3len(v3sub(hi, lo)) * 0.5;
    if (r < 1e-5) r = 1.0;
    mesh_translate(mc, v3mul(c, -1));
    s.nobj = 0;
    s.objs[0].mesh = mc;
    s.objs[0].mat = pick_material();
    memcpy(s.objs[0].name, m->name, sizeof s.objs[0].name);
    s.objs[0].name[sizeof s.objs[0].name - 1] = 0;
    s.nobj = 1;
    s.width = w;
    s.height = h;
    s.aa = 1;
    s.look = v3make(0, 0, 0);
    s.eye = v3make(0.62, 0.42, 1.0);
    {
        double l = v3len(s.eye);
        s.eye = v3mul(s.eye, 2.55 * r / l);
    }
    s.up = v3make(0, 1, 0);
    s.fov = 38;
    resolve_shadows(&s);
    memset(out, 0, sizeof *out);
    render_scene_aa(out, &s, w, h, m->nfaces <= 4000 ? 2 : 1, VIEW_SHADED, 0);
    out->scene = NULL;
    mesh_free(mc);
}

static int thumb_w(void) { return 168; }
static int thumb_h(void) { return 100; }

static void push_step(Mesh *m, const char *name, const char *detail, int kind, double secs,
                      int line)
{
    if (T.nsteps >= MAX_STEPS) return;
    Step *st = &T.steps[T.nsteps++];
    memset(st, 0, sizeof *st);
    snprintf(st->name, sizeof st->name, "%s", name);
    snprintf(st->detail, sizeof st->detail, "%s", detail);
    snprintf(st->mesh, sizeof st->mesh, "%s", m ? m->name : "");
    st->kind = kind;
    st->secs = secs;
    st->line = line;
    if (m) {
        st->verts = m->nverts;
        st->tris = m->nfaces;
        if (T.nsteps >= 2) {
            Step *pv = &T.steps[T.nsteps - 2];
            if (!strcmp(pv->mesh, m->name) && pv->kind <= kind) {
                st->dverts = m->nverts - pv->verts;
                st->dtris = m->nfaces - pv->tris;
            }
        }
        st->snap = mesh_clone(m);
        thumb_mesh(m, thumb_w(), thumb_h(), &st->thumb);
    }
}

static void tui_on_log(void *ud, const char *line)
{
    (void)ud;
    if (T.nlogs >= MAX_LOGS) return;
    LogEnt *e = &T.logs[T.nlogs++];
    snprintf(e->text, sizeof e->text, "%s", line);
    e->step = T.nsteps ? T.nsteps - 1 : 0;
    e->t = now_s() - T.run_seconds;
    e->line = T.stmt_line;
    e->level = 0;
    if (!strncmp(line, "  optimize", 10)) e->level = 1;
    else if (!strncmp(line, "place", 5)) e->level = 2;
    else if (!strncmp(line, "render", 6)) e->level = 3;
    else if (!strncmp(line, "material", 8)) e->level = 5;
    else if (strstr(line, "rejected") && strstr(line, " -> 0")) e->level = 4;
}

static void tui_on_stmt(void *ud, int line)
{
    (void)ud;
    T.stmt_line = line;
}

static void tui_on_opt_begin(void *ud, Mesh *m)
{
    (void)ud;
    push_step(m, "as declared", "source mesh", 0, 0, 0);
}

static void tui_on_pass(void *ud, Mesh *m, const char *name, const char *report, double secs)
{
    (void)ud;
    push_step(m, name, report, 1, secs, 0);
}

/* ---------------------------------------------------------------- the run */
static void tu_run(void)
{
    free_thumbs();
    runtime_free(&T.rt);
    if (T.arena) { ar_free(T.arena); T.arena = NULL; }
    if (T.prog) { T.prog = NULL; }
    T.arena = ar_new(1 << 20);
    T.err[0] = 0;
    T.failed = 0;
    T.have_run = 0;
    T.rev = 0;
    T.rev_t = 0;
    T.pass_sel = 0;
    T.mesh_sel = 0;
    T.ed_caret = -1;
    T.log_scroll = -1;
    T.scene_ok = 0;
    image_free(&T.scene_img);
    image_free(&T.mesh_thumb);
    T.mesh_thumb_ok = 0;

    T.prog = parse_program(T.arena, T.src, T.path[0] ? T.path : "<untitled>", T.err);
    if (!T.prog) {
        T.failed = 1;
        runtime_init(&T.rt, T.arena, NULL);
        T.rt.on_log = tui_on_log;
        set_msg(2, "parse error");
        if (T.nlogs < MAX_LOGS) {
            LogEnt *e = &T.logs[T.nlogs++];
            snprintf(e->text, sizeof e->text, "%s", T.err);
            e->step = 0;
            e->line = 0;
            e->level = 4;
            e->t = 0;
        }
        T.have_run = 1;
        return;
    }
    runtime_init(&T.rt, T.arena, T.prog);
    T.rt.on_log = tui_on_log;
    T.rt.on_stmt = tui_on_stmt;
    T.rt.on_pass = tui_on_pass;
    T.rt.on_opt_begin = tui_on_opt_begin;
    T.rt.suppress_files = 1;
    T.run_seconds = now_s();

    int rc = runtime_run(&T.rt);
    T.run_seconds = now_s() - T.run_seconds;

    /* restore the camera the script asked for: runtime_run left the scene
       exactly as the program described it */
    T.dist = v3len(v3sub(T.rt.scene.eye, T.rt.scene.look));
    v3 d = v3sub(T.rt.scene.eye, T.rt.scene.look);
    T.yaw = atan2(d.x, d.z);
    T.pitch = asin(d.y / (v3len(d) > 1e-6 ? v3len(d) : 1));
    T.view = VIEW_SHADED;
    T.wire = 0;
    T.aa = 1;
    T.have_run = 1;
    T.playing = 1;

    if (rc != 0) {
        T.failed = 1;
        snprintf(T.err, sizeof T.err, "%s", T.rt.err);
        set_msg(2, "%s", T.rt.err);
    } else {
        int np = 0, i;
        for (i = 0; i < T.nsteps; i++) if (T.steps[i].kind == 1) np++;
        set_msg(0, "%d passes over %d mesh%s in %.0f ms", np, T.rt.nmesh,
                T.rt.nmesh == 1 ? "" : "es", T.run_seconds * 1000.0);
    }
}

static void tu_open(const char *path)
{
    size_t n = 0;
    T.src[0] = 0;
    if (!path) {
        snprintf(T.path, sizeof T.path, "%s", "welcome.prism");
        snprintf(T.src, sizeof T.src, "%s", DEMO);
        T.srclen = (int)strlen(T.src);
    } else {
        snprintf(T.path, sizeof T.path, "%s", path);
        FILE *f = fopen(path, "rb");
        if (!f) {
            set_msg(2, "cannot open %s", path);
            snprintf(T.src, sizeof T.src, "%s", DEMO);
            snprintf(T.path, sizeof T.path, "%s", "welcome.prism");
        } else {
            n = fread(T.src, 1, sizeof T.src - 1, f);
            T.src[n] = 0;
            T.srclen = (int)n;
            fclose(f);
        }
    }
    split_lines();
    tu_run();
}

/* ------------------------------------------------------------------ views */
typedef struct { int x, y, w, h; } Rect;

static int is_kw(const char *w)
{
    static const char *kws[] = {"canvas", "camera", "sun", "light", "material", "mesh", "let",
                                "optimize", "place", "render", "stats", "print", "load", NULL};
    int i;
    for (i = 0; kws[i]; i++) if (!strcmp(w, kws[i])) return 1;
    return 0;
}

static int is_mod(const char *w)
{
    static const char *ms[] = {"at", "look", "up", "fov", "dir", "color", "colour", "intensity",
                               "power", "spec", "shine", "emissive", "shadow", "noshadow", "aa",
                               "bg", "from", "segs", "rings", "radius", "size", "height", "major",
                               "minor", "material", "rot", "x", "y", "z", NULL};
    int i;
    for (i = 0; ms[i]; i++) if (!strcmp(w, ms[i])) return 1;
    return 0;
}

static int is_builtin(const char *w)
{
    static const char *bs[] = {"sphere", "box", "cube", "torus", "plane", "cylinder", "cone",
                               "obj", "copy", "merge", "sin", "cos", "tan", "sqrt", "abs", "min",
                               "max", "clamp", "radians", "degrees", "vec", NULL};
    int i;
    for (i = 0; bs[i]; i++) if (!strcmp(w, bs[i])) return 1;
    return 0;
}

static int is_pass(const char *w)
{
    const PassDef *p = pass_find(w);
    return p ? 1 : 0;
}

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* paints one source line into per-column attribute arrays */
static void hl_line(const char *s, uint32_t *fg, unsigned char *attr, uint32_t *bg, int cols)
{
    int i;
    for (i = 0; i < cols; i++) {
        fg[i] = TH.text;
        bg[i] = 0;
        attr[i] = 0;
    }
    int i2 = 0;
    while (s[i2] && i2 < cols) {
        unsigned char ch = (unsigned char)s[i2];
        if (ch == ' ' || ch == '\t') { i2++; continue; }
        /* colour literal or comment */
        if (ch == '#') {
            int ok = 1, k;
            for (k = 1; k <= 6; k++)
                if (hexval((unsigned char)s[i2 + k]) < 0) ok = 0;
            if (ok && i2 + 6 < cols) {
                int r = hexval((unsigned char)s[i2 + 1]) * 16 + hexval((unsigned char)s[i2 + 2]);
                int g = hexval((unsigned char)s[i2 + 3]) * 16 + hexval((unsigned char)s[i2 + 4]);
                int b = hexval((unsigned char)s[i2 + 5]) * 16 + hexval((unsigned char)s[i2 + 6]);
                for (k = 0; k < 7 && i2 + k < cols; k++) {
                    bg[i2 + k] = RGB(r, g, b);
                    fg[i2 + k] = (r * 299 + g * 587 + b * 114) / 1000 > 140 ? RGB(10, 14, 20)
                                                                              : RGB(235, 240, 246);
                    attr[i2 + k] = A_BOLD;
                }
                i2 += 7;
            } else {
                for (; s[i2] && i2 < cols; i2++) {
                    fg[i2] = TH.faint;
                    attr[i2] = 0;
                }
            }
            continue;
        }
        if (ch == '"') {
            int k = i2;
            i2++;
            while (s[i2] && s[i2] != '"' && i2 < cols) i2++;
            if (s[i2] == '"') i2++;
            for (; k < i2 && k < cols; k++) fg[k] = TH.ok;
            continue;
        }
        if ((ch >= '0' && ch <= '9') ||
            (ch == '.' && s[i2 + 1] >= '0' && s[i2 + 1] <= '9')) {
            int k = i2;
            while (s[i2] && (strchr("0123456789.eE+-", s[i2]) || 0) && i2 < cols) {
                if (s[i2] == '+' || s[i2] == '-') {
                    char prev = s[i2 - 1];
                    if (prev != 'e' && prev != 'E') break;
                }
                i2++;
            }
            for (; k < i2 && k < cols; k++) fg[k] = TH.warn;
            continue;
        }
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_') {
            char word[48];
            int k = i2, n = 0;
            while (s[i2] && ((s[i2] >= 'a' && s[i2] <= 'z') || (s[i2] >= 'A' && s[i2] <= 'Z') ||
                             (s[i2] >= '0' && s[i2] <= '9') || s[i2] == '_') && n < 47) {
                word[n++] = s[i2++];
            }
            word[n] = 0;
            uint32_t c = TH.text;
            int a = 0;
            if (is_kw(word)) { c = TH.accent; a = A_BOLD; }
            else if (is_pass(word)) { c = TH.violet; a = A_BOLD; }
            else if (is_builtin(word)) c = TH.accent2;
            else if (is_mod(word)) c = TH.cyan;
            else { c = TH.text; }
            for (; k < i2 && k < cols; k++) { fg[k] = c; attr[k] = (unsigned char)a; }
            continue;
        }
        fg[i2] = TH.faint;
        i2++;
    }
}

static int highlight_line(void)
{
    int vis = 0, i;
    if (T.ed_caret >= 0) return T.ed_caret < T.nlines ? T.ed_caret : T.nlines - 1;
    for (i = 0; i < T.nlogs; i++) if (T.logs[i].step <= T.rev) vis = i;
    for (i = 0; i < T.nlogs; i++)
        if (T.logs[i].step <= T.rev && T.logs[i].line > 0) vis = T.logs[i].line - 1;
    return vis;
}

static void draw_source(Rect r, const char *title0, int focused)
{
    char title[300];
    if (T.edit && T.edit_line >= T.ed_scroll && T.edit_line < T.ed_scroll + r.h - 2)
        snprintf(title, sizeof title, "%s  -  editing line %d", title0, T.edit_line + 1);
    else
        snprintf(title, sizeof title, "%s", title0);
    panel(r.x, r.y, r.w, r.h, title, focused);
    if (r.w < 8 || r.h < 3) return;
    int iw = r.w - 2, ih = r.h - 2;
    int x0 = r.x + 1, y0 = r.y + 1;
    int show_nums = iw >= 40;
    int gutter = 1;
    if (show_nums) {
        char num[16];
        snprintf(num, sizeof num, "%d", T.nlines);
        gutter = strcols(num) + 2;
    }
    int cur = highlight_line();
    if (cur < 0) cur = 0;
    if (T.follow || T.ed_caret >= 0) {
        if (cur < T.ed_scroll || cur > T.ed_scroll + ih - 2) T.ed_scroll = cur - ih / 2;
    }
    if (T.ed_scroll > T.nlines - ih) T.ed_scroll = T.nlines - ih;
    if (T.ed_scroll < 0) T.ed_scroll = 0;

    uint32_t fg[512];
    unsigned char at[512];
    uint32_t bgc[512];
    int maxcols = iw - gutter - 1;
    if (maxcols > 511) maxcols = 511;

    int row;
    for (row = 0; row < ih; row++) {
        int li = T.ed_scroll + row;
        int editing_this = (T.edit && li == T.edit_line);
        int y = y0 + row;
        if (li >= T.nlines) break;
        int hot = (li == cur);
        uint32_t rbg = hot ? TH.panel_hi : TH.panel;
        fill(x0, y, iw, 1, rbg);
        if (show_nums) {
            char num[16];
            snprintf(num, sizeof num, "%d", li + 1);
            int nx = x0 + gutter - 1 - strcols(num);
            put_str(nx, y, strcols(num), num, hot ? TH.accent : TH.faint, rbg, hot ? A_BOLD : 0);
            if (hot) put_str(x0, y, 1, CS->v, TH.accent, rbg, 0);
        }
        if (maxcols > 0) {
            const char *text = editing_this ? T.editbuf : T.lines[li];
            int len = (int)strlen(text);
            int h = editing_this ? T.edit_hscroll : 0;
            int colorcols = len < 512 ? len : 511;
            hl_line(text, fg, at, bgc, colorcols);
            int k;
            for (k = 0; k < maxcols && h + k < len; k++) {
                uint32_t b = bgc[h + k] ? bgc[h + k] : rbg;
                px(x0 + gutter + k, y, (unsigned char)text[h + k], fg[h + k], b, at[h + k]);
            }
            if (editing_this && T.edit_col - h >= 0 && T.edit_col - h < maxcols) {
                int cx2 = x0 + gutter + (T.edit_col - h);
                unsigned ch2 = (unsigned char)text[T.edit_col];
                px(cx2, y, ch2 ? ch2 : ' ', rbg, TH.accent, 0);
            }
        }
    }
    /* scrollbar */
    if (T.nlines > ih && ih > 2) {
        int sbx = r.x + r.w - 1;
        int hgt = ih - 1;
        double frac = (double)ih / T.nlines;
        int barh = (int)(frac * hgt);
        if (barh < 1) barh = 1;
        int pos = (int)((double)T.ed_scroll / (T.nlines > ih ? T.nlines - ih : 1) * (hgt - barh));
        int i;
        for (i = 0; i < hgt; i++)
            put_str(sbx, y0 + i, 1, CS->v, (i >= pos && i < pos + barh) ? TH.line_hi : TH.panel, TH.panel, 0);
    }
}

/* --------------------------------------------------------------- image blit */
static const unsigned QUAD_CP[16] = {
    0x20, 0x2598, 0x259D, 0x2580, 0x2596, 0x258C, 0x259E, 0x259B,
    0x2597, 0x259A, 0x2590, 0x259C, 0x2584, 0x2599, 0x259F, 0x2588
};

static void sample_px(const Image *im, double u, double v, unsigned char *out)
{
    int x = (int)(u * im->w);
    int y = (int)(v * im->h);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= im->w) x = im->w - 1;
    if (y >= im->h) y = im->h - 1;
    const unsigned char *p = im->rgb + ((size_t)y * im->w + x) * 3;
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
}

static void draw_image(Rect r, const Image *im)
{
    if (!im || !im->rgb || r.w <= 0 || r.h <= 0) return;
    int cx, cy;
    if (!T.quad) {
        for (cy = 0; cy < r.h; cy++) {
            for (cx = 0; cx < r.w; cx++) {
                unsigned char top[3], bot[3];
                sample_px(im, (cx + 0.5) / r.w, (cy * 2 + 0.5) / (r.h * 2.0), top);
                sample_px(im, (cx + 0.5) / r.w, (cy * 2 + 1.5) / (r.h * 2.0), bot);
                uint32_t fg = RGB(top[0], top[1], top[2]);
                uint32_t bg = RGB(bot[0], bot[1], bot[2]);
                if (CS == &CS_UTF8)
                    px(r.x + cx, r.y + cy, 0x2580, fg, bg, 0);
                else
                    px(r.x + cx, r.y + cy, ' ', fg,
                       RGB((top[0] + bot[0]) / 2, (top[1] + bot[1]) / 2, (top[2] + bot[2]) / 2), 0);
            }
        }
    } else {
        for (cy = 0; cy < r.h; cy++) {
            for (cx = 0; cx < r.w; cx++) {
                unsigned char p[4][3];
                int k;
                for (k = 0; k < 4; k++) {
                    double u = (cx * 2 + (k & 1) + 0.5) / (r.w * 2.0);
                    double v = (cy * 2 + (k >> 1) + 0.5) / (r.h * 2.0);
                    sample_px(im, u, v, p[k]);
                }
                /* pick the two most distant samples as the palette */
                int a = 0, b = 1, i, j;
                double best = -1;
                for (i = 0; i < 4; i++)
                    for (j = i + 1; j < 4; j++) {
                        double d = 0;
                        int q;
                        for (q = 0; q < 3; q++) {
                            double t = (double)p[i][q] - p[j][q];
                            d += t * t;
                        }
                        if (d > best) { best = d; a = i; b = j; }
                    }
                int mask = 0, cnt_a = 0, cnt_b = 0;
                double sa[3] = {0, 0, 0}, sb[3] = {0, 0, 0};
                for (i = 0; i < 4; i++) {
                    double da = 0, db = 0;
                    int q;
                    for (q = 0; q < 3; q++) {
                        double t = (double)p[i][q] - p[a][q];
                        da += t * t;
                        t = (double)p[i][q] - p[b][q];
                        db += t * t;
                    }
                    if (da <= db) {
                        mask |= 1 << i;
                        cnt_a++;
                        for (q = 0; q < 3; q++) sa[q] += p[i][q];
                    } else {
                        cnt_b++;
                        for (q = 0; q < 3; q++) sb[q] += p[i][q];
                    }
                }
                if (cnt_a == 0) { cnt_a = 1; sa[0] = p[b][0]; sa[1] = p[b][1]; sa[2] = p[b][2]; mask = 15; }
                if (cnt_b == 0) { cnt_b = 1; sb[0] = p[a][0]; sb[1] = p[a][1]; sb[2] = p[a][2]; }
                uint32_t fg = RGB((int)(sa[0] / cnt_a), (int)(sa[1] / cnt_a), (int)(sa[2] / cnt_a));
                uint32_t bg = RGB((int)(sb[0] / cnt_b), (int)(sb[1] / cnt_b), (int)(sb[2] / cnt_b));
                px(r.x + cx, r.y + cy, QUAD_CP[mask], fg, bg, 0);
            }
        }
    }
}

/* renders the scene at exactly the pixel size a pane needs */
static void ensure_scene(Rect r, int aa)
{
    if (r.w <= 2 || r.h <= 2) return;
    int pxx = T.quad ? 2 : 1;
    int pw = r.w * pxx, ph = r.h * 2;
    if (pw > 1600) pw = 1600;
    if (ph > 1200) ph = 1200;
    int eff = aa;
    if ((long)pw * ph > 42000) eff = 1;
    if (T.scene_ok && T.scene_w == pw && T.scene_h == ph && T.scene_aa == eff) return;
    if (!T.rt.scene.nobj) return;

    Scene *s = &T.rt.scene;
    v3 save_eye = s->eye;
    double d = T.dist > 0.05 ? T.dist : 4.0;
    s->eye = v3add(s->look, v3make(cos(T.pitch) * sin(T.yaw) * d, sin(T.pitch) * d,
                                   cos(T.pitch) * cos(T.yaw) * d));
    resolve_shadows(s);
    memset(&T.scene_img, 0, sizeof T.scene_img);
    render_scene_aa(&T.scene_img, s, pw, ph, eff, T.view, T.wire);
    T.scene_img.scene = NULL;
    s->eye = save_eye;
    T.scene_ok = 1;
    T.scene_w = pw;
    T.scene_h = ph;
    T.scene_aa = eff;
}

static void render_panel(Rect r, const char *title, int focused)
{
    panel(r.x, r.y, r.w, r.h, title, focused);
    if (r.w < 8 || r.h < 5) return;
    /* a split pane on a phone has no rows to spare for a legend */
    int minimal = (r.w < 34 || r.h < 12);
    Rect inner = {r.x + 1, r.y + 1, r.w - 2, r.h - (minimal ? 2 : 4)};
    ensure_scene(inner, 1);
    draw_image(inner, &T.scene_img);
    if (minimal) return;
    static const char *vn[4] = {"shaded", "normals", "depth", "wire"};
    char legend[160];
    snprintf(legend, sizeof legend, "%s%s \xc2\xb7 %s \xc2\xb7 %dx%d px \xc2\xb7 %d tris \xc2\xb7 %.0f ms",
             vn[T.view & 3], T.wire ? "+wire" : "", T.quad ? "quad" : "half", inner.w,
             inner.h * 2, T.scene_img.tri_draws, T.scene_img.seconds * 1000.0);
    int ly = r.y + r.h - 3;
    fill(r.x + 1, ly, r.w - 2, 2, TH.panel);
    if (r.w < 52) {
        /* narrow pane: one fact, not six */
        char shortl[64];
        snprintf(shortl, sizeof shortl, "%s \xc2\xb7 %d tris", vn[T.view & 3], T.scene_img.tri_draws);
        put_str(r.x + 2, ly, r.w - 4, shortl, TH.dim, TH.panel, 0);
    } else {
        put_str(r.x + 2, ly, r.w - 4, legend, TH.dim, TH.panel, 0);
    }
    if (r.w >= 78)
        put_str(r.x + 2, ly + 1, r.w - 4,
                "\xe2\x86\x90\xe2\x86\x91\xe2\x86\x93\xe2\x86\x92 orbit   +- zoom   v view   w wire   u blocks   " "c png",
                TH.faint, TH.panel, 0);
    else
        put_str(r.x + 2, ly + 1, r.w - 4,
                "\xe2\x86\x90\xe2\x86\x91\xe2\x86\x93\xe2\x86\x92 orbit  +- zoom  v view", TH.faint, TH.panel, 0);
}

/* Phone-sized terminals (Termux, tmux in a small pane): below ~72 columns the
   six tab labels, the full path and the key hints do not fit, so the chrome
   switches to a shorter form. Nothing about the views changes. */
static int compact_ui(void) { return S->w < 72; }

static void draw_topbar(void)
{
    fill(0, 0, S->w, 1, TH.panel_hi);
    int x = 1;
    x = put_str(x, 0, S->w, "\xe2\x96\x9a", TH.accent, TH.panel_hi, A_BOLD);
    x = put_str(x, 0, S->w, "PRISM", TH.accent, TH.panel_hi, A_BOLD);
    x = put_str(x, 0, S->w, " ", TH.text, TH.panel_hi, 0);
    if (compact_ui()) {
        x = put_str(x, 0, S->w, "\xe2\x94\x82", TH.line, TH.panel_hi, 0);
    } else {
        x = put_str(x, 0, S->w, PRISM_VERSION, TH.faint, TH.panel_hi, 0);
        x = put_str(x + 1, 0, S->w, "\xe2\x94\x82", TH.line, TH.panel_hi, 0);
    }
    /* full path only on a wide terminal: below 100 columns the right-hand
       summary would collide with it */
    const char *shown = T.path;
    const char *slash = strrchr(T.path, '/');
    const char *base = (slash && slash[1]) ? slash + 1 : T.path;
    if (compact_ui() || S->w < 100) shown = base;
    x = put_str(x + 1, 0, S->w, shown, TH.text, TH.panel_hi, 0);

    if (T.msg[0] && now_s() - T.msg_t < 5.0 && S->w > 60) {
        int n = strcols(T.msg);
        uint32_t fg = T.msg_level == 2 ? TH.err : T.msg_level == 1 ? TH.warn : TH.ok;
        int bx = S->w - n - 2;
        if (bx > 40) {
            put_str(bx - 1, 0, 1, " ", fg, TH.panel_hi, 0);
            put_str(bx, 0, n, T.msg, fg, TH.panel_hi, A_BOLD);
            return;
        }
    }

    char info[200];
    int np = 0, i;
    double secs = 0;
    for (i = 0; i < T.nsteps; i++)
        if (T.steps[i].kind == 1) { np++; secs += T.steps[i].secs; }
    int tris = T.rt.scene.nobj ? T.rt.scene.objs[0].mesh->nfaces : 0;
    int tot = 0;
    for (i = 0; i < T.rt.scene.nobj; i++) tot += T.rt.scene.objs[i].mesh->nfaces;
    snprintf(info, sizeof info, "%d passes  %d tris  %.1f ms  ", np, tot, secs * 1000.0);
    int iw = strcols(info);
    if (S->w > iw + 40) put_str(S->w - iw - 1, 0, iw, info, TH.dim, TH.panel_hi, 0);
    (void)tris;
    if (T.playing && S->w > iw + 60) {
        put_str(S->w - iw - 12, 0, 10, CS->bullet, TH.warn, TH.panel_hi, A_BOLD);
        put_str(S->w - iw - 10, 0, 9, "replay", TH.warn, TH.panel_hi, A_BOLD);
    } else if (S->w > iw + 60) {
        put_str(S->w - iw - 8, 0, 8, CS->dot, TH.ok, TH.panel_hi, A_BOLD);
    }
}

static Rect g_tab_rect[TAB_COUNT];
static int  g_tab_rects;
static Rect g_pass_list, g_mesh_list;   /* set while drawing, for mouse hits */

static void draw_tabs(void)
{
    fill(0, 1, S->w, 1, TH.bg);
    int x = 1, i;
    g_tab_rects = 0;
    for (i = 0; i < TAB_COUNT; i++) {
        char label[32];
        if (compact_ui() && i != T.tab)
            snprintf(label, sizeof label, "%d", i + 1);
        else
            snprintf(label, sizeof label, "%d %s", i + 1, TAB_NAMES[i]);
        int n = strcols(label);
        int wsel = (i == T.tab);
        uint32_t bg = wsel ? TH.accent : TH.bg;
        uint32_t fg = wsel ? RGB(0x07, 0x12, 0x10) : TH.dim;
        px(x, 1, ' ', fg, bg, 0);
        put_str(x + 1, 1, n, label, fg, bg, wsel ? A_BOLD : 0);
        px(x + n + 1, 1, ' ', fg, bg, 0);
        g_tab_rect[i].x = x;
        g_tab_rect[i].w = n + 2;
        g_tab_rect[i].y = 1;
        g_tab_rect[i].h = 1;
        g_tab_rects++;
        x += n + 3;
    }
    const char *hint = "? help   : command   q quit";
    if (S->w > x + strcols(hint) + 2) put_right(S->w - 1, 1, hint, TH.faint, TH.bg, 0);
}

/* ------------------------------------------------------------------- log */
static int visible_logs(void)
{
    int n = 0, i;
    for (i = 0; i < T.nlogs; i++)
        if (T.logs[i].step < T.rev) n++;
    /* the in-flight step reveals its lines gradually */
    if (T.rev < T.nsteps) {
        int in_step = 0, k;
        for (k = 0; k < T.nlogs; k++)
            if (T.logs[k].step == T.rev) in_step++;
        n += (int)(in_step * T.rev_t);
    }
    return n;
}

static void draw_log(Rect r)
{
    panel(r.x, r.y, r.w, r.h, "log", 0);
    if (r.w < 10 || r.h < 3) return;
    int iw = r.w - 2, ih = r.h - 2;
    int vis = visible_logs();
    int start = 0;
    if (T.log_scroll < 0) {
        start = vis - ih;
        if (start < 0) start = 0;
    } else {
        start = T.log_scroll;
        if (T.log_scroll < 0) start = 0;
    }
    int row;
    for (row = 0; row < ih; row++) {
        int li = start + row;
        int y = r.y + 1 + row;
        fill(r.x + 1, y, iw, 1, TH.panel);
        if (li >= vis) continue;
        LogEnt *e = &T.logs[li];
        uint32_t fg = TH.text;
        switch (e->level) {
        case 1: fg = TH.violet; break;
        case 2: fg = TH.cyan; break;
        case 3: fg = TH.ok; break;
        case 4: fg = TH.warn; break;
        case 5: fg = TH.accent2; break;
        default: fg = TH.text; break;
        }
        char ts[16];
        snprintf(ts, sizeof ts, "%5.0fms", e->t * 1000.0);
        int x = put_str(r.x + 2, y, 8, ts, TH.faint, TH.panel, 0);
        x = put_str(x + 1, y, iw - 10, e->text, fg, TH.panel, 0);
        (void)x;
    }
    /* how much is scrolled off above */
    if (start > 0 && r.w > 12) {
        char more[32];
        snprintf(more, sizeof more, "\xe2\x86\x91 %d ", start);
        put_str(r.x + r.w - strcols(more) - 2, r.y, strcols(more), more, TH.faint, TH.panel, 0);
    }
}

/* ------------------------------------------------------------ status bar */
static void draw_status(int logh)
{
    int y = S->h - 1;
    fill(0, y, S->w, 1, TH.panel_hi);
    if (T.edit) {
        char msg[200];
        snprintf(msg, sizeof msg,
                 "editing line %d   enter re-runs the program   esc cancels   arrows move the caret",
                 T.edit_line + 1);
        put_str(2, y, S->w - 4, msg, TH.accent, TH.panel_hi, A_BOLD);
        return;
    }
    const char *hint = "";
    if (compact_ui()) {
        switch (T.tab) {
        case TAB_EDITOR: hint = "spc play  \xe2\x86\x90\xe2\x86\x92 step  e edit  x panes"; break;
        case TAB_RENDER: hint = "drag orbit  +- zoom  v view  w wire"; break;
        case TAB_MESH:   hint = "j/k mesh  s save  d diff"; break;
        case TAB_PASSES: hint = "j/k pass  spc play  \xe2\x86\x90\xe2\x86\x92 step  d diff"; break;
        case TAB_STATS:  hint = "r re-run  : command"; break;
        case TAB_HELP:   hint = "? close  q quit"; break;
        }
        put_str(2, y, S->w - 2, hint, TH.dim, TH.panel_hi, 0);
        char dim[32];
        int dw;
        snprintf(dim, sizeof dim, "%dx%d ", S->w, S->h);
        dw = strcols(dim);
        if (g_upd && S->w > dw + strcols(g_upd) + 8) {
            char badge[40];
            snprintf(badge, sizeof badge, " \xe2\x86\x91%s", g_upd);
            put_right(S->w - 1 - dw, y, badge, TH.accent, TH.panel_hi, A_BOLD);
        }
        if (S->w > dw + 12)
            put_right(S->w - 1, y, dim, TH.faint, TH.panel_hi, 0);
        return;
    }
    switch (T.tab) {
    case TAB_EDITOR: hint = g_upd ? "1-6 views   space play   e edit   x panes   U update"
                                  : "1-6 views   space play   \xe2\x86\x90\xe2\x86\x92 step   e edit   x panes"; break;
    case TAB_RENDER: hint = "arrows orbit   +- zoom   v view   w wire   a aa   u blocks   " "c png"; break;
    case TAB_MESH:   hint = "j/k mesh   s save .obj   d diff   space play/pause"; break;
    case TAB_PASSES: hint = "j/k pass   space play/pause   \xe2\x86\x90\xe2\x86\x92 step   d diff   g first   G last"; break;
    case TAB_STATS:  hint = "1-6 views   r re-run   : command"; break;
    case TAB_HELP:   hint = "? close help   q quit"; break;
    }
    /* Right-aligned readouts sit against the right edge - or against the
       update badge, when there is one, so the two never overlap. */
    char right[120], badge[64];
    int badge_w = 0, redge = S->w - 1;
    if (g_upd) {
        snprintf(badge, sizeof badge, "\xe2\x86\x91 %s  ", g_upd);
        badge_w = strcols(badge);
        redge = S->w - 1 - badge_w;
    }
    snprintf(right, sizeof right, "%s  %dx%d  %.0f fps", TAB_NAMES[T.tab], S->w, S->h, T.fps);
    int rw = strcols(right);
    int bw = 26;
    int bx = redge > 90 ? (redge - bw) / 2 : -1;
    int hintmax = redge - rw - 6;
    if (bx > 0 && bx - 4 < hintmax) hintmax = bx - 4;
    put_str(2, y, hintmax, hint, TH.dim, TH.panel_hi, 0);

    if (redge > rw + 8) put_right(redge, y, right, TH.faint, TH.panel_hi, 0);
    if (badge_w && S->w > badge_w + 2) put_right(S->w - 1, y, badge, TH.accent, TH.panel_hi, A_BOLD);

    /* replay progress in the middle - the label needs room to its right, so it
       is skipped rather than drawn over the readout on a narrow terminal */
    if (T.nsteps > 0 && bx > 0) {
        double frac = (T.rev + T.rev_t) / (double)T.nsteps;
        if (frac > 1) frac = 1;
        bar(bx, y, bw, frac, T.playing ? TH.accent : TH.line_hi, TH.panel_hi);
        if (bx + bw + 8 <= redge - rw) {
            char lbl[32];
            snprintf(lbl, sizeof lbl, " %d/%d ", T.rev + (T.rev < T.nsteps ? 1 : 0), T.nsteps);
            put_str(bx + bw + 1, y, strcols(lbl), lbl, TH.faint, TH.panel_hi, 0);
        }
    }
    (void)logh;


}

/* --------------------------------------------------------------- tab: mesh */
static void valence_hist(const Mesh *m, int *hist, int buckets)
{
    int i;
    int *count = (int *)calloc((size_t)(m->nverts ? m->nverts : 1), sizeof(int));
    for (i = 0; i < m->nfaces; i++) {
        if (m->faces[i].a >= 0 && m->faces[i].a < m->nverts) count[m->faces[i].a]++;
        if (m->faces[i].b >= 0 && m->faces[i].b < m->nverts) count[m->faces[i].b]++;
        if (m->faces[i].c >= 0 && m->faces[i].c < m->nverts) count[m->faces[i].c]++;
    }
    for (i = 0; i < buckets; i++) hist[i] = 0;
    for (i = 0; i < m->nverts; i++) {
        int b = count[i] - 1;
        if (b < 0) b = 0;
        if (b >= buckets) b = buckets - 1;
        hist[b]++;
    }
    free(count);
}

static void draw_mesh_list(Rect r, int focused)
{
    g_mesh_list = r;
    panel(r.x, r.y, r.w, r.h, "meshes", focused);
    if (r.w < 6 || r.h < 3) return;
    int ih = r.h - 2, i;
    for (i = 0; i < T.rt.nmesh && i < ih; i++) {
        int y = r.y + 1 + i;
        int sel = (i == T.mesh_sel);
        uint32_t bg = sel ? TH.panel_hi : TH.panel;
        fill(r.x + 1, y, r.w - 2, 1, bg);
        if (sel) put_str(r.x + 1, y, 1, CS->v, TH.accent, bg, 0);
        Mesh *m = T.rt.meshes[i];
        int x = put_str(r.x + 2, y, r.w - 4, m->name, sel ? TH.accent : TH.text, bg,
                        sel ? A_BOLD : 0);
        char c[32];
        snprintf(c, sizeof c, "%d", m->nfaces);
        put_right(r.x + r.w - 2, y, c, TH.dim, bg, 0);
        (void)x;
    }
    if (!T.rt.nmesh) put_str(r.x + 2, r.y + 1, r.w - 4, "no meshes", TH.faint, TH.panel, 0);
}

static void draw_mesh_view(Rect body)
{
    int lw = body.w / 5;
    if (lw < 18) lw = 18;
    if (lw > 30) lw = 30;
    Rect left = {body.x, body.y, lw, body.h};
    Rect right = {body.x + lw - 1, body.y, body.w - lw + 1, body.h};
    draw_mesh_list(left, 1);

    Mesh *m = (T.mesh_sel >= 0 && T.mesh_sel < T.rt.nmesh) ? T.rt.meshes[T.mesh_sel] : NULL;
    panel(right.x, right.y, right.w, right.h, "inspector", 0);
    if (!m) {
        put_str(right.x + 2, right.y + 1, right.w - 4, "declare a mesh to inspect it", TH.faint,
                TH.panel, 0);
        return;
    }
    int show_thumb = (right.w > 76 && right.h > 18);
    int thumbw = 40, thumbh = 18;
    int x = right.x + 2, y = right.y + 1;
    int w = right.w - 4 - (show_thumb ? thumbw + 2 : 0);
    char buf[200];

    /* header line */
    put_str(x, y, w, m->name, TH.accent, TH.panel, A_BOLD);
    snprintf(buf, sizeof buf, "%d verts   %d tris   was %d", m->nverts, m->nfaces, m->orig_tris);
    put_str(x + strcols(m->name) + 2, y, w, buf, TH.dim, TH.panel, 0);
    y++;
    hsep(x, y, w > 0 ? w : 0, TH.line);
    y++;

    /* saved bar */
    double red = m->orig_tris ? 100.0 * (1.0 - (double)m->nfaces / m->orig_tris) : 0;
    snprintf(buf, sizeof buf, "triangles removed  %.0f%%", red);
    put_str(x, y, w, buf, TH.text, TH.panel, 0);
    y++;
    bar(x, y, w - 24 > 8 ? w - 24 : 8, red / 100.0, TH.accent, TH.panel);
    y += 2;

    v3 lo, hi;
    mesh_bounds(m, &lo, &hi);
    snprintf(buf, sizeof buf, "area %.3f   volume %.3f   edges %d   %.1f kB", mesh_area(m),
             mesh_volume(m), mesh_edges(m), (double)mesh_memory(m) / 1024.0);
    put_str(x, y, w, buf, TH.dim, TH.panel, 0);
    y++;
    if (w > 74)
        snprintf(buf, sizeof buf, "bounds (%.2f %.2f %.2f) .. (%.2f %.2f %.2f)   crease %.0fdeg",
                 lo.x, lo.y, lo.z, hi.x, hi.y, hi.z, m->crease);
    else
        snprintf(buf, sizeof buf, "bounds (%.2f %.2f %.2f) .. (%.2f %.2f %.2f)",
                 lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
    put_str(x, y, w, buf, TH.dim, TH.panel, 0);
    if (w <= 74) {
        y++;
        snprintf(buf, sizeof buf, "crease %.0fdeg", m->crease);
        put_str(x, y, w, buf, TH.dim, TH.panel, 0);
    }
    y += 2;

    /* valence histogram - dropped entirely when there is no room for bars,
       so a phone-sized pane spends its rows on numbers that are readable */
    int hist[9];
    valence_hist(m, hist, 9);
    int hmax = 0, i;
    for (i = 0; i < 9; i++) if (hist[i] > hmax) hmax = hist[i];
    {
        int room = right.y + right.h - y - 4;
        if (room < 3) {
            double avgv = (m->nverts && mesh_edges(m)) ? 2.0 * (double)mesh_edges(m) / m->nverts : 0.0;
            if (w >= 34) snprintf(buf, sizeof buf, "valence avg %.1f   max %d", avgv, hmax);
            else         snprintf(buf, sizeof buf, "valence avg %.1f", avgv);
            put_str(x, y, w, buf, TH.faint, TH.panel, 0);
            return;
        }
    }
    put_str(x, y, w, "vertex valence", TH.text, TH.panel, A_BOLD);
    y++;
    int rows = 5;
    if (y + rows + 4 > right.y + right.h) rows = right.y + right.h - y - 4;
    int r;
    for (r = 0; r < rows; r++) {
        int lvl = rows - 1 - r;
        int yy = y + r;
        int bxx = x;
        int bw = (w - 8) / 9;
        if (bw < 2) bw = 2;
        for (i = 0; i < 9; i++) {
            double f = hmax ? (double)hist[i] / hmax : 0;
            double cell = f * rows;
            int filln = (int)(cell - lvl + 0.999);
            if (filln < 0) filln = 0;
            if (filln > 1) filln = 1;
            uint32_t c = lvl < 3 ? TH.accent : (lvl < 5 ? TH.cyan : TH.violet);
            put_str(bxx + i * bw, yy, bw, filln ? CS->full : CS->empty, filln ? c : RGB(0x1a, 0x24, 0x31),
                    TH.panel, 0);
        }
    }
    y += rows;
    {
        int bw2 = (w - 8) / 9;
        if (bw2 < 2) bw2 = 2;
        for (i = 0; i < 9; i++) {
            char lab[8];
            snprintf(lab, sizeof lab, "%d", i + 1);
            if (i == 8) snprintf(lab, sizeof lab, "9+");
            put_str(x + i * bw2, y, bw2, lab, TH.faint, TH.panel, 0);
        }
        y++;
    }
    if (hmax) {
        char lab[64];
        snprintf(lab, sizeof lab, "vertex valence 1..9+, tallest bucket %d verts", hmax);
        put_str(x, y, w, lab, TH.faint, TH.panel, 0);
    }
    y += 2;

    /* placements that point at this mesh */
    if (y < right.y + right.h - 2) {
        put_str(x, y, w, "placed as", TH.text, TH.panel, A_BOLD);
        y++;
        int found = 0, i;
        for (i = 0; i < T.rt.scene.nobj && y < right.y + right.h - 1; i++) {
            if (strcmp(T.rt.scene.objs[i].name, m->name)) continue;
            v3 lo2, hi2;
            mesh_bounds(T.rt.scene.objs[i].mesh, &lo2, &hi2);
            char b[160];
            snprintf(b, sizeof b, "object #%d   centre (%.2f, %.2f, %.2f)   %d tris",
                     i + 1, (lo2.x + hi2.x) / 2, (lo2.y + hi2.y) / 2, (lo2.z + hi2.z) / 2,
                     T.rt.scene.objs[i].mesh->nfaces);
            put_str(x, y, w, b, TH.cyan, TH.panel, 0);
            y++;
            found++;
        }
        if (!found) {
            put_str(x, y, w, "not placed - add `place " , TH.faint, TH.panel, 0);
            int px2 = x + strcols("not placed - add `place ");
            px2 = put_str(px2, y, w, m->name, TH.dim, TH.panel, 0);
            put_str(px2, y, w, "` to see it in the render", TH.faint, TH.panel, 0);
            y++;
        }
        y++;
    }

    /* the pass log carried on the mesh itself */
    if (m->nlog && y < right.y + right.h - 2) {
        put_str(x, y, w, "history", TH.text, TH.panel, A_BOLD);
        y++;
        for (i = 0; i < m->nlog && y < right.y + right.h - 1; i++) {
            put_str(x, y, w, m->log[i], TH.violet, TH.panel, 0);
            y++;
        }
    }
    /* live thumbnail of the selected mesh, rendered on demand */
    if (show_thumb) {
        if (!T.mesh_thumb_ok || T.mesh_thumb_idx != T.mesh_sel) {
            image_free(&T.mesh_thumb);
            memset(&T.mesh_thumb, 0, sizeof T.mesh_thumb);
            thumb_mesh(m, 168, 100, &T.mesh_thumb);
            T.mesh_thumb_idx = T.mesh_sel;
            T.mesh_thumb_ok = 1;
        }
        Rect tr = {right.x + right.w - 1 - thumbw, right.y + right.h - 1 - thumbh, thumbw, thumbh};
        draw_image(tr, &T.mesh_thumb);
        put_str(tr.x, tr.y - 1, thumbw, "final", TH.faint, TH.panel, 0);
    }
}

/* ------------------------------------------------------------- tab: passes */
static void draw_passes(Rect body)
{
    int lw = body.w * 46 / 100;
    if (lw < 34) lw = 34;
    if (lw > body.w - 24) lw = body.w - 24;
    Rect left = {body.x, body.y, lw, body.h};
    Rect right = {body.x + lw - 1, body.y, body.w - lw + 1, body.h};

    g_pass_list = left;
    char title[64];
    snprintf(title, sizeof title, "pipeline  %d steps", T.nsteps);
    panel(left.x, left.y, left.w, left.h, title, 1);
    int iw = left.w - 2, ih = left.h - 2;
    int i;
    double maxsec = 0.0001;
    for (i = 0; i < T.nsteps; i++) if (T.steps[i].secs > maxsec) maxsec = T.steps[i].secs;

    for (i = 0; i < T.nsteps && i < ih; i++) {
        Step *st = &T.steps[i];
        int y = left.y + 1 + i;
        int sel = (i == T.pass_sel);
        int done = (i < T.rev);
        int active = (i == T.rev && T.playing);
        uint32_t bg = sel ? TH.panel_hi : TH.panel;
        fill(left.x + 1, y, iw, 1, bg);
        if (sel) put_str(left.x + 1, y, 1, CS->v, TH.accent, bg, 0);
        char idx[8];
        snprintf(idx, sizeof idx, "%2d", i);
        int x = put_str(left.x + 2, y, 3, idx, done ? TH.faint : TH.line, bg, 0);
        x += 1;
        uint32_t fg = done ? (st->kind ? TH.violet : TH.accent2) : TH.faint;
        if (active) fg = TH.accent;
        int nw = 14;
        put_str(x, y, nw, st->name, fg, bg, (done || active) ? A_BOLD : 0);
        x += nw;
        /* fixed duration column, then the report text */
        if (st->kind == 1 && done && left.w > 40) {
            bar(x, y, 8, st->secs / maxsec, TH.accent2, bg);
            x += 9;
        } else if (active) {
            bar(x, y, 8, T.rev_t, TH.accent, bg);
            x += 9;
        } else {
            x += 9;
        }
        if (!done && !active) continue;   /* not revealed yet: name only */
        int avail = left.x + left.w - 2 - x;
        char tail[48];
        if (st->kind == 0) snprintf(tail, sizeof tail, "%d tris", st->tris);
        else if (st->dtris) snprintf(tail, sizeof tail, "%+d tris", st->dtris);
        else snprintf(tail, sizeof tail, "%+.1fms", st->secs * 1000);
        int tw = strcols(tail);
        if (avail > tw + 2) {
            put_str(x, y, avail - tw - 2, st->detail, TH.dim, bg, 0);
            put_right(left.x + left.w - 2, y, tail, done ? TH.text : TH.line, bg, 0);
        }
    }

    /* the preview side */
    int diff = T.diff_mode;
    char ptitle[64];
    snprintf(ptitle, sizeof ptitle, "step %d preview%s", T.pass_sel, diff ? " (diff)" : "");
    panel(right.x, right.y, right.w, right.h, ptitle, 1);
    int sel = T.pass_sel;
    if (sel < 0) sel = 0;
    if (sel >= T.nsteps) sel = T.nsteps - 1;
    if (T.nsteps == 0) {
        put_str(right.x + 2, right.y + 1, right.w - 4, "run the pipeline to see passes here",
                TH.faint, TH.panel, 0);
        return;
    }
    int info_rows = 3 + (diff ? 1 : 0);
    Rect area = {right.x + 1, right.y + 1, right.w - 2, right.h - 2 - info_rows};
    if (area.h < 4) area.h = 4;
    if (diff) {
        int half = area.w / 2;
        Rect a = {area.x, area.y, half - 1, area.h};
        Rect b = {area.x + half + 1, area.y, area.w - half - 1, area.h};
        int prev = sel > 0 ? sel - 1 : 0;
        draw_image(a, &T.steps[prev].thumb);
        draw_image(b, &T.steps[sel].thumb);
        int i;
        for (i = 0; i < area.h; i++) put_str(area.x + half - 1, area.y + i, 1, CS->v, TH.line_hi, TH.panel, 0);
        char cap[64];
        snprintf(cap, sizeof cap, "before \xc2\xb7 %s", T.steps[prev].name);
        put_str(a.x, area.y + area.h, a.w, cap, TH.dim, TH.panel, 0);
        snprintf(cap, sizeof cap, "after \xc2\xb7 %s", T.steps[sel].name);
        put_str(b.x, area.y + area.h, b.w, cap, TH.accent, TH.panel, 0);
    } else {
        draw_image(area, &T.steps[sel].thumb);
    }
    /* captions */
    Step *st = &T.steps[sel];
    int cy = right.y + right.h - 4;
    char buf[220];
    snprintf(buf, sizeof buf, " %s  \xc2\xb7  %d verts  \xc2\xb7  %d tris  \xc2\xb7  %.1f ms ",
             st->mesh, st->verts, st->tris, st->secs * 1000.0);
    put_str(right.x + 1, cy, right.w - 2, buf, TH.text, TH.panel, A_BOLD);
    snprintf(buf, sizeof buf, " %s", st->detail);
    put_str(right.x + 1, cy + 1, right.w - 2, buf, TH.violet, TH.panel, 0);
    int d = st->dtris;
    snprintf(buf, sizeof buf, " %+d verts   %+d tris   %s", st->dverts, d,
             d < 0 ? "smaller" : d > 0 ? "larger" : "unchanged");
    put_str(right.x + 1, cy + 2, right.w - 2, buf, d < 0 ? TH.ok : TH.dim, TH.panel, 0);
}

/* -------------------------------------------------------------- tab: stats */
static void draw_stats(Rect body)
{
    panel(body.x, body.y, body.w, body.h, "optimisation summary", 1);
    int x = body.x + 2, y = body.y + 1, w = body.w - 4;
    char buf[256];
    snprintf(buf, sizeof buf, "%-14s %8s %8s %8s %7s  %s", "mesh", "verts", "tris", "was", "saved",
             "triangles");
    put_str(x, y, w, buf, TH.dim, TH.panel, A_BOLD);
    y++;
    hsep(x, y, w, TH.line);
    y++;
    int i;
    int bw = w > 60 ? w - 52 : 10;
    double tot_before = 0, tot_after = 0;
    for (i = 0; i < T.rt.nmesh && y < body.y + body.h - 6; i++) {
        Mesh *m = T.rt.meshes[i];
        double red = m->orig_tris ? 100.0 * (1.0 - (double)m->nfaces / m->orig_tris) : 0;
        tot_before += m->orig_tris;
        tot_after += m->nfaces;
        snprintf(buf, sizeof buf, "%-14s %8d %8d %8d %6.0f%%", m->name, m->nverts, m->nfaces,
                 m->orig_tris, red);
        int sel = (i == T.mesh_sel);
        put_str(x, y, w, buf, sel ? TH.accent : TH.text, TH.panel, sel ? A_BOLD : 0);
        meter(x + w - bw, y, bw, red / 100.0, TH.accent, TH.panel);
        y++;
    }
    y++;
    if (tot_before > 0) {
        snprintf(buf, sizeof buf, "total  %.0f -> %.0f tris  (%.0f%% removed)   %d objects in scene   %d suns   %d point lights",
                 tot_before, tot_after, 100.0 * (1.0 - tot_after / tot_before), T.rt.scene.nobj,
                 T.rt.scene.nsun, T.rt.scene.npoint);
        put_str(x, y, w, buf, TH.text, TH.panel, 0);
        y++;
    }
    snprintf(buf, sizeof buf, "canvas %dx%d aa%d   render %d tri-draws in %.0f ms   shadow maps %d",
             T.rt.scene.width, T.rt.scene.height, T.rt.scene.aa,
             T.rt.have_image ? T.rt.last_image.tri_draws : 0,
             T.rt.have_image ? T.rt.last_image.seconds * 1000.0 : 0.0,
             T.rt.have_image ? T.rt.last_image.shadow_maps : 0);
    put_str(x, y, w, buf, TH.dim, TH.panel, 0);
    y += 2;

    /* where the triangles actually go: one bar per object in the scene */
    if (T.rt.scene.nobj && y < body.y + body.h - 4) {
        put_str(x, y, w, "scene composition (triangles per object)", TH.dim, TH.panel, 0);
        y++;
        int tot2 = 0, k;
        for (k = 0; k < T.rt.scene.nobj; k++) tot2 += T.rt.scene.objs[k].mesh->nfaces;
        int bwid = w > 60 ? w - 32 : w - 8;
        for (k = 0; k < T.rt.scene.nobj && y < body.y + body.h - 3; k++, y++) {
            SceneObject *o = &T.rt.scene.objs[k];
            double share = tot2 ? (double)o->mesh->nfaces / tot2 : 0;
            snprintf(buf, sizeof buf, "%-10s", o->name);
            put_str(x, y, 11, buf, TH.text, TH.panel, 0);
            bar(x + 11, y, bwid, share, k % 2 ? TH.accent2 : TH.accent, TH.panel);
            snprintf(buf, sizeof buf, " %5d  %2.0f%%", o->mesh->nfaces, share * 100);
            put_str(x + 12 + bwid, y, 16, buf, TH.dim, TH.panel, 0);
        }
        y++;
    }

    /* per-pass timings as a sparkline */
    if (T.nsteps > 1 && y < body.y + body.h - 3) {
        double v[MAX_STEPS];
        int n = 0, k;
        for (k = 0; k < T.nsteps; k++)
            if (T.steps[k].kind == 1) v[n++] = T.steps[k].secs * 1000.0;
        if (n > 0) {
            put_str(x, y, w, "pass time (ms)", TH.dim, TH.panel, 0);
            y++;
            spark(x, y, w < 100 ? w : 100, v, n, TH.accent2, TH.panel);
            y++;
            char lbl[96];
            double mx = 0;
            for (k = 0; k < n; k++) if (v[k] > mx) mx = v[k];
            snprintf(lbl, sizeof lbl, "0 .. %.1f ms over %d passes", mx, n);
            put_str(x, y, w, lbl, TH.faint, TH.panel, 0);
        }
    }
}

/* --------------------------------------------------------------- tab: help */
static void draw_help(Rect body)
{
    panel(body.x, body.y, body.w, body.h, "keys", 1);
    static const char *keys[][2] = {
        {"1 2 3 4 5 6", "switch view (editor, render, mesh, passes, stats)"},
        {"tab / shift-tab", "next / previous view"},
        {"space", "play or pause the pass replay"},
        {"\xe2\x86\x90 \xe2\x86\x92", "step one pass back / forward"},
        {"g / G", "jump to the first / last pass"},
        {"j k \xe2\x86\x91 \xe2\x86\x93", "move inside the list on screen"},
        {"d", "diff: show the mesh before and after a pass"},
        {"e", "edit the line under the caret, then enter to re-run"},
        {"x", "editor panes: auto, code only, code + render"},
        {"r", "re-run the whole program"},
        {"v", "cycle render view: shaded, normals, depth, wire"},
        {"w", "wireframe overlay"},
        {"a", "supersample the preview (1x, 2x)"},
        {"u", "block mode: half blocks or quadrant blocks"},
        {"o", "auto-orbit the render (off by default)"},
        {"+ -", "zoom the camera in / out"},
        {"s", "save the selected mesh as .obj"},
        {":", "command line (:run :open :save :lod :view :quit)"},
        {"ctrl-c / q", "quit"},
        {NULL, NULL}
    };
    int x = body.x + 2, y = body.y + 1, w = body.w - 4;
    int i;
    for (i = 0; keys[i][0] && y < body.y + body.h - 2; i++) {
        put_str(x, y, 18, keys[i][0], TH.accent, TH.panel, A_BOLD);
        put_str(x + 19, y, w - 20, keys[i][1], TH.text, TH.panel, 0);
        y++;
    }
    y++;
    if (y < body.y + body.h - 3) {
        put_str(x, y, w, "The language", TH.accent2, TH.panel, A_BOLD);
        y++;
        const char *lines[] = {
            "13 statements: canvas camera sun light material mesh let optimize place render stats print",
            "12 passes: weld dedupe orient simplify smooth quantize center flip mirror move rotate",
            "Everything on this screen is drawn by PRISM's own console layer - no ncurses, no Python.",
            "Rendering uses the same C rasteriser as `prism run`, projected straight into block glyphs.",
            NULL};
        for (i = 0; lines[i] && y < body.y + body.h - 1; i++, y++)
            put_str(x, y, w, lines[i], TH.dim, TH.panel, 0);
    }
}

/* ---------------------------------------------------------- editor / render */
static void draw_facts(Rect r)
{
    panel(r.x, r.y, r.w, r.h, "scene", 0);
    int x = r.x + 2, y = r.y + 1, w = r.w - 4;
    char buf[200];
    snprintf(buf, sizeof buf, "%d objects   %d suns   %d lights", T.rt.scene.nobj, T.rt.scene.nsun,
             T.rt.scene.npoint);
    put_str(x, y, w, buf, TH.text, TH.panel, 0);
    y++;
    snprintf(buf, sizeof buf, "canvas %dx%d   aa %d", T.rt.scene.width, T.rt.scene.height,
             T.rt.scene.aa);
    put_str(x, y, w, buf, TH.dim, TH.panel, 0);
    y++;
    double before = 0, after = 0;
    int i;
    for (i = 0; i < T.rt.nmesh; i++) {
        before += T.rt.meshes[i]->orig_tris;
        after += T.rt.meshes[i]->nfaces;
    }
    snprintf(buf, sizeof buf, "tris %.0f -> %.0f", before, after);
    put_str(x, y, w, buf, TH.dim, TH.panel, 0);
    y++;
    if (y < r.y + r.h - 1 && before > 0) {
        bar(x, y, w > 4 ? w - 2 : 2, 1.0 - after / before, TH.accent, TH.panel);
        y++;
    }
    y++;
    for (i = 0; i < T.rt.nmesh && y < r.y + r.h - 1; i++) {
        Mesh *m = T.rt.meshes[i];
        snprintf(buf, sizeof buf, "%-10s %5d tris", m->name, m->nfaces);
        put_str(x, y, w, buf, i == T.mesh_sel ? TH.accent : TH.dim, TH.panel, 0);
        y++;
    }
}

/* The editor tab is the one view that wants two panes at every size: code on
   the left, the render it produces on the right.  On a phone that is the whole
   UI, so the split survives down to 44 columns and the facts panel only appears
   when there is room for it.  `x` cycles auto -> code only -> code + render. */
static void draw_editor_tab(Rect body)
{
    int split;
    if (T.pane == 1) split = 0;
    else if (T.pane == 2) split = body.w >= 40;
    else split = body.w >= 44;

    if (!split) {
        draw_source(body, T.path, 1);
        return;
    }

    int lw = body.w >= 92 ? body.w * 62 / 100 : body.w * 54 / 100;
    if (lw < 19) lw = 19;
    if (lw > body.w - 15) lw = body.w - 15;
    Rect left = {body.x, body.y, lw, body.h};
    Rect right = {body.x + lw - 1, body.y, body.w - lw + 1, body.h};

    const char *title = T.path;
    if (compact_ui()) {
        const char *slash = strrchr(T.path, '/');
        title = (slash && slash[1]) ? slash + 1 : T.path;
    }
    draw_source(left, title, 1);

    if (right.h >= 20 && right.w >= 40) {
        Rect prev = {right.x, right.y, right.w, right.h - 8};
        render_panel(prev, "render", 0);
        Rect facts = {right.x, right.y + prev.h, right.w, right.h - prev.h};
        draw_facts(facts);
    } else {
        render_panel(right, "render", 0);
    }
}

static void draw_render_tab(Rect body)
{
    int lw = body.w * 34 / 100;
    if (lw < 24) lw = 0;
    if (lw) {
        Rect left = {body.x, body.y, lw, body.h};
        Rect right = {body.x + lw - 1, body.y, body.w - lw + 1, body.h};
        draw_source(left, T.path, 0);
        render_panel(right, "render", 1);
    } else {
        render_panel(body, "render", 1);
    }
}

/* ------------------------------------------------------------------ frame */
static int log_height(void)
{
    if (T.tab == TAB_HELP) return 0;
    if (T.tab == TAB_STATS) return S->h >= 30 ? 5 : 0;
    if (S->h >= 34) return 7;
    if (S->h >= 26) return 5;
    if (S->h >= 20) return 4;
    return 0;
}

static void frame(void)
{
    scr_clear(TH.bg);
    if (S->w < 32 || S->h < 9) {
        /* Too small to say anything useful - say that, and nothing else. */
        int y = S->h / 2;
        char msg[64];
        snprintf(msg, sizeof msg, "need 32x9, have %dx%d", S->w, S->h);
        if (y >= 0 && y < S->h) {
            int n = strcols(msg);
            put_str((S->w - n) / 2 > 0 ? (S->w - n) / 2 : 0, y, S->w, msg,
                    TH.warn, TH.bg, A_BOLD);
        }
        return;
    }
    draw_topbar();
    draw_tabs();
    int logh = log_height();
    int bodyy = 2;
    int bodyh = S->h - 2 - logh - 1;
    if (bodyh < 4) bodyh = 4;
    Rect body = {0, bodyy, S->w, bodyh};
    switch (T.tab) {
    case TAB_EDITOR: draw_editor_tab(body); break;
    case TAB_RENDER: draw_render_tab(body); break;
    case TAB_MESH:   draw_mesh_view(body); break;
    case TAB_PASSES: draw_passes(body); break;
    case TAB_STATS:  draw_stats(body); break;
    case TAB_HELP:   draw_help(body); break;
    }
    if (logh) {
        Rect lr = {0, bodyy + bodyh, S->w, logh};
        draw_log(lr);
    }
    draw_status(logh);
    if (T.cmd_active) {
        int y = S->h - 2;
        fill(0, y, S->w, 1, TH.panel_hi);
        int x = put_str(1, y, S->w - 2, ":", TH.accent, TH.panel_hi, A_BOLD);
        x = put_str(x, y, S->w - x - 1, T.cmd, TH.text, TH.panel_hi, 0);
        px(x, y, ' ', TH.text, TH.panel_hi, A_REV);
        if (T.msg[0] && T.msg_level == 2)
            put_str(x + 2, y, S->w - x - 3, T.msg, TH.err, TH.panel_hi, 0);
    }
}

/* --------------------------------------------------------------- commands */
static void save_obj(void)
{
    Mesh *m = (T.mesh_sel >= 0 && T.mesh_sel < T.rt.nmesh) ? T.rt.meshes[T.mesh_sel] : NULL;
    if (!m) { set_msg(1, "no mesh selected"); return; }
    char path[300];
    snprintf(path, sizeof path, "%s.obj", m->name);
    if (mesh_save_obj(m, path) == 0) set_msg(0, "saved %s (%d tris)", path, m->nfaces);
    else set_msg(2, "cannot write %s", path);
}

static void save_png(void)
{
    if (!T.scene_ok || !T.scene_img.rgb) { set_msg(1, "nothing rendered yet"); return; }
    const char *path = "prism_preview.png";
    if (png_write(path, T.scene_img.rgb, T.scene_img.w, T.scene_img.h) == 0)
        set_msg(0, "wrote %s (%dx%d)", path, T.scene_img.w, T.scene_img.h);
    else set_msg(2, "cannot write %s", path);
}

static void run_command(void)
{
    char cmd[220];
    snprintf(cmd, sizeof cmd, "%s", T.cmd);
    T.cmd_active = 0;
    T.cmd_len = 0;
    T.cmd[0] = 0;
    /* trim */
    char *p = cmd;
    while (*p == ' ') p++;
    char *e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\n')) *--e = 0;
    if (!*p) return;

    if (!strcmp(p, "run") || !strcmp(p, "r")) { tu_run(); T.playing = 1; T.rev = 0; T.rev_t = 0; return; }
    if (!strcmp(p, "quit") || !strcmp(p, "q")) { T.want_quit = 1; return; }
    if (!strcmp(p, "replay")) { T.rev = 0; T.rev_t = 0; T.playing = 1; return; }
    if (!strncmp(p, "open ", 5)) { tu_open(p + 5); return; }
    if (!strncmp(p, "save ", 5)) {
        Mesh *m = (T.mesh_sel >= 0 && T.mesh_sel < T.rt.nmesh) ? T.rt.meshes[T.mesh_sel] : NULL;
        if (!m) { set_msg(1, "no mesh selected"); return; }
        if (mesh_save_obj(m, p + 5) == 0) set_msg(0, "saved %s", p + 5);
        else set_msg(2, "cannot write %s", p + 5);
        return;
    }
    if (!strcmp(p, "save")) { save_obj(); return; }
    if (!strcmp(p, "png") || !strcmp(p, "copy")) { save_png(); return; }
    if (!strncmp(p, "png ", 4)) {
        if (T.scene_ok && T.scene_img.rgb && png_write(p + 4, T.scene_img.rgb, T.scene_img.w,
                                                       T.scene_img.h) == 0)
            set_msg(0, "wrote %s", p + 4);
        else set_msg(2, "cannot write %s", p + 4);
        return;
    }
    if (!strncmp(p, "lod ", 4)) {
        double f = atof(p + 4);
        if (f < 0.02) f = 0.02;
        if (f > 1.0) f = 1.0;
        tu_run();
        T.rt.lod_scale = f;
        tu_run();
        set_msg(0, "lod %.2f: simplify ratios scaled", f);
        return;
    }
    if (!strncmp(p, "view ", 5)) {
        const char *v = p + 5;
        if (!strcmp(v, "shaded")) T.view = VIEW_SHADED;
        else if (!strcmp(v, "normals")) T.view = VIEW_NORMALS;
        else if (!strcmp(v, "depth")) T.view = VIEW_DEPTH;
        else if (!strcmp(v, "wire")) T.view = VIEW_WIRE;
        else { set_msg(2, "unknown view %s", v); return; }
        T.scene_ok = 0;
        set_msg(0, "view: %s", v);
        return;
    }
    if (!strcmp(p, "wire")) { T.wire = !T.wire; T.scene_ok = 0; set_msg(0, "wire %s", T.wire ? "on" : "off"); return; }
    if (!strcmp(p, "help") || !strcmp(p, "?")) { T.tab = TAB_HELP; return; }
    if (!strncmp(p, "tab ", 4)) { T.tab = atoi(p + 4) - 1; if (T.tab < 0) T.tab = 0; if (T.tab >= TAB_COUNT) T.tab = TAB_COUNT - 1; return; }
    if (!strncmp(p, "aa ", 3)) { T.aa = atoi(p + 3); if (T.aa < 1) T.aa = 1; if (T.aa > 4) T.aa = 4; T.scene_ok = 0; return; }

    /* anything else is a PRISM statement, evaluated against the live scene */
    if (!T.have_run) { set_msg(2, "nothing to talk to yet"); return; }
    char err[PRISM_ERR] = {0};
    if (runtime_exec_line(&T.rt, p, err) == 0) {
        set_msg(0, "ok");
        T.scene_ok = 0;
    } else {
        set_msg(2, "%s", err);
    }
}

/* ------------------------------------------------------------------ input */
static void animate(double dt)
{
    if (T.playing) {
        if (T.rev >= T.nsteps) {
            T.playing = 0;
            T.rev_t = 1;
            return;
        }
        double dur = 0.34;
        if (T.nsteps > 12) dur = 2.4 / T.nsteps;
        T.rev_t += dt / dur;
        while (T.rev_t >= 1.0 && T.rev < T.nsteps) {
            T.rev_t -= 1.0;
            T.rev++;
        }
        if (T.rev >= T.nsteps) { T.rev = T.nsteps; T.rev_t = 1; T.playing = 0; }
        T.pass_sel = T.rev < T.nsteps ? T.rev : T.nsteps - 1;
    }
}

static void orbit(double dyaw, double dpitch)
{
    T.yaw += dyaw;
    T.pitch += dpitch;
    if (T.pitch > 1.45) T.pitch = 1.45;
    if (T.pitch < -1.45) T.pitch = -1.45;
    T.scene_ok = 0;
}

static void step_reveal(int delta)
{
    T.playing = 0;
    T.rev += delta;
    if (T.rev < 0) T.rev = 0;
    if (T.rev > T.nsteps) T.rev = T.nsteps;
    T.rev_t = 1;
    if (T.rev < T.nsteps) T.pass_sel = T.rev;
    else T.pass_sel = T.nsteps - 1;
}

static void edit_key(Key k)
{
    int maxcols = S->w / 2;
    if (k.code == KEY_ESC || k.code == KEY_CTRL_C) { edit_cancel(); return; }
    if (k.code == KEY_ENTER) { edit_commit(); return; }
    if (k.code == KEY_LEFT) { if (T.edit_col > 0) T.edit_col--; }
    else if (k.code == KEY_RIGHT) { if (T.edit_col < T.editlen) T.edit_col++; }
    else if (k.code == KEY_HOME) T.edit_col = 0;
    else if (k.code == KEY_END) T.edit_col = T.editlen;
    else if (k.code == KEY_BACKSPACE) {
        if (T.edit_col > 0) {
            memmove(T.editbuf + T.edit_col - 1, T.editbuf + T.edit_col,
                    (size_t)(T.editlen - T.edit_col + 1));
            T.edit_col--;
            T.editlen--;
        }
    } else if (k.code == KEY_DELETE) {
        if (T.edit_col < T.editlen) {
            memmove(T.editbuf + T.edit_col, T.editbuf + T.edit_col + 1,
                    (size_t)(T.editlen - T.edit_col));
            T.editlen--;
        }
    } else if (k.code == KEY_TAB || k.code == KEY_CHAR) {
        char g[5];
        int gl = 0;
        unsigned cp = k.code == KEY_TAB ? ' ' : (unsigned)k.ch;
        if (cp < 0x80) { g[gl++] = (char)cp; }
        else if (cp < 0x800) {
            g[gl++] = (char)(0xC0 | (cp >> 6));
            g[gl++] = (char)(0x80 | (cp & 0x3F));
        } else {
            g[gl++] = (char)(0xE0 | (cp >> 12));
            g[gl++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            g[gl++] = (char)(0x80 | (cp & 0x3F));
        }
        if (T.editlen + gl < (int)sizeof T.editbuf - 1) {
            memmove(T.editbuf + T.edit_col + gl, T.editbuf + T.edit_col,
                    (size_t)(T.editlen - T.edit_col + 1));
            memcpy(T.editbuf + T.edit_col, g, (size_t)gl);
            T.edit_col += gl;
            T.editlen += gl;
        }
    }
    /* keep the caret inside the pane */
    if (T.edit_col < T.edit_hscroll) T.edit_hscroll = T.edit_col;
    if (maxcols > 12 && T.edit_col - T.edit_hscroll > maxcols - 12)
        T.edit_hscroll = T.edit_col - (maxcols - 12);
}

static void handle_key(Key k)
{
    if (T.edit) { edit_key(k); return; }
    if (T.cmd_active) {
        if (k.code == KEY_CHAR) {
            if (T.cmd_len < (int)sizeof T.cmd - 6) {
                char g[5];
                unsigned cp = (unsigned)k.ch;
                int gl;
                if (cp < 0x80) { g[0] = (char)cp; gl = 1; }
                else if (cp < 0x800) { g[0] = (char)(0xC0 | (cp >> 6)); g[1] = (char)(0x80 | (cp & 0x3F)); gl = 2; }
                else if (cp < 0x10000) {
                    g[0] = (char)(0xE0 | (cp >> 12));
                    g[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    g[2] = (char)(0x80 | (cp & 0x3F));
                    gl = 3;
                } else {
                    g[0] = (char)(0xF0 | (cp >> 18));
                    g[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
                    g[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    g[3] = (char)(0x80 | (cp & 0x3F));
                    gl = 4;
                }
                memcpy(T.cmd + T.cmd_len, g, (size_t)gl);
                T.cmd_len += gl;
                T.cmd[T.cmd_len] = 0;
            }
            return;
        }
        if (k.code == KEY_BACKSPACE) {
            if (T.cmd_len > 0) {
                do { T.cmd_len--; } while (T.cmd_len > 0 && ((unsigned char)T.cmd[T.cmd_len] & 0xC0) == 0x80);
                T.cmd[T.cmd_len] = 0;
            }
            return;
        }
        if (k.code == KEY_ENTER) { run_command(); return; }
        if (k.code == KEY_ESC || k.code == KEY_CTRL_C) { T.cmd_active = 0; T.cmd_len = 0; T.cmd[0] = 0; return; }
        return;
    }

    switch (k.code) {
    case KEY_CTRL_C: T.want_quit = 1; return;
    case KEY_ESC:    T.want_quit = 1; return;
    case KEY_CHAR:   break;
    case KEY_TAB:    T.tab = (T.tab + 1) % TAB_COUNT; return;
    case KEY_BTAB:   T.tab = (T.tab + TAB_COUNT - 1) % TAB_COUNT; return;
    case KEY_F1:     T.tab = TAB_HELP; return;
    case KEY_LEFT:   step_reveal(-1); return;
    case KEY_RIGHT:  step_reveal(1); return;
    case KEY_PGUP:   step_reveal(-4); return;
    case KEY_PGDN:   step_reveal(4); return;
    case KEY_HOME:   T.rev = 0; T.rev_t = 1; T.playing = 0; T.pass_sel = 0; return;
    case KEY_END:    T.rev = T.nsteps; T.rev_t = 1; T.playing = 0; T.pass_sel = T.nsteps - 1; return;
    default: return;
    }

    int ch = k.ch;
    if (ch == 'q') { T.want_quit = 1; return; }
    if (ch >= '1' && ch <= '6') { T.tab = ch - '1'; return; }
    if (ch == '?') { T.tab = T.tab == TAB_HELP ? TAB_EDITOR : TAB_HELP; return; }
    if (ch == ':') { T.cmd_active = 1; T.cmd_len = 0; T.cmd[0] = 0; return; }
    if (ch == ' ') {
        if (T.playing) T.playing = 0;
        else {
            if (T.rev >= T.nsteps) { T.rev = 0; T.rev_t = 0; }
            T.playing = 1;
        }
        return;
    }
    if (ch == 'r') {
        tu_run();
        T.rev = 0;
        T.rev_t = 0;
        T.playing = 1;
        return;
    }
    if (ch == 'g') { T.rev = 0; T.rev_t = 1; T.playing = 0; T.pass_sel = 0; return; }
    if (ch == 'G') { T.rev = T.nsteps; T.rev_t = 1; T.playing = 0; T.pass_sel = T.nsteps - 1; return; }
    if (ch == 'd') { T.diff_mode = !T.diff_mode; return; }
    if (ch == 'e' && (T.tab == TAB_EDITOR || T.tab == TAB_RENDER)) {
        if (T.tab == TAB_RENDER) T.tab = TAB_EDITOR;
        edit_begin();
        return;
    }
    if (ch == 'o') {
        T.orbit_auto = !T.orbit_auto;
        set_msg(0, "auto-orbit %s", T.orbit_auto ? "on" : "off");
        return;
    }
    if (ch == 'x') {
        T.pane = (T.pane + 1) % 3;
        set_msg(0, "panes: %s", T.pane == 0 ? "auto" : T.pane == 1 ? "code only" : "code + render");
        return;
    }
    if (ch == 'U' && g_upd) {
        /* Leave the alternate screen first: the download prints progress, and a
           half-drawn TUI behind a curl dialog is worse than no TUI at all. */
        T.want_update = 1;
        T.want_quit = 1;
        return;
    }
    if (ch == 's' && T.tab == TAB_MESH) { save_obj(); return; }
    if (ch == 'c') { save_png(); return; }
    if (ch == 'l') { T.log_scroll = T.log_scroll < 0 ? 0 : T.log_scroll + 3; return; }
    if (ch == 'L') { T.log_scroll = T.log_scroll <= 3 ? -1 : T.log_scroll - 3; return; }

    switch (T.tab) {
    case TAB_RENDER:
        if (ch == 'v') { T.view = (T.view + 1) % VIEW_COUNT; T.scene_ok = 0; return; }
        if (ch == 'w') { T.wire = !T.wire; T.scene_ok = 0; return; }
        if (ch == 'a') { T.aa = T.aa >= 2 ? 1 : 2; T.scene_ok = 0; return; }
        if (ch == 'u') { T.quad = !T.quad; T.scene_ok = 0; return; }
        if (ch == '+' || ch == '=') { T.dist *= 0.88; if (T.dist < 0.2) T.dist = 0.2; T.scene_ok = 0; return; }
        if (ch == '-') { T.dist *= 1.14; if (T.dist > 60) T.dist = 60; T.scene_ok = 0; return; }
        if (ch == 'h') { orbit(-0.15, 0); return; }
        if (ch == 'l') { orbit(0.15, 0); return; }
        if (ch == 'k') { orbit(0, 0.1); return; }
        if (ch == 'j') { orbit(0, -0.1); return; }
        break;
    case TAB_PASSES:
        if (ch == 'j' || ch == KEY_DOWN) { T.playing = 0; if (T.pass_sel + 1 < T.nsteps) T.pass_sel++; return; }
        if (ch == 'k') { T.playing = 0; if (T.pass_sel > 0) T.pass_sel--; return; }
        if (ch == 'o') { T.pass_sel = T.rev < T.nsteps ? T.rev : T.rev - 1; return; }
        break;
    case TAB_MESH:
        if (ch == 'j') { if (T.mesh_sel + 1 < T.rt.nmesh) T.mesh_sel++; return; }
        if (ch == 'k') { if (T.mesh_sel > 0) T.mesh_sel--; return; }
        break;
    case TAB_EDITOR:
    case TAB_STATS:
        if (ch == 'j' || ch == 'k') {
            int cur = highlight_line();
            if (ch == 'j') { if (cur + 1 < T.nlines) T.ed_caret = cur + 1; }
            else { if (cur > 0) T.ed_caret = cur - 1; }
            if (T.ed_caret >= 0 && (T.ed_caret < T.ed_scroll || T.ed_caret > T.ed_scroll + 3))
                T.ed_scroll = T.ed_caret > 3 ? T.ed_caret - 3 : 0;
            return;
        }
        if (ch == 'f') { T.ed_caret = -1; T.follow = !T.follow; set_msg(0, "caret follows the pipeline"); return; }
        break;
    }
}

static void handle_mouse(Key k)
{
    int btn = MOUSE_BTN(&k);
    /* the terminal reports 1-based coordinates; everything here is 0-based */
    int mx = k.x - 1, my = k.y - 1;
    if (btn == 64 || btn == 65) {   /* wheel */
        int dir = btn == 64 ? -1 : 1;
        if (T.tab == TAB_RENDER) {
            T.dist *= dir < 0 ? 0.9 : 1.1;
            T.scene_ok = 0;
        } else if (T.tab == TAB_PASSES) {
            T.pass_sel += dir;
            if (T.pass_sel < 0) T.pass_sel = 0;
            if (T.pass_sel >= T.nsteps) T.pass_sel = T.nsteps - 1;
        } else {
            if (T.log_scroll < 0) T.log_scroll = 0;
            T.log_scroll += dir * 2;
            if (T.log_scroll < 0) T.log_scroll = 0;
        }
        return;
    }
    if (MOUSE_IS_UP(&k)) { T.mouse_down = 0; return; }
    if (my == 1) {                   /* the tab bar */
        int i;
        for (i = 0; i < g_tab_rects; i++)
            if (mx >= g_tab_rect[i].x && mx < g_tab_rect[i].x + g_tab_rect[i].w) {
                T.tab = i;
                return;
            }
        return;
    }
    /* clicking a list row selects it */
    if (T.tab == TAB_PASSES && my > g_pass_list.y && my < g_pass_list.y + g_pass_list.h - 1) {
        int row = my - g_pass_list.y - 1;
        if (row >= 0 && row < T.nsteps) {
            T.pass_sel = row;
            T.playing = 0;
            T.rev = row + 1 > T.nsteps ? T.nsteps : row + 1;
            T.rev_t = 1;
            return;
        }
    }
    if (T.tab == TAB_MESH && my > g_mesh_list.y && my < g_mesh_list.y + g_mesh_list.h - 1) {
        int row = my - g_mesh_list.y - 1;
        if (row >= 0 && row < T.rt.nmesh) { T.mesh_sel = row; return; }
    }
    if (T.tab == TAB_RENDER) {
        T.mouse_down = 1;
        T.drag_x = k.x;
        T.drag_y = k.y;
    }
}

static void handle_mouse_drag(Key k)
{
    if (!T.mouse_down || T.tab != TAB_RENDER) return;
    T.mouse_down = 1;
    int dx = k.x - T.drag_x, dy = k.y - T.drag_y;
    T.drag_x = k.x;
    T.drag_y = k.y;
    if (dx || dy) orbit(dx * 0.02, -dy * 0.02);
}

/* -------------------------------------------------------------- main loop */
int tui_run(const char *path)
{
    theme_init();
    memset(&T, 0, sizeof T);
    T.tab = TAB_EDITOR;
    T.follow = 1;
    T.ed_caret = -1;
    T.quad = 0;
    T.aa = 1;
    T.dist = 4.0;
    T.yaw = 0.0;
    T.pitch = 0.2;

    /* Ask GitHub whether there is a newer build - in the background, once a
       day, and never blocking the first frame.  The answer lands in the cache
       directory and is read on the *next* start; that is the whole point of
       checking in the background.  PRISM_NO_UPDATE=1 turns it off. */
    update_spawn_check();
    g_upd = update_available();

    /* Opt-in: apply it without being asked (still only the executable, still
       with the old one kept as .old, still nothing else touched). */
    if (g_upd && getenv("PRISM_AUTO_UPDATE")) {
        printf("prism: updating to %s before starting ...\n", g_upd);
        update_install(0);
        g_upd = update_available();
    }

    term_init();
    if (!term_is_tty()) {
        fprintf(stderr, "prism: the terminal UI needs an interactive console.\n"
                        "       try `prism run FILE` or `prism ui` in a real terminal.\n");
        return 1;
    }
    if (!term_vt()) {
        /* Old conhost (before Windows 10 1511) or a wrapper that strips
           ENABLE_VIRTUAL_TERMINAL_PROCESSING: cursor addressing will not work,
           so say so rather than spilling escape codes over the screen. */
        fprintf(stderr, "prism: this console does not support VT escape sequences.\n"
                        "       Use Windows Terminal, or Windows 10 1511 or newer.\n"
                        "       Everything except `prism ui` still works.\n");
        term_shutdown();
        return 1;
    }
    CS = term_ascii() ? &CS_ASCII : &CS_UTF8;
    if (term_colors() == 0) { /* still fine: text only */ }

    int w = term_width(), h = term_height();
    if (w < 20 || h < 8) { term_shutdown(); fprintf(stderr, "prism: window too small\n"); return 1; }
    scr_alloc(&g_scr, w, h);
    scr_alloc(&g_prev, w, h);
    S = &g_scr;
    scr_clear(TH.bg);
    term_set_title("PRISM");
    tu_open(path);
    {
        Key drain;                    /* anything typed during startup */
        term_poll_key(0, &drain);
    }

    T.t_prev = now_s();
    int frames = 0;
    double fps_t = T.t_prev;

    while (!T.want_quit) {
        double t0 = now_s();
        double dt = t0 - T.t_prev;
        if (dt > 0.25) dt = 0.25;
        T.t_prev = t0;
        T.clock = t0;

        int nw = term_width(), nh = term_height();
        if (nw != S->w || nh != S->h) {
            if (nw >= 20 && nh >= 8) {
                scr_alloc(&g_scr, nw, nh);
                S = &g_scr;
                T.scene_ok = 0;
            }
        }

        animate(dt);
        if (T.orbit_auto && T.tab == TAB_RENDER && dt < 0.2) {
            T.yaw += dt * 0.45;
            T.scene_ok = 0;
        }
        frame();
        scr_flush();

        frames++;
        if (t0 - fps_t > 0.5) {
            T.fps = frames / (t0 - fps_t);
            frames = 0;
            fps_t = t0;
        }

        Key k;
        int timeout = T.playing ? 16 : 120;
        if (term_poll_key(timeout, &k)) {
            if (k.code == KEY_MOUSE) {
                if (T.mouse_down && !MOUSE_IS_UP(&k) && MOUSE_BTN(&k) < 32 && k.x) handle_mouse_drag(k);
                else handle_mouse(k);
            } else if (k.code == KEY_RESIZE) {
                T.scene_ok = 0;
            } else if (k.code != KEY_NONE) {
                handle_key(k);
            }
        }
    }

    term_shutdown();
    image_free(&T.scene_img);
    image_free(&T.mesh_thumb);
    free_thumbs();
    scr_free(&g_scr);
    scr_free(&g_prev);

    if (T.want_update) {
        printf("\n");
        if (update_install(0) == 0) printf("restart prism to run the new build\n");
    }
    return 0;
}

/* ------------------------------------------------------------ cell dump */
int tui_dump(const char *out_path, const char *src_path, int w, int h, int tab, int step,
             int ascii, const char *keys)
{
    theme_init();
    memset(&T, 0, sizeof T);
    g_upd = update_available();   /* dumps show the badge too, but never fetch */
    T.tab = tab;
    T.follow = 1;
    T.dist = 4.0;
    T.pitch = 0.2;
    CS = ascii ? &CS_ASCII : &CS_UTF8;
    scr_alloc(&g_scr, w, h);
    S = &g_scr;
    scr_clear(TH.bg);
    tu_open(src_path);
    if (step < 0) { T.rev = T.nsteps; T.rev_t = 1; T.playing = 0; }
    else { T.rev = step; T.rev_t = 1; T.playing = 0; }
    T.tab = tab;
    if (T.nsteps) { T.pass_sel = T.rev < T.nsteps ? T.rev : T.nsteps - 1; }
    T.fps = 0;
    /* one throwaway frame so the clickable rects exist before the key script */
    frame();
    /* a tiny key script, so screenshots can show any interaction state */
    if (keys) {
        const char *p = keys;
        while (*p) {
            Key k;
            memset(&k, 0, sizeof k);
            if (!strncmp(p, "click:", 6)) {
                k.code = KEY_MOUSE;
                k.ch = 0;
                if (sscanf(p + 6, "%d,%d", &k.x, &k.y) != 2) { p += 6; continue; }
                p += 6;
                while (*p && *p != ',') p++;
                while (*p && ((*p >= '0' && *p <= '9') || *p == ',')) p++;
                handle_mouse(k);
                continue;
            }
            if (!strncmp(p, "bs", 2)) { k.code = KEY_BACKSPACE; p += 2; }
            else if (!strncmp(p, "enter", 5)) { k.code = KEY_ENTER; p += 5; }
            else if (!strncmp(p, "esc", 3)) { k.code = KEY_ESC; p += 3; }
            else if (!strncmp(p, "right", 5)) { k.code = KEY_RIGHT; p += 5; }
            else if (!strncmp(p, "left", 4)) { k.code = KEY_LEFT; p += 4; }
            else if (!strncmp(p, "up", 2)) { k.code = KEY_UP; p += 2; }
            else if (!strncmp(p, "down", 4)) { k.code = KEY_DOWN; p += 4; }
            else if (!strncmp(p, "space", 5)) { k.code = KEY_CHAR; k.ch = ' '; p += 5; }
            else { k.code = KEY_CHAR; k.ch = (unsigned char)*p; p++; }
            handle_key(k);
        }
    }
    frame();

    FILE *f = fopen(out_path, "wb");
    if (!f) {
        fprintf(stderr, "prism: cannot write '%s'\n", out_path);
        return -1;
    }
    fprintf(f, "PRISMFRAME 1\n%d %d\n", w, h);
    int y, x;
    for (y = 0; y < h; y++) {
        x = 0;
        while (x < w) {
            Cell *c = &S->c[y * w + x];
            int x2 = x + 1;
            while (x2 < w) {
                Cell *d = &S->c[y * w + x2];
                if (d->fg != c->fg || d->bg != c->bg || d->attr != c->attr) break;
                x2++;
            }
            fprintf(f, "r %d %d %d %06x %06x %d ", x, x2 - x, y, c->fg & 0xFFFFFF,
                    c->bg & 0xFFFFFF, c->attr);
            int k;
            for (k = x; k < x2; k++) {
                unsigned cp = S->c[y * w + k].ch;
                if (cp == 0) continue;          /* continuation of a wide glyph */
                if (cp < 0x80) fputc((int)cp, f);
                else if (cp < 0x800) {
                    fputc((int)(0xC0 | (cp >> 6)), f);
                    fputc((int)(0x80 | (cp & 0x3F)), f);
                } else if (cp < 0x10000) {
                    fputc((int)(0xE0 | (cp >> 12)), f);
                    fputc((int)(0x80 | ((cp >> 6) & 0x3F)), f);
                    fputc((int)(0x80 | (cp & 0x3F)), f);
                } else {
                    fputc((int)(0xF0 | (cp >> 18)), f);
                    fputc((int)(0x80 | ((cp >> 12) & 0x3F)), f);
                    fputc((int)(0x80 | ((cp >> 6) & 0x3F)), f);
                    fputc((int)(0x80 | (cp & 0x3F)), f);
                }
            }
            fputc('\n', f);
            x = x2;
        }
    }
    fclose(f);
    image_free(&T.scene_img);
    free_thumbs();
    scr_free(&g_scr);
    return 0;
}
