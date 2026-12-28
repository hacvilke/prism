/* parser.c - recursive descent, line oriented statements. */
#include "prism.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Token  *t;
    int     n, pos;
    Arena  *a;
    char   *src;
    char   *err;
    int     failed;
} P;

static Token *pk(P *p, int off)
{
    int i = p->pos + off;
    if (i >= p->n) i = p->n - 1;
    return &p->t[i];
}
static Token *adv(P *p) { return &p->t[p->pos < p->n - 1 ? p->pos++ : p->pos]; }
static int at_eol(P *p) { return pk(p, 0)->k == T_NL || pk(p, 0)->k == T_EOF; }
static void skip_nl(P *p) { while (pk(p, 0)->k == T_NL) p->pos++; }

static void src_line(const char *src, int line, char *buf, int cap)
{
    int i = 1;
    const char *s = src;
    buf[0] = 0;
    while (*s && i < line) { if (*s == '\n') i++; s++; }
    int n = 0;
    while (s[n] && s[n] != '\n' && n < cap - 1) { buf[n] = s[n]; n++; }
    buf[n] = 0;
}

static void fail(P *p, Token *t, const char *fmt, ...)
{
    if (p->failed) return;
    p->failed = 1;
    char msg[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    char line[200];
    src_line(p->src, t->line, line, sizeof line);
    char caret[256];
    int col = t->col > 0 ? t->col : 1;
    if (col > 200) col = 200;
    memset(caret, ' ', sizeof caret);
    caret[0] = '\n'; caret[1] = ' ';
    memset(caret + 2, ' ', (size_t)col - 1);
    caret[col + 1] = '^';
    caret[col + 2] = 0;
    snprintf(p->err, PRISM_ERR, "line %d, col %d: %s\n  %s%s", t->line, t->col, msg, line, caret);
}

static const char *tok_desc(Token *t, char *buf)
{
    switch (t->k) {
    case T_NL: return "end of line";
    case T_EOF: return "end of file";
    case T_NUM: snprintf(buf, 32, "%g", t->num); return buf;
    case T_SYM: snprintf(buf, 32, "'%s'", t->s); return buf;
    default: snprintf(buf, 64, "'%s'", t->s ? t->s : "?"); return buf;
    }
}

/* ------------------------------------------------------------- expressions */
static Expr *new_expr(P *p, ExprKind k, int line)
{
    Expr *e = (Expr *)ar_alloc(p->a, sizeof(Expr));
    e->k = k;
    e->line = line;
    return e;
}

static Expr *parse_expr(P *p);

static Expr *parse_primary(P *p)
{
    Token *t = pk(p, 0);
    char buf[64];
    if (t->k == T_NUM) { adv(p); Expr *e = new_expr(p, E_NUM, t->line); e->num = t->num; return e; }
    if (t->k == T_STR) { adv(p); Expr *e = new_expr(p, E_STR, t->line); e->s = t->s; return e; }
    if (t->k == T_COLOR) {
        adv(p);
        Expr *e = new_expr(p, E_COLOR, t->line);
        const char *h = t->s + 1;
        char part[3] = {0, 0, 0};
        int i;
        for (i = 0; i < 3; i++) {
            part[0] = h[i * 2]; part[1] = h[i * 2 + 1];
            e->vec[i] = (double)strtol(part, NULL, 16) / 255.0;
        }
        return e;
    }
    if (t->k == T_SYM && t->s[0] == '(') {
        adv(p);
        Expr *comps[8];
        int n = 0;
        comps[n++] = parse_expr(p);
        while (pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == ',') {
            adv(p);
            if (n < 8) comps[n++] = parse_expr(p);
            else parse_expr(p);
        }
        if (!(pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == ')')) {
            fail(p, pk(p, 0), "expected ')' but found %s", tok_desc(pk(p, 0), buf));
            return NULL;
        }
        adv(p);
        if (n == 1) return comps[0];
        Expr *e = new_expr(p, E_VEC, t->line);
        int i;
        for (i = 0; i < n && i < 3; i++) e->vec[i] = 0;
        e->nargs = n;
        e->args = (Expr **)ar_alloc(p->a, sizeof(Expr *) * (size_t)n);
        for (i = 0; i < n; i++) e->args[i] = comps[i];
        return e;
    }
    if (t->k == T_IDENT) {
        adv(p);
        if (pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == '(') {
            adv(p);
            Expr *e = new_expr(p, E_CALL, t->line);
            e->s = t->s;
            Expr *pos_args[16];
            char *kwn[16];
            Expr *kwv[16];
            int np = 0, nk = 0;
            while (!(pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == ')')) {
                if (pk(p, 0)->k == T_IDENT && pk(p, 1)->k == T_SYM && pk(p, 1)->s[0] == ':') {
                    if (nk < 16) {
                        kwn[nk] = adv(p)->s;
                        adv(p);
                        kwv[nk++] = parse_expr(p);
                    } else { adv(p); adv(p); parse_expr(p); }
                } else {
                    if (np < 16) pos_args[np++] = parse_expr(p);
                    else parse_expr(p);
                }
                if (pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == ',') adv(p);
                else if (!(pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == ')')) {
                    fail(p, pk(p, 0), "expected ',' or ')' in argument list");
                    return NULL;
                }
            }
            adv(p);
            e->nargs = np;
            e->args = (Expr **)ar_alloc(p->a, sizeof(Expr *) * (size_t)(np ? np : 1));
            int i;
            for (i = 0; i < np; i++) e->args[i] = pos_args[i];
            e->nkw = nk;
            e->kwnames = (char **)ar_alloc(p->a, sizeof(char *) * (size_t)(nk ? nk : 1));
            e->kwvals = (Expr **)ar_alloc(p->a, sizeof(Expr *) * (size_t)(nk ? nk : 1));
            for (i = 0; i < nk; i++) { e->kwnames[i] = kwn[i]; e->kwvals[i] = kwv[i]; }
            return e;
        }
        Expr *e = new_expr(p, E_VAR, t->line);
        e->s = t->s;
        return e;
    }
    fail(p, t, "unexpected %s", tok_desc(t, buf));
    return NULL;
}

static Expr *parse_unary(P *p)
{
    Token *t = pk(p, 0);
    if (t->k == T_SYM && t->s[0] == '-') {
        adv(p);
        Expr *e = new_expr(p, E_NEG, t->line);
        e->l = parse_unary(p);
        return e;
    }
    return parse_primary(p);
}

static Expr *parse_mul(P *p)
{
    Expr *l = parse_unary(p);
    while (pk(p, 0)->k == T_SYM && strchr("*/%", pk(p, 0)->s[0])) {
        Token *op = adv(p);
        Expr *e = new_expr(p, E_BIN, op->line);
        e->op = op->s[0];
        e->l = l;
        e->r = parse_unary(p);
        l = e;
    }
    return l;
}

static Expr *parse_expr(P *p)
{
    Expr *l = parse_mul(p);
    while (pk(p, 0)->k == T_SYM && strchr("+-", pk(p, 0)->s[0])) {
        Token *op = adv(p);
        Expr *e = new_expr(p, E_BIN, op->line);
        e->op = op->s[0];
        e->l = l;
        e->r = parse_mul(p);
        l = e;
    }
    return l;
}

/* -------------------------------------------------------------- statements */
static void expect_sym(P *p, const char *s, const char *what)
{
    char buf[64];
    if (!(pk(p, 0)->k == T_SYM && strcmp(pk(p, 0)->s, s) == 0))
        fail(p, pk(p, 0), "expected %s but found %s", what, tok_desc(pk(p, 0), buf));
    else adv(p);
}

static char *expect_ident(P *p, const char *what)
{
    char buf[64];
    if (pk(p, 0)->k != T_IDENT) {
        fail(p, pk(p, 0), "expected %s but found %s", what, tok_desc(pk(p, 0), buf));
        return NULL;
    }
    return adv(p)->s;
}

static int word_is(P *p, const char *w)
{
    return pk(p, 0)->k == T_IDENT && strcmp(pk(p, 0)->s, w) == 0;
}
static int take_word(P *p, const char *w)
{
    if (word_is(p, w)) { adv(p); return 1; }
    return 0;
}

static Stmt *new_stmt(P *p, StKind k, int line)
{
    Stmt *s = (Stmt *)ar_alloc(p->a, sizeof(Stmt));
    s->k = k;
    s->line = line;
    s->shadow = -1;
    return s;
}

static Pass parse_pass(P *p)
{
    Pass ps;
    memset(&ps, 0, sizeof ps);
    char buf[64];
    if (pk(p, 0)->k != T_IDENT) {
        fail(p, pk(p, 0), "expected an optimization pass but found %s", tok_desc(pk(p, 0), buf));
        return ps;
    }
    Token *t = adv(p);
    ps.line = t->line;
    snprintf(ps.name, sizeof ps.name, "%s", t->s);
    if (pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == '(') {
        adv(p);
        while (!(pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == ')') && !at_eol(p)) {
            if (ps.nargs < 4) ps.args[ps.nargs++] = parse_expr(p);
            else parse_expr(p);
            if (pk(p, 0)->k == T_SYM && pk(p, 0)->s[0] == ',') adv(p);
        }
        expect_sym(p, ")", "')'");
    }
    return ps;
}

static Stmt *parse_stmt(P *p)
{
    char buf[64];
    Token *t = pk(p, 0);
    if (t->k != T_IDENT) {
        fail(p, t, "expected a statement keyword but found %s", tok_desc(t, buf));
        return NULL;
    }
    Stmt *s = NULL;

    if (!strcmp(t->s, "canvas")) {
        adv(p);
        s = new_stmt(p, S_CANVAS, t->line);
        int npos = 0;
        while (!at_eol(p)) {
            if (word_is(p, "aa")) { adv(p); s->exprs[2] = parse_expr(p); }
            else if (word_is(p, "bg")) { adv(p); s->exprs[3] = parse_expr(p); }
            else {
                Expr *e = parse_expr(p);
                if (npos == 0) s->exprs[0] = e;
                else if (npos == 1) s->exprs[1] = e;
                npos++;
            }
            if (p->failed) return s;
        }
        if (npos < 2) fail(p, t, "canvas needs a width and a height");
        return s;
    }

    if (!strcmp(t->s, "camera")) {
        adv(p);
        s = new_stmt(p, S_CAMERA, t->line);
        while (!at_eol(p)) {
            Token *w = pk(p, 0);
            if (w->k != T_IDENT) { fail(p, w, "expected at, look, up or fov"); return s; }
            adv(p);
            if (!strcmp(w->s, "at")) s->exprs[0] = parse_expr(p);
            else if (!strcmp(w->s, "look")) s->exprs[1] = parse_expr(p);
            else if (!strcmp(w->s, "up")) s->exprs[2] = parse_expr(p);
            else if (!strcmp(w->s, "fov")) s->exprs[3] = parse_expr(p);
            else { fail(p, w, "unknown keyword '%s' in camera (try at, look, up, fov)", w->s); return s; }
        }
        return s;
    }

    if (!strcmp(t->s, "sun")) {
        adv(p);
        s = new_stmt(p, S_SUN, t->line);
        while (!at_eol(p)) {
            Token *w = pk(p, 0);
            if (w->k != T_IDENT) { fail(p, w, "expected dir, color, intensity, shadow or noshadow"); return s; }
            adv(p);
            if (!strcmp(w->s, "dir") || !strcmp(w->s, "direction")) s->exprs[0] = parse_expr(p);
            else if (!strcmp(w->s, "color")) s->exprs[1] = parse_expr(p);
            else if (!strcmp(w->s, "intensity")) s->exprs[2] = parse_expr(p);
            else if (!strcmp(w->s, "shadow")) s->shadow = 1;
            else if (!strcmp(w->s, "noshadow")) s->shadow = 0;
            else { fail(p, w, "unknown keyword '%s' in sun", w->s); return s; }
        }
        return s;
    }

    if (!strcmp(t->s, "light")) {
        adv(p);
        s = new_stmt(p, S_LIGHT, t->line);
        s->name = expect_ident(p, "a light name");
        while (!at_eol(p)) {
            Token *w = pk(p, 0);
            if (w->k != T_IDENT) { fail(p, w, "expected at, color or power"); return s; }
            adv(p);
            if (!strcmp(w->s, "at")) s->exprs[0] = parse_expr(p);
            else if (!strcmp(w->s, "color")) s->exprs[1] = parse_expr(p);
            else if (!strcmp(w->s, "power")) s->exprs[2] = parse_expr(p);
            else { fail(p, w, "unknown keyword '%s' in light", w->s); return s; }
        }
        return s;
    }

    if (!strcmp(t->s, "material")) {
        adv(p);
        s = new_stmt(p, S_MATERIAL, t->line);
        s->name = expect_ident(p, "a material name");
        while (!at_eol(p)) {
            Token *w = pk(p, 0);
            if (w->k != T_IDENT) { fail(p, w, "expected color, spec, shine or emissive"); return s; }
            adv(p);
            if (!strcmp(w->s, "color")) s->exprs[0] = parse_expr(p);
            else if (!strcmp(w->s, "spec")) s->exprs[1] = parse_expr(p);
            else if (!strcmp(w->s, "shine")) s->exprs[2] = parse_expr(p);
            else if (!strcmp(w->s, "emissive")) s->exprs[3] = parse_expr(p);
            else { fail(p, w, "unknown keyword '%s' in material", w->s); return s; }
        }
        return s;
    }

    if (!strcmp(t->s, "mesh") || !strcmp(t->s, "let")) {
        int is_mesh = t->s[0] == 'm';
        adv(p);
        s = new_stmt(p, is_mesh ? S_MESH : S_LET, t->line);
        s->name = expect_ident(p, "a name");
        expect_sym(p, "=", "'='");
        s->exprs[0] = parse_expr(p);
        return s;
    }

    if (!strcmp(t->s, "load")) {
        adv(p);
        s = new_stmt(p, S_MESH, t->line);
        s->name = expect_ident(p, "a mesh name");
        take_word(p, "from");
        if (pk(p, 0)->k != T_STR) { fail(p, pk(p, 0), "load expects a quoted .obj path"); return s; }
        Expr *call = new_expr(p, E_CALL, pk(p, 0)->line);
        call->s = (char *)"obj";
        call->nargs = 1;
        call->args = (Expr **)ar_alloc(p->a, sizeof(Expr *));
        Expr *path = new_expr(p, E_STR, pk(p, 0)->line);
        path->s = adv(p)->s;
        call->args[0] = path;
        s->exprs[0] = call;
        return s;
    }

    if (!strcmp(t->s, "optimize")) {
        adv(p);
        s = new_stmt(p, S_OPTIMIZE, t->line);
        s->name = expect_ident(p, "a mesh name");
        int cap = 8;
        s->passes = (Pass *)ar_alloc(p->a, sizeof(Pass) * (size_t)cap);
        while (!at_eol(p)) {
            if (p->failed) return s;
            Pass ps = parse_pass(p);
            if (s->npass == cap) {
                Pass *np = (Pass *)ar_alloc(p->a, sizeof(Pass) * (size_t)cap * 2);
                memcpy(np, s->passes, sizeof(Pass) * (size_t)s->npass);
                s->passes = np; cap *= 2;
            }
            s->passes[s->npass++] = ps;
        }
        /* a pipeline continues on following lines while they start with a known pass */
        for (;;) {
            int save = p->pos;
            skip_nl(p);
            if (pk(p, 0)->k == T_IDENT && pass_find(pk(p, 0)->s)) {
                Pass ps = parse_pass(p);
                if (s->npass == cap) {
                    Pass *np = (Pass *)ar_alloc(p->a, sizeof(Pass) * (size_t)cap * 2);
                    memcpy(np, s->passes, sizeof(Pass) * (size_t)s->npass);
                    s->passes = np; cap *= 2;
                }
                s->passes[s->npass++] = ps;
            } else {
                p->pos = save;
                break;
            }
        }
        if (s->npass == 0)
            fail(p, t, "optimize needs at least one pass, e.g. optimize foo weld(1e-4) simplify(0.2)");
        return s;
    }

    if (!strcmp(t->s, "place")) {
        adv(p);
        s = new_stmt(p, S_PLACE, t->line);
        s->name = expect_ident(p, "a mesh name");
        while (!at_eol(p)) {
            Token *w = pk(p, 0);
            if (w->k != T_IDENT) { fail(p, w, "expected material, at, rot or scale"); return s; }
            adv(p);
            if (!strcmp(w->s, "material")) { s->name2 = expect_ident(p, "a material name"); s->has_material = 1; }
            else if (!strcmp(w->s, "at")) s->exprs[0] = parse_expr(p);
            else if (!strcmp(w->s, "scale")) s->exprs[1] = parse_expr(p);
            else if (!strcmp(w->s, "rot")) {
                char *axis = expect_ident(p, "an axis (x, y or z)");
                if (s->nrots < 2) {
                    s->rot_axis[s->nrots] = axis ? axis[0] : 'y';
                    s->rot_deg[s->nrots] = parse_expr(p);
                    s->nrots++;
                } else parse_expr(p);
            } else { fail(p, w, "unknown keyword '%s' in place", w->s); return s; }
        }
        return s;
    }

    if (!strcmp(t->s, "render")) {
        adv(p);
        s = new_stmt(p, S_RENDER, t->line);
        if (pk(p, 0)->k != T_STR) { fail(p, pk(p, 0), "render expects a quoted output path"); return s; }
        s->name = adv(p)->s;
        return s;
    }

    if (!strcmp(t->s, "stats")) {
        adv(p);
        s = new_stmt(p, S_STATS, t->line);
        if (pk(p, 0)->k == T_IDENT && !at_eol(p)) s->name = adv(p)->s;
        return s;
    }

    if (!strcmp(t->s, "print")) {
        adv(p);
        s = new_stmt(p, S_PRINT, t->line);
        s->exprs[0] = parse_expr(p);
        return s;
    }

    fail(p, t, "unknown statement '%s'", t->s);
    return NULL;
}

Program *parse_program(Arena *a, const char *src, const char *filename, char *err)
{
    int ntok = 0, nlines = 0;
    Token *toks = lex_all(a, src, &ntok, &nlines, err);
    if (!toks) return NULL;

    P p;
    p.t = toks; p.n = ntok; p.pos = 0; p.a = a;
    p.err = err; p.failed = 0;
    p.src = (char *)src;

    Program *prog = (Program *)ar_alloc(a, sizeof(Program));
    prog->source = (char *)src;
    prog->filename = (char *)filename;
    prog->nlines = nlines;
    prog->cap = 32;
    prog->stmts = (Stmt **)ar_alloc(a, sizeof(Stmt *) * (size_t)prog->cap);

    skip_nl(&p);
    while (pk(&p, 0)->k != T_EOF) {
        Stmt *s = parse_stmt(&p);
        if (p.failed) return NULL;
        if (s) {
            if (prog->nstmts == prog->cap) {
                Stmt **ns = (Stmt **)ar_alloc(a, sizeof(Stmt *) * (size_t)prog->cap * 2);
                memcpy(ns, prog->stmts, sizeof(Stmt *) * (size_t)prog->nstmts);
                prog->stmts = ns; prog->cap *= 2;
            }
            prog->stmts[prog->nstmts++] = s;
        }
        skip_nl(&p);
    }
    return prog;
}

void program_free(Program *p) { (void)p; }
