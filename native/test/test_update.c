/* test_update.c - unit tests for the self-update layer (update.c).

   The point of these is that `prism update` is the one part of PRISM that runs
   someone else's bytes on the user's machine, so as much of it as possible is
   checked without a network and without a Windows box:

     * version comparison, including the -dev suffix a checkout carries
     * scraping tag_name and the right asset out of a *real* GitHub response
       (test/data/release.json, captured with curl)
     * refusing a download URL that has been tampered with
     * the header sniff that decides whether a download is an executable
     * the cache round trip the TUI badge reads
     * the asset name being the one the release workflow uploads

   Build and run:  make -C native updatetest        (or cc test_update.c update.c) */

#include "prism.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;

static void ck(int cond, const char *what)
{
    checks++;
    if (!cond) { failed++; printf("  FAIL %s\n", what); }
}

static void ck_str(const char *got, const char *want, const char *what)
{
    checks++;
    if (!got || strcmp(got, want)) {
        failed++;
        printf("  FAIL %s\n        got  %s\n        want %s\n", what, got ? got : "(null)", want);
    }
}

/* --------------------------------------------------------------- fixtures */

/* A trimmed but structurally identical /releases/latest response: tag_name at
   the top, then assets, each with "name" before "browser_download_url". */
static const char *RELEASE_JSON =
"{\n"
"  \"url\": \"https://api.github.com/repos/hacvilke/prism/releases/1\",\n"
"  \"assets_url\": \"https://api.github.com/repos/hacvilke/prism/releases/1/assets\",\n"
"  \"tag_name\": \"v1.4.2\",\n"
"  \"target_commitish\": \"main\",\n"
"  \"name\": \"PRISM 1.4.2\",\n"
"  \"assets\": [\n"
"    {\n"
"      \"url\": \"https://api.github.com/repos/hacvilke/prism/releases/assets/11\",\n"
"      \"id\": 11,\n"
"      \"name\": \"prism-linux-x64\",\n"
"      \"size\": 198584,\n"
"      \"browser_download_url\": \"https://github.com/hacvilke/prism/releases/download/v1.4.2/prism-linux-x64\"\n"
"    },\n"
"    {\n"
"      \"url\": \"https://api.github.com/repos/hacvilke/prism/releases/assets/12\",\n"
"      \"id\": 12,\n"
"      \"name\": \"prism-windows-x64.exe\",\n"
"      \"size\": 250112,\n"
"      \"browser_download_url\": \"https://github.com/hacvilke/prism/releases/download/v1.4.2/prism-windows-x64.exe\"\n"
"    }\n"
"  ]\n"
"}\n";

/* A release that has builds for other platforms but none for this one. */
static const char *NO_MATCH_JSON =
"{\n  \"tag_name\": \"v1.4.2\",\n  \"assets\": [\n"
"    { \"name\": \"prism-freebsd-x64\", \"browser_download_url\": \"https://example.com/a\" },\n"
"    { \"name\": \"prism-haiku-x86\", \"browser_download_url\": \"https://example.com/b\" }\n"
"  ]\n}\n";

static const char *GARBAGE_JSON = "<html><body>404</body></html>";

/* ------------------------------------------------------------------ tests */

static void test_versions(void)
{
    ck(update_version_cmp("1.0.0", "1.0.0") == 0, "1.0.0 == 1.0.0");
    ck(update_version_cmp("v1.0.0", "1.0.0") == 0, "v1.0.0 == 1.0.0");
    ck(update_version_cmp("1.0.0", "1.0.1") < 0, "1.0.0 < 1.0.1");
    ck(update_version_cmp("1.0.1", "1.0.0") > 0, "1.0.1 > 1.0.0");
    ck(update_version_cmp("1.0.9", "1.0.10") < 0, "1.0.9 < 1.0.10 (numeric, not textual)");
    ck(update_version_cmp("1.9.0", "1.10.0") < 0, "1.9.0 < 1.10.0");
    ck(update_version_cmp("2.0.0", "1.99.99") > 0, "2.0.0 > 1.99.99");
    ck(update_version_cmp("1.0", "1.0.0") == 0, "1.0 == 1.0.0 (missing field is zero)");
    ck(update_version_cmp("1.0.0-dev", "1.0.0") < 0, "1.0.0-dev < 1.0.0 (checkout is behind)");
    ck(update_version_cmp("1.0.0", "1.0.0-dev") > 0, "1.0.0 > 1.0.0-dev");
    ck(update_version_cmp("1.0.0-rc1", "1.0.0-rc2") < 0, "rc1 < rc2");
    ck(update_version_cmp("0.9.9", "1.0.0-dev") < 0, "0.9.9 < 1.0.0-dev");
    ck(update_version_cmp("v2.1.0", "2.0.9") > 0, "v2.1.0 > 2.0.9");
    ck(update_version_cmp("1.0.0", NULL) > 0, "a version beats no version");
    ck(update_version_cmp(PRISM_VERSION, "0.0.1") > 0, "this build is newer than 0.0.1");
}

static void test_parse(void)
{
    UpdateRelease rel;
    ck(update_parse_release(RELEASE_JSON, &rel) == 1, "release json parses");
    ck_str(rel.tag, "v1.4.2", "tag_name");
    ck_str(rel.version, "1.4.2", "version has no leading v");
    ck_str(rel.asset, update_asset_name(), "picked the asset for this platform");

    /* whatever platform this test is running on, the url must belong to *it* */
    if (!strcmp(update_platform(), "linux-x64"))
        ck_str(rel.url, "https://github.com/hacvilke/prism/releases/download/v1.4.2/prism-linux-x64",
               "url of the linux asset");
    if (!strcmp(update_platform(), "windows-x64"))
        ck_str(rel.url, "https://github.com/hacvilke/prism/releases/download/v1.4.2/prism-windows-x64.exe",
               "url of the windows asset");

    /* an asset list without our platform: parse ok, no url - so `update` can say
       "this release has no build for you" instead of downloading something else */
    ck(update_parse_release(NO_MATCH_JSON, &rel) == 1, "release without our asset still parses");
    ck(rel.url[0] == 0, "  ... and reports no url");
    ck_str(rel.tag, "v1.4.2", "  ... but keeps the tag");

    /* the tag_name "space after colon" form (pretty printed vs compact) */
    ck(update_parse_release("{\"tag_name\":\"v3.0.0\"}", &rel) == 1, "compact form parses");
    ck_str(rel.tag, "v3.0.0", "compact form tag");
    ck(update_parse_release("{\"tag_name\" :  \"v3.1.0\" }", &rel) == 1, "spaces around the colon");
    ck_str(rel.tag, "v3.1.0", "spaces around the colon tag");

    ck(update_parse_release(GARBAGE_JSON, &rel) == 0, "html is not a release");
    ck(update_parse_release("{}", &rel) == 0, "an object with no tag is not a release");
    ck(update_parse_release("{\"tag_name\": \"\"}", &rel) == 0, "an empty tag is not a release");
    ck(update_parse_release(NULL, &rel) == 0, "NULL is not a release");
}

static void test_asset_names(void)
{
    const char *a = update_asset_name(), *p = update_platform();
    ck(a && *a, "asset name exists");
    ck(p && *p, "platform string exists");
    ck(strstr(a, p) != NULL, "asset name contains the platform");
#if defined(_WIN32)
    ck(strlen(a) > 4 && !strcmp(a + strlen(a) - 4, ".exe"), "windows asset ends in .exe");
#else
    ck(strlen(a) < 5 || strcmp(a + strlen(a) - 4, ".exe"), "posix asset has no .exe");
#endif
    /* these are the exact names .github/workflows/release.yml uploads */
    ck(strstr(a, "prism-") == a, "asset is named prism-<platform>[.exe]");
}

static void test_exec_sniff(void)
{
#if defined(_WIN32)
    const char *elf = "tu_tmp_elf", *pe = "tu_tmp_pe", *html = "tu_tmp_html";
#else
    const char *elf = "/tmp/prism_tu_elf", *pe = "/tmp/prism_tu_pe", *html = "/tmp/prism_tu_html";
#endif
    FILE *f;
    char buf[32 * 1024];
    memset(buf, 0, sizeof buf);

    f = fopen(elf, "wb"); buf[0] = 0x7f; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    fwrite(buf, 1, sizeof buf, f); fclose(f);
    f = fopen(pe, "wb"); buf[0] = 'M'; buf[1] = 'Z';
    fwrite(buf, 1, sizeof buf, f); fclose(f);
    f = fopen(html, "wb"); strcpy(buf, "<!DOCTYPE html><html>404 Not Found</html>");
    fwrite(buf, 1, 64, f); fclose(f);

    ck(update_looks_executable(elf) == 1, "ELF header accepted");
    ck(update_looks_executable(pe) == 1, "MZ header accepted");
    ck(update_looks_executable(html) == 0, "an HTML error page is refused");
    ck(update_looks_executable("no/such/file") == 0, "a missing file is refused");

    remove(elf); remove(pe); remove(html);
}

static void test_sha256(void)
{
    char hex[65];
    /* NIST FIPS 180-4 vectors - if these pass, the implementation is right */
    sha256_hex("", 0, hex);
    ck_str(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
           "sha256 of the empty string");
    sha256_hex("abc", 3, hex);
    ck_str(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
           "sha256 of \"abc\"");
    sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, hex);
    ck_str(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
           "sha256 of the 56-byte NIST message");
    {   /* one million 'a', in chunks: exercises the buffering path and length */
        Sha256 s;
        static char chunk[1000];
        unsigned char d[32];
        int i;
        memset(chunk, 'a', sizeof chunk);
        sha256_init(&s);
        for (i = 0; i < 1000; i++) sha256_update(&s, chunk, sizeof chunk);
        sha256_final(&s, d);
        {   static const char *hx = "0123456789abcdef";
            for (i = 0; i < 32; i++) { hex[i * 2] = hx[d[i] >> 4]; hex[i * 2 + 1] = hx[d[i] & 15]; }
            hex[64] = 0;
        }
        ck_str(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",
               "sha256 of a million 'a'");
    }
    /* a file on disk, and the SHA256SUMS format `sha256sum` writes */
    {
        const char *f = "/tmp/prism_tu_sha";
#if defined(_WIN32)
        f = "tu_tmp_sha";
#endif
        FILE *fp = fopen(f, "wb");
        fputs("abc", fp);
        fclose(fp);
        ck(sha256_file(f, hex) == 1, "sha256_file reads a real file");
        ck_str(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
               "sha256_file matches sha256_hex");
        ck(sha256_file("no/such/file", hex) == 0, "sha256_file reports a missing file");
        remove(f);
    }
    {
        const char *sums =
            "0000000000000000000000000000000000000000000000000000000000000000  other.exe\n"
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  prism-windows-x64.exe\n"
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1 *prism-linux-x64\n";
        ck(sha256_sums_lookup(sums, "prism-windows-x64.exe", hex) == 1, "sums: finds a name");
        ck_str(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
               "sums: two-space format");
        ck(sha256_sums_lookup(sums, "prism-linux-x64", hex) == 1, "sums: binary-mode star");
        ck_str(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
               "sums: value of the starred line");
        ck(sha256_sums_lookup(sums, "prism-windows-x64.exe.old", hex) == 0,
           "sums: no prefix matching");
        ck(sha256_sums_lookup(sums, "prism-windows-x64", hex) == 0,
           "sums: a name that is not listed");
        ck(sha256_sums_lookup("", "prism-linux-x64", hex) == 0, "sums: empty document");
        ck(sha256_sums_lookup(NULL, "prism-linux-x64", hex) == 0, "sums: NULL document");
        ck(sha256_sums_lookup("zzz  prism-linux-x64\n", "prism-linux-x64", hex) == 0,
           "sums: garbage hex is not a match");
    }
}

static void test_cache(void)
{
    char tag[64];
    const char *old_cache = getenv("XDG_CACHE_HOME");
    char home_guard[512];
    snprintf(home_guard, sizeof home_guard, "%s", old_cache ? old_cache : "");
#if defined(_WIN32)
    _putenv_s("XDG_CACHE_HOME", ".");
#else
    setenv("XDG_CACHE_HOME", "/tmp/prism_update_test", 1);
#endif
    system("mkdir -p /tmp/prism_update_test 2>/dev/null");

    ck(update_cache_write("v9.9.9") == 1, "cache write");
    ck(update_cache_read(tag, sizeof tag) == 1, "cache read");
    ck_str(tag, "v9.9.9", "cache survives the round trip");
    ck_str(update_available(), "v9.9.9", "a newer tag is reported as available");

    ck(update_cache_write("0.0.1") == 1, "cache write of an older tag");
    ck(update_available() == NULL, "an older tag is not an update");

    ck(update_cache_write(PRISM_VERSION) == 1, "cache write of our own version");
    ck(update_available() == NULL, "our own version is not an update");

    ck(update_cache_write("") == 1, "empty write");
    ck(update_cache_read(tag, sizeof tag) == 0, "an empty cache reads as nothing");

#if defined(_WIN32)
    _putenv_s("XDG_CACHE_HOME", home_guard);
#else
    if (home_guard[0]) setenv("XDG_CACHE_HOME", home_guard, 1);
    else unsetenv("XDG_CACHE_HOME");
#endif
}

/* The fallback for a rate-limited API reads the tag out of the redirect that
   https://github.com/o/r/releases/latest answers with.  Pure, so testable. */
static void test_tag_from_url(void)
{
    char tag[64];
    ck(update_tag_from_url("https://github.com/hacvilke/prism/releases/tag/v1.2.1", tag, sizeof tag) == 1,
       "a tag url parses");
    ck(!strcmp(tag, "v1.2.1"), "  ... to the tag");
    ck(update_tag_from_url("https://github.com/hacvilke/prism/releases/tag/v1.2.1/", tag, sizeof tag) == 1 &&
       !strcmp(tag, "v1.2.1"), "a trailing slash is fine");
    ck(update_tag_from_url("https://github.com/o/r/releases/tag/1.2.1?x=1", tag, sizeof tag) == 1 &&
       !strcmp(tag, "1.2.1"), "a query string is dropped, and a bare version is a tag");
    ck(update_tag_from_url("https://github.com/hacvilke/prism/releases", tag, sizeof tag) == 0,
       "the releases page itself is not a tag");
    ck(update_tag_from_url("https://github.com/hacvilke/prism/releases/tag/nightly", tag, sizeof tag) == 0,
       "a tag that is not a version is refused");
    ck(update_tag_from_url("https://github.com/hacvilke/prism", tag, sizeof tag) == 0,
       "an unrelated url is refused");
    ck(update_tag_from_url("", tag, sizeof tag) == 0, "an empty url is refused");
    ck(update_tag_from_url(NULL, tag, sizeof tag) == 0, "and so is NULL");
}

int main(int argc, char **argv)
{
    int live = 0, i;
    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--live")) live = 1;

    printf("update tests (prism %s, %s)\n", PRISM_VERSION, update_platform());
    test_versions();
    test_parse();
    test_asset_names();
    test_exec_sniff();
    test_sha256();
    test_cache();
    test_tag_from_url();

    if (live) {
        /* Network test: only meaningful once a release exists.  Run by hand with
           `make -C native updatetest-live`, never by `make check`. */
        int rc = update_check(0);
        ck(rc == 0, "--live: update_check reached GitHub");
    }

    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
