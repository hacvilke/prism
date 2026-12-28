/* lexer.c - tokens. Line oriented; `#rrggbb` (exactly six hex digits) is a
   colour literal, any other `#` starts a comment. */
#include "prism.h"

#include <stdlib.h>
#include <string.h>

static char sym_buf[128][2];

static int is_hex(int c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static int is_digit(int c) { return c >= '0' && c <= '9'; }
static int is_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int is_alnum(int c) { return is_alpha(c) || is_digit(c); }
static int is_sym(int c) { return c > 0 && c < 128 && strchr("()[],=:+-*/%<>", c) != NULL; }

typedef struct {
    Arena  *a;
    Token  *toks;
    int     n, cap;
    int     line, col;
} Lex;

static void push(Lex *L, TokKind k, char *s, double num)
{
    if (L->n >= L->cap) {
        Token *nt = (Token *)ar_alloc(L->a, sizeof(Token) * (size_t)L->cap * 2);
        memcpy(nt, L->toks, sizeof(Token) * (size_t)L->n);
        L->toks = nt;
        L->cap *= 2;
    }
    Token *t = &L->toks[L->n++];
    memset(t, 0, sizeof *t);
    t->k = k; t->s = s; t->num = num; t->line = L->line; t->col = L->col;
}

Token *lex_all(Arena *a, const char *src, int *count_out, int *lines_out, char *err)
{
    Lex L;
    L.a = a;
    L.cap = 256;
    L.n = 0;
    L.line = 1;
    L.col = 1;
    L.toks = (Token *)ar_alloc(a, sizeof(Token) * (size_t)L.cap);

    int i;
    for (i = 1; i < 128; i++) { sym_buf[i][0] = (char)i; sym_buf[i][1] = 0; }

    const char *p = src;
    while (*p) {
        int c = (unsigned char)*p;

        if (c == '\n') {
            push(&L, T_NL, (char *)"\n", 0);
            p++; L.line++; L.col = 1;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') { p++; L.col++; continue; }

        if (c == '#') {
            int ok = 1, k;
            for (k = 1; k <= 6; k++)
                if (!is_hex((unsigned char)p[k])) { ok = 0; break; }
            if (ok && !is_hex((unsigned char)p[7])) {
                char *s = (char *)ar_alloc(a, 8);
                for (k = 0; k < 7; k++) {
                    char ch = p[k];
                    s[k] = (char)((ch >= 'A' && ch <= 'Z') ? ch + 32 : ch);
                }
                push(&L, T_COLOR, s, 0);
                p += 7; L.col += 7;
                continue;
            }
            while (*p && *p != '\n') p++;    /* comment */
            continue;
        }

        if (c == '"') {
            size_t cap2 = 64, len = 0;
            char *buf = (char *)ar_alloc(a, cap2);
            p++; L.col++;
            while (*p && *p != '"') {
                char ch = *p;
                if (ch == '\\' && p[1]) {
                    char e = p[1];
                    ch = (e == 'n') ? '\n' : (e == 't') ? '\t' : e;
                    p += 2; L.col += 2;
                } else { p++; L.col++; }
                if (len + 1 >= cap2) {
                    char *nb = (char *)ar_alloc(a, cap2 * 2);
                    memcpy(nb, buf, len);
                    buf = nb; cap2 *= 2;
                }
                buf[len++] = ch;
            }
            if (*p != '"') {
                snprintf(err, PRISM_ERR, "line %d, col %d: unterminated string", L.line, L.col);
                return NULL;
            }
            p++; L.col++;
            buf[len] = 0;
            push(&L, T_STR, buf, 0);
            continue;
        }

        if (is_digit(c) || (c == '.' && is_digit((unsigned char)p[1]))) {
            const char *start = p;
            int seen_dot = 0;
            while (*p) {
                if (is_digit((unsigned char)*p)) p++;
                else if (*p == '.' && !seen_dot) { seen_dot = 1; p++; }
                else break;
            }
            if (*p == 'e' || *p == 'E') {
                const char *q = p + 1;
                if (*q == '+' || *q == '-') q++;
                if (is_digit((unsigned char)*q)) { p = q; while (is_digit((unsigned char)*p)) p++; }
            }
            size_t len = (size_t)(p - start);
            char tmp[64];
            if (len >= sizeof tmp) len = sizeof tmp - 1;
            memcpy(tmp, start, len);
            tmp[len] = 0;
            push(&L, T_NUM, NULL, atof(tmp));
            L.col += (int)len;
            continue;
        }

        if (is_alpha(c)) {
            const char *start = p;
            while (is_alnum((unsigned char)*p)) p++;
            size_t len = (size_t)(p - start);
            char *s = (char *)ar_alloc(a, len + 1);
            memcpy(s, start, len);
            push(&L, T_IDENT, s, 0);
            L.col += (int)len;
            continue;
        }

        if (is_sym(c)) {
            push(&L, T_SYM, sym_buf[c], 0);
            p++; L.col++;
            continue;
        }

        snprintf(err, PRISM_ERR, "line %d, col %d: unexpected character '%c'", L.line, L.col, c);
        return NULL;
    }

    push(&L, T_NL, (char *)"\n", 0);
    push(&L, T_EOF, NULL, 0);

    if (count_out) *count_out = L.n;
    if (lines_out) {
        int l = 1;
        const char *q;
        for (q = src; *q; q++) if (*q == '\n') l++;
        *lines_out = l;
    }
    return L.toks;
}
