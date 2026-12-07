/* Host test for the config JSON parser (src/config.c is portable except for
 * the sceIo* calls, which are stubbed here so the parsing logic can be
 * exercised on the PC). Build with MSVC or gcc:
 *
 *   cl /std:c11 /I src /Fe:build\test_config.exe tools\test_config.c src\config.c
 *
 * Checks the cases that actually bite on-device: unknown keys, nesting,
 * escaped quotes in the token, bare IP vs IP:port, bad numbers.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <psp2/io/fcntl.h>
#include "config.h"

/* ---- stubs for the psp2 IO layer -------------------------------------- */

#define FAKE_MAX 8192
static char g_file[FAKE_MAX];
static int g_file_len = 0;
static int g_file_exists = 0;


SceUID sceIoOpen(const char *path, int flags, SceMode mode) {
    (void)flags; (void)mode;
    if (strstr(path, ".tmp")) return 2;      /* write handle */
    return g_file_exists ? 1 : -1;
}
int sceIoClose(SceUID fd) { (void)fd; return 0; }
SceSSize sceIoRead(SceUID fd, void *buf, SceSize n) {
    (void)fd;
    int c = g_file_len < (int)n ? g_file_len : (int)n;
    memcpy(buf, g_file, c);
    return c;
}
SceSSize sceIoWrite(SceUID fd, const void *buf, SceSize n) {
    (void)fd;
    if (n > FAKE_MAX) n = FAKE_MAX;
    memcpy(g_file, buf, n);
    g_file_len = (int)n;
    return n;
}
int sceIoRemove(const char *p) { (void)p; return 0; }
int sceIoRename(const char *a, const char *b) { (void)a; (void)b; g_file_exists = 1; return 0; }
int sceIoMkdir(const char *d, SceMode m) { (void)d; (void)m; return 0; }

/* ---- test helpers ------------------------------------------------------ */

static int g_fail = 0;

static void expect_str(const char *what, const char *got, const char *want) {
    if (strcmp(got, want) != 0) {
        printf("  FAIL %-22s got=\"%s\" want=\"%s\"\n", what, got, want);
        g_fail = 1;
    } else {
        printf("  ok   %-22s \"%s\"\n", what, got);
    }
}
static void expect_int(const char *what, int got, int want) {
    if (got != want) {
        printf("  FAIL %-22s got=%d want=%d\n", what, got, want);
        g_fail = 1;
    } else {
        printf("  ok   %-22s %d\n", what, got);
    }
}

static void load_text(const char *json, int exists) {
    g_file_len = (int)strlen(json);
    memcpy(g_file, json, g_file_len);
    g_file_exists = exists;
}

int main(void) {
    YmConfig c;
    char url[192];

    printf("[1] no file -> defaults kept, load returns 0\n");
    load_text("", 0);
    expect_int("return", ym_config_load(&c), 0);
    expect_str("default server", c.server, "192.168.1.100:8080");
    expect_str("default token", c.token, "");
    expect_int("default quality", c.quality, YM_QUALITY_HIGH);
    expect_int("default tab", c.last_tab, 0);

    printf("[2] full doc with unknown + nested keys\n");
    load_text("{\n"
              "  \"server\": \"10.0.0.5:9000\",\n"
              "  \"token\": \"abc\\\"def\",\n"
              "  \"quality\": 1,\n"
              "  \"last_tab\": 3,\n"
              "  \"future\": {\"nested\": [1,2,{\"deep\":\"x\"}]},\n"
              "  \"extra\": \"ignored\"\n"
              "}\n", 1);
    expect_int("return", ym_config_load(&c), 1);
    expect_str("server", c.server, "10.0.0.5:9000");
    expect_str("token", c.token, "abc\"def");
    expect_int("quality", c.quality, 1);
    expect_int("last_tab", c.last_tab, 3);

    printf("[3] out-of-range values get clamped\n");
    load_text("{\"server\":\"h\",\"quality\":9,\"last_tab\":-4}", 1);
    ym_config_load(&c);
    expect_int("quality clamped", c.quality, YM_QUALITY_HIGH);
    expect_int("tab clamped", c.last_tab, 0);

    printf("[4] truncated JSON must not crash or hang\n");
    load_text("{\"server\": \"1.2.3.4\", \"quality\":", 1);
    ym_config_load(&c);
    expect_str("server survives", c.server, "1.2.3.4");

    printf("[5] base_url normalisation\n");
    strcpy(c.server, "192.168.1.7");
    ym_config_base_url(&c, url, sizeof(url));
    expect_str("bare ip", url, "http://192.168.1.7:8080");
    strcpy(c.server, "192.168.1.7:9000");
    ym_config_base_url(&c, url, sizeof(url));
    expect_str("ip:port", url, "http://192.168.1.7:9000");
    strcpy(c.server, "http://myhost:8080");
    ym_config_base_url(&c, url, sizeof(url));
    expect_str("already schemed", url, "http://myhost:8080");

    printf("[6] save -> load round trip\n");
    strcpy(c.server, "172.16.0.9:8080");
    strcpy(c.token, "tok en");
    c.quality = YM_QUALITY_LOW;
    c.last_tab = 2;
    expect_int("save rc", ym_config_save(&c), 0);
    printf("  saved bytes: %d\n", g_file_len);
    YmConfig back;
    expect_int("reload rc", ym_config_load(&back), 1);
    expect_str("server", back.server, "172.16.0.9:8080");
    expect_str("token", back.token, "tok en");
    expect_int("quality", back.quality, YM_QUALITY_LOW);
    expect_int("tab", back.last_tab, 2);

    printf(g_fail ? "\nRESULT: FAIL\n" : "\nRESULT: PASS\n");
    return g_fail;
}
