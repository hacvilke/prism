/* mesh.c - the Mesh container, primitives, OBJ import/export, normals. */
#include "prism.h"

#include <stdlib.h>
#include <string.h>

Mesh *mesh_new(void)
{
    Mesh *m = (Mesh *)calloc(1, sizeof(Mesh));
    m->crease = 40.0;
    return m;
}

void mesh_free(Mesh *m)
{
    if (!m) return;
    free(m->verts);
    free(m->faces);
    free(m);
}

int mesh_push_vert(Mesh *m, v3 p)
{
    if (m->nverts == m->capverts) {
        m->capverts = m->capverts ? m->capverts * 2 : 64;
        m->verts = (v3 *)realloc(m->verts, sizeof(v3) * (size_t)m->capverts);
    }
    m->verts[m->nverts] = p;
    return m->nverts++;
}

void mesh_push_face(Mesh *m, int a, int b, int c)
{
    if (m->nfaces == m->capfaces) {
        m->capfaces = m->capfaces ? m->capfaces * 2 : 64;
        m->faces = (TriIdx *)realloc(m->faces, sizeof(TriIdx) * (size_t)m->capfaces);
    }
    m->faces[m->nfaces].a = a;
    m->faces[m->nfaces].b = b;
    m->faces[m->nfaces].c = c;
    m->nfaces++;
}

Mesh *mesh_clone(const Mesh *m)
{
    Mesh *c = mesh_new();
    c->nverts = c->capverts = m->nverts;
    c->verts = (v3 *)malloc(sizeof(v3) * (size_t)(m->nverts ? m->nverts : 1));
    memcpy(c->verts, m->verts, sizeof(v3) * (size_t)m->nverts);
    c->nfaces = c->capfaces = m->nfaces;
    c->faces = (TriIdx *)malloc(sizeof(TriIdx) * (size_t)(m->nfaces ? m->nfaces : 1));
    memcpy(c->faces, m->faces, sizeof(TriIdx) * (size_t)m->nfaces);
    memcpy(c->name, m->name, sizeof c->name);
    c->crease = m->crease;
    c->orig_verts = m->orig_verts;
    c->orig_tris = m->orig_tris;
    memcpy(c->log, m->log, sizeof c->log);
    c->nlog = m->nlog;
    return c;
}

void mesh_compact(Mesh *m)
{
    int *remap = (int *)malloc(sizeof(int) * (size_t)(m->nverts ? m->nverts : 1));
    int i;
    for (i = 0; i < m->nverts; i++) remap[i] = -1;
    for (i = 0; i < m->nfaces; i++) {
        remap[m->faces[i].a] = 0;
        remap[m->faces[i].b] = 0;
        remap[m->faces[i].c] = 0;
    }
    int n = 0;
    for (i = 0; i < m->nverts; i++) if (remap[i] == 0) remap[i] = n++;
    v3 *nv = (v3 *)malloc(sizeof(v3) * (size_t)(n ? n : 1));
    for (i = 0; i < m->nverts; i++) if (remap[i] >= 0) nv[remap[i]] = m->verts[i];
    for (i = 0; i < m->nfaces; i++) {
        m->faces[i].a = remap[m->faces[i].a];
        m->faces[i].b = remap[m->faces[i].b];
        m->faces[i].c = remap[m->faces[i].c];
    }
    free(m->verts);
    m->verts = nv;
    m->nverts = m->capverts = n;
    free(remap);
}

void mesh_bounds(const Mesh *m, v3 *lo, v3 *hi)
{
    *lo = v3make(0, 0, 0);
    *hi = v3make(0, 0, 0);
    if (!m->nverts) return;
    *lo = *hi = m->verts[0];
    int i;
    for (i = 1; i < m->nverts; i++) {
        v3 p = m->verts[i];
        if (p.x < lo->x) lo->x = p.x;
        if (p.y < lo->y) lo->y = p.y;
        if (p.z < lo->z) lo->z = p.z;
        if (p.x > hi->x) hi->x = p.x;
        if (p.y > hi->y) hi->y = p.y;
        if (p.z > hi->z) hi->z = p.z;
    }
}

double mesh_area(const Mesh *m)
{
    double total = 0;
    int i;
    for (i = 0; i < m->nfaces; i++) {
        v3 a = m->verts[m->faces[i].a];
        v3 b = m->verts[m->faces[i].b];
        v3 c = m->verts[m->faces[i].c];
        total += v3len(v3cross(v3sub(b, a), v3sub(c, a))) * 0.5;
    }
    return total;
}

double mesh_volume(const Mesh *m)
{
    double vol = 0;
    int i;
    for (i = 0; i < m->nfaces; i++) {
        v3 a = m->verts[m->faces[i].a];
        v3 b = m->verts[m->faces[i].b];
        v3 c = m->verts[m->faces[i].c];
        vol += v3dot(a, v3cross(b, c));
    }
    return vol / 6.0;
}

static int cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

/* unique undirected edges: 3F/2 only holds for closed manifolds, and the TUI
   inspector shows meshes that are neither closed nor manifold. */
int mesh_edges(const Mesh *m)
{
    int cap = m->nfaces * 3, i, k, n = 0, unique = 0;
    if (cap <= 0) return 0;
    uint64_t *keys = (uint64_t *)malloc(sizeof(uint64_t) * (size_t)cap);
    if (!keys) return 0;
    for (i = 0; i < m->nfaces; i++) {
        int v[3] = {m->faces[i].a, m->faces[i].b, m->faces[i].c};
        for (k = 0; k < 3; k++) {
            int a = v[k], b = v[(k + 1) % 3];
            if (a > b) { int t = a; a = b; b = t; }
            keys[n++] = ((uint64_t)(uint32_t)a << 32) | (uint32_t)b;
        }
    }
    qsort(keys, (size_t)n, sizeof(uint64_t), cmp_u64);
    for (i = 0; i < n; i++)
        if (i == 0 || keys[i] != keys[i - 1]) unique++;
    free(keys);
    return unique;
}

size_t mesh_memory(const Mesh *m)
{
    return (size_t)m->nverts * 24u + (size_t)m->nfaces * 12u;
}

void mesh_face_normals(const Mesh *m, v3 *out)
{
    int i;
    for (i = 0; i < m->nfaces; i++) {
        v3 a = m->verts[m->faces[i].a];
        v3 b = m->verts[m->faces[i].b];
        v3 c = m->verts[m->faces[i].c];
        out[i] = v3norm(v3cross(v3sub(b, a), v3sub(c, a)));
    }
}

void mesh_vertex_normals(const Mesh *m, v3 *out)
{
    int i;
    for (i = 0; i < m->nverts; i++) out[i] = v3make(0, 0, 0);
    for (i = 0; i < m->nfaces; i++) {
        v3 a = m->verts[m->faces[i].a];
        v3 b = m->verts[m->faces[i].b];
        v3 c = m->verts[m->faces[i].c];
        v3 n = v3cross(v3sub(b, a), v3sub(c, a));   /* area weighted */
        out[m->faces[i].a] = v3add(out[m->faces[i].a], n);
        out[m->faces[i].b] = v3add(out[m->faces[i].b], n);
        out[m->faces[i].c] = v3add(out[m->faces[i].c], n);
    }
    for (i = 0; i < m->nverts; i++) out[i] = v3norm(out[i]);
}

void mesh_translate(Mesh *m, v3 d)
{
    int i;
    for (i = 0; i < m->nverts; i++) m->verts[i] = v3add(m->verts[i], d);
}

void mesh_scale(Mesh *m, v3 s)
{
    int i;
    for (i = 0; i < m->nverts; i++) {
        m->verts[i].x *= s.x;
        m->verts[i].y *= s.y;
        m->verts[i].z *= s.z;
    }
}

void mesh_apply_rot(Mesh *m, char axis, double deg)
{
    double a = deg * 3.14159265358979323846 / 180.0;
    double c = cos(a), s = sin(a);
    int i;
    for (i = 0; i < m->nverts; i++) {
        v3 p = m->verts[i];
        if (axis == 'x') m->verts[i] = v3make(p.x, c * p.y - s * p.z, s * p.y + c * p.z);
        else if (axis == 'z') m->verts[i] = v3make(c * p.x - s * p.y, s * p.x + c * p.y, p.z);
        else m->verts[i] = v3make(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
    }
}

/* ------------------------------------------------------------- primitives */
Mesh *prim_sphere(double radius, int segs, int rings)
{
    if (segs < 3) segs = 3;
    if (rings < 2) rings = 2;
    Mesh *m = mesh_new();
    int r, s;
    for (r = 0; r <= rings; r++) {
        double phi = PRISM_PI * r / rings;
        double y = cos(phi) * radius, rr = sin(phi) * radius;
        for (s = 0; s < segs; s++) {
            double th = 2.0 * PRISM_PI * s / segs;
            mesh_push_vert(m, v3make(rr * cos(th), y, rr * sin(th)));
        }
    }
    for (r = 0; r < rings; r++) {
        for (s = 0; s < segs; s++) {
            int a = r * segs + s;
            int b = r * segs + (s + 1) % segs;
            int c = (r + 1) * segs + s;
            int d = (r + 1) * segs + (s + 1) % segs;
            if (r != 0) mesh_push_face(m, a, b, c);
            if (r != rings - 1) mesh_push_face(m, b, d, c);
        }
    }
    snprintf(m->name, sizeof m->name, "sphere");
    return m;
}

Mesh *prim_box(double size)
{
    double h = size * 0.5;
    static const double P[8][3] = {
        {-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
        {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}
    };
    static const int F[12][3] = {
        {0, 2, 3}, {0, 1, 2}, {4, 6, 5}, {4, 7, 6},
        {0, 5, 1}, {0, 4, 5}, {3, 2, 6}, {3, 6, 7},
        {0, 3, 7}, {0, 7, 4}, {1, 6, 2}, {1, 5, 6}
    };
    Mesh *m = mesh_new();
    int i;
    for (i = 0; i < 8; i++) mesh_push_vert(m, v3make(P[i][0] * h, P[i][1] * h, P[i][2] * h));
    for (i = 0; i < 12; i++) mesh_push_face(m, F[i][0], F[i][1], F[i][2]);
    snprintf(m->name, sizeof m->name, "box");
    return m;
}

Mesh *prim_torus(double major, double minor, int segs, int rings)
{
    if (segs < 3) segs = 3;
    if (rings < 3) rings = 3;
    Mesh *m = mesh_new();
    int i, j;
    for (i = 0; i < segs; i++) {
        double u = 2.0 * PRISM_PI * i / segs;
        for (j = 0; j < rings; j++) {
            double v = 2.0 * PRISM_PI * j / rings;
            double x = (major + minor * cos(v)) * cos(u);
            double y = minor * sin(v);
            double z = (major + minor * cos(v)) * sin(u);
            mesh_push_vert(m, v3make(x, y, z));
        }
    }
    for (i = 0; i < segs; i++) {
        for (j = 0; j < rings; j++) {
            int a = i * rings + j;
            int b = ((i + 1) % segs) * rings + j;
            int c = ((i + 1) % segs) * rings + (j + 1) % rings;
            int d = i * rings + (j + 1) % rings;
            mesh_push_face(m, a, c, b);
            mesh_push_face(m, a, d, c);
        }
    }
    snprintf(m->name, sizeof m->name, "torus");
    return m;
}

Mesh *prim_plane(double size, int segs)
{
    if (segs < 1) segs = 1;
    Mesh *m = mesh_new();
    int i, j;
    for (i = 0; i <= segs; i++)
        for (j = 0; j <= segs; j++)
            mesh_push_vert(m, v3make(-size / 2 + size * j / segs, 0.0, -size / 2 + size * i / segs));
    for (i = 0; i < segs; i++) {
        for (j = 0; j < segs; j++) {
            int a = i * (segs + 1) + j;
            int b = a + 1;
            int c = a + segs + 1;
            int d = c + 1;
            mesh_push_face(m, a, c, b);
            mesh_push_face(m, b, c, d);
        }
    }
    snprintf(m->name, sizeof m->name, "plane");
    return m;
}

Mesh *prim_cylinder(double radius, double height, int segs)
{
    if (segs < 3) segs = 3;
    Mesh *m = mesh_new();
    double h = height * 0.5;
    int s;
    for (s = 0; s < segs; s++) {
        double a = 2.0 * PRISM_PI * s / segs;
        mesh_push_vert(m, v3make(radius * cos(a), -h, radius * sin(a)));
    }
    for (s = 0; s < segs; s++) {
        double a = 2.0 * PRISM_PI * s / segs;
        mesh_push_vert(m, v3make(radius * cos(a), h, radius * sin(a)));
    }
    int cb = mesh_push_vert(m, v3make(0, -h, 0));
    int ct = mesh_push_vert(m, v3make(0, h, 0));
    for (s = 0; s < segs; s++) {
        int s2 = (s + 1) % segs;
        mesh_push_face(m, s, segs + s2, s2);
        mesh_push_face(m, s, segs + s, segs + s2);
        mesh_push_face(m, cb, s, s2);
        mesh_push_face(m, ct, segs + s2, segs + s);
    }
    snprintf(m->name, sizeof m->name, "cylinder");
    return m;
}

Mesh *prim_cone(double radius, double height, int segs)
{
    if (segs < 3) segs = 3;
    Mesh *m = mesh_new();
    double h = height * 0.5;
    int s;
    for (s = 0; s < segs; s++) {
        double a = 2.0 * PRISM_PI * s / segs;
        mesh_push_vert(m, v3make(radius * cos(a), -h, radius * sin(a)));
    }
    int apex = mesh_push_vert(m, v3make(0, h, 0));
    int centre = mesh_push_vert(m, v3make(0, -h, 0));
    for (s = 0; s < segs; s++) {
        int s2 = (s + 1) % segs;
        mesh_push_face(m, s, apex, s2);
        mesh_push_face(m, centre, s, s2);
    }
    snprintf(m->name, sizeof m->name, "cone");
    return m;
}

Mesh *mesh_merge(const Mesh *a, const Mesh *b)
{
    Mesh *m = mesh_new();
    int i;
    for (i = 0; i < a->nverts; i++) mesh_push_vert(m, a->verts[i]);
    for (i = 0; i < b->nverts; i++) mesh_push_vert(m, b->verts[i]);
    for (i = 0; i < a->nfaces; i++)
        mesh_push_face(m, a->faces[i].a, a->faces[i].b, a->faces[i].c);
    for (i = 0; i < b->nfaces; i++)
        mesh_push_face(m, b->faces[i].a + a->nverts, b->faces[i].b + a->nverts,
                       b->faces[i].c + a->nverts);
    snprintf(m->name, sizeof m->name, "merged");
    return m;
}

/* -------------------------------------------------------------------- OBJ */
Mesh *mesh_from_obj(const char *path, const char *base_dir, char *err)
{
    char full[512];
    if (path[0] == '/' || (path[0] && path[1] == ':'))
        snprintf(full, sizeof full, "%s", path);
    else
        snprintf(full, sizeof full, "%s/%s", base_dir && base_dir[0] ? base_dir : ".", path);

    FILE *f = fopen(full, "rb");
    if (!f) {
        snprintf(err, PRISM_ERR, "cannot read mesh file '%.100s' (looked in %.80s)",
                 path, full);
        return NULL;
    }
    Mesh *m = mesh_new();
    char line[1024];
    int ntri = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == 'v' && line[1] == ' ') {
            double x = 0, y = 0, z = 0;
            if (sscanf(line + 2, "%lf %lf %lf", &x, &y, &z) == 3)
                mesh_push_vert(m, v3make(x, y, z));
        } else if (line[0] == 'f' && line[1] == ' ') {
            int idx[64], n = 0;
            char *p = line + 2;
            while (*p && n < 64) {
                while (*p == ' ' || *p == '\t') p++;
                if (!*p || *p == '\n' || *p == '\r') break;
                int v = atoi(p);
                if (v > 0) idx[n++] = v - 1;
                else if (v < 0) idx[n++] = m->nverts + v;
                while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
            }
            int k;
            for (k = 1; k + 1 < n; k++) {
                if (idx[0] < 0 || idx[k] < 0 || idx[k + 1] < 0) continue;
                if (idx[0] >= m->nverts || idx[k] >= m->nverts || idx[k + 1] >= m->nverts) continue;
                mesh_push_face(m, idx[0], idx[k], idx[k + 1]);
                ntri++;
            }
        }
    }
    fclose(f);
    if (!ntri) {
        snprintf(err, PRISM_ERR, "'%s' contains no faces", path);
        mesh_free(m);
        return NULL;
    }
    const char *base = strrchr(full, '/');
    snprintf(m->name, sizeof m->name, "%.*s", (int)sizeof m->name - 1,
             base ? base + 1 : full);
    char *dot = strrchr(m->name, '.');
    if (dot) *dot = 0;
    return m;
}

int mesh_save_obj(const Mesh *m, const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "# written by PRISM %s\n# %s: %d verts / %d tris\n", PRISM_VERSION,
            m->name, m->nverts, m->nfaces);
    int i;
    for (i = 0; i < m->nverts; i++)
        fprintf(f, "v %.6f %.6f %.6f\n", m->verts[i].x, m->verts[i].y, m->verts[i].z);
    for (i = 0; i < m->nfaces; i++)
        fprintf(f, "f %d %d %d\n", m->faces[i].a + 1, m->faces[i].b + 1, m->faces[i].c + 1);
    fclose(f);
    return 0;
}
