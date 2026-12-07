#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/threadmgr.h>

#include "search.h"
#include "render.h"
#include "net.h"
#include "json.h"
#include "cover.h"
#include "downloads.h"
#include "ym_api.h"

static const char *CHIPS[4]      = { "Треки", "Исполнители", "Альбомы", "Плейлисты" };
static const char *CHIP_TYPES[4] = { "track", "artist", "album", "playlist" };

static char g_body[48 * 1024];
static char g_url[512];
static char g_sdet_url[320];

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    strncpy(dst, src ? src : "", cap - 1);
    dst[cap - 1] = '\0';
}

static void url_encode(const char *in, char *out, size_t cap) {
    static const char HEX[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *in && o + 4 < cap; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%'; out[o++] = HEX[c >> 4]; out[o++] = HEX[c & 15];
        }
    }
    out[o] = '\0';
}

int ym_parse_tracks_json(const char *json, YmTrack *out, int max_n) {
    static char scr[1024];
    int n = 0;
    const char *p = json;
    JsVal root, arr, el, v;
    if (js_parse(&p, &root, scr, sizeof(scr)) != 0 || root.type != JS_OBJECT) return 0;
    if (!js_object_get(&root, "tracks", &arr, scr, sizeof(scr)) || arr.type != JS_ARRAY) return 0;

    const char *cur = arr.start;
    while (n < max_n && js_array_next(&cur, &arr, &el, scr, sizeof(scr))) {
        if (el.type != JS_OBJECT) continue;
        YmTrack *t = &out[n];
        memset(t, 0, sizeof(*t));
        t->avail = 1;
        if (js_object_get(&el, "id", &v, scr, sizeof(scr))) {
            if (v.type == JS_STRING) copy_str(t->id, sizeof(t->id), v.str);
            else if (v.type == JS_NUMBER) snprintf(t->id, sizeof(t->id), "%.0f", v.num);
        }
        if (js_object_get(&el, "title", &v, scr, sizeof(scr)) && v.type == JS_STRING)
            copy_str(t->title, sizeof(t->title), v.str);
        if (js_object_get(&el, "artist", &v, scr, sizeof(scr)) && v.type == JS_STRING)
            copy_str(t->artist, sizeof(t->artist), v.str);
        if (js_object_get(&el, "album", &v, scr, sizeof(scr)) && v.type == JS_STRING)
            copy_str(t->album, sizeof(t->album), v.str);
        if (js_object_get(&el, "duration_ms", &v, scr, sizeof(scr)) && v.type == JS_NUMBER)
            t->dur_ms = (int)v.num;
        if (js_object_get(&el, "available", &v, scr, sizeof(scr)) && v.type == JS_BOOL)
            t->avail = v.boolean;
        if (t->id[0]) n++;
    }
    return n;
}

static int parse_items_json(const char *json, YmSearchItem *out, int max_n) {
    static char scr[1024];
    int n = 0; const char *p = json; JsVal root, arr, el, v;
    if (js_parse(&p, &root, scr, sizeof(scr)) != 0 || root.type != JS_OBJECT) return 0;
    if (!js_object_get(&root, "items", &arr, scr, sizeof(scr)) || arr.type != JS_ARRAY) return 0;
    const char *cur = arr.start;
    while (n < max_n && js_array_next(&cur, &arr, &el, scr, sizeof(scr))) {
        if (el.type != JS_OBJECT) continue;
        YmSearchItem *it = &out[n]; memset(it, 0, sizeof(*it));
        if (js_object_get(&el, "id", &v, scr, sizeof(scr)) && v.type == JS_STRING) copy_str(it->id, sizeof(it->id), v.str);
        if (js_object_get(&el, "uid", &v, scr, sizeof(scr)) && v.type == JS_STRING) copy_str(it->uid, sizeof(it->uid), v.str);
        if (js_object_get(&el, "kind", &v, scr, sizeof(scr)) && v.type == JS_STRING) copy_str(it->kind, sizeof(it->kind), v.str);
        if (js_object_get(&el, "title", &v, scr, sizeof(scr)) && v.type == JS_STRING) copy_str(it->title, sizeof(it->title), v.str);
        if (js_object_get(&el, "artist", &v, scr, sizeof(scr)) && v.type == JS_STRING) copy_str(it->artist, sizeof(it->artist), v.str);
        if (js_object_get(&el, "track_count", &v, scr, sizeof(scr)) && v.type == JS_NUMBER) it->track_count = (int)v.num;
        if (it->id[0]) n++;
    }
    return n;
}

static int g_sdet_kind = 0;
static char g_sdet_a[40], g_sdet_b[24];

static int search_thread(unsigned int args, void *arg) {
    (void)args;
    YmSearch *s = *(YmSearch **)arg;
    int chip = s->chip & 3;
    int n = (chip == 0)
            ? ym_api_search_tracks(s->query, s->tr, YM_MAX_RESULTS)
            : ym_api_search_items(s->query, CHIP_TYPES[chip], s->items, YM_MAX_RESULTS);
    if (n < 0) {
        copy_str(s->err, sizeof(s->err), ym_api_has_token() ? "Ошибка поиска (нет сети)" : "Не авторизован (Настройки)");
        s->state = YM_SS_ERROR;
        sceKernelExitDeleteThread(0);
        return 0;
    }
    if (chip == 0) { s->count = n; s->item_count = 0; }
    else           { s->item_count = n; s->count = 0; }
    s->sel = n > 0 ? 0 : -1;
    s->scroll = 0;
    s->state = n ? YM_SS_OK : YM_SS_EMPTY;
    ym_logf("search: %d results type=%s", n, CHIP_TYPES[chip]);
    sceKernelExitDeleteThread(0);
    return 0;
}

static int sdetail_thread(unsigned int args, void *arg) {
    (void)args; YmSearch *s = *(YmSearch **)arg;
    int n = -1;
    if (g_sdet_kind == 1)      n = ym_api_artist_tracks(g_sdet_a, s->detail_tr, YM_MAX_RESULTS);
    else if (g_sdet_kind == 2) n = ym_api_album_tracks(g_sdet_a, s->detail_tr, YM_MAX_RESULTS);
    else                       n = ym_api_playlist_tracks(g_sdet_a, g_sdet_b, s->detail_tr, YM_MAX_RESULTS);
    if (n >= 0) {
        s->detail_count = n; s->detail_sel = 0; s->detail_scroll = 0;
        s->detail_state = n ? YM_SS_OK : YM_SS_EMPTY;
    } else s->detail_state = YM_SS_ERROR;
    sceKernelExitDeleteThread(0);
    return 0;
}

static void open_search_item(YmSearch *s, int idx) {
    if (idx < 0 || idx >= s->item_count) return;
    const YmSearchItem *it = &s->items[idx];
    s->in_detail = 1;
    s->detail_chip = s->chip;
    copy_str(s->detail_title, sizeof(s->detail_title), it->title);
    copy_str(s->detail_artist, sizeof(s->detail_artist), it->artist);
    copy_str(s->detail_cover_id, sizeof(s->detail_cover_id), it->id);
    s->detail_count = 0; s->detail_sel = 0; s->detail_scroll = 0;
    s->detail_state = YM_SS_LOADING;
    g_sdet_kind = s->chip;
    if (s->chip == 3) { copy_str(g_sdet_a, sizeof(g_sdet_a), it->uid); copy_str(g_sdet_b, sizeof(g_sdet_b), it->kind); }
    else              { copy_str(g_sdet_a, sizeof(g_sdet_a), it->id);  g_sdet_b[0] = '\0'; }
    SceUID t = sceKernelCreateThread("ym_sdet", sdetail_thread, 0x10000100, 0x80000, 0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, sizeof(YmSearch *), &s);
    else s->detail_state = YM_SS_ERROR;
}

void ym_search_init(YmSearch *s) {
    memset(s, 0, sizeof(*s));
    s->sel = -1;
}

void ym_search_run(YmSearch *s, const char *base_url, const char *query) {
    if (!query || !query[0]) return;
    if (s->state == YM_SS_LOADING) return;
    copy_str(s->query, sizeof(s->query), query);
    copy_str(s->base, sizeof(s->base), base_url);
    s->in_detail = 0;
    s->state = YM_SS_LOADING;
    s->count = 0; s->item_count = 0;
    s->sel = -1;
    SceUID t = sceKernelCreateThread("ym_search", search_thread, 0x10000100, 0x80000, 0, 0, NULL);
    if (t < 0) {
        copy_str(s->err, sizeof(s->err), "Не удалось запустить поток");
        s->state = YM_SS_ERROR;
        return;
    }
    sceKernelStartThread(t, sizeof(YmSearch *), &s);
}

static void switch_chip(YmSearch *s, int chip) {
    if (chip == s->chip) return;
    s->chip = chip & 3;
    s->in_detail = 0;
    if (s->query[0] && s->base[0]) ym_search_run(s, s->base, s->query);
}

int ym_search_input(YmSearch *s, unsigned int pressed, unsigned int *consumed, int *handled_o) {
    if (handled_o) *handled_o = 0;
    *consumed = SCE_CTRL_UP | SCE_CTRL_DOWN | SCE_CTRL_LEFT | SCE_CTRL_RIGHT |
                SCE_CTRL_CROSS | SCE_CTRL_TRIANGLE;

    if (s->in_detail) {
        if (pressed & SCE_CTRL_CIRCLE) { s->in_detail = 0; if (handled_o) *handled_o = 1; return YM_SI_NONE; }
        if ((s->detail_chip == 2 || s->detail_chip == 3) && (pressed & SCE_CTRL_TRIANGLE) &&
            s->detail_state == YM_SS_OK && s->detail_count > 0)
            return YM_SI_DL_ALBUM;
        int dn = s->detail_count;
        if (dn > 0 && s->detail_state == YM_SS_OK) {
            if ((pressed & SCE_CTRL_DOWN) && s->detail_sel < dn - 1) s->detail_sel++;
            if ((pressed & SCE_CTRL_UP) && s->detail_sel > 0) s->detail_sel--;
            if (s->detail_sel < s->detail_scroll) s->detail_scroll = s->detail_sel;
            if (s->detail_sel >= s->detail_scroll + 5) s->detail_scroll = s->detail_sel - 4;
            if (pressed & SCE_CTRL_CROSS) {
                s->out_list = s->detail_tr; s->out_count = dn; s->out_idx = s->detail_sel;
                return YM_SI_PLAY;
            }
        }
        return YM_SI_NONE;
    }

    if (pressed & SCE_CTRL_LEFT)  switch_chip(s, (s->chip + 3) % 4);
    if (pressed & SCE_CTRL_RIGHT) switch_chip(s, (s->chip + 1) % 4);
    if (pressed & SCE_CTRL_TRIANGLE) return YM_SI_OPEN_IME;

    int n = (s->chip == 0) ? s->count : s->item_count;
    if (n > 0 && s->state == YM_SS_OK) {
        if ((pressed & SCE_CTRL_DOWN) && s->sel < n - 1) s->sel++;
        if ((pressed & SCE_CTRL_UP) && s->sel > -1) s->sel--;
        if (s->sel >= 0) {
            if (s->sel < s->scroll) s->scroll = s->sel;
            if (s->sel >= s->scroll + 4) s->scroll = s->sel - 3;
        }
    }

    if (pressed & SCE_CTRL_CROSS) {
        if (s->sel >= 0 && s->sel < n && s->state == YM_SS_OK) {
            if (s->chip == 0) {
                if (s->tr[s->sel].avail) {
                    s->out_list = s->tr; s->out_count = s->count; s->out_idx = s->sel;
                    return YM_SI_PLAY;
                }
            } else {
                open_search_item(s, s->sel);
            }
        } else if (s->state != YM_SS_LOADING) {
            return YM_SI_OPEN_IME;
        }
    }
    return YM_SI_NONE;
}

int ym_search_touch(YmSearch *s, int x, int y) {
    if (s->in_detail) {
        if (s->detail_chip == 2 || s->detail_chip == 3) {
            if (y >= 96 && y <= 156 && x >= 740 && x <= 904 && s->detail_state == YM_SS_OK && s->detail_count > 0)
                return YM_SI_DL_ALBUM;
            if (y >= 192 && y < MINIPLAYER_Y && s->detail_state == YM_SS_OK) {
                int idx = s->detail_scroll + (y - 192) / 50;
                if (idx >= 0 && idx < s->detail_count) {
                    s->detail_sel = idx;
                    s->out_list = s->detail_tr; s->out_count = s->detail_count; s->out_idx = idx;
                    return YM_SI_PLAY;
                }
            }
            return YM_SI_NONE;
        }
        if (y >= 80 && y <= 122 && x >= SCREEN_W - 180) { s->in_detail = 0; return YM_SI_NONE; }
        if (y >= 132 && y < MINIPLAYER_Y && s->detail_state == YM_SS_OK) {
            int idx = s->detail_scroll + (y - 132) / 56;
            if (idx >= 0 && idx < s->detail_count) {
                s->detail_sel = idx;
                s->out_list = s->detail_tr; s->out_count = s->detail_count; s->out_idx = idx;
                return YM_SI_PLAY;
            }
        }
        return YM_SI_NONE;
    }
    if (y >= 88 && y <= 140 && x >= PAGE_PAD_X && x <= SCREEN_W - PAGE_PAD_X) {
        s->sel = -1; return YM_SI_OPEN_IME;
    }
    if (y >= 156 && y <= 196) {
        int cx = PAGE_PAD_X;
        for (int i = 0; i < 4; i++) {
            int cw = r_text_w(15, 1, CHIPS[i]) + 36;
            if (x >= cx && x <= cx + cw) { switch_chip(s, i); return YM_SI_NONE; }
            cx += cw + 8;
        }
    }
    int n = (s->chip == 0) ? s->count : s->item_count;
    if (s->state == YM_SS_OK && n > 0 && y >= 212 && y < MINIPLAYER_Y &&
        x >= PAGE_PAD_X && x <= SCREEN_W - PAGE_PAD_X) {
        int idx = s->scroll + (y - 212) / 56;
        if (idx >= 0 && idx < n) {
            s->sel = idx;
            if (s->chip == 0) {
                if (s->tr[idx].avail) {
                    s->out_list = s->tr; s->out_count = s->count; s->out_idx = idx;
                    return YM_SI_PLAY;
                }
            } else {
                open_search_item(s, idx);
            }
        }
    }
    return YM_SI_NONE;
}

void ym_search_scroll(YmSearch *s, int delta) {
    if (s->in_detail) {
        if (s->detail_state != YM_SS_OK || s->detail_count <= 0) return;
        int max_sc = s->detail_count > 5 ? s->detail_count - 5 : 0;
        s->detail_scroll += delta;
        if (s->detail_scroll < 0) s->detail_scroll = 0;
        if (s->detail_scroll > max_sc) s->detail_scroll = max_sc;
        if (s->detail_sel < s->detail_scroll) s->detail_sel = s->detail_scroll;
        if (s->detail_sel >= s->detail_scroll + 5) s->detail_sel = s->detail_scroll + 4;
        return;
    }
    int n = (s->chip == 0) ? s->count : s->item_count;
    if (s->state != YM_SS_OK || n <= 0) return;
    int max_sc = n > 4 ? n - 4 : 0;
    s->scroll += delta;
    if (s->scroll < 0) s->scroll = 0;
    if (s->scroll > max_sc) s->scroll = max_sc;
    if (s->sel < s->scroll) s->sel = s->scroll;
    if (s->sel >= s->scroll + 4) s->sel = s->scroll + 3;
    if (s->sel >= n) s->sel = n - 1;
}

static void fmt_dur(int ms, char *out, size_t cap) {
    if (ms <= 0) { snprintf(out, cap, "--:--"); return; }
    int sec = ms / 1000;
    snprintf(out, cap, "%d:%02d", sec / 60, sec % 60);
}

void ym_search_draw(const YmSearch *s) {
    const int x = PAGE_PAD_X;
    const int w = SCREEN_W - PAGE_PAD_X * 2;  /* 832 */
    int y = CONTENT_Y + 24;                   /* 88 */

    if (s->in_detail) {
        if (s->detail_chip == 2 || s->detail_chip == 3) {
            /* Album / Playlist header: cover 96x96 + title + artist + "Скачать" pill button */
            ym_cover_draw_scaled(s->detail_cover_id, (float)x, 78.0f, 96.0f, 220, 1.0f);
            char acut[128], arcut[128], meta[64];
            r_text_fit(s->detail_title, 540, 20, 1, acut, sizeof(acut));
            r_text_fit(s->detail_artist, 540, 16, 0, arcut, sizeof(arcut));
            r_text_px(x + 114, 86, 20, 1, COL_TEXT, acut);
            r_text_px(x + 114, 118, 16, 0, COL_TEXT_DIM, arcut);
            if (s->detail_state == YM_SS_OK)
                snprintf(meta, sizeof(meta), "%d треков", s->detail_count);
            else
                meta[0] = '\0';
            if (meta[0]) r_text_px(x + 114, 148, 14, 0, COL_TEXT_DIM, meta);

            char dbtn[32];
            if (ym_dl_busy()) {
                int dd = 0, dt = 0; ym_dl_progress(&dd, &dt);
                snprintf(dbtn, sizeof(dbtn), "%d/%d...", dd, dt);
            } else {
                snprintf(dbtn, sizeof(dbtn), "Скачать");
            }
            r_pill(x + w - 144, 104, 144, 42, 21, COL_INVERSE_BG);
            r_text_px_center(x + w - 72, 116, 15, 1, COL_INVERSE_TEXT, dbtn);
            r_hline(x, 184, w, COL_DIVIDER);

            if (s->detail_state == YM_SS_LOADING) {
                r_text_px_center(SCREEN_W / 2, 270, 18, 1, COL_TEXT, "Загрузка треков...");
                return;
            }
            if (s->detail_count <= 0) {
                r_text_px_center(SCREEN_W / 2, 270, 16, 0, COL_TEXT_DIM, "Нет треков");
                return;
            }
            r_clip_begin(0, 192, SCREEN_W, MINIPLAYER_Y - 192);
            for (int i = 0; i < 5; i++) {
                int idx = s->detail_scroll + i; if (idx >= s->detail_count) break;
                const YmTrack *t = &s->detail_tr[idx];
                int ry = 192 + i * 50, act = (idx == s->detail_sel);
                if (act) { r_pill(x, ry + 2, w, 46, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 10, 3, 30, 2, COL_TEXT); }
                char num[12], tcut[128], dur[16];
                snprintf(num, sizeof(num), "%d", idx + 1);
                r_text_px_right(x + 38, ry + 16, 15, 1, act ? COL_TEXT : COL_TEXT_DIM, num);
                r_text_fit(t->title, w - 140, 16, 1, tcut, sizeof(tcut));
                r_text_px(x + 54, ry + 15, 16, 1, t->avail ? COL_TEXT : COL_TEXT_DIM, tcut);
                fmt_dur(t->dur_ms, dur, sizeof(dur));
                r_text_px_right(x + w - 16, ry + 16, 14, 0, COL_TEXT_DIM, dur);
                if (!act) r_hline(x, ry + 49, w, COL_DIVIDER);
            }
            r_clip_end();
            return;
        }
        r_text_px(x, CONTENT_Y + 20, 20, 1, COL_TEXT, s->detail_title);
        if (s->detail_state == YM_SS_LOADING) {
            r_text_px_center(SCREEN_W / 2, CONTENT_Y + 150, 18, 1, COL_TEXT, "Загрузка треков...");
            return;
        }
        if (s->detail_count <= 0) {
            r_text_px_center(SCREEN_W / 2, CONTENT_Y + 150, 16, 0, COL_TEXT_DIM, "Нет треков");
            return;
        }
        r_clip_begin(0, 132, SCREEN_W, MINIPLAYER_Y - 132);
        for (int i = 0; i < 5; i++) {
            int idx = s->detail_scroll + i; if (idx >= s->detail_count) break;
            const YmTrack *t = &s->detail_tr[idx];
            int ry = 132 + i * 56, act = (idx == s->detail_sel);
            if (act) { r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT); }
            ym_cover_draw(t->id, x + 8, ry + 6, 44);
            char tcut[128], acut[128], dur[16];
            r_text_fit(t->title,  w - 190, 16, 1, tcut, sizeof(tcut));
            r_text_fit(t->artist, w - 190, 14, 0, acut, sizeof(acut));
            r_text_px(x + 68, ry + 10, 16, 1, COL_TEXT, tcut);
            r_text_px(x + 68, ry + 31, 14, 0, COL_TEXT_DIM, acut);
            fmt_dur(t->dur_ms, dur, sizeof(dur));
            r_text_px_right(x + w - 16, ry + 20, 14, 0, COL_TEXT_DIM, dur);
            if (!act) r_hline(x, ry + 55, w, COL_DIVIDER);
        }
        r_clip_end();
        return;
    }

    /* Search pill */
    int bar_foc = (s->sel < 0);
    r_pill_outline(x, y, w, 52, 26, COL_PANEL, bar_foc ? COL_TEXT : COL_CHIP_BORDER);
    r_icon_search((float)(x + 20), (float)(y + 15), 22.0f, bar_foc ? COL_TEXT : COL_TEXT_DIM);
    if (s->query[0]) {
        char qcut[128];
        r_text_fit(s->query, w - 76, 18, 0, qcut, sizeof(qcut));
        r_text_px(x + 54, y + 16, 18, 0, COL_TEXT, qcut);
    } else {
        r_text_px(x + 54, y + 16, 18, 0, COL_TEXT_DIM, "Трек, исполнитель, альбом");
    }
    y += 52 + 16;   /* 156 */

    /* Filter chips */
    int cx = x;
    for (int i = 0; i < 4; i++) {
        int cw = r_text_w(15, 1, CHIPS[i]) + 36;
        if (i == s->chip) {
            r_pill(cx, y, cw, 40, 20, COL_INVERSE_BG);
            r_text_px(cx + 18, y + 12, 15, 1, COL_INVERSE_TEXT, CHIPS[i]);
        } else {
            r_pill_outline(cx, y, cw, 40, 20, COL_BG, COL_CHIP_BORDER);
            r_text_px(cx + 18, y + 12, 15, 1, COL_TEXT_DIM, CHIPS[i]);
        }
        cx += cw + 8;
    }
    y += 40 + 16;   /* 212 */

    if (s->state == YM_SS_LOADING) { r_text_px_center(SCREEN_W / 2, y + 80, 18, 1, COL_TEXT, "Поиск..."); return; }
    if (s->state == YM_SS_ERROR)   { r_text_px_center(SCREEN_W / 2, y + 66, 18, 1, COL_TEXT, "Ошибка поиска"); r_text_px_center(SCREEN_W / 2, y + 98, 14, 0, COL_TEXT_DIM, s->err); return; }
    if (s->state == YM_SS_EMPTY)   { r_text_px_center(SCREEN_W / 2, y + 76, 18, 1, COL_TEXT, "Ничего не найдено"); return; }
    if (s->state != YM_SS_OK)      { r_text_px_center(SCREEN_W / 2, y + 76, 16, 0, COL_TEXT_DIM, "Нажмите X или коснитесь строки поиска, чтобы открыть клавиатуру"); return; }

    r_clip_begin(0, y, SCREEN_W, MINIPLAYER_Y - y);
    if (s->chip == 0) {
        for (int i = 0; i < 4; i++) {
            int idx = s->scroll + i; if (idx >= s->count) break;
            const YmTrack *t = &s->tr[idx];
            int ry = y + i * 56, act = (idx == s->sel);
            if (act) { r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT); }
            ym_cover_draw(t->id, x + 8, ry + 6, 44);
            char tcut[128], acut[128], dur[16];
            r_text_fit(t->title,  w - 190, 16, 1, tcut, sizeof(tcut));
            r_text_fit(t->artist, w - 190, 14, 0, acut, sizeof(acut));
            r_text_px(x + 68, ry + 10, 16, 1, t->avail ? COL_TEXT : COL_TEXT_DIM, tcut);
            r_text_px(x + 68, ry + 31, 14, 0, COL_TEXT_DIM, acut);
            fmt_dur(t->dur_ms, dur, sizeof(dur));
            r_text_px_right(x + w - 58, ry + 20, 14, 0, COL_TEXT_DIM, t->avail ? dur : "--:--");
            r_icon_more((float)(x + w - 28), (float)(ry + 28), COL_TEXT_DIM);
            if (!act) r_hline(x, ry + 55, w, COL_DIVIDER);
        }
    } else {
        for (int i = 0; i < 4; i++) {
            int idx = s->scroll + i; if (idx >= s->item_count) break;
            const YmSearchItem *it = &s->items[idx];
            int ry = y + i * 56, act = (idx == s->sel);
            if (act) { r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT); }
            ym_cover_draw(it->id, x + 8, ry + 6, 44);
            char tcut[128], sub[128];
            r_text_fit(it->title, w - 160, 16, 1, tcut, sizeof(tcut));
            if (it->track_count > 0) snprintf(sub, sizeof(sub), "%s · %d треков", it->artist, it->track_count);
            else snprintf(sub, sizeof(sub), "%s", it->artist);
            r_text_px(x + 68, ry + 10, 16, 1, COL_TEXT, tcut);
            r_text_px(x + 68, ry + 31, 14, 0, COL_TEXT_DIM, sub);
            r_icon_chevron((float)(x + w - 16), (float)(ry + 28), 18.0f, COL_TEXT_DIM);
            if (!act) r_hline(x, ry + 55, w, COL_DIVIDER);
        }
    }
    r_clip_end();
}
