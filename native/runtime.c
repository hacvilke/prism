/* runtime.c - the interpreter: values, materials, placements, stats. */
#include "prism.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static void rt_fail(Runtime *rt, int line, const char *fmt, ...)
{
    if (rt->failed) return;
    va_list ap;
    va_start(ap, fmt);
    char msg[200];
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (line > 0)
        snprintf(rt->err, PRISM_ERR, "%s:%d: %s", rt->prog->filename, line, msg);
    else
        snprintf(rt->err, PRISM_ERR, "%s", msg);
    rt->failed = 1;
}

void runtime_log(Runtime *rt, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (rt->on_log) rt->on_log(rt->ud, buf);
    else printf("%s\n", buf);
}

void runtime_init(Runtime *rt, Arena *arena, Program *prog)
{
    memset(rt, 0, sizeof *rt);
    rt->arena = arena;
    rt->prog = prog;
    rt->default_lights = 1;
    rt->lod_scale = 1.0;
    scene_init(&rt->scene);
}

void runtime_free(Runtime *rt)
{
    int i;
    for (i = 0; i < rt->nmesh; i++) mesh_free(rt->meshes[i]);
    rt->nmesh = 0;
    image_free(&rt->last_image);
    rt->have_image = 0;
}

Mesh *runtime_find_mesh(Runtime *rt, const char *name)
{
    int i;
    for (i = 0; i < rt->nmesh; i++)
        if (!strcmp(rt->meshes[i]->name, name)) return rt->meshes[i];
    return NULL;
}

static void env_set(Runtime *rt, const char *name, Value v)
{
    int i;
    for (i = 0; i < rt->nenv; i++)
        if (!strcmp(rt->envnames[i], name)) { rt->env[i] = v; return; }
    if (rt->nenv < 256) {
        snprintf(rt->envnames[rt->nenv], 48, "%s", name);
        rt->env[rt->nenv++] = v;
    }
}

static int env_get(Runtime *rt, const char *name, Value *out)
{
    int i;
    for (i = 0; i < rt->nenv; i++)
        if (!strcmp(rt->envnames[i], name)) { *out = rt->env[i]; return 1; }
    return 0;
}

/* ------------------------------------------------------------------- eval */
static Value v_num(double x) { Value v; memset(&v, 0, sizeof v); v.k = V_NUM; v.num = x; return v; }
static Value v_vec(v3 p) { Value v; memset(&v, 0, sizeof v); v.k = V_VEC; v.vec = p; return v; }
static Value v_mesh(Mesh *m) { Value v; memset(&v, 0, sizeof v); v.k = V_MESH; v.mesh = m; return v; }
static Value v_str(char *s) { Value v; memset(&v, 0, sizeof v); v.k = V_STR; v.str = s; return v; }

const char *value_str(VKind *unused, Value v, char *buf, int cap)
{
    (void)unused;
    switch (v.k) {
    case V_NUM: snprintf(buf, cap, "%g", v.num); return buf;
    case V_VEC: snprintf(buf, cap, "(%g, %g, %g)", v.vec.x, v.vec.y, v.vec.z); return buf;
    case V_MESH: snprintf(buf, cap, "<mesh %s: %d verts / %d tris>", v.mesh->name,
                          v.mesh->nverts, v.mesh->nfaces); return buf;
    case V_STR: snprintf(buf, cap, "%s", v.str); return buf;
    }
    return "?";
}

static int as_vec(Runtime *rt, Value v, v3 *out, const char *what)
{
    if (v.k == V_VEC) { *out = v.vec; return 0; }
    if (v.k == V_NUM) { *out = v3make(v.num, v.num, v.num); return 0; }
    rt_fail(rt, 0, "%s expects a vector", what);
    return -1;
}

static double as_num(Runtime *rt, Value v, const char *what)
{
    if (v.k == V_NUM) return v.num;
    if (v.k == V_VEC && v.vec.x == v.vec.y && v.vec.y == v.vec.z) return v.vec.x;
    rt_fail(rt, 0, "%s expects a number", what);
    return 0;
}

static Value eval(Runtime *rt, Expr *e);

static int kw_index(Expr *call, const char *name)
{
    int i;
    for (i = 0; i < call->nkw; i++)
        if (!strcmp(call->kwnames[i], name)) return i;
    return -1;
}

static Value eval_call(Runtime *rt, Expr *e)
{
    const char *n = e->s;
    Value args[8];
    int nargs = e->nargs < 8 ? e->nargs : 8;
    int i;
    for (i = 0; i < nargs; i++) args[i] = eval(rt, e->args[i]);
    if (rt->failed) return v_num(0);

#define ARG(i, dflt) ((i) < nargs ? args[(i)] : v_num(dflt))
#define KW(name, dflt)                                                       \
    (kw_index(e, name) >= 0 ? eval(rt, e->kwvals[kw_index(e, name)]) : v_num(dflt))

    if (!strcmp(n, "sphere"))
        return v_mesh(prim_sphere(as_num(rt, KW("radius", nargs > 0 ? as_num(rt, args[0], "sphere") : 1.0), "sphere"),
                                  (int)as_num(rt, KW("segs", nargs > 1 ? as_num(rt, args[1], "sphere") : 24), "sphere"),
                                  (int)as_num(rt, KW("rings", nargs > 2 ? as_num(rt, args[2], "sphere") : 12), "sphere")));
    if (!strcmp(n, "box") || !strcmp(n, "cube"))
        return v_mesh(prim_box(as_num(rt, KW("size", nargs > 0 ? as_num(rt, args[0], "box") : 1.0), "box")));
    if (!strcmp(n, "torus"))
        return v_mesh(prim_torus(as_num(rt, KW("major", nargs > 0 ? as_num(rt, args[0], "torus") : 1.0), "torus"),
                                 as_num(rt, KW("minor", nargs > 1 ? as_num(rt, args[1], "torus") : 0.35), "torus"),
                                 (int)as_num(rt, KW("segs", nargs > 2 ? as_num(rt, args[2], "torus") : 32), "torus"),
                                 (int)as_num(rt, KW("rings", nargs > 3 ? as_num(rt, args[3], "torus") : 16), "torus")));
    if (!strcmp(n, "plane"))
        return v_mesh(prim_plane(as_num(rt, KW("size", nargs > 0 ? as_num(rt, args[0], "plane") : 2.0), "plane"),
                                 (int)as_num(rt, KW("segs", nargs > 1 ? as_num(rt, args[1], "plane") : 1), "plane")));
    if (!strcmp(n, "cylinder"))
        return v_mesh(prim_cylinder(as_num(rt, KW("radius", nargs > 0 ? as_num(rt, args[0], "cylinder") : 0.5), "cylinder"),
                                    as_num(rt, KW("height", nargs > 1 ? as_num(rt, args[1], "cylinder") : 1.0), "cylinder"),
                                    (int)as_num(rt, KW("segs", nargs > 2 ? as_num(rt, args[2], "cylinder") : 24), "cylinder")));
    if (!strcmp(n, "cone"))
        return v_mesh(prim_cone(as_num(rt, KW("radius", nargs > 0 ? as_num(rt, args[0], "cone") : 0.6), "cone"),
                                as_num(rt, KW("height", nargs > 1 ? as_num(rt, args[1], "cone") : 1.2), "cone"),
                                (int)as_num(rt, KW("segs", nargs > 2 ? as_num(rt, args[2], "cone") : 24), "cone")));
    if (!strcmp(n, "obj")) {
        char err[PRISM_ERR];
        char base[400];
        const char *dir = strrchr(rt->prog->filename, '/');
        const char *dir2 = strrchr(rt->prog->filename, '\\');
        if (dir2 && (!dir || dir2 > dir)) dir = dir2;
        if (dir) {
            size_t len = (size_t)(dir - rt->prog->filename);
            if (len >= sizeof base) len = sizeof base - 1;
            memcpy(base, rt->prog->filename, len);
            base[len] = 0;
        } else snprintf(base, sizeof base, ".");
        char *path = (args[0].k == V_STR) ? args[0].str : (char *)"";
        Mesh *m = mesh_from_obj(path, base, err);
        if (!m) { rt_fail(rt, e->line, "%s", err); return v_num(0); }
        return v_mesh(m);
    }
    if (!strcmp(n, "copy")) {
        if (nargs < 1 || args[0].k != V_MESH) { rt_fail(rt, e->line, "copy() needs a mesh"); return v_num(0); }
        return v_mesh(mesh_clone(args[0].mesh));
    }
    if (!strcmp(n, "merge")) {
        if (nargs < 2 || args[0].k != V_MESH || args[1].k != V_MESH) {
            rt_fail(rt, e->line, "merge() needs two meshes");
            return v_num(0);
        }
        return v_mesh(mesh_merge(args[0].mesh, args[1].mesh));
    }
    if (!strcmp(n, "sin")) return v_num(sin(as_num(rt, ARG(0, 0), "sin")));
    if (!strcmp(n, "cos")) return v_num(cos(as_num(rt, ARG(0, 0), "cos")));
    if (!strcmp(n, "tan")) return v_num(tan(as_num(rt, ARG(0, 0), "tan")));
    if (!strcmp(n, "sqrt")) return v_num(sqrt(fmax(0.0, as_num(rt, ARG(0, 0), "sqrt"))));
    if (!strcmp(n, "abs")) return v_num(fabs(as_num(rt, ARG(0, 0), "abs")));
    if (!strcmp(n, "min")) return v_num(fmin(as_num(rt, ARG(0, 0), "min"), as_num(rt, ARG(1, 0), "min")));
    if (!strcmp(n, "max")) return v_num(fmax(as_num(rt, ARG(0, 0), "max"), as_num(rt, ARG(1, 0), "max")));
    if (!strcmp(n, "clamp")) {
        double v = as_num(rt, ARG(0, 0), "clamp");
        double lo = as_num(rt, ARG(1, 0), "clamp");
        double hi = as_num(rt, ARG(2, 1), "clamp");
        return v_num(v < lo ? lo : v > hi ? hi : v);
    }
    if (!strcmp(n, "radians")) return v_num(as_num(rt, ARG(0, 0), "radians") * PRISM_PI / 180.0);
    if (!strcmp(n, "degrees")) return v_num(as_num(rt, ARG(0, 0), "degrees") * 180.0 / PRISM_PI);
    if (!strcmp(n, "vec"))
        return v_vec(v3make(as_num(rt, ARG(0, 0), "vec"), as_num(rt, ARG(1, 0), "vec"),
                            as_num(rt, ARG(2, 0), "vec")));
#undef ARG
#undef KW
    rt_fail(rt, e->line, "unknown function %s()", n);
    return v_num(0);
}

static Value eval(Runtime *rt, Expr *e)
{
    if (!e || rt->failed) return v_num(0);
    switch (e->k) {
    case E_NUM: return v_num(e->num);
    case E_STR: return v_str(e->s);
    case E_COLOR: return v_vec(v3make(e->vec[0], e->vec[1], e->vec[2]));
    case E_VEC: {
        v3 p = v3make(0, 0, 0);
        int i;
        for (i = 0; i < e->nargs && i < 3; i++) {
            Value v = eval(rt, e->args[i]);
            (&p.x)[i] = as_num(rt, v, "vector component");
        }
        return v_vec(p);
    }
    case E_VAR: {
        Value v;
        if (!env_get(rt, e->s, &v)) {
            rt_fail(rt, e->line, "undefined name '%s'", e->s);
            return v_num(0);
        }
        return v;
    }
    case E_NEG: {
        Value v = eval(rt, e->l);
        if (v.k == V_VEC) return v_vec(v3mul(v.vec, -1));
        return v_num(-v.num);
    }
    case E_BIN: {
        Value a = eval(rt, e->l), b = eval(rt, e->r);
        if (rt->failed) return v_num(0);
        if (a.k == V_VEC || b.k == V_VEC) {
            v3 av, bv;
            if (as_vec(rt, a, &av, "operator") < 0) return v_num(0);
            if (as_vec(rt, b, &bv, "operator") < 0) return v_num(0);
            switch (e->op) {
            case '+': return v_vec(v3add(av, bv));
            case '-': return v_vec(v3sub(av, bv));
            case '*': return v_vec(v3make(av.x * bv.x, av.y * bv.y, av.z * bv.z));
            case '/': return v_vec(v3make(av.x / bv.x, av.y / bv.y, av.z / bv.z));
            }
            rt_fail(rt, e->line, "operator '%c' is not defined for vectors", e->op);
            return v_num(0);
        }
        switch (e->op) {
        case '+': return v_num(a.num + b.num);
        case '-': return v_num(a.num - b.num);
        case '*': return v_num(a.num * b.num);
        case '/':
            if (b.num == 0) { rt_fail(rt, e->line, "division by zero"); return v_num(0); }
            return v_num(a.num / b.num);
        case '%': return v_num(fmod(a.num, b.num));
        }
        return v_num(0);
    }
    case E_CALL: return eval_call(rt, e);
    }
    return v_num(0);
}

/* --------------------------------------------------------------- statments */
static void add_mesh(Runtime *rt, const char *name, Mesh *m)
{
    m->orig_verts = m->nverts;
    m->orig_tris = m->nfaces;
    snprintf(m->name, sizeof m->name, "%s", name);
    Mesh *old = runtime_find_mesh(rt, name);
    if (old) {
        int i;
        for (i = 0; i < rt->nmesh; i++) if (rt->meshes[i] == old) rt->meshes[i] = m;
        mesh_free(old);
        return;
    }
    if (rt->nmesh < PRISM_MAX_OBJ) rt->meshes[rt->nmesh++] = m;
}

static Material default_material(Runtime *rt)
{
    static const double pal[6][3] = {
        {0.20, 0.72, 0.60}, {0.95, 0.62, 0.28}, {0.36, 0.60, 0.92},
        {0.90, 0.38, 0.45}, {0.66, 0.52, 0.92}, {0.88, 0.84, 0.42}
    };
    Material m;
    const double *c = pal[rt->auto_material++ % 6];
    m.rgb[0] = c[0]; m.rgb[1] = c[1]; m.rgb[2] = c[2];
    m.spec = 0.35; m.shine = 24; m.emissive = 0;
    return m;
}

static int find_material(Runtime *rt, const char *name, Material *out)
{
    int i;
    for (i = 0; i < rt->nmat; i++)
        if (rt->mats[i].valid && !strcmp(rt->mats[i].name, name)) { *out = rt->mats[i].mat; return 1; }
    return 0;
}

static void hex_of(const double *rgb, char *buf)
{
    int i;
    for (i = 0; i < 3; i++) {
        double c = rgb[i];
        int v = (int)((c < 0 ? 0 : c > 1 ? 1 : c) * 255.0 + 0.5);
        snprintf(buf + i * 2, 3, "%02x", v);
    }
    buf[6] = 0;
}

static void mesh_table(Runtime *rt, Mesh *m)
{
    char hex[8];
    (void)hex;
    double red = m->orig_tris ? (1.0 - (double)m->nfaces / (double)m->orig_tris) * 100.0 : 0;
    size_t mem = mesh_memory(m);
    runtime_log(rt, "%s: %d verts / %d tris (%d before, -%.0f%% tris, %.1f kB)",
                m->name, m->nverts, m->nfaces, m->orig_tris, red, (double)mem / 1024.0);
    int i;
    for (i = 0; i < m->nlog; i++) runtime_log(rt, "    %s", m->log[i]);
}

static void summary_table(Runtime *rt)
{
    if (!rt->nmesh && !rt->scene.nobj) {
        runtime_log(rt, "no meshes");
        return;
    }
    runtime_log(rt, "%-14s%8s%8s%8s%8s%10s", "mesh", "verts", "tris", "was", "saved", "GPU");
    runtime_log(rt, "----------------------------------------------");
    int i;
    for (i = 0; i < rt->nmesh; i++) {
        Mesh *m = rt->meshes[i];
        double red = m->orig_tris ? (1.0 - (double)m->nfaces / (double)m->orig_tris) * 100.0 : 0;
        runtime_log(rt, "%-14s%8d%8d%8d%7.0f%%%9.1f kB", m->name, m->nverts, m->nfaces,
                    m->orig_tris, red, (double)mesh_memory(m) / 1024.0);
    }
    if (rt->have_image) {
        runtime_log(rt, "");
        runtime_log(rt, "render %s: %dx%d, %d tri-draws, %.2fs", rt->last_render,
                    rt->last_image.w, rt->last_image.h, rt->last_image.tri_draws,
                    rt->last_image.seconds);
    }
    runtime_log(rt, "placements: %d, objects in scene: %d", rt->placements, rt->scene.nobj);
}

int runtime_render(Runtime *rt, int width, int height, int aa, int view, int wire, Image *out)
{
    if (aa < 1) aa = 1;
    resolve_shadows(&rt->scene);
    render_scene_aa(out, &rt->scene, width, height, aa, view, wire);
    return 0;
}

static int exec_stmt(Runtime *rt, Stmt *st)
{
    if (rt->on_stmt) rt->on_stmt(rt->ud, st->line);

    switch (st->k) {
    case S_CANVAS: {
        double w = as_num(rt, eval(rt, st->exprs[0]), "canvas width");
        double h = as_num(rt, eval(rt, st->exprs[1]), "canvas height");
        if (w <= 0 || h <= 0) { rt_fail(rt, st->line, "canvas size must be positive"); return -1; }
        rt->scene.width = (int)w;
        rt->scene.height = (int)h;
        if (st->exprs[2]) {
            int aa = (int)as_num(rt, eval(rt, st->exprs[2]), "canvas aa");
            rt->scene.aa = aa < 1 ? 1 : aa > 4 ? 4 : aa;
        }
        if (st->exprs[3]) {
            v3 c = v3make(0, 0, 0);
            if (as_vec(rt, eval(rt, st->exprs[3]), &c, "canvas bg") == 0) {
                rt->scene.bg[0] = c.x; rt->scene.bg[1] = c.y; rt->scene.bg[2] = c.z;
            }
        }
        return 0;
    }
    case S_CAMERA: {
        v3 v;
        if (st->exprs[0] && as_vec(rt, eval(rt, st->exprs[0]), &v, "camera at") == 0) rt->scene.eye = v;
        if (st->exprs[1] && as_vec(rt, eval(rt, st->exprs[1]), &v, "camera look") == 0) rt->scene.look = v;
        if (st->exprs[2] && as_vec(rt, eval(rt, st->exprs[2]), &v, "camera up") == 0) rt->scene.up = v;
        if (st->exprs[3]) rt->scene.fov = as_num(rt, eval(rt, st->exprs[3]), "camera fov");
        return 0;
    }
    case S_SUN: {
        Sun s;
        memset(&s, 0, sizeof s);
        s.dir = v3make(-0.4, -1.0, -0.5);
        s.rgb[0] = 1.0; s.rgb[1] = 0.97; s.rgb[2] = 0.92;
        s.intensity = 1.0;
        s.shadow = st->shadow;
        if (st->exprs[0]) as_vec(rt, eval(rt, st->exprs[0]), &s.dir, "sun dir");
        if (st->exprs[1]) {
            v3 c = v3make(0, 0, 0);
            as_vec(rt, eval(rt, st->exprs[1]), &c, "sun color");
            s.rgb[0] = c.x; s.rgb[1] = c.y; s.rgb[2] = c.z;
        }
        if (st->exprs[2]) s.intensity = as_num(rt, eval(rt, st->exprs[2]), "sun intensity");
        if (rt->default_lights) { rt->scene.nsun = 0; rt->default_lights = 0; }
        if (rt->scene.nsun < PRISM_MAX_SUNS) rt->scene.suns[rt->scene.nsun++] = s;
        return 0;
    }
    case S_LIGHT: {
        PointLight pl;
        memset(&pl, 0, sizeof pl);
        pl.at = v3make(2, 2, 2);
        pl.rgb[0] = 0.6; pl.rgb[1] = 0.75; pl.rgb[2] = 1.0;
        pl.power = 4.0;
        if (st->exprs[0]) as_vec(rt, eval(rt, st->exprs[0]), &pl.at, "light at");
        if (st->exprs[1]) {
            v3 c = v3make(0, 0, 0);
            as_vec(rt, eval(rt, st->exprs[1]), &c, "light color");
            pl.rgb[0] = c.x; pl.rgb[1] = c.y; pl.rgb[2] = c.z;
        }
        if (st->exprs[2]) pl.power = as_num(rt, eval(rt, st->exprs[2]), "light power");
        if (rt->default_lights) { rt->scene.nsun = 0; rt->default_lights = 0; }
        if (rt->scene.npoint < PRISM_MAX_POINTS) rt->scene.points[rt->scene.npoint++] = pl;
        return 0;
    }
    case S_MATERIAL: {
        Material m = default_material(rt);
        rt->auto_material--;
        if (st->exprs[0]) {
            v3 c = v3make(0, 0, 0);
            as_vec(rt, eval(rt, st->exprs[0]), &c, "material color");
            m.rgb[0] = c.x; m.rgb[1] = c.y; m.rgb[2] = c.z;
        }
        if (st->exprs[1]) m.spec = as_num(rt, eval(rt, st->exprs[1]), "material spec");
        if (st->exprs[2]) m.shine = as_num(rt, eval(rt, st->exprs[2]), "material shine");
        if (st->exprs[3]) m.emissive = as_num(rt, eval(rt, st->exprs[3]), "material emissive");
        MatEntry *slot = NULL;
        int i;
        for (i = 0; i < rt->nmat; i++)
            if (rt->mats[i].valid && !strcmp(rt->mats[i].name, st->name)) slot = &rt->mats[i];
        if (!slot && rt->nmat < PRISM_MAX_OBJ) {
            slot = &rt->mats[rt->nmat++];
            snprintf(slot->name, sizeof slot->name, "%s", st->name);
        }
        if (slot) { slot->mat = m; slot->valid = 1; }
        char hex[8];
        hex_of(m.rgb, hex);
        runtime_log(rt, "material %s: #%s spec=%g shine=%g%s", st->name, hex, m.spec, m.shine,
                    m.emissive > 0 ? " emissive" : "");
        return 0;
    }
    case S_LET: {
        env_set(rt, st->name, eval(rt, st->exprs[0]));
        return 0;
    }
    case S_MESH: {
        Value v = eval(rt, st->exprs[0]);
        if (rt->failed) return -1;
        if (v.k != V_MESH) {
            char buf[128];
            rt_fail(rt, st->line, "mesh '%s' must be built from a mesh expression, not %s",
                    st->name, value_str(NULL, v, buf, sizeof buf));
            return -1;
        }
        add_mesh(rt, st->name, v.mesh);
        env_set(rt, st->name, v);
        runtime_log(rt, "mesh %s: %d verts, %d tris", st->name, v.mesh->nverts, v.mesh->nfaces);
        return 0;
    }
    case S_OPTIMIZE: {
        Mesh *m = runtime_find_mesh(rt, st->name);
        if (!m) {
            char known[200] = {0};
            int i;
            for (i = 0; i < rt->nmesh; i++) {
                strncat(known, rt->meshes[i]->name, sizeof known - strlen(known) - 1);
                if (i + 1 < rt->nmesh) strncat(known, ", ", sizeof known - strlen(known) - 1);
            }
            rt_fail(rt, st->line, "unknown mesh '%s' (known meshes: %s)", st->name,
                    known[0] ? known : "none declared");
            return -1;
        }
        if (rt->on_opt_begin) rt->on_opt_begin(rt->ud, m);
        int i;
        for (i = 0; i < st->npass; i++) {
            Pass *p = &st->passes[i];
            double argv[4];
            int n = 0;
            int j;
            for (j = 0; j < p->nargs && n < 4; j++) {
                Expr *a = p->args[j];
                if (a->k == E_VAR && (!strcmp(a->s, "x") || !strcmp(a->s, "y") || !strcmp(a->s, "z"))) {
                    argv[n++] = a->s[0] == 'x' ? 1.0 : a->s[0] == 'z' ? 3.0 : 2.0;
                } else {
                    argv[n++] = as_num(rt, eval(rt, a), p->name);
                }
            }
            if (!strcmp(p->name, "simplify") && n > 0 && rt->lod_scale != 1.0) {
                argv[0] *= rt->lod_scale;
                if (argv[0] > 1.0) argv[0] = 1.0;
                if (argv[0] < 0.01) argv[0] = 0.01;
            }
            char rep[160], err[PRISM_ERR];
            rep[0] = 0;
            err[0] = 0;
            double t0 = now_seconds();
            if (pass_run(m, p->name, argv, n, rep, sizeof rep, err) < 0) {
                rt_fail(rt, p->line, "%s", err);
                return -1;
            }
            if (rt->on_pass) rt->on_pass(rt->ud, m, p->name, rep, now_seconds() - t0);
            runtime_log(rt, "  optimize %s: %s", st->name, rep);
            if (m->nlog < PRISM_MAX_LOG) snprintf(m->log[m->nlog++], 128, "%s", rep);
        }
        return 0;
    }
    case S_PLACE: {
        Mesh *m = runtime_find_mesh(rt, st->name);
        if (!m) {
            rt_fail(rt, st->line, "unknown mesh '%s'", st->name);
            return -1;
        }
        if (rt->scene.nobj >= PRISM_MAX_OBJ) {
            rt_fail(rt, st->line, "too many objects (max %d)", PRISM_MAX_OBJ);
            return -1;
        }
        Mesh *c = mesh_clone(m);
        if (st->exprs[1]) {
            v3 s;
            if (as_vec(rt, eval(rt, st->exprs[1]), &s, "scale") == 0) mesh_scale(c, s);
        }
        int i;
        for (i = 0; i < st->nrots; i++)
            mesh_apply_rot(c, st->rot_axis[i], as_num(rt, eval(rt, st->rot_deg[i]), "rotation"));
        if (st->exprs[0]) {
            v3 t;
            if (as_vec(rt, eval(rt, st->exprs[0]), &t, "at") == 0) mesh_translate(c, t);
        }
        Material mat;
        if (st->has_material) {
            if (!find_material(rt, st->name2, &mat)) {
                rt_fail(rt, st->line, "unknown material '%s'", st->name2);
                mesh_free(c);
                return -1;
            }
        } else mat = default_material(rt);
        SceneObject *o = &rt->scene.objs[rt->scene.nobj++];
        o->mesh = c;
        o->mat = mat;
        snprintf(o->name, sizeof o->name, "%s", st->name);
        rt->placements++;
        runtime_log(rt, "place %s -> object #%d (%d tris)", st->name, rt->placements, c->nfaces);
        return 0;
    }
    case S_RENDER: {
        if (!rt->scene.nobj) {
            rt_fail(rt, st->line, "nothing to render: use `place <mesh>` first");
            return -1;
        }
        image_free(&rt->last_image);
        runtime_render(rt, rt->scene.width, rt->scene.height, rt->scene.aa, VIEW_SHADED, 0,
                       &rt->last_image);
        rt->have_image = 1;
        if (!rt->suppress_files &&
            png_write(st->name, rt->last_image.rgb, rt->last_image.w, rt->last_image.h) < 0) {
            rt_fail(rt, st->line, "cannot write '%s'", st->name);
            return -1;
        }
        snprintf(rt->last_render, sizeof rt->last_render, "%s", st->name);
        rt->render_count++;
        runtime_log(rt, "render -> %s  %dx%d  %d tri-draws  %.2fs", st->name,
                    rt->scene.width, rt->scene.height, rt->last_image.tri_draws,
                    rt->last_image.seconds);
        return 0;
    }
    case S_STATS: {
        if (st->name) {
            Mesh *m = runtime_find_mesh(rt, st->name);
            if (!m) { rt_fail(rt, st->line, "unknown mesh '%s'", st->name); return -1; }
            mesh_table(rt, m);
        } else summary_table(rt);
        return 0;
    }
    case S_PRINT: {
        Value v = eval(rt, st->exprs[0]);
        char buf[160];
        runtime_log(rt, "%s", value_str(NULL, v, buf, sizeof buf));
        return 0;
    }
    }
    return 0;
}

int runtime_run(Runtime *rt)
{
    int i;
    for (i = 0; i < rt->prog->nstmts; i++) {
        exec_stmt(rt, rt->prog->stmts[i]);
        if (rt->failed) return -1;
    }
    runtime_log(rt, "");
    summary_table(rt);
    return 0;
}

int runtime_exec_line(Runtime *rt, const char *src, char *err)
{
    Program *p = parse_program(rt->arena, src, "<repl>", err);
    if (!p) return -1;
    int i;
    for (i = 0; i < p->nstmts; i++) {
        exec_stmt(rt, p->stmts[i]);
        if (rt->failed) {
            snprintf(err, PRISM_ERR, "%s", rt->err);
            rt->failed = 0;
            rt->err[0] = 0;
            return -1;
        }
    }
    return 0;
}
