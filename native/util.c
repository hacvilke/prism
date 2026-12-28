/* util.c - arena allocator, clock, file helpers. */
#include "prism.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#  include <direct.h>
#else
#  include <errno.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <time.h>
#  include <unistd.h>
#endif

/* ------------------------------------------------------------------ arena */
#define ARENA_BLOCK (1u << 18)

struct Arena {
    struct ArenaBlock {
        struct ArenaBlock *next;
        size_t used, cap;
        char   data[1];
    } *head;
    size_t blocks;
};

Arena *ar_new(size_t block)
{
    Arena *a = (Arena *)calloc(1, sizeof(Arena));
    if (!a) return NULL;
    (void)block;
    return a;
}

void ar_free(Arena *a)
{
    if (!a) return;
    struct ArenaBlock *b = a->head;
    while (b) {
        struct ArenaBlock *n = b->next;
        free(b);
        b = n;
    }
    free(a);
}

void *ar_alloc(Arena *a, size_t n)
{
    n = (n + 15u) & ~(size_t)15u;
    if (!a->head || a->head->used + n > a->head->cap) {
        size_t cap = n > ARENA_BLOCK ? n : ARENA_BLOCK;
        struct ArenaBlock *b = (struct ArenaBlock *)malloc(sizeof(struct ArenaBlock) + cap);
        if (!b) { fprintf(stderr, "prism: out of memory\n"); exit(2); }
        b->used = 0;
        b->cap = cap;
        b->next = a->head;
        a->head = b;
        a->blocks++;
    }
    void *p = a->head->data + a->head->used;
    a->head->used += n;
    memset(p, 0, n);
    return p;
}

char *ar_strdup(Arena *a, const char *s)
{
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    char *p = (char *)ar_alloc(a, n);
    memcpy(p, s, n);
    return p;
}

char *ar_sprintf(Arena *a, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *p = (char *)ar_alloc(a, (size_t)n + 1);
    vsnprintf(p, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return p;
}

/* ------------------------------------------------------------------ clock */
double now_seconds(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    static int init = 0;
    LARGE_INTEGER c;
    if (!init) { QueryPerformanceFrequency(&freq); init = 1; }
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
#endif
}

void sleep_ms(int ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

/* Create every directory leading up to `path`, so `render "out/x.png"` works
   in a fresh checkout with no out/ directory.  One level is enough for the
   examples, but a nested path costs nothing.  Existing directories are fine. */
int ensure_parent_dir(const char *path)
{
    char buf[1024];
    size_t i, n;
    if (!path) return -1;
    n = strlen(path);
    if (n >= sizeof buf) return -1;
    memcpy(buf, path, n + 1);
    for (i = 1; i < n; i++) {
        if (buf[i] != '/'
#ifdef _WIN32
            && buf[i] != '\\'
#endif
           )
            continue;
        buf[i] = 0;
        if (buf[0]) {
#ifdef _WIN32
            _mkdir(buf);
#else
            mkdir(buf, 0777);
#endif
        }
        buf[i] = path[i];
    }
    return 0;
}

int file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

char *read_file(Arena *a, const char *path, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *buf = (char *)ar_alloc(a, (size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    buf[got] = 0;
    fclose(f);
    if (len_out) *len_out = got;
    return buf;
}
