/* update.c - `prism update`: ask GitHub for the newest release and replace
   this executable with it.

   Design notes, because "self-updating binary" can mean a lot of things:

   * No dependency.  The download is done by `curl`, or `wget`, or (Windows
     only) PowerShell as a last resort - the three things every machine that can
     reach the internet already has.  No libcurl, no OpenSSL, no HTTP parser of
     our own to get wrong.  If none of them exist, `prism update` says so and
     points at the releases page; the rest of PRISM never needs the network.

   * The program is the only thing replaced.  User programs, renders, saved
     meshes and the config directory are never touched - a failed update leaves
     the old binary in place.  The order is: download to <exe>.new, sanity check
     its header, flush it, rename the old one to <exe>.old, rename the new one
     into place, and if that last rename fails, put the old one back.  There is
     no moment where a half-written file has the program's name.

   * URLs come from a network response, so they are validated before they go
     anywhere near a shell: only [A-Za-z0-9._~:/?&=%,+-#] is accepted.  A
     "browser_download_url" that contains a quote or a semicolon is refused.

   * The version check is cheap and cached.  `update --check` writes the newest
     tag it saw into the cache directory; the TUI reads that file at startup
     (no network in the UI thread, ever) and puts a one-line badge in the status
     bar if there is something newer.

   Everything here is portable C99 with no Windows SDK, so native/test/test_update.c
   tests the version comparison, the JSON scraping, the header sniffing and the
   cache round trip on any host - and can be run against the real API. */

#include "prism.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#  include <direct.h>
extern char *_pgmptr;          /* MSVC and mingw both define this */
#else
#  include <sys/stat.h>
#  include <sys/types.h>
#  include <unistd.h>
#endif

#define UPDATE_MAX_JSON   (1024 * 512)

/* where to send output nobody wants */
#if defined(_WIN32)
#  define DEVNULL      "2>nul"
#  define DEVNULL_NULL "nul"
#else
#  define DEVNULL      "2>/dev/null"
#  define DEVNULL_NULL "/dev/null"
#endif

static int url_ok(const char *u);
static int have_cmd(const char *cmd);
static int cache_path(char *buf, size_t n, const char *name);
#define UPDATE_CMD_MAX    1400
#define UPDATE_URL_MAX    512

/* The releases endpoint is a compile-time constant, but PRISM_RELEASES_URL can
   point the updater at a mirror (or at a test server on loopback).  It must
   still pass url_ok(), so this cannot be used to aim the updater somewhere
   plaintext on the network. */
static const char *releases_url(void)
{
    const char *env = getenv("PRISM_RELEASES_URL");
    if (env && *env && url_ok(env)) return env;
    return PRISM_RELEASES_API;
}

/* --------------------------------------------------------------- platform */

const char *update_platform(void)
{
#if defined(_WIN32)
#  if defined(__aarch64__) || defined(_M_ARM64)
    return "windows-arm64";
#  else
    return "windows-x64";
#  endif
#elif defined(__ANDROID__)
#  if defined(__aarch64__)
    return "android-aarch64";
#  elif defined(__arm__)
    return "android-armv7";
#  else
    return "android-x86_64";
#  endif
#else
#  if defined(__aarch64__)
    return "linux-aarch64";
#  elif defined(__arm__)
    return "linux-armv7";
#  elif defined(__x86_64__) || defined(_M_X64)
    return "linux-x64";
#  else
    return "linux-x86";
#  endif
#endif
}

const char *update_asset_name(void)
{
    static char name[64];
#if defined(_WIN32)
    snprintf(name, sizeof name, "prism-%s.exe", update_platform());
#else
    snprintf(name, sizeof name, "prism-%s", update_platform());
#endif
    return name;
}

/* ----------------------------------------------------------------- semver */

/* Compares dotted versions.  A leading v is ignored, missing fields count as
   zero, and any trailing tag ("-dev", "-rc1") sorts *below* the plain release,
   so a checkout falls behind a tag with the same number and offers to update -
   which is what you want for a development build. */
int update_version_cmp(const char *a, const char *b)
{
    const char *pa = a, *pb = b;
    int i;
    if (!a || !b) return a ? 1 : (b ? -1 : 0);
    if (*pa == 'v' || *pa == 'V') pa++;
    if (*pb == 'v' || *pb == 'V') pb++;
    for (i = 0; i < 4; i++) {
        long na = 0, nb = 0;
        while (*pa >= '0' && *pa <= '9') { na = na * 10 + (*pa++ - '0'); if (na > 1000000) na = 1000000; }
        while (*pb >= '0' && *pb <= '9') { nb = nb * 10 + (*pb++ - '0'); if (nb > 1000000) nb = 1000000; }
        if (na != nb) return na < nb ? -1 : 1;
        if (*pa == '.' && *pb == '.') { pa++; pb++; }
        else if (*pa == '.') { pa++; pb++; }        /* "1.0.1" vs "1.0" */
        else break;
    }
    {   /* suffixes: none > any, otherwise plain compare */
        int sa = (*pa && *pa != '.') ? 1 : 0, sb = (*pb && *pb != '.') ? 1 : 0;
        if (sa != sb) return sa ? -1 : 1;
        if (sa && strcmp(pa, pb)) return strcmp(pa, pb) < 0 ? -1 : 1;
    }
    return 0;
}

/* ------------------------------------------------------------ JSON scraping

   Deliberately not a JSON parser.  The only document ever read is GitHub's
   "latest release" response, whose shape is fixed: tag_name near the top, and a
   list of assets each of which has "name" before "browser_download_url".  Two
   string pulls catch that; anything cleverer would be a parser to maintain for
   one URL.  If GitHub ever changes the shape, update_parse_release returns 0 and
   `prism update` says "cannot read the release information" instead of doing
   something surprising. */

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

/* p points at a quoted key; returns the value string, or NULL. */
static const char *json_value(const char *p, const char *key, char *out, size_t n)
{
    char pat[64];
    const char *at;
    size_t k;
    if (!p || !key || n == 0) return NULL;
    snprintf(pat, sizeof pat, "\"%s\"", key);
    at = strstr(p, pat);
    if (!at) return NULL;
    at = skip_ws(at + strlen(pat));
    if (*at != ':') return NULL;
    at = skip_ws(at + 1);
    if (*at != '"') return NULL;
    at++;
    for (k = 0; at[k] && at[k] != '"' && k + 1 < n; k++) {
        if (at[k] == '\\') return NULL;     /* not expecting escapes here */
        out[k] = at[k];
    }
    out[k] = 0;
    return at + k;
}

int update_parse_release(const char *json, UpdateRelease *out)
{
    const char *p;
    char asset[64];
    const char *nm;
    if (!json || !out) return 0;
    memset(out, 0, sizeof *out);
    if (!json_value(json, "tag_name", out->tag, sizeof out->tag)) return 0;
    if (!out->tag[0]) return 0;
    snprintf(out->version, sizeof out->version, "%s",
             (out->tag[0] == 'v' || out->tag[0] == 'V') ? out->tag + 1 : out->tag);

    snprintf(asset, sizeof asset, "%s", update_asset_name());
    nm = strstr(json, asset);
    if (nm) {
        /* walk back to the start of the enclosing "name": "..." so the search
           for the download url cannot pick up the *previous* asset */
        const char *q = nm;
        while (q > json && *q != '{') q--;
        p = json_value(q, "name", out->asset, sizeof out->asset);
        if (p && !strcmp(out->asset, asset)) {
            if (!json_value(q, "browser_download_url", out->url, sizeof out->url)) {
                out->url[0] = 0;
                out->asset[0] = 0;
            }
        } else {
            out->asset[0] = 0;
        }
    }
    return 1;
}

/* The releases API allows 60 requests an hour per address, and a shared
   connection (an office, a university, a phone network's CGNAT) can spend that
   before PRISM ever runs, in which case the API answers 403 and the checks stop
   working for no reason the user can see.  GitHub's own install instructions
   use the *web* URL instead:  https://github.com/o/r/releases/latest  answers
   with a redirect to .../releases/tag/vX.Y.Z, is not rate limited at all, and
   needs no JSON.  That path is the fallback.

   The parsing half is a pure function so test_update.c can hold it down. */

int update_tag_from_url(const char *url, char *out, size_t n)
{
    const char *at, *end;
    size_t len;
    if (!url || !out || n < 2) return 0;
    at = strstr(url, "/releases/tag/");
    if (!at) return 0;
    at += strlen("/releases/tag/");
    end = at;
    while (*end && *end != '?' && *end != '#' && *end != '/') end++;
    len = (size_t)(end - at);
    if (len == 0 || len >= n) return 0;
    /* a tag has to look like a version: v1.2.1, 1.2.1 */
    if (!(isdigit((unsigned char)at[0]) ||
          ((at[0] == 'v' || at[0] == 'V') && isdigit((unsigned char)at[1]))))
        return 0;
    memcpy(out, at, len);
    out[len] = 0;
    return 1;
}

static int tag_from_redirect(char *out, size_t n)
{
    /* no popen here: it is _popen under MSVC, and the rest of this file already
       shells out with system(), so keep one way of doing it */
    char cmd[UPDATE_CMD_MAX], tmp[600], url[UPDATE_URL_MAX];
    FILE *f;
    size_t i;
    if (!have_cmd("curl")) return 0;
    if (!cache_path(tmp, sizeof tmp, "tag.txt")) return 0;
    snprintf(cmd, sizeof cmd,
             "curl -sSIL --max-time 20 -o \"%s\" -w \"%%{url_effective}\" "
             "\"" PRISM_RELEASES_PAGE "/latest\" > \"%s\" " DEVNULL,
             DEVNULL_NULL, tmp);
    if (system(cmd) != 0) return 0;
    f = fopen(tmp, "rb");
    if (!f) return 0;
    i = fread(url, 1, sizeof url - 1, f);
    fclose(f);
    remove(tmp);
    url[i] = 0;
    while (i && (url[i - 1] == '\n' || url[i - 1] == '\r' || url[i - 1] == ' ')) url[--i] = 0;
    return update_tag_from_url(url, out, n);
}

/* ------------------------------------------------------------- url safety */

static int url_ok(const char *u)
{
    size_t i, start;
    if (!u || !*u) return 0;
    if (!strncmp(u, "https://", 8)) {
        start = 8;
    } else if (!strncmp(u, "http://127.0.0.1", 16) || !strncmp(u, "http://localhost", 16)) {
        /* Plain http is tolerated for loopback only: that is where a mirror or
           a test server lives, and it never leaves the machine.  Anything on a
           network must be https. */
        start = 7;
    } else {
        return 0;
    }
    for (i = start; u[i]; i++) {
        unsigned char c = (unsigned char)u[i];
        if (isalnum(c)) continue;
        if (strchr("._~:/?&=%,+-#", c)) continue;
        return 0;
    }
    return 1;
}

/* --------------------------------------------------------- files and dirs */

static long file_size(const char *path)
{
    FILE *f = fopen(path, "rb");
    long n;
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    n = ftell(f);
    fclose(f);
    return n;
}

static int slurp(const char *path, char **out)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *buf;
    *out = NULL;
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    n = ftell(f);
    if (n <= 0 || n > UPDATE_MAX_JSON) { fclose(f); return 0; }
    rewind(f);
    buf = (char *)malloc((size_t)n + 1);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return 0; }
    buf[n] = 0;
    fclose(f);
    *out = buf;
    return 1;
}

static int mkdir_p(const char *path)
{
    char tmp[512];
    size_t i, n;
    if (!path || !*path) return 0;
    n = strlen(path);
    if (n >= sizeof tmp) return 0;
    memcpy(tmp, path, n + 1);
    for (i = 1; i <= n; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\' || tmp[i] == 0) {
            char save = tmp[i];
            tmp[i] = 0;
#if defined(_WIN32)
            _mkdir(tmp);
#else
            mkdir(tmp, 0755);
#endif
            tmp[i] = save;
            if (save == 0) break;
        }
    }
    return 1;
}

/* Cache directory: ~/.cache/prism, or %LOCALAPPDATA%\prism on Windows. */
static const char *cache_dir(void)
{
    static char dir[512];
    const char *env;
#if defined(_WIN32)
    env = getenv("LOCALAPPDATA");
    if (env && *env) snprintf(dir, sizeof dir, "%s\\prism", env);
    else {
        env = getenv("TEMP");
        snprintf(dir, sizeof dir, "%s\\prism", (env && *env) ? env : ".");
    }
#else
    env = getenv("XDG_CACHE_HOME");
    if (env && *env) snprintf(dir, sizeof dir, "%s/prism", env);
    else {
        env = getenv("HOME");
        if (env && *env) snprintf(dir, sizeof dir, "%s/.cache/prism", env);
        else snprintf(dir, sizeof dir, "/tmp/prism-cache");
    }
#endif
    mkdir_p(dir);
    return dir;
}

static int cache_path(char *buf, size_t n, const char *name)
{
    const char *d = cache_dir();
#if defined(_WIN32)
    snprintf(buf, n, "%s\\%s", d, name);
#else
    snprintf(buf, n, "%s/%s", d, name);
#endif
    return buf[0] != 0;
}

int update_cache_write(const char *tag)
{
    char path[600];
    FILE *f;
    if (!tag) return 0;
    if (!cache_path(path, sizeof path, "latest")) return 0;
    f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "%s\n", tag);
    fclose(f);
    return 1;
}

int update_cache_read(char *tag, size_t n)
{
    char path[600];
    FILE *f;
    size_t k = 0;
    int c;
    if (!tag || n < 2) return 0;
    tag[0] = 0;
    if (!cache_path(path, sizeof path, "latest")) return 0;
    f = fopen(path, "rb");
    if (!f) return 0;
    while ((c = fgetc(f)) != EOF && c != '\n' && c != '\r' && k + 1 < n) tag[k++] = (char)c;
    tag[k] = 0;
    fclose(f);
    return tag[0] != 0;
}

const char *update_available(void)
{
    static char tag[64];
    if (!update_cache_read(tag, sizeof tag)) return NULL;
    if (update_version_cmp(tag, PRISM_VERSION) <= 0) return NULL;
    return tag;
}

/* ------------------------------------------------------------- downloading */

static int have_cmd(const char *cmd)
{
    char probe[128];
#if defined(_WIN32)
    snprintf(probe, sizeof probe, "%s --version >nul 2>nul", cmd);
#else
    snprintf(probe, sizeof probe, "%s --version >/dev/null 2>&1", cmd);
#endif
    return system(probe) == 0;
}

/* Fetches url into path.  Returns 0 on success, 2 when the server said 404
   (no releases published yet, or the repository was renamed), 1 for anything
   else.  The 404 case deserves its own message: it is a normal state for a new
   project, not a network problem. */
#define HTTP_OK     0
#define HTTP_ERROR  1
#define HTTP_NOTFOUND 2
#define HTTP_RATELIMIT 3

static int http_fetch(const char *url, const char *path)
{
    char cmd[UPDATE_CMD_MAX], code_path[640], code[16];
    int rc = HTTP_ERROR;
    if (!url_ok(url)) return HTTP_ERROR;
    remove(path);

    /* curl can tell us the status code, which is the whole point of using it
       first: "no releases yet" and "cannot reach the internet" are different
       problems and the user should not have to guess which one they have. */
    snprintf(code_path, sizeof code_path, "%s.code", path);
    remove(code_path);
    snprintf(cmd, sizeof cmd,
             "curl -sSL --max-time 30 -o \"%s\" -w \"%%{http_code}\" -o \"%s\" \"%s\" >\"%s\" " DEVNULL,
             path, path, url, code_path);
    if (system(cmd) == 0 && file_size(path) > 0) {
        code[0] = 0;
        {   FILE *f = fopen(code_path, "rb");
            if (f) { if (fread(code, 1, sizeof code - 1, f) == 0) code[0] = 0; code[sizeof code - 1] = 0; fclose(f); }
        }
        remove(code_path);
        if (code[0] == '2') rc = HTTP_OK;                  /* 2xx */
        else if (code[0] == '4' && code[1] == '0' && code[2] == '4') rc = HTTP_NOTFOUND;
        else if (code[0] == '4' && code[1] == '0' && code[2] == '3') rc = HTTP_RATELIMIT;
        else if (code[0] == '4' && code[1] == '2' && code[2] == '9') rc = HTTP_RATELIMIT;
        else if (!code[0]) rc = HTTP_OK;                   /* no -w support */
        else rc = HTTP_ERROR;
        if (rc != HTTP_OK) { remove(path); return rc; }
        return HTTP_OK;
    }
    remove(code_path);

    snprintf(cmd, sizeof cmd, "wget -q -O \"%s\" \"%s\" " DEVNULL, path, url);
    if (system(cmd) == 0 && file_size(path) > 0) return HTTP_OK;
#if defined(_WIN32)
    /* Windows 10 1803+ ships curl.exe, so this is only for odd setups. */
    snprintf(cmd, sizeof cmd,
             "powershell -NoProfile -ExecutionPolicy Bypass -Command "
             "\"try { Invoke-WebRequest -UseBasicParsing -Uri '%s' -OutFile '%s' } catch { exit 1 }\" " DEVNULL,
             url, path);
    if (system(cmd) == 0 && file_size(path) > 0) return HTTP_OK;
#endif
#undef DEVNULL
    return HTTP_ERROR;
}

/* .../releases/download/<tag>/<asset>  ->  .../releases/download/<tag>/SHA256SUMS */
static int sums_url_for(const char *asset_url, char *out, size_t n)
{
    const char *slash;
    size_t keep;
    if (!asset_url || !*asset_url) return 0;
    slash = strrchr(asset_url, '/');
    if (!slash || slash[1] == 0) return 0;
    keep = (size_t)(slash - asset_url) + 1;
    if (keep + strlen("SHA256SUMS") + 1 > n) return 0;
    memcpy(out, asset_url, keep);
    snprintf(out + keep, n - keep, "SHA256SUMS");
    return 1;
}

/* ---------------------------------------------------------------- the exe */

/* Full path of the running executable. */
static int exe_path(char *buf, size_t n)
{
#if defined(_WIN32)
    if (_pgmptr && *_pgmptr) { snprintf(buf, n, "%s", _pgmptr); return 1; }
    return 0;
#else
    ssize_t k = readlink("/proc/self/exe", buf, n - 1);
    if (k > 0) { buf[k] = 0; return 1; }
    return 0;
#endif
}

int update_looks_executable(const char *path)
{
    unsigned char h[4];
    FILE *f = fopen(path, "rb");
    long n = file_size(path);
    if (!f) return 0;
    if (fread(h, 1, 4, f) != 4) { fclose(f); return 0; }
    fclose(f);
    if (n < 16 * 1024) return 0;              /* nothing that small is us */
    if (h[0] == 'M' && h[1] == 'Z') return 1;                    /* PE   */
    if (h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F') return 1;
    if (h[0] == 0xcf || h[0] == 0xce || h[0] == 0xca) return 1;  /* Mach-O */
    return 0;                                  /* HTML error page, zlib, ... */
}

static int set_executable(const char *path)
{
#if defined(_WIN32)
    (void)path;
    return 1;
#else
    return chmod(path, 0755) == 0;
#endif
}

/* ------------------------------------------------------------------ check */

static int release_json_path(char *buf, size_t n)
{
    return cache_path(buf, n, "release.json");
}

/* The fetch target is a temporary name.  http_fetch() deletes its destination
   when the request fails, and the cached document from the last successful
   check is still useful: a laptop with no wifi should still be able to install
   a release it saw an hour ago. */
static int release_json_tmp(char *buf, size_t n)
{
    return cache_path(buf, n, "release.json.new");
}

int update_check(int quiet)
{
    char json_path[600], tmp_path[620];
    char *json = NULL;
    UpdateRelease rel;
    int rc = 1;

    if (!release_json_path(json_path, sizeof json_path) ||
        !release_json_tmp(tmp_path, sizeof tmp_path)) {
        if (!quiet) fprintf(stderr, "prism: no cache directory to work in\n");
        return 1;
    }
    {   int rc = http_fetch(releases_url(), tmp_path);
        if (rc != HTTP_OK) {
            if (rc == HTTP_NOTFOUND) {
                /* A 404 from the releases API is not an error: it is a project
                   that has not cut a release yet, which is the normal state for
                   a fresh clone.  Do not write the cache, or the TUI would show
                   a badge for a release that does not exist. */
                if (!quiet)
                    printf("prism %s: no published releases yet\n  %s\n",
                           PRISM_VERSION, PRISM_RELEASES_PAGE);
                return 3;
            }
            /* Before giving up: the web redirect works when the API does not,
               and only when we are talking to the real GitHub (a mirror set
               through PRISM_RELEASES_URL speaks for itself). */
            {   char tag[64];
                int used_default = !getenv("PRISM_RELEASES_URL") || !*getenv("PRISM_RELEASES_URL");
                if (used_default && (rc == HTTP_RATELIMIT || rc == HTTP_ERROR) &&
                    tag_from_redirect(tag, sizeof tag)) {
                    char asset[64];
                    FILE *f;
                    snprintf(asset, sizeof asset, "%s", update_asset_name());
                    f = fopen(tmp_path, "wb");
                    if (f) {
                        /* the same document shape the API returns, so the cache,
                           the badge and the download path all work unchanged */
                        fprintf(f, "{\"tag_name\":\"%s\",\"assets\":[{\"name\":\"%s\","
                                   "\"browser_download_url\":\"%s/latest/download/%s\"}]}\n",
                                tag, asset, PRISM_RELEASES_PAGE, asset);
                        fclose(f);
                        rc = HTTP_OK;
                    }
                }
            }
        }
        if (rc != HTTP_OK) {
            if (!quiet) {
                if (rc == HTTP_RATELIMIT)
                    fprintf(stderr, "prism: GitHub is rate-limiting this address (HTTP 403) - "
                                    "try later, or set PRISM_RELEASES_URL to a mirror\n");
                else
                    fprintf(stderr, "prism: cannot reach GitHub (%s)\n", releases_url());
                if (!have_cmd("curl") && !have_cmd("wget"))
                    fprintf(stderr, "prism: neither curl nor wget is installed\n");
            }
            return 1;
        }
    }
    if (rename(tmp_path, json_path) != 0) {
        /* could not keep it; parse the fresh copy instead */
        remove(json_path);
        if (rename(tmp_path, json_path) != 0) {
            if (!quiet) fprintf(stderr, "prism: cannot write to the cache directory\n");
            return 1;
        }
    }
    if (!slurp(json_path, &json)) {
        if (!quiet) fprintf(stderr, "prism: the release response was empty\n");
        return 1;
    }
    if (!update_parse_release(json, &rel)) {
        if (!quiet)
            fprintf(stderr, "prism: cannot read the release information\n"
                            "prism: see %s\n", PRISM_RELEASES_PAGE);
        free(json);
        return 1;
    }
    update_cache_write(rel.tag);
    {   /* timestamp of the last successful check: update_spawn_check() uses it to
           keep the once-a-day promise without needing stat() */
        char stamp[600];
        FILE *sf;
        if (cache_path(stamp, sizeof stamp, "checked")) {
            sf = fopen(stamp, "wb");
            if (sf) { fprintf(sf, "%ld\n", (long)time(NULL)); fclose(sf); }
        }
    }
    if (!quiet) {
        int c = update_version_cmp(rel.version, PRISM_VERSION);
        if (c > 0)
            printf("prism %s -> %s is available\n", PRISM_VERSION, rel.version);
        else if (c == 0)
            printf("prism %s is up to date\n", PRISM_VERSION);
        else
            printf("prism %s is newer than the newest release (%s)\n", PRISM_VERSION, rel.version);
        if (c > 0 && rel.url[0])
            printf("  download: %s\n  install:  prism update\n", rel.url);
        else if (c > 0)
            printf("  no %s asset in this release - see %s\n",
                   update_asset_name(), PRISM_RELEASES_PAGE);
    }
    free(json);
    rc = 0;
    return rc;
}

/* ---------------------------------------------------------------- install */

int update_install(int force)
{
    char json_path[600], tmp[640], self[600], old[650];
    char *json = NULL;
    UpdateRelease rel;
    long n;
    int c;

    /* One network round trip, quiet: it leaves release.json in the cache
       directory, which is what we then parse.  If the network is down we fall
       back to whatever document is already cached. */
    if (update_check(1) != 0) {
        /* No network, or no releases yet.  A document cached by an earlier
           check is still usable - say so rather than failing silently. */
        char probe[600];
        FILE *pf = NULL;
        if (release_json_path(probe, sizeof probe)) pf = fopen(probe, "rb");
        if (pf) {
            fclose(pf);
            printf("prism: cannot reach GitHub just now, using the cached release list\n");
        }
    }
    if (!release_json_path(json_path, sizeof json_path) || !slurp(json_path, &json)) {
        fprintf(stderr, "prism: cannot read the release information\n");
        return 1;
    }
    if (!update_parse_release(json, &rel)) {
        fprintf(stderr, "prism: cannot read the release information\n");
        free(json);
        return 1;
    }
    c = update_version_cmp(rel.version, PRISM_VERSION);
    if (!force && c <= 0) {
        printf("prism %s is up to date", PRISM_VERSION);
        if (rel.tag[0]) printf(" (newest release: %s)", rel.version);
        printf("\n");
        free(json);
        return 0;
    }
    if (!rel.url[0]) {
        fprintf(stderr, "prism: release %s has no %s asset\n"
                        "prism: see %s\n", rel.tag, update_asset_name(), PRISM_RELEASES_PAGE);
        free(json);
        return 1;
    }
    if (!exe_path(self, sizeof self)) {
        fprintf(stderr, "prism: cannot find my own path, so I cannot replace myself\n");
        free(json);
        return 1;
    }
    snprintf(tmp, sizeof tmp, "%s.new", self);
    snprintf(old, sizeof old, "%s.old", self);
    remove(tmp);

    printf("downloading %s ...\n", rel.asset);
    if (http_fetch(rel.url, tmp) != HTTP_OK) {
        fprintf(stderr, "prism: download failed\nprompt: %s\n", rel.url);
        remove(tmp);
        free(json);
        return 1;
    }
    n = file_size(tmp);
    if (!update_looks_executable(tmp)) {
        fprintf(stderr, "prism: what came back from %s is not an executable\n", rel.asset);
        remove(tmp);
        free(json);
        return 1;
    }
    /* Integrity: the release publishes SHA256SUMS beside the binaries.  If it
       is there, the hash must match; if it is not (older releases), say so and
       carry on - refusing outright would strand anyone on 1.0.x. */
    {   char sums_url[UPDATE_URL_MAX], sums_path[620], want[65], got[65];
        int checked = 0;
        if (sums_url_for(rel.url, sums_url, sizeof sums_url) &&
            cache_path(sums_path, sizeof sums_path, "SHA256SUMS")) {
            if (http_fetch(sums_url, sums_path) == HTTP_OK) {
                char *sums = NULL;
                if (slurp(sums_path, &sums) && sha256_sums_lookup(sums, rel.asset, want)) {
                    if (sha256_file(tmp, got)) {
                        if (strcmp(want, got)) {
                            fprintf(stderr, "prism: checksum mismatch for %s\n"
                                            "  expected %s\n  got      %s\n"
                                            "prism: nothing was installed\n", rel.asset, want, got);
                            free(sums);
                            remove(tmp);
                            free(json);
                            return 1;
                        }
                        checked = 1;
                    }
                }
                free(sums);
                remove(sums_path);
            }
        }
        if (!checked)
            printf("prism: no checksum for %s in this release, skipping verification\n",
                   rel.asset);
    }
    set_executable(tmp);

    /* Swap.  Old binary is kept as .old so a bad release is recoverable by
       renaming it back; if the final rename fails we do that for you. */
    remove(old);
    if (rename(self, old) != 0) {
        fprintf(stderr, "prism: cannot move the current binary aside (%s)\n", self);
        remove(tmp);
        free(json);
        return 1;
    }
    if (rename(tmp, self) != 0) {
        fprintf(stderr, "prism: cannot install the new binary - putting the old one back\n");
        rename(old, self);
        remove(tmp);
        free(json);
        return 1;
    }
    printf("updated %s -> %s  (%ld kB)\n", PRISM_VERSION, rel.version, n / 1024);
    printf("  previous binary kept as %s\n", old);
    printf("  restart prism to run the new one\n");
    free(json);
    return 0;
}

/* ------------------------------------------------------------------- TUI */

void update_spawn_check(void)
{
    char self[700], cmd[UPDATE_CMD_MAX], stamp[600];
    if (getenv("PRISM_NO_UPDATE")) return;        /* explicit opt-out */
    if (!exe_path(self, sizeof self)) return;
    if (cache_path(stamp, sizeof stamp, "checked")) {
        FILE *sf = fopen(stamp, "rb");
        if (sf) {
            long last = 0;
            if (fscanf(sf, "%ld", &last) == 1) {
                fclose(sf);
                /* once a day is plenty: releases are not that fast, and nobody
                   wants their editor phoning home on every launch */
                if (last > 0 && (long)time(NULL) - last < 86400 && last <= (long)time(NULL) + 60)
                    return;
            } else {
                fclose(sf);
            }
        }
    }
#if defined(_WIN32)
    snprintf(cmd, sizeof cmd, "start /b \"\" \"%s\" update --check --quiet >nul 2>&1", self);
#else
    snprintf(cmd, sizeof cmd, "\"%s\" update --check --quiet >/dev/null 2>&1 &", self);
#endif
    if (system(cmd) != 0) { /* no shell, no problem: the badge just stays cold */ }
}
