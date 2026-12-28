/* render.c - software rasteriser: perspective projection, z-buffer, per-pixel
   Blinn-Phong, orthographic shadow maps with 3x3 PCF, ACES tone map. */
#include "prism.h"

#include <stdlib.h>
#include <string.h>

void scene_init(Scene *s)
{
    memset(s, 0, sizeof *s);
    s->width = 640;
    s->height = 360;
    s->aa = 2;
    s->bg[0] = 0.05; s->bg[1] = 0.065; s->bg[2] = 0.095;
    s->eye = v3make(0, 1.6, 4.2);
    s->look = v3make(0, 0, 0);
    s->up = v3make(0, 1, 0);
    s->fov = 40.0;
    s->shadow_res = 512;
    s->nsun = 3;
    s->suns[0] = (Sun){v3make(-0.55, -1.0, -0.5), {1.0, 0.95, 0.87}, 0.85, -1};
    s->suns[1] = (Sun){v3make(0.9, -0.15, 0.35), {0.45, 0.60, 0.95}, 0.25, -1};
    s->suns[2] = (Sun){v3make(0.1, 0.45, 0.9), {1.0, 0.72, 0.50}, 0.35, -1};
}

void resolve_shadows(Scene *s)
{
    int i, best = -1, explicit_count = 0;
    for (i = 0; i < s->nsun; i++) {
        if (s->suns[i].shadow == 1) explicit_count++;
        if (best < 0 || s->suns[i].intensity > s->suns[best].intensity) best = i;
    }
    for (i = 0; i < s->nsun; i++) {
        if (explicit_count) s->suns[i].shadow = (s->suns[i].shadow == 1);
        else s->suns[i].shadow = (i == best);
    }
}

void image_free(Image *img)
{
    if (!img) return;
    free(img->rgb);
    img->rgb = NULL;
}

/* -------------------------------------------------------------- shadow map */
typedef struct {
    double *depth;
    int     res;
    v3      right, up, fwd, centre;
    double  extent, bias;
} ShadowMap;

static void shadow_free(ShadowMap *sm) { free(sm->depth); sm->depth = NULL; }

static int shadow_build(ShadowMap *sm, const Scene *s, v3 travel, int res)
{
    int i, k;
    sm->res = res;
    sm->fwd = v3norm(travel);
    v3 ref = v3make(0, 1, 0);
    if (fabs(v3dot(ref, sm->fwd)) > 0.95) ref = v3make(1, 0, 0);
    sm->right = v3norm(v3cross(ref, sm->fwd));
    sm->up = v3cross(sm->fwd, sm->right);
    sm->depth = (double *)malloc(sizeof(double) * (size_t)res * (size_t)res);
    for (i = 0; i < res * res; i++) sm->depth[i] = 1e30;

    /* fit the light frustum to the scene */
    v3 lo = v3make(1e30, 1e30, 1e30), hi = v3make(-1e30, -1e30, -1e30);
    int any = 0;
    for (i = 0; i < s->nobj; i++) {
        Mesh *m = s->objs[i].mesh;
        for (k = 0; k < m->nverts; k++) {
            v3 p = m->verts[k];
            if (p.x < lo.x) lo.x = p.x;
            if (p.y < lo.y) lo.y = p.y;
            if (p.z < lo.z) lo.z = p.z;
            if (p.x > hi.x) hi.x = p.x;
            if (p.y > hi.y) hi.y = p.y;
            if (p.z > hi.z) hi.z = p.z;
            any = 1;
        }
    }
    if (!any) return 0;
    sm->centre = v3mul(v3add(lo, hi), 0.5);
    double ext = 0;
    double dmin = 1e30, dmax = -1e30;
    for (i = 0; i < 8; i++) {
        v3 p = v3make((i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z);
        v3 d = v3sub(p, sm->centre);
        double ru = fabs(v3dot(d, sm->right)), uu = fabs(v3dot(d, sm->up));
        if (ru > ext) ext = ru;
        if (uu > ext) ext = uu;
        double dd = v3dot(d, sm->fwd);
        if (dd < dmin) dmin = dd;
        if (dd > dmax) dmax = dd;
    }
    sm->extent = ext * 1.05 + 1e-6;
    sm->bias = (dmax - dmin) * 0.004 + 1e-4;

    for (i = 0; i < s->nobj; i++) {
        Mesh *m = s->objs[i].mesh;
        for (k = 0; k < m->nfaces; k++) {
            v3 P[3];
            P[0] = m->verts[m->faces[k].a];
            P[1] = m->verts[m->faces[k].b];
            P[2] = m->verts[m->faces[k].c];
            double sx[3], sy[3], sz[3];
            int j;
            for (j = 0; j < 3; j++) {
                v3 d = v3sub(P[j], sm->centre);
                sx[j] = (v3dot(d, sm->right) / sm->extent * 0.5 + 0.5) * res;
                sy[j] = (v3dot(d, sm->up) / sm->extent * 0.5 + 0.5) * res;
                sz[j] = v3dot(d, sm->fwd);
            }
            int x0 = (int)floor(sx[0]), x1 = (int)ceil(sx[0]);
            int y0 = (int)floor(sy[0]), y1 = (int)ceil(sy[0]);
            for (j = 1; j < 3; j++) {
                if ((int)floor(sx[j]) < x0) x0 = (int)floor(sx[j]);
                if ((int)ceil(sx[j]) > x1) x1 = (int)ceil(sx[j]);
                if ((int)floor(sy[j]) < y0) y0 = (int)floor(sy[j]);
                if ((int)ceil(sy[j]) > y1) y1 = (int)ceil(sy[j]);
            }
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > res - 1) x1 = res - 1;
            if (y1 > res - 1) y1 = res - 1;
            if (x0 > x1 || y0 > y1) continue;
            double area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
            if (fabs(area) < 1e-12) continue;
            double inv = 1.0 / area;
            int x, y;
            for (y = y0; y <= y1; y++) {
                double py = y + 0.5;
                for (x = x0; x <= x1; x++) {
                    double px = x + 0.5;
                    double w0 = ((sx[2] - sx[1]) * (py - sy[1]) - (px - sx[1]) * (sy[2] - sy[1])) * inv;
                    double w1 = ((sx[0] - sx[2]) * (py - sy[2]) - (px - sx[2]) * (sy[0] - sy[2])) * inv;
                    double w2 = 1.0 - w0 - w1;
                    if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9) continue;
                    double zz = w0 * sz[0] + w1 * sz[1] + w2 * sz[2];
                    double *cell = &sm->depth[y * res + x];
                    if (zz < *cell) *cell = zz;
                }
            }
        }
    }
    return 1;
}

static double shadow_lookup(const ShadowMap *sm, v3 pos, v3 nrm)
{
    v3 pb = v3add(pos, v3mul(nrm, 2.0 * sm->extent / sm->res * 2.0));
    v3 d = v3sub(pb, sm->centre);
    double u = v3dot(d, sm->right) / sm->extent * 0.5 + 0.5;
    double v = v3dot(d, sm->up) / sm->extent * 0.5 + 0.5;
    double depth = v3dot(d, sm->fwd);
    if (u < 0 || u > 1 || v < 0 || v > 1) return 1.0;
    int xi = (int)(u * sm->res), yi = (int)(v * sm->res);
    int lit = 0, taps = 0, dx, dy;
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int sx = xi + dx, sy = yi + dy;
            if (sx < 0) sx = 0;
            if (sy < 0) sy = 0;
            if (sx > sm->res - 1) sx = sm->res - 1;
            if (sy > sm->res - 1) sy = sm->res - 1;
            double stored = sm->depth[sy * sm->res + sx];
            if (depth <= stored + sm->bias) lit++;
            taps++;
        }
    }
    return (double)lit / (double)taps;
}

/* ---------------------------------------------------------------- shading */
static void shade(const Scene *s, v3 pos, v3 nrm, const Material *mat,
                  const ShadowMap *shadows, const int *shadow_of_sun,
                  double *out)
{
    v3 view = v3norm(v3sub(s->eye, pos));
    double t = nrm.y * 0.5 + 0.5;
    double amb[3] = {0.115, 0.145, 0.205};
    double gnd[3] = {0.028, 0.026, 0.030};
    out[0] = mat->rgb[0] * (gnd[0] * (1 - t) + amb[0] * t);
    out[1] = mat->rgb[1] * (gnd[1] * (1 - t) + amb[1] * t);
    out[2] = mat->rgb[2] * (gnd[2] * (1 - t) + amb[2] * t);

    double shine = mat->shine > 1 ? mat->shine : 1;
    int i;
    for (i = 0; i < s->nsun; i++) {
        const Sun *su = &s->suns[i];
        v3 ldir = v3mul(v3norm(su->dir), -1.0);
        double raw = v3dot(nrm, ldir);
        double lit = 1.0;
        if (shadow_of_sun[i] >= 0) {
            const ShadowMap *sm = &shadows[shadow_of_sun[i]];
            lit = shadow_lookup(sm, pos, nrm);
        }
        double wrap = (raw + 0.35) / 1.35;
        if (wrap < 0) wrap = 0;
        double lam = ((raw > 0 ? raw : 0) + 0.10 * wrap) * lit * su->intensity;
        out[0] += mat->rgb[0] * su->rgb[0] * lam;
        out[1] += mat->rgb[1] * su->rgb[1] * lam;
        out[2] += mat->rgb[2] * su->rgb[2] * lam;
        v3 half = v3norm(v3add(ldir, view));
        double sp = v3dot(nrm, half);
        if (sp > 0 && raw > 0) {
            double spec = pow(sp, shine) * mat->spec * su->intensity * lit;
            out[0] += su->rgb[0] * spec;
            out[1] += su->rgb[1] * spec;
            out[2] += su->rgb[2] * spec;
        }
    }
    for (i = 0; i < s->npoint; i++) {
        const PointLight *pl = &s->points[i];
        v3 d = v3sub(pl->at, pos);
        double dist2 = v3dot(d, d);
        double dist = sqrt(dist2);
        v3 ldir = dist > 1e-6 ? v3mul(d, 1.0 / dist) : v3make(0, 1, 0);
        double lam = v3dot(nrm, ldir);
        if (lam < 0) lam = 0;
        double atten = pl->power / (1.0 + dist2);
        out[0] += mat->rgb[0] * pl->rgb[0] * lam * atten;
        out[1] += mat->rgb[1] * pl->rgb[1] * lam * atten;
        out[2] += mat->rgb[2] * pl->rgb[2] * lam * atten;
        v3 half = v3norm(v3add(ldir, view));
        double sp = v3dot(nrm, half);
        if (sp > 0 && lam > 0) {
            double spec = pow(sp, shine) * mat->spec * atten;
            out[0] += pl->rgb[0] * spec;
            out[1] += pl->rgb[1] * spec;
            out[2] += pl->rgb[2] * spec;
        }
    }
    if (mat->emissive > 0) {
        out[0] += mat->rgb[0] * mat->emissive;
        out[1] += mat->rgb[1] * mat->emissive;
        out[2] += mat->rgb[2] * mat->emissive;
    }
}

/* ------------------------------------------------------------------ lines */
static void plot_line(double *zbuf, unsigned char *wire, int w, int h,
                      double x0, double y0, double z0, double x1, double y1, double z1)
{
    int ix0 = (int)(x0 + 0.5), iy0 = (int)(y0 + 0.5);
    int ix1 = (int)(x1 + 0.5), iy1 = (int)(y1 + 0.5);
    int dx = abs(ix1 - ix0), dy = abs(iy1 - iy0);
    int sx = ix0 < ix1 ? 1 : -1, sy = iy0 < iy1 ? 1 : -1;
    int err = dx - dy, steps = dx > dy ? dx : dy;
    int i;
    if (steps <= 0) return;
    for (i = 0; i <= steps; i++) {
        if (ix0 >= 0 && iy0 >= 0 && ix0 < w && iy0 < h) {
            double z = z0 + (z1 - z0) * ((double)i / (double)steps);
            int idx = iy0 * w + ix0;
            if (z <= zbuf[idx] + 1e-4) wire[idx] = 1;
        }
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; ix0 += sx; }
        if (e2 < dx) { err += dx; iy0 += sy; }
    }
}

/* --------------------------------------------------------------- renderer */
Image *render_scene(Image *img, Scene *s, int W, int H, int view, int wireframe)
{
    double t0 = now_seconds();
    int i, k;
    if (W < 8) W = 8;
    if (H < 8) H = 8;

    double *zbuf = (double *)malloc(sizeof(double) * (size_t)W * (size_t)H);
    double *col = (double *)malloc(sizeof(double) * (size_t)W * (size_t)H * 3);
    unsigned char *wire = NULL;
    if (wireframe) wire = (unsigned char *)calloc((size_t)W * (size_t)H, 1);
    for (i = 0; i < W * H; i++) zbuf[i] = 1e30;

    /* background: vertical gradient plus a gentle vignette */
    for (int y = 0; y < H; y++) {
        double ty = (double)y / (double)(H > 1 ? H - 1 : 1);
        double grad = 0.55 + 0.75 * pow(1.0 - ty, 0.9);
        for (int x = 0; x < W; x++) {
            double nx = (double)x / (double)(W > 1 ? W - 1 : 1) * 2.0 - 1.0;
            double ny = ty * 2.0 - 1.0;
            double vig = 1.0 - 0.22 * ((nx * nx + ny * ny) * 0.6 - 0.25 > 0
                                       ? ((nx * nx + ny * ny) * 0.6 - 0.25 > 1 ? 1 : (nx * nx + ny * ny) * 0.6 - 0.25)
                                       : 0);
            for (k = 0; k < 3; k++) {
                double v = s->bg[k] * grad * vig;
                col[(y * W + x) * 3 + k] = v > 1 ? 1 : v;
            }
        }
    }

    /* camera */
    v3 eye = s->eye, look = s->look, up = s->up;
    v3 f = v3norm(v3sub(look, eye));
    v3 r = v3cross(f, up);
    if (v3len(r) < 1e-9) r = v3make(1, 0, 0);
    r = v3norm(r);
    v3 u = v3cross(r, f);
    double focal = 0.5 * H / tan(s->fov * PRISM_PI / 180.0 * 0.5);
    double cx = W * 0.5, cy = H * 0.5;
    double near = 0.05;

    /* shadow maps for the flagged suns */
    ShadowMap shadows[PRISM_MAX_SUNS];
    int shadow_of_sun[PRISM_MAX_SUNS];
    int nshadow = 0;
    for (i = 0; i < s->nsun; i++) {
        shadow_of_sun[i] = -1;
        if (s->suns[i].shadow == 1 && nshadow < PRISM_MAX_SUNS) {
            if (shadow_build(&shadows[nshadow], s, s->suns[i].dir, s->shadow_res))
                shadow_of_sun[i] = nshadow++;
            else
                shadow_free(&shadows[nshadow]);
        }
    }

    int tri_draws = 0, tris_total = 0;

    for (int oi = 0; oi < s->nobj; oi++) {
        SceneObject *obj = &s->objs[oi];
        Mesh *m = obj->mesh;
        if (!m->nverts || !m->nfaces) continue;
        const Material *mat = &obj->mat;

        v3 *vn = (v3 *)malloc(sizeof(v3) * (size_t)m->nverts);
        v3 *fn = (v3 *)malloc(sizeof(v3) * (size_t)m->nfaces);
        v3 *corner = (v3 *)malloc(sizeof(v3) * (size_t)m->nfaces * 3);
        mesh_vertex_normals(m, vn);
        mesh_face_normals(m, fn);
        double crease_cos = cos(m->crease * PRISM_PI / 180.0);
        for (i = 0; i < m->nfaces; i++) {
            int v[3] = {m->faces[i].a, m->faces[i].b, m->faces[i].c};
            for (k = 0; k < 3; k++) {
                v3 nv = vn[v[k]];
                corner[i * 3 + k] = (v3dot(nv, fn[i]) >= crease_cos) ? nv : fn[i];
            }
        }

        v3 *cam = (v3 *)malloc(sizeof(v3) * (size_t)m->nverts);
        for (i = 0; i < m->nverts; i++) {
            v3 d = v3sub(m->verts[i], eye);
            cam[i] = v3make(v3dot(d, r), v3dot(d, u), v3dot(d, f));
        }

        for (i = 0; i < m->nfaces; i++) {
            tris_total++;
            int ia = m->faces[i].a, ib = m->faces[i].b, ic = m->faces[i].c;
            v3 P[3] = {m->verts[ia], m->verts[ib], m->verts[ic]};
            v3 C[3] = {cam[ia], cam[ib], cam[ic]};
            v3 N[3] = {corner[i * 3 + 0], corner[i * 3 + 1], corner[i * 3 + 2]};
            v3 centre = v3mul(v3add(v3add(P[0], P[1]), P[2]), 1.0 / 3.0);
            v3 geo = v3cross(v3sub(P[1], P[0]), v3sub(P[2], P[0]));
            if (v3dot(geo, v3sub(eye, centre)) < 0) {
                N[0] = v3mul(N[0], -1); N[1] = v3mul(N[1], -1); N[2] = v3mul(N[2], -1);
            }

            /* near plane clip into a polygon of up to 4 vertices */
            v3 pc[5], pw[5], pn[5];
            int np = 0;
            if (C[0].z >= near && C[1].z >= near && C[2].z >= near) {
                for (k = 0; k < 3; k++) { pc[k] = C[k]; pw[k] = P[k]; pn[k] = N[k]; }
                np = 3;
            } else {
                for (k = 0; k < 3; k++) {
                    int nk = (k + 1) % 3;
                    int in0 = C[k].z >= near, in1 = C[nk].z >= near;
                    if (in0) { pc[np] = C[k]; pw[np] = P[k]; pn[np] = N[k]; np++; }
                    if (in0 != in1) {
                        double t = (near - C[k].z) / (C[nk].z - C[k].z);
                        pc[np] = v3add(C[k], v3mul(v3sub(C[nk], C[k]), t));
                        pw[np] = v3add(P[k], v3mul(v3sub(P[nk], P[k]), t));
                        pn[np] = v3norm(v3add(N[k], v3mul(v3sub(N[nk], N[k]), t)));
                        np++;
                    }
                }
                if (np < 3) continue;
            }

            for (k = 1; k + 1 < np; k++) {
                v3 a = pc[0], b = pc[k], c = pc[k + 1];
                v3 wa = pw[0], wb = pw[k], wc = pw[k + 1];
                v3 na = pn[0], nb = pn[k], nc = pn[k + 1];
                double iz0 = 1.0 / a.z, iz1 = 1.0 / b.z, iz2 = 1.0 / c.z;
                double sx[3], sy[3];
                sx[0] = cx + focal * a.x * iz0; sy[0] = cy - focal * a.y * iz0;
                sx[1] = cx + focal * b.x * iz1; sy[1] = cy - focal * b.y * iz1;
                sx[2] = cx + focal * c.x * iz2; sy[2] = cy - focal * c.y * iz2;

                double area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
                if (fabs(area) < 1e-9) continue;
                double inv = 1.0 / area;

                int x0 = (int)floor(sx[0] < sx[1] ? (sx[0] < sx[2] ? sx[0] : sx[2])
                                                 : (sx[1] < sx[2] ? sx[1] : sx[2]));
                int x1 = (int)ceil(sx[0] > sx[1] ? (sx[0] > sx[2] ? sx[0] : sx[2])
                                                : (sx[1] > sx[2] ? sx[1] : sx[2]));
                int y0 = (int)floor(sy[0] < sy[1] ? (sy[0] < sy[2] ? sy[0] : sy[2])
                                                 : (sy[1] < sy[2] ? sy[1] : sy[2]));
                int y1 = (int)ceil(sy[0] > sy[1] ? (sy[0] > sy[2] ? sy[0] : sy[2])
                                                : (sy[1] > sy[2] ? sy[1] : sy[2]));
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 > W - 1) x1 = W - 1;
                if (y1 > H - 1) y1 = H - 1;
                if (x0 > x1 || y0 > y1) continue;
                tri_draws++;

                if (wire) {
                    plot_line(zbuf, wire, W, H, sx[0], sy[0], a.z, sx[1], sy[1], b.z);
                    plot_line(zbuf, wire, W, H, sx[1], sy[1], b.z, sx[2], sy[2], c.z);
                    plot_line(zbuf, wire, W, H, sx[2], sy[2], c.z, sx[0], sy[0], a.z);
                }

                for (int py = y0; py <= y1; py++) {
                    double fy = py + 0.5;
                    for (int px = x0; px <= x1; px++) {
                        double fx = px + 0.5;
                        double w0 = ((sx[2] - sx[1]) * (fy - sy[1]) - (fx - sx[1]) * (sy[2] - sy[1])) * inv;
                        double w1 = ((sx[0] - sx[2]) * (fy - sy[2]) - (fx - sx[2]) * (sy[0] - sy[2])) * inv;
                        double w2 = 1.0 - w0 - w1;
                        if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9) continue;
                        double iz = w0 * iz0 + w1 * iz1 + w2 * iz2;
                        double zz = 1.0 / iz;
                        int idx = py * W + px;
                        if (zz >= zbuf[idx]) continue;
                        zbuf[idx] = zz;

                        v3 pos = v3mul(v3add(v3add(v3mul(wa, w0 * iz0), v3mul(wb, w1 * iz1)),
                                             v3mul(wc, w2 * iz2)), zz);
                        v3 nrm = v3norm(v3add(v3add(v3mul(na, w0 * iz0), v3mul(nb, w1 * iz1)),
                                              v3mul(nc, w2 * iz2)));
                        double rgb[3];
                        if (view == VIEW_NORMALS) {
                            rgb[0] = nrm.x * 0.5 + 0.5;
                            rgb[1] = nrm.y * 0.5 + 0.5;
                            rgb[2] = nrm.z * 0.5 + 0.5;
                        } else if (view == VIEW_DEPTH) {
                            double t = (zz - near) / (v3len(v3sub(s->look, eye)) * 3.0);
                            if (t < 0) t = 0;
                            if (t > 1) t = 1;
                            double g = 1.0 - t;
                            rgb[0] = g * 0.85; rgb[1] = g * 0.92; rgb[2] = g;
                        } else {
                            shade(s, pos, nrm, mat, shadows, shadow_of_sun, rgb);
                        }
                        col[idx * 3 + 0] = rgb[0];
                        col[idx * 3 + 1] = rgb[1];
                        col[idx * 3 + 2] = rgb[2];
                    }
                }
            }
        }
        free(vn); free(fn); free(corner); free(cam);
    }

    /* wireframe overlay */
    if (wire) {
        for (i = 0; i < W * H; i++) {
            if (!wire[i]) continue;
            double g = 0.75;
            for (k = 0; k < 3; k++)
                col[i * 3 + k] = col[i * 3 + k] * 0.25 + g * 0.75;
        }
    }

    /* tone map, gamma, pack */
    if (!img->rgb) img->rgb = (unsigned char *)malloc((size_t)W * (size_t)H * 3);
    for (i = 0; i < W * H * 3; i++) {
        double v = col[i] * 1.05;
        if (v < 0) v = 0;
        v = (v * (2.51 * v + 0.03)) / (v * (2.43 * v + 0.59) + 0.14);
        if (v < 0) v = 0;
        if (v > 1) v = 1;
        v = pow(v, 1.0 / 2.2);
        img->rgb[i] = (unsigned char)(v * 255.0 + 0.5);
    }
    img->w = W;
    img->h = H;
    img->seconds = now_seconds() - t0;
    img->tri_draws = tri_draws;
    img->tris_total = tris_total;
    img->shadow_maps = nshadow;
    img->scene = s;

    for (i = 0; i < nshadow; i++) shadow_free(&shadows[i]);
    free(zbuf);
    free(col);
    free(wire);
    return img;
}

/* renders at w*aa x h*aa and box filters down: the same path the CLI and the
   TUI use, so a preview looks exactly like the saved PNG. */
Image *render_scene_aa(Image *out, Scene *s, int w, int h, int aa, int view, int wire)
{
    if (aa < 2 || w < 2 || h < 2) return render_scene(out, s, w, h, view, wire);
    Image big;
    memset(&big, 0, sizeof big);
    render_scene(&big, s, w * aa, h * aa, view, wire);
    image_free(out);
    out->rgb = (unsigned char *)malloc((size_t)w * (size_t)h * 3);
    if (!out->rgb) { image_free(&big); return NULL; }
    out->w = w;
    out->h = h;
    out->seconds = big.seconds;
    out->tri_draws = big.tri_draws;
    out->tris_total = big.tris_total;
    out->shadow_maps = big.shadow_maps;
    out->scene = NULL;
    int x, y, dx, dy, k;
    int W = w * aa;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            int sum[3] = {0, 0, 0};
            for (dy = 0; dy < aa; dy++)
                for (dx = 0; dx < aa; dx++) {
                    int idx = ((y * aa + dy) * W + (x * aa + dx)) * 3;
                    for (k = 0; k < 3; k++) sum[k] += big.rgb[idx + k];
                }
            for (k = 0; k < 3; k++)
                out->rgb[((size_t)y * w + x) * 3 + k] = (unsigned char)(sum[k] / (aa * aa));
        }
    }
    image_free(&big);
    return out;
}
