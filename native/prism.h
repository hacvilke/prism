/* ============================================================================
   PRISM - a language that optimizes 3D objects and renders them.
   Native C99 core. No dependencies beyond the C standard library and the
   platform console API (Win32 on Windows, termios elsewhere).

   prism.h - every type the compiler, the optimiser, the rasteriser and the
   terminal UI share.
   ========================================================================= */
#ifndef PRISM_H
#define PRISM_H

/* Feature-test macros go first: POSIX.1-2008 for clock_gettime/nanosleep in
   strict C99 mode, and MSVC's silence-the-portable-warnings switch. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif
#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#  define _CRT_SECURE_NO_WARNINGS
#endif

/* MSVC hides M_PI and friends unless this is defined before <math.h>. */
#ifndef _USE_MATH_DEFINES
#define _USE_MATH_DEFINES
#endif
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Version stamp.  CI writes native/version.h before building a release, so a
   downloaded binary knows exactly which tag it came from; a plain checkout has
   no version.h and falls back to the string below.  Both compilers we care
   about (MSVC 2017+, gcc/clang) have __has_include. */
#if defined(__has_include)
#  if __has_include("version.h")
#    include "version.h"
#  endif
#endif
#ifndef PRISM_VERSION
#define PRISM_VERSION "1.0.0-dev"
#endif
/* Where releases live.  `prism update` talks to this repository and nothing
   else; change both lines together if the project ever moves. */
#define PRISM_REPO "hacvilke/prism"
#define PRISM_RELEASES_API  "https://api.github.com/repos/" PRISM_REPO "/releases/latest"
#define PRISM_RELEASES_PAGE "https://github.com/" PRISM_REPO "/releases"
#ifndef PRISM_PI
#define PRISM_PI 3.14159265358979323846
#endif
#define PRISM_MAX_OBJ     256
#define PRISM_MAX_SUNS    8
#define PRISM_MAX_POINTS  16
#define PRISM_MAX_LOG     64
#define PRISM_ERR         256

/* ------------------------------------------------------------------ arena */
typedef struct Arena Arena;
Arena *ar_new(size_t block);
void   ar_free(Arena *a);
void  *ar_alloc(Arena *a, size_t n);
char  *ar_strdup(Arena *a, const char *s);
char  *ar_sprintf(Arena *a, const char *fmt, ...);

double now_seconds(void);
void   sleep_ms(int ms);
int    file_exists(const char *path);
int    ensure_parent_dir(const char *path);
char  *read_file(Arena *a, const char *path, size_t *len_out);

/* ------------------------------------------------------------------ maths */
typedef struct { double x, y, z; } v3;
static inline v3 v3make(double x, double y, double z) { v3 v = {x, y, z}; return v; }
static inline v3 v3add(v3 a, v3 b) { return v3make(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline v3 v3sub(v3 a, v3 b) { return v3make(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline v3 v3mul(v3 a, double s) { return v3make(a.x * s, a.y * s, a.z * s); }
static inline double v3dot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline v3 v3cross(v3 a, v3 b)
{
    return v3make(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static inline double v3len(v3 a) { return sqrt(v3dot(a, a)); }
static inline v3 v3norm(v3 a)
{
    double l = v3len(a);
    return l > 1e-12 ? v3mul(a, 1.0 / l) : v3make(0, 0, 0);
}

/* ------------------------------------------------------------------- mesh */
typedef struct { int a, b, c; } TriIdx;

typedef struct {
    v3     *verts;
    int     nverts, capverts;
    TriIdx *faces;
    int     nfaces, capfaces;
    char    name[64];
    double  crease;      /* shading crease angle in degrees */
    int     orig_verts, orig_tris;
    char    log[PRISM_MAX_LOG][128];
    int     nlog;
} Mesh;

Mesh *mesh_new(void);
Mesh *mesh_clone(const Mesh *m);
void  mesh_free(Mesh *m);
int   mesh_push_vert(Mesh *m, v3 p);
void  mesh_push_face(Mesh *m, int a, int b, int c);
void  mesh_compact(Mesh *m);

double mesh_area(const Mesh *m);
double mesh_volume(const Mesh *m);
void   mesh_bounds(const Mesh *m, v3 *lo, v3 *hi);
int    mesh_edges(const Mesh *m);
size_t mesh_memory(const Mesh *m);
void   mesh_face_normals(const Mesh *m, v3 *out);
void   mesh_vertex_normals(const Mesh *m, v3 *out);

void   mesh_apply_rot(Mesh *m, char axis, double deg);
void   mesh_translate(Mesh *m, v3 d);
void   mesh_scale(Mesh *m, v3 s);

Mesh  *prim_sphere(double radius, int segs, int rings);
Mesh  *prim_box(double size);
Mesh  *prim_torus(double major, double minor, int segs, int rings);
Mesh  *prim_plane(double size, int segs);
Mesh  *prim_cylinder(double radius, double height, int segs);
Mesh  *prim_cone(double radius, double height, int segs);
Mesh  *mesh_from_obj(const char *path, const char *base_dir, char *err);
Mesh  *mesh_merge(const Mesh *a, const Mesh *b);
int    mesh_save_obj(const Mesh *m, const char *path);

/* -------------------------------------------------------------- optimize */
/* every pass returns 0 on success, -1 on failure with a message in err     */
typedef int (*PassFn)(Mesh *m, const double *args, int nargs, char *report, int reportcap,
                      char *err);

typedef struct { const char *name; PassFn fn; int minargs, maxargs; const char *help; } PassDef;

const PassDef *pass_find(const char *name);
const PassDef *pass_table(int *count);
int  pass_run(Mesh *m, const char *name, const double *args, int nargs,
              char *report, int reportcap, char *err);

/* ----------------------------------------------------------------- render */
typedef struct { double rgb[3]; double spec, shine, emissive; } Material;
typedef struct { v3 dir; double rgb[3], intensity; int shadow; } Sun;
typedef struct { v3 at; double rgb[3], power; } PointLight;
typedef struct { Mesh *mesh; Material mat; char name[48]; } SceneObject;

typedef struct {
    int    width, height, aa;
    double bg[3];
    v3     eye, look, up;
    double fov;
    Sun    suns[PRISM_MAX_SUNS];
    int    nsun;
    PointLight points[PRISM_MAX_POINTS];
    int    npoint;
    SceneObject objs[PRISM_MAX_OBJ];
    int    nobj;
    int    shadow_res;
} Scene;

typedef enum { VIEW_SHADED = 0, VIEW_NORMALS = 1, VIEW_DEPTH = 2, VIEW_WIRE = 3, VIEW_COUNT = 4 } ViewMode;

typedef struct {
    int w, h;
    unsigned char *rgb;          /* w*h*3 */
    double seconds;
    int tri_draws, tris_total, shadow_maps;
    Scene *scene;
} Image;

void scene_init(Scene *s);
Image *render_scene(Image *img, Scene *s, int width, int height, int view, int wireframe);
Image *render_scene_aa(Image *out, Scene *s, int w, int h, int aa, int view, int wire);
void  image_free(Image *img);
void  resolve_shadows(Scene *s);

int   png_write(const char *path, const unsigned char *rgb, int w, int h);
/* zlib-stream DEFLATE (fixed Huffman + LZ77); buffer is malloc'd, caller frees */
unsigned char *deflate_all(const unsigned char *src, size_t n, size_t *out_len);
int   bmp_write(const char *path, const unsigned char *rgb, int w, int h);

/* ------------------------------------------------------------ lexer/AST */
typedef enum { T_EOF, T_NL, T_NUM, T_STR, T_COLOR, T_IDENT, T_SYM } TokKind;
typedef struct {
    TokKind k;
    int     line, col;
    double  num;
    char   *s;        /* ident / string / colour text, arena owned */
} Token;

typedef enum { E_NUM, E_STR, E_COLOR, E_VEC, E_VAR, E_CALL, E_NEG, E_BIN } ExprKind;
typedef struct Expr Expr;
struct Expr {
    ExprKind k;
    int      line;
    double   num;
    char    *s;                 /* string literal / var name / call name */
    double   vec[3];
    int      nargs, nkw;
    Expr   **args;
    char   **kwnames;
    Expr   **kwvals;
    char     op;
    Expr    *l, *r;
};

typedef struct { char name[24]; int nargs; Expr *args[4]; int line; } Pass;

typedef enum {
    S_CANVAS, S_CAMERA, S_SUN, S_LIGHT, S_MATERIAL, S_MESH, S_LET,
    S_OPTIMIZE, S_PLACE, S_RENDER, S_STATS, S_PRINT
} StKind;

typedef struct {
    StKind k;
    int    line;
    char  *name;      /* mesh / material / light name */
    char  *name2;     /* place: material name */
    Expr  *exprs[8];  /* kind dependent */
    int    shadow;    /* -1 unspecified, 0 noshadow, 1 shadow */
    int    npass;
    Pass  *passes;
    int    nrots;
    char   rot_axis[2];
    Expr  *rot_deg[2];
    int    has_material;
} Stmt;

typedef struct {
    Stmt **stmts;
    int    nstmts, cap;
    int    nlines;
    char  *source;
    char  *filename;
} Program;

Token *lex_all(Arena *arena, const char *src, int *count_out, int *lines_out, char *err);
Program *parse_program(Arena *arena, const char *src, const char *filename, char *err);
void   program_free(Program *p);

/* ----------------------------------------------------------------- runtime */
typedef enum { V_NUM, V_VEC, V_MESH, V_STR } VKind;
typedef struct {
    VKind  k;
    double num;
    v3     vec;
    Mesh  *mesh;
    char  *str;
} Value;

typedef struct {
    char    name[48];
    Material mat;
    int     valid;
} MatEntry;

typedef struct {
    Arena  *arena;
    Program *prog;
    Mesh   *meshes[PRISM_MAX_OBJ];
    int     nmesh;
    MatEntry mats[PRISM_MAX_OBJ];
    int     nmat;
    Value   env[256];
    char    envnames[256][48];
    int     nenv;
    Scene   scene;
    int     default_lights;
    int     placements;
    int     auto_material;
    int     failed;
    char    err[PRISM_ERR];
    int     render_count;
    char    last_render[260];
    Image   last_image;
    int     have_image;
    /* live feedback hooks used by the TUI */
    void  (*on_log)(void *ud, const char *line);
    void  (*on_stmt)(void *ud, int line);
    void  (*on_opt_begin)(void *ud, Mesh *m);
    void  (*on_pass)(void *ud, Mesh *m, const char *name, const char *report, double secs);
    void   *ud;
    int     suppress_files;   /* the TUI renders in memory, it writes no PNGs */
    double  lod_scale;        /* multiplies every simplify(ratio) */
} Runtime;

void runtime_init(Runtime *rt, Arena *arena, Program *prog);
void runtime_free(Runtime *rt);
int  runtime_run(Runtime *rt);                     /* 0 ok, -1 error (rt->err) */
int  runtime_exec_line(Runtime *rt, const char *src, char *err);  /* REPL */
void runtime_log(Runtime *rt, const char *fmt, ...);
const char *value_str(VKind *k /*unused*/, Value v, char *buf, int cap);
/* helpers the TUI needs */
Mesh *runtime_find_mesh(Runtime *rt, const char *name);
/* renders the runtime scene at width x height (supersampled by aa, then box
   filtered down) into *out, which is reallocated. Returns 0.            */
int   runtime_render(Runtime *rt, int width, int height, int aa, int view, int wire, Image *out);

/* -------------------------------------------------------------------- TUI */
int tui_run(const char *path);       /* the interactive terminal front end */
/* renders one frame of the TUI headlessly into a cell dump (dev/screenshot aid) */
int tui_dump(const char *out_path, const char *src_path, int w, int h, int tab, int step,
             int ascii, const char *keys);
int cli_main(int argc, char **argv);

/* ------------------------------------------------------------- terminal */
typedef struct {
    int  code;      /* see KEY_* below */
    int  ch;        /* printable codepoint when code == KEY_CHAR,
                       mouse button/wheel bits when code == KEY_MOUSE */
    int  x, y;      /* 1-based cell for KEY_MOUSE */
} Key;

enum {
    KEY_NONE = 0, KEY_CHAR = 1, KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_PGUP, KEY_PGDN, KEY_HOME, KEY_END, KEY_ENTER, KEY_TAB, KEY_BTAB,
    KEY_ESC, KEY_BACKSPACE, KEY_DELETE, KEY_INSERT, KEY_F1, KEY_F2, KEY_F3, KEY_F4,
    KEY_F5, KEY_F6, KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_CTRL_C,
    KEY_MOUSE, KEY_RESIZE, KEY_PASTE_ON, KEY_PASTE_OFF
};

/* KEY_MOUSE: ch & 0x7F is the xterm button code (0 left, 1 middle, 2 right,
   32 motion, 64 wheel up, 65 wheel down), ch & 0x100 marks a release. */
#define MOUSE_BTN(k)  ((k)->ch & 0x7F)
#define MOUSE_IS_UP(k) ((k)->ch & 0x100)

/* ---------------------------------------------- platform-neutral raw keys */
/* The Win32 console reports input as KEY_EVENT_RECORDs: a virtual key code, one
   UTF-16 code unit and a modifier mask.  Mapping that to Key used to live inside
   an #ifdef _WIN32 block, which meant only a Windows machine could compile it
   and nothing could test it.  It now lives in win_key.c and takes this plain
   struct instead, so the same mapping runs - and is unit-tested - everywhere.
   The virtual key values below are the Windows ones, because that is what the
   field carries there; other platforms never fill a RawKey in. */
#define PRISM_VK_BACK    0x08
#define PRISM_VK_TAB     0x09
#define PRISM_VK_RETURN  0x0D
#define PRISM_VK_ESCAPE  0x1B
#define PRISM_VK_PRIOR   0x21
#define PRISM_VK_NEXT    0x22
#define PRISM_VK_END     0x23
#define PRISM_VK_HOME    0x24
#define PRISM_VK_LEFT    0x25
#define PRISM_VK_UP      0x26
#define PRISM_VK_RIGHT   0x27
#define PRISM_VK_DOWN    0x28
#define PRISM_VK_INSERT  0x2D
#define PRISM_VK_DELETE  0x2E
#define PRISM_VK_F1      0x70
#define PRISM_VK_F10     0x79

typedef struct {
    int vk;                 /* PRISM_VK_* or a letter/digit code, 0 if none */
    int ch;                 /* one UTF-16 code unit from the console, 0 if none */
    int ctrl, alt, shift;   /* modifier state at the time of the event */
} RawKey;

/* Translates one key event.  Returns 1 when out was filled, 0 when the event
   carries nothing usable (key up, dead key, lone low surrogate...). */
int  win_key_from_raw(const RawKey *raw, Key *out);
void win_key_reset(void);   /* drop a half-received surrogate pair */

int  term_init(void);
void term_shutdown(void);
int  term_width(void);
int  term_height(void);
int  term_wants_utf8(void);
void term_write(const char *buf, size_t n);
void term_flush(void);
int  term_poll_key(int timeout_ms, Key *out);
int  term_colors(void);        /* 0 none, 1 sixteen, 2 xterm-256, 3 truecolour */
int  term_ascii(void);         /* PRISM_ASCII=1 forces the ASCII glyph set   */
int  term_is_tty(void);
int  term_vt(void);            /* can this console do VT sequences? (Win: 1511+) */
void term_set_title(const char *title);

/* ------------------------------------------------------------ self update

   `prism update` asks GitHub for the newest release, compares it with
   PRISM_VERSION, and replaces this executable if the release is newer.  It
   never touches anything else on disk: the new binary is written alongside the
   old one, checked for a plausible executable header, flushed, and only then
   renamed into place, with the previous binary kept as <exe>.old.  Nothing in
   here needs a library or a Windows SDK, so it is compiled and unit tested on
   any host (native/test/test_update.c). */

typedef struct {
    char tag[32];          /* "v1.2.3" as GitHub spells it */
    char version[32];      /* the same, minus any leading v */
    char url[512];         /* browser_download_url of this platform's asset */
    char asset[64];        /* its file name */
} UpdateRelease;

/* ---------------------------------------------------------------- colour

   RGB -> terminal palette.  depth 3 is truecolor and never needs this; depth 2
   is the xterm-256 palette, depth 1 is the 16 colours every console has. */

int prism_ansi256(int r, int g, int b);   /* 0-255 index into the xterm palette */
int prism_ansi16(int r, int g, int b);    /* 0-15, the classic console palette  */
int prism_ansi_bright(int index);         /* 1 for the 8 "bright" ANSI colours   */

/* --------------------------------------------------------------- sha256

   Used by the updater to verify a download against the SHA256SUMS asset the
   release workflow publishes next to the binaries.  FIPS 180-4; no allocation,
   no platform code, tested against the NIST vectors. */

typedef struct {
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
} Sha256;

void sha256_init(Sha256 *s);
void sha256_update(Sha256 *s, const void *data, size_t n);
void sha256_final(Sha256 *s, unsigned char out[32]);
void sha256_hex(const void *data, size_t n, char out[65]);
int  sha256_file(const char *path, char out[65]);   /* 1 ok, 0 cannot read */

/* Finds the hash for `name` in a SHA256SUMS document ("<hex>  <name>" lines).
   Returns 1 and fills out[65], or 0 when the file is not listed. */
int  sha256_sums_lookup(const char *sums, const char *name, char out[65]);

const char *update_asset_name(void);   /* prism-windows-x64.exe and friends  */
const char *update_platform(void);     /* "windows-x64", "linux-aarch64", ...*/
int  update_version_cmp(const char *a, const char *b);  /* <0, 0, >0        */
int  update_parse_release(const char *json, UpdateRelease *out);  /* 1 = ok  */
int  update_tag_from_url(const char *url, char *out, size_t n);   /* /releases/tag/vX */
int  update_looks_executable(const char *path);         /* header sniff      */
int  update_cache_read(char *tag, size_t n);   /* newest tag we know of, or "" */
int  update_cache_write(const char *tag);
int  update_check(int quiet);        /* network round trip, fills the cache  */
int  update_install(int force);      /* download + atomic replace            */
const char *update_available(void);  /* cached tag if newer than ours, else 0*/
void update_spawn_check(void);       /* fire-and-forget refresh for the TUI  */

#endif /* PRISM_H */
