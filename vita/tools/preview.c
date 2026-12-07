/* Host preview harness: drives the real src/render.c + src/ui.c off-console.
 *
 * It fills an YmApp by hand (as if the config had been loaded and a health
 * probe had run), draws every tab into a plain uint32 framebuffer, and dumps
 * each frame as raw RGBA so tools/preview.py can turn it into a PNG.
 *
 * Portable on purpose: render.c/ui.c include no psp2 headers, so this compiles
 * with any host C compiler. It proves the drawing code, NOT the Vita port.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "render.h"
#include "ui.h"

static uint32_t g_fb[SCREEN_W * SCREEN_H];

static void write_raw(const char *path) {
    /* The console framebuffer is a8b8g8r8 = RGB(A) byte order little-endian,
     * so bytes of our 0xAABBGGRR words already land in R,G,B,A order. */
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    unsigned char *p = (unsigned char *)g_fb;
    fwrite(p, 4, SCREEN_W * SCREEN_H, f);
    fclose(f);
}

static void render_tab(YmApp *app, int tab, int net_state, const char *out) {
    app->tab = tab;
    app->net_state = net_state;
    r_init(g_fb, SCREEN_W);
    ui_draw(app);
    write_raw(out);
    printf("wrote %s\n", out);
}

int main(int argc, char **argv) {
    const char *outdir = argc > 1 ? argv[1] : "build";

    YmApp app;
    memset(&app, 0, sizeof(app));
    strcpy(app.cfg.server, "192.168.1.100:8080");
    app.cfg.quality = YM_QUALITY_HIGH;
    strcpy(app.base_url, "http://192.168.1.100:8080");
    strcpy(app.input_line, "R1");
    ui_init(&app);

    char path[512];

    snprintf(path, sizeof(path), "%s/preview_1_home.raw", outdir);
    render_tab(&app, YM_TAB_HOME, YM_NET_PENDING, path);

    snprintf(path, sizeof(path), "%s/preview_2_home_online.raw", outdir);
    app.health_code = 200;
    app.health_len = 32;
    strcpy(app.health_body, "{\"status\":\"ok\",\"api\":2}");
    strcpy(app.input_line, "X");
    render_tab(&app, YM_TAB_HOME, YM_NET_OK, path);

    strcpy(app.input_line, "R1");
    snprintf(path, sizeof(path), "%s/preview_3_search.raw", outdir);
    render_tab(&app, YM_TAB_SEARCH, YM_NET_OK, path);

    strcpy(app.input_line, "R1");
    snprintf(path, sizeof(path), "%s/preview_4_library.raw", outdir);
    render_tab(&app, YM_TAB_LIBRARY, YM_NET_OK, path);

    strcpy(app.input_line, "R1");
    strcpy(app.health_body, "нет ответа");
    snprintf(path, sizeof(path), "%s/preview_5_settings.raw", outdir);
    render_tab(&app, YM_TAB_SETTINGS, YM_NET_FAIL, path);

    return 0;
}
