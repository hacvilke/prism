/* optimize.c - the optimisation passes: weld, dedupe, orient, quadric error
   metric decimation, quantise, and baked transforms.

   Every pass mutates a Mesh in place and writes a one-line report. */
#include "prism.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- small utils */
typedef struct { int *v; int n, cap; } IList;

static void il_push(IList *l, int x)
{
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 4;
        l->v = (int *)realloc(l->v, sizeof(int) * (size_t)l->cap);
    }
    l->v[l->n++] = x;
}

static void il_remove(IList *l, int x)
{
    int i;
    for (i = 0; i < l->n; i++)
        if (l->v[i] == x) { l->v[i] = l->v[--l->n]; return; }
}

static int il_has(const IList *l, int x)
{
    int i;
    for (i = 0; i < l->n; i++) if (l->v[i] == x) return 1;
    return 0;
}

static void il_free(IList *l) { free(l->v); l->v = NULL; l->n = l->cap = 0; }

static inline uint64_t ekey(int u, int v)
{
    if (u > v) { int t = u; u = v; v = t; }
    return ((uint64_t)(uint32_t)u << 32) | (uint32_t)v;
}

/* open addressing map: 64-bit key -> two ints, 0 key means empty */
typedef struct { uint64_t *keys; int *a, *b; int cap, n; } Map;

static void map_init(Map *m, int want)
{
    int cap = 16;
    while (cap < want * 2) cap <<= 1;
    m->cap = cap; m->n = 0;
    m->keys = (uint64_t *)calloc((size_t)cap, sizeof(uint64_t));
    m->a = (int *)calloc((size_t)cap, sizeof(int));
    m->b = (int *)calloc((size_t)cap, sizeof(int));
}

static void map_free(Map *m) { free(m->keys); free(m->a); free(m->b); }

static int map_find(const Map *m, uint64_t key)
{
    uint64_t h = (key + 1) * 0x9E3779B97F4A7C15ull;
    int i = (int)(h >> 33) & (m->cap - 1);
    while (m->keys[i]) {
        if (m->keys[i] == key + 1) return i;
        i = (i + 1) & (m->cap - 1);
    }
    return -1;
}

/* returns the slot holding key, inserting a zeroed entry when absent */
static int map_claim(Map *m, uint64_t key)
{
    uint64_t h = (key + 1) * 0x9E3779B97F4A7C15ull;
    int i = (int)(h >> 33) & (m->cap - 1);
    while (m->keys[i]) {
        if (m->keys[i] == key + 1) return i;
        i = (i + 1) & (m->cap - 1);
    }
    m->keys[i] = key + 1;
    m->a[i] = -1;
    m->b[i] = -1;
    m->n++;
    return i;
}

/* ---------------------------------------------------------------- degrees */
static double sliver_threshold(const Mesh *m)
{
    v3 lo, hi;
    mesh_bounds(m, &lo, &hi);
    double e = hi.x - lo.x;
    if (hi.y - lo.y > e) e = hi.y - lo.y;
    if (hi.z - lo.z > e) e = hi.z - lo.z;
    if (e < 1e-6) e = 1e-6;
    return e * e * 1e-10;
}

static double tri_area(v3 a, v3 b, v3 c)
{
    return v3len(v3cross(v3sub(b, a), v3sub(c, a))) * 0.5;
}

static double face_area(const Mesh *m, TriIdx f)
{
    return tri_area(m->verts[f.a], m->verts[f.b], m->verts[f.c]);
}

static uint64_t tri_key(int a, int b, int c)
{
    int t;
    if (a > b) { t = a; a = b; b = t; }
    if (b > c) { t = b; b = c; c = t; }
    if (a > b) { t = a; a = b; b = t; }
    return ((uint64_t)(uint32_t)a << 42) ^ ((uint64_t)(uint32_t)b << 21) ^ (uint32_t)c;
}

/* ------------------------------------------------------------------- weld */
static int pass_weld(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    double eps = nargs > 0 ? args[0] : 1e-4;
    if (eps <= 0) {
        snprintf(err, PRISM_ERR, "weld needs a positive epsilon, e.g. weld(1e-4)");
        return -1;
    }

    int nv = m->nverts;
    int *remap = (int *)malloc(sizeof(int) * (size_t)(nv ? nv : 1));
    v3 *nvpos = (v3 *)malloc(sizeof(v3) * (size_t)(nv ? nv : 1));
    int *next = (int *)malloc(sizeof(int) * (size_t)(nv ? nv : 1));
    int nn = 0;

    int hcap = 16;
    while (hcap < nv * 4) hcap <<= 1;
    int *head = (int *)malloc(sizeof(int) * (size_t)hcap);
    int i, k;
    for (i = 0; i < hcap; i++) head[i] = -1;

    double inv = 1.0 / eps;
    for (i = 0; i < nv; i++) {
        v3 p = m->verts[i];
        int cx = (int)floor(p.x * inv), cy = (int)floor(p.y * inv), cz = (int)floor(p.z * inv);
        int found = -1;
        int dx, dy, dz;
        for (dz = -1; dz <= 1 && found < 0; dz++)
            for (dy = -1; dy <= 1 && found < 0; dy++)
                for (dx = -1; dx <= 1 && found < 0; dx++) {
                    uint64_t hk = ((uint64_t)(uint32_t)(cx + dx) * 73856093ull)
                                ^ ((uint64_t)(uint32_t)(cy + dy) * 19349663ull)
                                ^ ((uint64_t)(uint32_t)(cz + dz) * 83492791ull);
                    int slot = (int)(hk & (uint64_t)(hcap - 1));
                    int idx = head[slot];
                    while (idx >= 0) {
                        v3 q = nvpos[idx];
                        if (fabs(q.x - p.x) <= eps && fabs(q.y - p.y) <= eps
                            && fabs(q.z - p.z) <= eps) { found = idx; break; }
                        idx = next[idx];
                    }
                }
        if (found < 0) {
            found = nn;
            nvpos[nn] = p;
            uint64_t hk = ((uint64_t)(uint32_t)cx * 73856093ull)
                        ^ ((uint64_t)(uint32_t)cy * 19349663ull)
                        ^ ((uint64_t)(uint32_t)cz * 83492791ull);
            int slot = (int)(hk & (uint64_t)(hcap - 1));
            next[nn] = head[slot];
            head[slot] = nn;
            nn++;
        }
        remap[i] = found;
    }
    free(head); free(next);

    double thr = sliver_threshold(m);
    Map seen;
    map_init(&seen, m->nfaces > 0 ? m->nfaces : 1);
    TriIdx *nf = (TriIdx *)malloc(sizeof(TriIdx) * (size_t)(m->nfaces ? m->nfaces : 1));
    int nfn = 0, degenerate = 0, duplicate = 0;
    for (i = 0; i < m->nfaces; i++) {
        TriIdx f;
        f.a = remap[m->faces[i].a];
        f.b = remap[m->faces[i].b];
        f.c = remap[m->faces[i].c];
        if (f.a == f.b || f.b == f.c || f.a == f.c) { degenerate++; continue; }
        if (tri_area(nvpos[f.a], nvpos[f.b], nvpos[f.c]) <= thr) { degenerate++; continue; }
        uint64_t key = tri_key(f.a, f.b, f.c);
        if (map_find(&seen, key) >= 0) { duplicate++; continue; }
        map_claim(&seen, key);
        nf[nfn++] = f;
    }
    map_free(&seen);

    free(m->verts);
    m->verts = nvpos;
    m->nverts = m->capverts = nn;
    free(m->faces);
    m->faces = nf;
    m->nfaces = m->capfaces = nfn;
    mesh_compact(m);

    if (degenerate || duplicate)
        snprintf(rep, cap, "weld(%g) -> %d verts, dropped %d degenerate + %d duplicate faces",
                 eps, m->nverts, degenerate, duplicate);
    else
        snprintf(rep, cap, "weld(%g) -> %d verts", eps, m->nverts);
    (void)k;
    return 0;
}

/* ----------------------------------------------------------------- dedupe */
static int pass_dedupe(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    (void)args; (void)nargs; (void)err;
    double thr = sliver_threshold(m);
    Map seen;
    map_init(&seen, m->nfaces > 0 ? m->nfaces : 1);
    TriIdx *nf = (TriIdx *)malloc(sizeof(TriIdx) * (size_t)(m->nfaces ? m->nfaces : 1));
    int i, n = 0, dropped = 0;
    for (i = 0; i < m->nfaces; i++) {
        TriIdx f = m->faces[i];
        if (f.a == f.b || f.b == f.c || f.a == f.c) { dropped++; continue; }
        if (face_area(m, f) <= thr) { dropped++; continue; }
        uint64_t key = tri_key(f.a, f.b, f.c);
        if (map_find(&seen, key) >= 0) { dropped++; continue; }
        map_claim(&seen, key);
        nf[n++] = f;
    }
    map_free(&seen);
    free(m->faces);
    m->faces = nf;
    m->nfaces = m->capfaces = n;
    snprintf(rep, cap, "dedupe() -> %d tris (%d removed)", m->nfaces, dropped);
    return 0;
}

/* ----------------------------------------------------------------- orient */
static int pass_orient(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    (void)args; (void)nargs; (void)err;
    if (m->nfaces <= 0) { snprintf(rep, cap, "orient() -> empty mesh"); return 0; }

    int i, k;
    Map em;
    map_init(&em, m->nfaces * 3 + 8);
    for (i = 0; i < m->nfaces; i++) {
        int v[3][2] = {{m->faces[i].a, m->faces[i].b},
                       {m->faces[i].b, m->faces[i].c},
                       {m->faces[i].c, m->faces[i].a}};
        for (k = 0; k < 3; k++) {
            int slot = map_claim(&em, ekey(v[k][0], v[k][1]));
            if (em.a[slot] < 0) em.a[slot] = i;
            else if (em.b[slot] < 0) em.b[slot] = i;
        }
    }

    /* nfaces > 0 here (checked above); keep it in a size_t so the allocator
       argument cannot be read as a negative int widened to 400 exabytes */
    size_t nf = (size_t)m->nfaces;
    char *visited = (char *)calloc(nf, 1);
    int *stack = (int *)malloc(sizeof(int) * nf);
    int flipped = 0;

    for (int seed = 0; seed < m->nfaces; seed++) {
        if (visited[seed]) continue;
        int sp = 0;
        visited[seed] = 1;
        stack[sp++] = seed;
        while (sp) {
            int fid = stack[--sp];
            int verts[3] = {m->faces[fid].a, m->faces[fid].b, m->faces[fid].c};
            for (k = 0; k < 3; k++) {
                int u = verts[k], v = verts[(k + 1) % 3];
                int slot = map_find(&em, ekey(u, v));
                if (slot < 0) continue;
                int nbs[2] = {em.a[slot], em.b[slot]};
                int j;
                for (j = 0; j < 2; j++) {
                    int nb = nbs[j];
                    if (nb < 0 || nb == fid || visited[nb]) continue;
                    int fv[3] = {m->faces[nb].a, m->faces[nb].b, m->faces[nb].c};
                    int same = 0, q;
                    for (q = 0; q < 3; q++)
                        if (fv[q] == u && fv[(q + 1) % 3] == v) same = 1;
                    if (same) {                    /* neighbour must be flipped */
                        m->faces[nb].a = fv[0];
                        m->faces[nb].b = fv[2];
                        m->faces[nb].c = fv[1];
                        flipped++;
                    }
                    visited[nb] = 1;
                    stack[sp++] = nb;
                }
            }
        }
    }

    double vol = mesh_volume(m);
    if (vol < 0) {
        for (i = 0; i < m->nfaces; i++) {
            int t = m->faces[i].b; m->faces[i].b = m->faces[i].c; m->faces[i].c = t;
        }
        snprintf(rep, cap, "orient() -> flipped %d tris, whole shell inverted outward (volume %.3f)",
                 flipped, -vol);
    } else {
        snprintf(rep, cap, "orient() -> flipped %d tris, %d tris outward", flipped, m->nfaces);
    }
    free(visited); free(stack);
    map_free(&em);
    return 0;
}

/* --------------------------------------------------------------- simplify */
typedef struct { double q[10]; } Quadric;

static void quad_from_plane(Quadric *Q, v3 p0, v3 n, double w)
{
    double d = -v3dot(n, p0);
    Q->q[0] = n.x * n.x * w;
    Q->q[1] = n.x * n.y * w;
    Q->q[2] = n.x * n.z * w;
    Q->q[3] = n.x * d * w;
    Q->q[4] = n.y * n.y * w;
    Q->q[5] = n.y * n.z * w;
    Q->q[6] = n.y * d * w;
    Q->q[7] = n.z * n.z * w;
    Q->q[8] = n.z * d * w;
    Q->q[9] = d * d * w;
}

static void quad_add(Quadric *dst, const Quadric *src)
{
    int i;
    for (i = 0; i < 10; i++) dst->q[i] += src->q[i];
}

static double quad_cost(const Quadric *Q, v3 x)
{
    const double *q = Q->q;
    double s = q[9];
    s += x.x * x.x * q[0] + x.y * x.y * q[4] + x.z * x.z * q[7];
    s += 2.0 * (x.x * x.y * q[1] + x.x * x.z * q[2] + x.y * x.z * q[5]);
    s += 2.0 * (x.x * q[3] + x.y * q[6] + x.z * q[8]);
    return s;
}

static double det3(const double M[3][3])
{
    return M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1])
         - M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0])
         + M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
}

static int solve3(double M[3][3], double r[3], double out[3])
{
    double D = det3((const double (*)[3])M);
    if (fabs(D) < 1e-12) return 0;
    int c, i, j;
    for (c = 0; c < 3; c++) {
        double T[3][3];
        for (i = 0; i < 3; i++)
            for (j = 0; j < 3; j++)
                T[i][j] = (j == c) ? r[i] : M[i][j];
        out[c] = det3((const double (*)[3])T) / D;
    }
    return 1;
}

static v3 best_position(const Quadric *Q, v3 p1, v3 p2, double *cost_out)
{
    const double *q = Q->q;
    double A[3][3] = {{q[0], q[1], q[2]}, {q[1], q[4], q[5]}, {q[2], q[5], q[7]}};
    double b[3] = {-q[3], -q[6], -q[8]};
    v3 cands[4];
    int nc = 0, i;
    double sol[3];
    if (solve3(A, b, sol)) cands[nc++] = v3make(sol[0], sol[1], sol[2]);
    cands[nc++] = v3mul(v3add(p1, p2), 0.5);
    cands[nc++] = p1;
    cands[nc++] = p2;
    v3 best = cands[0];
    double bc = quad_cost(Q, best);
    for (i = 1; i < nc; i++) {
        double c = quad_cost(Q, cands[i]);
        if (c < bc) { bc = c; best = cands[i]; }
    }
    *cost_out = bc;
    return best;
}

typedef struct { double cost; int u, v, vu, vv; v3 pos; } HEnt;
typedef struct { HEnt *e; int n, cap; } Heap;

static void heap_push(Heap *h, HEnt x)
{
    if (h->n == h->cap) {
        h->cap = h->cap ? h->cap * 2 : 1024;
        h->e = (HEnt *)realloc(h->e, sizeof(HEnt) * (size_t)h->cap);
    }
    int i = h->n++;
    h->e[i] = x;
    while (i > 0) {
        int p = (i - 1) / 2;
        if (h->e[p].cost <= h->e[i].cost) break;
        HEnt t = h->e[p]; h->e[p] = h->e[i]; h->e[i] = t;
        i = p;
    }
}

static int heap_pop(Heap *h, HEnt *out)
{
    if (!h->n) return 0;
    *out = h->e[0];
    h->e[0] = h->e[--h->n];
    int i = 0;
    for (;;) {
        int l = i * 2 + 1, r = l + 1, m = i;
        if (l < h->n && h->e[l].cost < h->e[m].cost) m = l;
        if (r < h->n && h->e[r].cost < h->e[m].cost) m = r;
        if (m == i) break;
        HEnt t = h->e[m]; h->e[m] = h->e[i]; h->e[i] = t;
        i = m;
    }
    return 1;
}

static int pass_simplify(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    double ratio = nargs > 0 ? args[0] : 0.25;
    if (!(ratio > 0.0 && ratio <= 1.0)) {
        snprintf(err, PRISM_ERR, "simplify ratio must be in (0, 1], e.g. simplify(0.25)");
        return -1;
    }
    int target = (int)(m->nfaces * ratio + 0.5);
    if (target < 4) target = 4;
    if (m->nfaces <= target) {
        snprintf(rep, cap, "simplify(%g) -> already at %d tris", ratio, m->nfaces);
        return 0;
    }

    int nv = m->nverts, nf = m->nfaces, i, k;
    v3 *verts = (v3 *)malloc(sizeof(v3) * (size_t)nv);
    memcpy(verts, m->verts, sizeof(v3) * (size_t)nv);
    TriIdx *faces = (TriIdx *)malloc(sizeof(TriIdx) * (size_t)nf);
    memcpy(faces, m->faces, sizeof(TriIdx) * (size_t)nf);

    Quadric *quad = (Quadric *)calloc((size_t)nv, sizeof(Quadric));
    IList *vf = (IList *)calloc((size_t)nv, sizeof(IList));
    IList *adj = (IList *)calloc((size_t)nv, sizeof(IList));

    for (i = 0; i < nf; i++) {
        v3 a = verts[faces[i].a], b = verts[faces[i].b], c = verts[faces[i].c];
        v3 n = v3cross(v3sub(b, a), v3sub(c, a));
        double area = v3len(n) * 0.5;
        if (area <= 0) continue;
        n = v3mul(n, 1.0 / (area * 2.0));
        Quadric Q;
        quad_from_plane(&Q, a, n, area);
        quad_add(&quad[faces[i].a], &Q);
        quad_add(&quad[faces[i].b], &Q);
        quad_add(&quad[faces[i].c], &Q);
        il_push(&vf[faces[i].a], i);
        il_push(&vf[faces[i].b], i);
        il_push(&vf[faces[i].c], i);
    }
    for (i = 0; i < nf; i++) {
        int v[3] = {faces[i].a, faces[i].b, faces[i].c};
        for (k = 0; k < 3; k++) {
            /* every manifold edge belongs to two faces, so guard against
               pushing the same neighbour twice: a duplicated one-ring makes
               the link condition below count 4 shared neighbours and reject
               every single collapse. */
            if (!il_has(&adj[v[k]], v[(k + 1) % 3])) il_push(&adj[v[k]], v[(k + 1) % 3]);
            if (!il_has(&adj[v[(k + 1) % 3]], v[k])) il_push(&adj[v[(k + 1) % 3]], v[k]);
        }
    }

    /* pin boundary edges with a strong perpendicular quadric */
    Map em;
    map_init(&em, nf * 3 + 8);
    for (i = 0; i < nf; i++) {
        int v[3] = {faces[i].a, faces[i].b, faces[i].c};
        for (k = 0; k < 3; k++) {
            int slot = map_claim(&em, ekey(v[k], v[(k + 1) % 3]));
            em.a[slot] = (em.a[slot] < 0) ? 1 : em.a[slot] + 1;
        }
    }
    for (i = 0; i < em.cap; i++) {
        if (!em.keys[i] || em.a[i] != 1) continue;
        uint64_t key = em.keys[i] - 1;
        int u = (int)(key >> 32), v = (int)(key & 0xffffffffu);
        v3 e = v3sub(verts[v], verts[u]);
        v3 n = v3cross(e, v3make(1, 0, 0));
        if (v3len(n) < 1e-8) n = v3cross(e, v3make(0, 1, 0));
        n = v3norm(n);
        Quadric Q;
        quad_from_plane(&Q, verts[u], n, 1000.0 * v3dot(e, e));
        quad_add(&quad[u], &Q);
        quad_add(&quad[v], &Q);
    }
    map_free(&em);

    int *version = (int *)calloc((size_t)nv, sizeof(int));
    char *dead = (char *)calloc((size_t)nv, 1);
    int *mark = (int *)calloc((size_t)nv, sizeof(int));
    int mark_token = 1;

    Heap heap;
    memset(&heap, 0, sizeof heap);

    Map seeded;
    map_init(&seeded, nf * 3 + 8);
    for (i = 0; i < nf; i++) {
        int v[3] = {faces[i].a, faces[i].b, faces[i].c};
        for (k = 0; k < 3; k++) {
            int u = v[k], w = v[(k + 1) % 3];
            uint64_t key = ekey(u, w);
            if (map_find(&seeded, key) >= 0) continue;
            map_claim(&seeded, key);
            Quadric Q = quad[u];
            quad_add(&Q, &quad[w]);
            HEnt h;
            h.u = u; h.v = w; h.vu = 0; h.vv = 0;
            h.pos = best_position(&Q, verts[u], verts[w], &h.cost);
            heap_push(&heap, h);
        }
    }
    map_free(&seeded);

    int live = nf, collapses = 0, rejected = 0;

    while (heap.n && live > target) {
        HEnt h;
        if (!heap_pop(&heap, &h)) break;
        int u = h.u, v = h.v, t;
        if (dead[u] || dead[v]) continue;
        if (version[u] != h.vu || version[v] != h.vv) continue;
        if (!vf[u].n || !vf[v].n) continue;

        mark_token++;
        for (t = 0; t < adj[u].n; t++) mark[adj[u].v[t]] = mark_token;
        int shared = 0;
        for (t = 0; t < adj[v].n; t++) if (mark[adj[v].v[t]] == mark_token) shared++;
        if (shared > 2) { rejected++; continue; }

        int bad = 0;
        for (t = 0; t < vf[u].n && !bad; t++) {
            TriIdx f = faces[vf[u].v[t]];
            if (f.a < 0) continue;
            if (f.a == v || f.b == v || f.c == v) continue;   /* will die anyway */
            v3 a = verts[f.a], b = verts[f.b], c = verts[f.c];
            v3 before = v3norm(v3cross(v3sub(b, a), v3sub(c, a)));
            v3 pa = (f.a == u) ? h.pos : a;
            v3 pb = (f.b == u) ? h.pos : b;
            v3 pc = (f.c == u) ? h.pos : c;
            v3 after = v3norm(v3cross(v3sub(pb, pa), v3sub(pc, pa)));
            if (v3dot(before, after) < 0.2) bad = 1;
        }
        if (bad) { rejected++; continue; }

        for (t = 0; t < vf[u].n; t++) {
            int fid = vf[u].v[t];
            TriIdx *f = &faces[fid];
            if (f->a < 0) continue;
            if (f->a == u) f->a = v;
            if (f->b == u) f->b = v;
            if (f->c == u) f->c = v;
            if (f->a == f->b || f->b == f->c || f->a == f->c) {
                il_remove(&vf[f->a], fid);
                il_remove(&vf[f->b], fid);
                il_remove(&vf[f->c], fid);
                f->a = -1;
                live--;
            } else {
                il_push(&vf[v], fid);
            }
        }
        vf[u].n = 0;
        verts[v] = h.pos;
        quad_add(&quad[v], &quad[u]);
        dead[u] = 1;
        version[u] = -1;
        version[v]++;

        /* rebuild the one-ring adjacency around the survivor */
        IList ring;
        memset(&ring, 0, sizeof ring);
        for (t = 0; t < adj[u].n; t++) il_push(&ring, adj[u].v[t]);
        for (t = 0; t < adj[v].n; t++) if (!il_has(&ring, adj[v].v[t])) il_push(&ring, adj[v].v[t]);
        for (t = 0; t < ring.n; t++) {
            int w = ring.v[t];
            if (dead[w]) continue;
            adj[w].n = 0;
            int z, j;
            for (z = 0; z < vf[w].n; z++) {
                TriIdx f = faces[vf[w].v[z]];
                if (f.a < 0) continue;
                int fv[3] = {f.a, f.b, f.c};
                for (j = 0; j < 3; j++) {
                    if (fv[j] == w) continue;
                    if (!il_has(&adj[w], fv[j])) il_push(&adj[w], fv[j]);
                }
            }
        }
        adj[u].n = 0;
        adj[v].n = 0;
        int z, j;
        for (z = 0; z < vf[v].n; z++) {
            TriIdx f = faces[vf[v].v[z]];
            if (f.a < 0) continue;
            int fv[3] = {f.a, f.b, f.c};
            for (j = 0; j < 3; j++)
                if (fv[j] != v && !il_has(&adj[v], fv[j])) il_push(&adj[v], fv[j]);
        }
        for (z = 0; z < adj[v].n; z++) {
            int w = adj[v].v[z];
            if (!il_has(&adj[w], v)) il_push(&adj[w], v);
            Quadric Q = quad[v];
            quad_add(&Q, &quad[w]);
            HEnt nh;
            nh.u = v; nh.v = w;
            nh.vu = version[v]; nh.vv = version[w];
            nh.pos = best_position(&Q, verts[v], verts[w], &nh.cost);
            heap_push(&heap, nh);
        }
        il_free(&ring);
        collapses++;
    }

    int nkeep = 0;
    for (i = 0; i < nf; i++) if (faces[i].a >= 0) nkeep++;
    free(m->faces);
    m->faces = (TriIdx *)malloc(sizeof(TriIdx) * (size_t)(nkeep ? nkeep : 1));
    m->nfaces = m->capfaces = 0;
    for (i = 0; i < nf; i++) if (faces[i].a >= 0) m->faces[m->nfaces++] = faces[i];
    free(m->verts);
    m->verts = verts;
    m->nverts = m->capverts = nv;
    mesh_compact(m);

    for (i = 0; i < nv; i++) { il_free(&vf[i]); il_free(&adj[i]); }
    free(vf); free(adj); free(quad); free(version); free(dead); free(mark);
    free(faces); free(heap.e);

    snprintf(rep, cap, "simplify(%g) -> %d tris (%d collapses, %d rejected)",
             ratio, m->nfaces, collapses, rejected);
    return 0;
}

/* ----------------------------------------------------------------- others */
static int pass_smooth(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    double deg = nargs > 0 ? args[0] : 40.0;
    if (deg < 0 || deg > 180) {
        snprintf(err, PRISM_ERR, "smooth() takes an angle between 0 and 180 degrees");
        return -1;
    }
    m->crease = deg;
    snprintf(rep, cap, "smooth(%g) -> crease angle %gdeg", deg, deg);
    return 0;
}

static int pass_quantize(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    int bits = nargs > 0 ? (int)(args[0] + 0.5) : 16;
    if (bits < 4 || bits > 24) {
        snprintf(err, PRISM_ERR, "quantize() takes between 4 and 24 bits");
        return -1;
    }
    int levels = (1 << bits) - 1;
    v3 lo, hi;
    mesh_bounds(m, &lo, &hi);
    v3 ext = v3make(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z);
    if (ext.x < 1e-9) ext.x = 1e-9;
    if (ext.y < 1e-9) ext.y = 1e-9;
    if (ext.z < 1e-9) ext.z = 1e-9;
    int i, before = m->nverts;
    for (i = 0; i < m->nverts; i++) {
        v3 p = m->verts[i];
        p.x = round((p.x - lo.x) / ext.x * levels) / levels * ext.x + lo.x;
        p.y = round((p.y - lo.y) / ext.y * levels) / levels * ext.y + lo.y;
        p.z = round((p.z - lo.z) / ext.z * levels) / levels * ext.z + lo.z;
        m->verts[i] = p;
    }
    double e = ext.x > ext.y ? ext.x : ext.y;
    if (ext.z > e) e = ext.z;
    double eps[] = {e / levels * 0.5};
    char tmp[128];
    pass_weld(m, eps, 1, tmp, sizeof tmp, err);
    snprintf(rep, cap, "quantize(%d) -> %d verts (%d merged), indices fit in %d bytes",
             bits, m->nverts, before - m->nverts, bits <= 16 ? 2 : 4);
    return 0;
}

static int pass_center(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    (void)args; (void)nargs; (void)err;
    v3 lo, hi;
    mesh_bounds(m, &lo, &hi);
    v3 c = v3mul(v3add(lo, hi), 0.5);
    double ext = hi.x - lo.x;
    if (hi.y - lo.y > ext) ext = hi.y - lo.y;
    if (hi.z - lo.z > ext) ext = hi.z - lo.z;
    int i;
    for (i = 0; i < m->nverts; i++) {
        v3 p = v3sub(m->verts[i], c);
        m->verts[i] = ext > 0 ? v3mul(p, 2.0 / ext) : p;
    }
    snprintf(rep, cap, "center() -> centred, longest edge = 2.0");
    return 0;
}

static int pass_flip(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    (void)args; (void)nargs; (void)err;
    int i;
    for (i = 0; i < m->nfaces; i++) {
        int t = m->faces[i].b; m->faces[i].b = m->faces[i].c; m->faces[i].c = t;
    }
    snprintf(rep, cap, "flip() -> winding reversed");
    return 0;
}

static const char *axis_name(int idx)
{
    return idx == 1 ? "x" : idx == 3 ? "z" : "y";
}

static int axis_from(double v)
{
    int i = (int)(v + 0.5);
    return (i >= 1 && i <= 3) ? i : 2;
}

static int pass_mirror(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    (void)err;
    int axis = nargs > 0 ? axis_from(args[0]) : 1;
    const char *name = axis_name(axis);
    int k = axis - 1, i;
    for (i = 0; i < m->nverts; i++) (&m->verts[i].x)[k] *= -1.0;
    for (i = 0; i < m->nfaces; i++) {
        int t = m->faces[i].b; m->faces[i].b = m->faces[i].c; m->faces[i].c = t;
    }
    snprintf(rep, cap, "mirror(%s) -> mirrored across %s", name, name);
    return 0;
}

static int pass_move(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    (void)err;
    double x = nargs > 0 ? args[0] : 0, y = nargs > 1 ? args[1] : 0, z = nargs > 2 ? args[2] : 0;
    mesh_translate(m, v3make(x, y, z));
    snprintf(rep, cap, "move(%g, %g, %g) -> baked into %d verts", x, y, z, m->nverts);
    return 0;
}

static int pass_rotate(Mesh *m, const double *args, int nargs, char *rep, int cap, char *err)
{
    (void)err;
    int axis = nargs > 0 ? axis_from(args[0]) : 2;
    double deg = nargs > 1 ? args[1] : 0.0;
    mesh_apply_rot(m, axis_name(axis)[0], deg);
    snprintf(rep, cap, "rotate(%s, %g) -> baked into %d verts", axis_name(axis), deg, m->nverts);
    return 0;
}

/* ------------------------------------------------------------------ table */
static const PassDef PASSES[] = {
    {"weld",     pass_weld,     0, 1, "weld(eps)          merge vertices closer than eps (default 1e-4)"},
    {"dedupe",   pass_dedupe,   0, 0, "dedupe()           drop duplicate, degenerate and sliver tris"},
    {"orient",   pass_orient,   0, 0, "orient()           consistent outward winding"},
    {"simplify", pass_simplify, 0, 1, "simplify(ratio)    quadric error metric decimation"},
    {"smooth",   pass_smooth,   0, 1, "smooth(deg)        shading crease angle (default 40)"},
    {"crease",   pass_smooth,   0, 1, "crease(deg)        alias for smooth"},
    {"quantize", pass_quantize, 0, 1, "quantize(bits)     snap positions to a bits-wide grid"},
    {"center",   pass_center,   0, 0, "center()           recentre and normalise size"},
    {"flip",     pass_flip,     0, 0, "flip()             reverse triangle winding"},
    {"mirror",   pass_mirror,   0, 1, "mirror(x|y|z)      mirror across an axis"},
    {"move",     pass_move,     0, 3, "move(dx, dy, dz)   bake a translation"},
    {"rotate",   pass_rotate,   0, 2, "rotate(x|y|z, deg) bake a rotation"},
};

const PassDef *pass_table(int *count)
{
    if (count) *count = (int)(sizeof PASSES / sizeof PASSES[0]);
    return PASSES;
}

const PassDef *pass_find(const char *name)
{
    int n, i;
    pass_table(&n);
    for (i = 0; i < n; i++) if (!strcmp(PASSES[i].name, name)) return &PASSES[i];
    return NULL;
}

int pass_run(Mesh *m, const char *name, const double *args, int nargs,
             char *report, int reportcap, char *err)
{
    const PassDef *p = pass_find(name);
    if (!p) {
        char list[400];
        int n, i;
        size_t used = 0;
        list[0] = 0;
        pass_table(&n);
        for (i = 0; i < n; i++) {
            used += (size_t)snprintf(list + used, sizeof list - used, "%s%s",
                                     PASSES[i].name, (i + 1 < n) ? ", " : "");
            if (used >= sizeof list) break;
        }
        snprintf(err, PRISM_ERR, "unknown optimization pass '%s'. available: %s", name, list);
        return -1;
    }
    if (nargs < p->minargs || nargs > p->maxargs) {
        snprintf(err, PRISM_ERR, "%s: wrong number of arguments", name);
        return -1;
    }
    return p->fn(m, args, nargs, report, reportcap, err);
}
