/* main.c - command line front end.  `prism` alone opens the TUI. */
#include "prism.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

static void usage(void)
{
    printf("PRISM %s - optimize 3D objects, then render them\n\n", PRISM_VERSION);
    printf("usage:\n");
    printf("  prism                     open the terminal UI\n");
    printf("  prism ui [file.prism]     open the terminal UI with a file loaded\n");
    printf("  prism run FILE [options]  optimize and render, write PNGs\n");
    printf("  prism check FILE          parse only, report errors\n");
    printf("  prism ast FILE            dump the parsed program\n");
    printf("  prism passes              list the optimisation passes\n");
    printf("  prism version             print the version and platform\n");
    printf("  prism update [--check]    install the newest release from GitHub\n");
    printf("  prism update --check      only report whether a newer one exists\n\n");
    printf("run options:\n");
    printf("  --png FILE       render the final scene to FILE (no script needed)\n");
    printf("  --width N        canvas width for --png  (default 800)\n");
    printf("  --height N       canvas height for --png (default 600)\n");
    printf("  --aa N           supersampling for --png (1-4, default 1)\n");
    printf("  --view MODE      shaded | normals | depth | wire\n");
    printf("  --wire           overlay the wireframe\n");
    printf("  --lod F          scale every simplify(ratio) by F (0.02 - 1)\n");
    printf("  --quiet          only print errors\n");
    printf("  --stats          print the mesh summary table at the end\n");
}

/* --------------------------------------------------------------------- ast */
static void pr_expr(Expr *e, int depth)
{
    int i;
    if (!e) return;
    for (i = 0; i < depth; i++) printf("  ");
    switch (e->k) {
    case E_NUM: printf("%g\n", e->num); break;
    case E_STR: printf("\"%s\"\n", e->s); break;
    case E_COLOR: printf("#%02x%02x%02x\n", (int)(e->vec[0] * 255), (int)(e->vec[1] * 255),
                        (int)(e->vec[2] * 255)); break;
    case E_VAR: printf("var %s\n", e->s); break;
    case E_VEC:
        printf("vec[%d]\n", e->nargs);
        for (i = 0; i < e->nargs; i++) pr_expr(e->args[i], depth + 1);
        break;
    case E_CALL:
        printf("call %s/%d\n", e->s, e->nargs);
        for (i = 0; i < e->nargs; i++) pr_expr(e->args[i], depth + 1);
        for (i = 0; i < e->nkw; i++) {
            int j;
            for (j = 0; j < depth + 1; j++) printf("  ");
            printf("kw %s=\n", e->kwnames[i]);
            pr_expr(e->kwvals[i], depth + 2);
        }
        break;
    case E_NEG:
        printf("neg\n");
        pr_expr(e->l, depth + 1);
        break;
    case E_BIN:
        printf("bin '%c'\n", e->op);
        pr_expr(e->l, depth + 1);
        pr_expr(e->r, depth + 1);
        break;
    }
}

static const char *stname(StKind k)
{
    switch (k) {
    case S_CANVAS: return "canvas";
    case S_CAMERA: return "camera";
    case S_SUN: return "sun";
    case S_LIGHT: return "light";
    case S_MATERIAL: return "material";
    case S_MESH: return "mesh";
    case S_LET: return "let";
    case S_OPTIMIZE: return "optimize";
    case S_PLACE: return "place";
    case S_RENDER: return "render";
    case S_STATS: return "stats";
    case S_PRINT: return "print";
    }
    return "?";
}

static void dump_program(Program *p)
{
    int i, j;
    for (i = 0; i < p->nstmts; i++) {
        Stmt *st = p->stmts[i];
        printf("%4d  %s", st->line, stname(st->k));
        if (st->name) printf(" %s", st->name);
        if (st->name2) printf(" material %s", st->name2);
        printf("\n");
        for (j = 0; j < 8; j++)
            if (st->exprs[j]) pr_expr(st->exprs[j], 1);
        for (j = 0; j < st->npass; j++) {
            int k;
            printf("      pass %s(", st->passes[j].name);
            for (k = 0; k < st->passes[j].nargs; k++) printf("%s", k ? ", " : "");
            printf(")\n");
            for (k = 0; k < st->passes[j].nargs; k++) pr_expr(st->passes[j].args[k], 4);
        }
        for (j = 0; j < st->nrots; j++) {
            printf("      rotate %c ", st->rot_axis[j]);
            pr_expr(st->rot_deg[j], 4);
        }
    }
}

/* -------------------------------------------------------------------- run */
typedef struct {
    int done;
    int quiet;
} LogState;

static void cli_log(void *ud, const char *line)
{
    LogState *ls = (LogState *)ud;
    if (!ls->quiet) printf("%s\n", line);
}

static int view_from_name(const char *s)
{
    if (!strcmp(s, "shaded")) return VIEW_SHADED;
    if (!strcmp(s, "normals")) return VIEW_NORMALS;
    if (!strcmp(s, "depth")) return VIEW_DEPTH;
    if (!strcmp(s, "wire")) return VIEW_WIRE;
    return -1;
}

static int cmd_run(int argc, char **argv, const char *path)
{
    Arena *ar = ar_new(1 << 20);
    size_t len = 0;
    char *src = read_file(ar, path, &len);
    if (!src) {
        fprintf(stderr, "prism: cannot read '%s'\n", path);
        ar_free(ar);
        return 1;
    }
    char err[PRISM_ERR] = {0};
    Program *prog = parse_program(ar, src, path, err);
    if (!prog) {
        fprintf(stderr, "%s\n", err);
        ar_free(ar);
        return 1;
    }

    const char *png = NULL;
    int pw = 800, ph = 600, aa = 1, view = VIEW_SHADED, wire = 0, stats = 0;
    double lod = 1.0;
    LogState ls;
    ls.done = 0;
    ls.quiet = 0;

    int i;
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--png") && i + 1 < argc) png = argv[++i];
        else if (!strcmp(a, "--width") && i + 1 < argc) pw = atoi(argv[++i]);
        else if (!strcmp(a, "--height") && i + 1 < argc) ph = atoi(argv[++i]);
        else if (!strcmp(a, "--aa") && i + 1 < argc) aa = atoi(argv[++i]);
        else if (!strcmp(a, "--view") && i + 1 < argc) {
            view = view_from_name(argv[++i]);
            if (view < 0) { fprintf(stderr, "prism: unknown view mode\n"); ar_free(ar); return 2; }
        } else if (!strcmp(a, "--wire")) wire = 1;
        else if (!strcmp(a, "--lod") && i + 1 < argc) lod = atof(argv[++i]);
        else if (!strcmp(a, "--quiet")) ls.quiet = 1;
        else if (!strcmp(a, "--stats")) stats = 1;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); ar_free(ar); return 0; }
    }
    (void)stats;

    Runtime rt;
    runtime_init(&rt, ar, prog);
    rt.on_log = cli_log;
    rt.ud = &ls;
    rt.lod_scale = lod;
    int rc = runtime_run(&rt);

    if (rc == 0 && png && rt.scene.nobj) {
        Image img;
        memset(&img, 0, sizeof img);
        runtime_render(&rt, pw, ph, aa < 1 ? 1 : aa > 4 ? 4 : aa, view, wire, &img);
        if (png_write(png, img.rgb, img.w, img.h) < 0) {
            fprintf(stderr, "prism: cannot write '%s'\n", png);
            rc = 1;
        } else if (!ls.quiet) {
            printf("\nwrote %s  %dx%d  aa%d  %d tri-draws  %.2fs\n", png, img.w, img.h,
                   aa < 1 ? 1 : aa, img.tri_draws, img.seconds);
        }
        image_free(&img);
    } else if (rc == 0 && png) {
        fprintf(stderr, "prism: nothing was placed, so there is nothing to render\n");
    }

    if (rc != 0) fprintf(stderr, "%s\n", rt.err[0] ? rt.err : "runtime error");
    runtime_free(&rt);
    ar_free(ar);
    return rc == 0 ? 0 : 1;
}

static int cmd_check(const char *path, int dump)
{
    Arena *ar = ar_new(1 << 20);
    size_t len = 0;
    char *src = read_file(ar, path, &len);
    if (!src) {
        fprintf(stderr, "prism: cannot read '%s'\n", path);
        ar_free(ar);
        return 1;
    }
    char err[PRISM_ERR] = {0};
    Program *prog = parse_program(ar, src, path, err);
    int rc = 0;
    if (!prog) {
        fprintf(stderr, "%s\n", err);
        rc = 1;
    } else if (dump) {
        dump_program(prog);
    } else {
        printf("%s: ok, %d statement%s, %d line%s\n", path, prog->nstmts,
               prog->nstmts == 1 ? "" : "s", prog->nlines, prog->nlines == 1 ? "" : "s");
    }
    ar_free(ar);
    return rc;
}

static int cmd_passes(void)
{
    int n = 0;
    const PassDef *t = pass_table(&n);
    int i;
    printf("%-10s %-12s %s\n", "pass", "arguments", "what it does");
    printf("---------------------------------------------------------------\n");
    for (i = 0; i < n; i++) {
        char args[32];
        if (t[i].maxargs == 0) snprintf(args, sizeof args, "-");
        else if (t[i].minargs == t[i].maxargs) snprintf(args, sizeof args, "%d", t[i].maxargs);
        else snprintf(args, sizeof args, "%d-%d", t[i].minargs, t[i].maxargs);
        printf("%-10s %-12s %s\n", t[i].name, args, t[i].help);
    }
    return 0;
}

int cli_main(int argc, char **argv)
{
    const char *cmd = argv[1];
    if (!strcmp(cmd, "run")) {
        if (argc < 3) { usage(); return 2; }
        return cmd_run(argc - 3, argv + 3, argv[2]);
    }
    if (!strcmp(cmd, "check")) {
        if (argc < 3) { usage(); return 2; }
        return cmd_check(argv[2], 0);
    }
    if (!strcmp(cmd, "ast")) {
        if (argc < 3) { usage(); return 2; }
        return cmd_check(argv[2], 1);
    }
    if (!strcmp(cmd, "passes")) return cmd_passes();
    if (!strcmp(cmd, "version") || !strcmp(cmd, "--version") || !strcmp(cmd, "-V")) {
        const char *newer = update_available();
        printf("prism %s (%s, %s)\n", PRISM_VERSION, update_platform(), __DATE__);
        if (newer) printf("  %s is available - run: prism update\n", newer);
        return 0;
    }
    if (!strcmp(cmd, "update")) {
        int check = 0, force = 0, i;
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--check")) check = 1;
            else if (!strcmp(argv[i], "--force")) force = 1;
            else if (!strcmp(argv[i], "--quiet")) check = 1;
            else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
                printf("usage: prism update [--check] [--force]\n\n");
                printf("  --check   ask GitHub for the newest release, install nothing\n");
                printf("  --force   reinstall the newest release even if it is this version\n\n");
                printf("Downloads from %s\n", PRISM_RELEASES_PAGE);
                printf("Replaces only this executable; the old one is kept as .old.\n");
                return 0;
            } else {
                fprintf(stderr, "prism: unknown update option '%s'\n", argv[i]);
                return 2;
            }
        }
        return check ? update_check(0) : update_install(force);
    }
    if (!strcmp(cmd, "ui") || !strcmp(cmd, "tui")) {
        const char *file = NULL, *dump = NULL, *keys = NULL;
        int w = 120, h = 34, tab = 0, step = -1, ascii = 0;
        int i;
        for (i = 2; i < argc; i++) {
            const char *a = argv[i];
            if (!strcmp(a, "--dump") && i + 1 < argc) dump = argv[++i];
            else if (!strcmp(a, "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
            else if (!strcmp(a, "--tab") && i + 1 < argc) tab = atoi(argv[++i]);
            else if (!strcmp(a, "--step") && i + 1 < argc) step = atoi(argv[++i]);
            else if (!strcmp(a, "--ascii")) ascii = 1;
            else if (!strcmp(a, "--keys") && i + 1 < argc) keys = argv[++i];
            else if (a[0] != '-') file = a;
        }
        if (dump) return tui_dump(dump, file, w, h, tab, step, ascii, keys) == 0 ? 0 : 1;
        return tui_run(file);
    }
    if (!strcmp(cmd, "help") || !strcmp(cmd, "--help") || !strcmp(cmd, "-h")) { usage(); return 0; }
    if (cmd[0] != '-') {
        /* `prism file.prism` is a convenience alias for run */
        if (strstr(cmd, ".prism")) return cmd_run(argc - 2, argv + 2, cmd);
    }
    fprintf(stderr, "prism: unknown command '%s'\n\n", cmd);
    usage();
    return 2;
}
