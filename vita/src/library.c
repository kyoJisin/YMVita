#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/ctrl.h>
#include <psp2/kernel/threadmgr.h>

#include "library.h"
#include "downloads.h"
#include "render.h"
#include "cover.h"
#include "ym_api.h"

static const char *LIB_TABS[4] = { "Мне нравится", "Плейлисты", "Альбомы", "Скачанное" };

static int g_ldet_is_pl = 0;
static char g_ldet_a[40], g_ldet_b[24];

static void cstr(char *dst, size_t cap, const char *src) {
    if (!cap) return;
    strncpy(dst, src ? src : "", cap - 1);
    dst[cap - 1] = '\0';
}

static void spawn_lib(const char *name, SceKernelThreadEntry fn, YmLibrary *l) {
    SceUID t = sceKernelCreateThread(name, fn, 0x10000100, 0x80000, 0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, sizeof(YmLibrary *), &l);
}

static int likes_th(unsigned int a, void *arg) {
    (void)a; YmLibrary *l = *(YmLibrary **)arg;
    int n = ym_api_likes(l->likes, YM_MAX_RESULTS);
    if (n >= 0) { l->likes_count = n; l->likes_sel = 0; l->likes_scroll = 0; l->likes_state = n ? YM_SS_OK : YM_SS_EMPTY; }
    else l->likes_state = YM_SS_ERROR;
    sceKernelExitDeleteThread(0); return 0;
}

static int pl_th(unsigned int a, void *arg) {
    (void)a; YmLibrary *l = *(YmLibrary **)arg;
    int n = ym_api_playlists(l->pls, YM_LIB_MAX_ITEMS);
    if (n >= 0) { l->pl_count = n; l->pl_sel = 0; l->pl_scroll = 0; l->pl_state = n ? YM_SS_OK : YM_SS_EMPTY; }
    else l->pl_state = YM_SS_ERROR;
    sceKernelExitDeleteThread(0); return 0;
}

static int al_th(unsigned int a, void *arg) {
    (void)a; YmLibrary *l = *(YmLibrary **)arg;
    int n = ym_api_liked_albums(l->als, YM_LIB_MAX_ITEMS);
    if (n >= 0) { l->al_count = n; l->al_sel = 0; l->al_scroll = 0; l->al_state = n ? YM_SS_OK : YM_SS_EMPTY; }
    else l->al_state = YM_SS_ERROR;
    sceKernelExitDeleteThread(0); return 0;
}

static int detail_th(unsigned int a, void *arg) {
    (void)a; YmLibrary *l = *(YmLibrary **)arg;
    int n = g_ldet_is_pl
            ? ym_api_playlist_tracks(g_ldet_a, g_ldet_b, l->detail_tr, YM_MAX_RESULTS)
            : ym_api_album_tracks(g_ldet_a, l->detail_tr, YM_MAX_RESULTS);
    if (n >= 0) { l->detail_count = n; l->detail_sel = 0; l->detail_scroll = 0; l->detail_state = n ? YM_SS_OK : YM_SS_EMPTY; }
    else l->detail_state = YM_SS_ERROR;
    sceKernelExitDeleteThread(0); return 0;
}

void ym_lib_init(YmLibrary *l) {
    memset(l, 0, sizeof(*l));
}

static void rebuild_dl_view(YmLibrary *l) {
    l->dl_view_count = 0;
    const char *want = (l->in_dl_album && l->dl_album_idx >= 0 && l->dl_album_idx < l->dl_album_count)
                       ? l->dl_albums[l->dl_album_idx] : NULL;
    for (int i = 0; i < l->dl_all_count && l->dl_view_count < YM_MAX_RESULTS; i++) {
        const char *al = l->dl_all[i].album[0] ? l->dl_all[i].album : "Без альбома";
        if (!want || !strcmp(al, want)) {
            l->dl_view[l->dl_view_count++] = l->dl_all[i];
        }
    }
    if (l->dl_sel >= l->dl_view_count) l->dl_sel = l->dl_view_count > 0 ? l->dl_view_count - 1 : 0;
    if (l->dl_scroll > l->dl_sel) l->dl_scroll = l->dl_sel;
}

void ym_lib_refresh_downloads(YmLibrary *l) {
    l->dl_all_count = ym_dl_load(l->dl_all, YM_MAX_RESULTS);
    l->dl_album_count = 0;
    for (int i = 0; i < l->dl_all_count && l->dl_album_count < 20; i++) {
        const char *al = l->dl_all[i].album[0] ? l->dl_all[i].album : "Без альбома";
        int found = -1;
        for (int j = 0; j < l->dl_album_count; j++) {
            if (!strcmp(l->dl_albums[j], al)) { found = j; break; }
        }
        if (found >= 0) {
            l->dl_al_cnt[found]++;
        } else {
            int k = l->dl_album_count++;
            cstr(l->dl_albums[k], 64, al);
            cstr(l->dl_al_artist[k], 96, l->dl_all[i].artist);
            cstr(l->dl_al_cover[k], 24, l->dl_all[i].id);
            l->dl_al_cnt[k] = 1;
        }
    }
    if (l->dl_album_idx >= l->dl_album_count) { l->dl_album_idx = 0; l->in_dl_album = 0; }
    if (l->dl_al_sel >= l->dl_album_count) l->dl_al_sel = l->dl_album_count > 0 ? l->dl_album_count - 1 : 0;
    rebuild_dl_view(l);
}

static void open_dl_album(YmLibrary *l, int idx) {
    if (idx < 0 || idx >= l->dl_album_count) return;
    l->dl_album_idx = idx;
    l->in_dl_album = 1;
    l->dl_sel = 0; l->dl_scroll = 0;
    rebuild_dl_view(l);
}

static int delete_open_dl_album(YmLibrary *l) {
    if (!l->in_dl_album || l->dl_album_idx < 0 || l->dl_album_idx >= l->dl_album_count) return YM_LI_NONE;
    char name[64]; cstr(name, sizeof(name), l->dl_albums[l->dl_album_idx]);
    l->in_dl_album = 0;
    ym_dl_delete_album(name);
    ym_lib_refresh_downloads(l);
    return YM_LI_DEL_ALBUM;
}

void ym_lib_ensure_loaded(YmLibrary *l, const char *base_url) {
    cstr(l->base, sizeof(l->base), base_url);
    if (l->chip == YM_LC_LIKES && l->likes_state == YM_SS_IDLE) {
        l->likes_state = YM_SS_LOADING; spawn_lib("ym_llk", likes_th, l);
    } else if (l->chip == YM_LC_PLAYLISTS && l->pl_state == YM_SS_IDLE) {
        l->pl_state = YM_SS_LOADING; spawn_lib("ym_lpl", pl_th, l);
    } else if (l->chip == YM_LC_ALBUMS && l->al_state == YM_SS_IDLE) {
        l->al_state = YM_SS_LOADING; spawn_lib("ym_lal", al_th, l);
    } else if (l->chip == YM_LC_DOWNLOADS) {
        ym_lib_refresh_downloads(l);
    }
}

static void open_playlist(YmLibrary *l, int idx) {
    if (idx < 0 || idx >= l->pl_count) return;
    l->in_detail = 1;
    cstr(l->detail_title, sizeof(l->detail_title), l->pls[idx].title);
    cstr(l->detail_artist, sizeof(l->detail_artist), l->pls[idx].liked ? "Понравился плейлист" : "Мой плейлист");
    cstr(l->detail_cover_id, sizeof(l->detail_cover_id), l->pls[idx].id);
    l->detail_count = 0; l->detail_sel = 0; l->detail_scroll = 0;
    l->detail_state = YM_SS_LOADING;
    g_ldet_is_pl = 1; cstr(g_ldet_a, sizeof(g_ldet_a), l->pls[idx].uid); cstr(g_ldet_b, sizeof(g_ldet_b), l->pls[idx].kind);
    spawn_lib("ym_ldet", detail_th, l);
}

static void open_album(YmLibrary *l, int idx) {
    if (idx < 0 || idx >= l->al_count) return;
    l->in_detail = 1;
    cstr(l->detail_title, sizeof(l->detail_title), l->als[idx].title);
    cstr(l->detail_artist, sizeof(l->detail_artist), l->als[idx].artist[0] ? l->als[idx].artist : "Альбом");
    cstr(l->detail_cover_id, sizeof(l->detail_cover_id), l->als[idx].id);
    l->detail_count = 0; l->detail_sel = 0; l->detail_scroll = 0;
    l->detail_state = YM_SS_LOADING;
    g_ldet_is_pl = 0; cstr(g_ldet_a, sizeof(g_ldet_a), l->als[idx].id); g_ldet_b[0] = '\0';
    spawn_lib("ym_ldet", detail_th, l);
}

static void step_sel(int *sel, int *scroll, int n, int vis, unsigned int p) {
    if (n <= 0) return;
    if ((p & SCE_CTRL_DOWN) && *sel < n - 1) (*sel)++;
    if ((p & SCE_CTRL_UP) && *sel > 0) (*sel)--;
    if (*sel < *scroll) *scroll = *sel;
    if (*sel >= *scroll + vis) *scroll = *sel - vis + 1;
}

int ym_lib_input(YmLibrary *l, unsigned int pressed, const char *base_url, int *handled_o) {
    if (handled_o) *handled_o = 0;
    cstr(l->base, sizeof(l->base), base_url);

    if (l->in_detail) {
        if (pressed & SCE_CTRL_CIRCLE) { l->in_detail = 0; if (handled_o) *handled_o = 1; return YM_LI_NONE; }
        step_sel(&l->detail_sel, &l->detail_scroll, l->detail_count, 5, pressed);
        if (l->detail_count > 0 && l->detail_state == YM_SS_OK) {
            if (pressed & SCE_CTRL_CROSS) {
                l->out_list = l->detail_tr; l->out_count = l->detail_count; l->out_idx = l->detail_sel;
                return YM_LI_PLAY;
            }
            if (pressed & SCE_CTRL_TRIANGLE) {
                return YM_LI_DL_LIST;
            }
        }
        return YM_LI_NONE;
    }

    if (l->chip == YM_LC_DOWNLOADS && l->in_dl_album) {
        if (pressed & SCE_CTRL_CIRCLE) { l->in_dl_album = 0; rebuild_dl_view(l); if (handled_o) *handled_o = 1; return YM_LI_NONE; }
        if (pressed & SCE_CTRL_TRIANGLE) return delete_open_dl_album(l);
        step_sel(&l->dl_sel, &l->dl_scroll, l->dl_view_count, 5, pressed);
        if ((pressed & SCE_CTRL_CROSS) && l->dl_view_count > 0) {
            l->out_list = l->dl_view; l->out_count = l->dl_view_count; l->out_idx = l->dl_sel;
            return YM_LI_PLAY_FILE;
        }
        return YM_LI_NONE;
    }

    if (pressed & SCE_CTRL_RIGHT) { l->chip = (l->chip + 1) % 4; ym_lib_ensure_loaded(l, base_url); return YM_LI_NONE; }
    if (pressed & SCE_CTRL_LEFT)  { l->chip = (l->chip + 3) % 4; ym_lib_ensure_loaded(l, base_url); return YM_LI_NONE; }

    if (l->chip == YM_LC_LIKES) {
        step_sel(&l->likes_sel, &l->likes_scroll, l->likes_count, 5, pressed);
        if (l->likes_count > 0 && l->likes_state == YM_SS_OK) {
            if (pressed & SCE_CTRL_CROSS) {
                l->out_list = l->likes; l->out_count = l->likes_count; l->out_idx = l->likes_sel;
                return YM_LI_PLAY;
            }
            if (pressed & SCE_CTRL_TRIANGLE) {
                l->out_list = l->likes; l->out_count = l->likes_count; l->out_idx = l->likes_sel;
                return YM_LI_DOWNLOAD;
            }
        }
    } else if (l->chip == YM_LC_PLAYLISTS) {
        step_sel(&l->pl_sel, &l->pl_scroll, l->pl_count, 5, pressed);
        if ((pressed & SCE_CTRL_CROSS) && l->pl_count > 0 && l->pl_state == YM_SS_OK) open_playlist(l, l->pl_sel);
    } else if (l->chip == YM_LC_ALBUMS) {
        step_sel(&l->al_sel, &l->al_scroll, l->al_count, 5, pressed);
        if ((pressed & SCE_CTRL_CROSS) && l->al_count > 0 && l->al_state == YM_SS_OK) open_album(l, l->al_sel);
    } else if (l->chip == YM_LC_DOWNLOADS) {
        if (l->in_dl_album) {
            if (pressed & SCE_CTRL_CIRCLE) { l->in_dl_album = 0; rebuild_dl_view(l); if (handled_o) *handled_o = 1; return YM_LI_NONE; }
            if (pressed & SCE_CTRL_TRIANGLE) return delete_open_dl_album(l);
            step_sel(&l->dl_sel, &l->dl_scroll, l->dl_view_count, 5, pressed);
            if ((pressed & SCE_CTRL_CROSS) && l->dl_view_count > 0) {
                l->out_list = l->dl_view; l->out_count = l->dl_view_count; l->out_idx = l->dl_sel;
                return YM_LI_PLAY_FILE;
            }
            return YM_LI_NONE;
        }
        if (pressed & SCE_CTRL_TRIANGLE) { l->dl_sub = !l->dl_sub; rebuild_dl_view(l); return YM_LI_NONE; }
        if (l->dl_sub == 0) {
            step_sel(&l->dl_sel, &l->dl_scroll, l->dl_view_count, 4, pressed);
            if ((pressed & SCE_CTRL_CROSS) && l->dl_view_count > 0) {
                l->out_list = l->dl_view; l->out_count = l->dl_view_count; l->out_idx = l->dl_sel;
                return YM_LI_PLAY_FILE;
            }
        } else {
            step_sel(&l->dl_al_sel, &l->dl_al_scroll, l->dl_album_count, 4, pressed);
            if ((pressed & SCE_CTRL_CROSS) && l->dl_album_count > 0) open_dl_album(l, l->dl_al_sel);
        }
    }
    return YM_LI_NONE;
}

int ym_lib_touch(YmLibrary *l, int x, int y, const char *base_url) {
    cstr(l->base, sizeof(l->base), base_url);
    if (l->in_detail) {
        if (y >= 96 && y <= 156 && x >= 740 && x <= 904 && l->detail_state == YM_SS_OK && l->detail_count > 0)
            return YM_LI_DL_LIST;
        if (y >= 192 && y < MINIPLAYER_Y && l->detail_state == YM_SS_OK) {
            int idx = l->detail_scroll + (y - 192) / 50;
            if (idx >= 0 && idx < l->detail_count) {
                l->detail_sel = idx;
                l->out_list = l->detail_tr; l->out_count = l->detail_count; l->out_idx = idx;
                return YM_LI_PLAY;
            }
        }
        return YM_LI_NONE;
    }

    if (l->chip == YM_LC_DOWNLOADS && l->in_dl_album) {
        if (y >= 96 && y <= 156 && x >= 740 && x <= 904) return delete_open_dl_album(l);
        if (y >= 192 && y < MINIPLAYER_Y) {
            int idx = l->dl_scroll + (y - 192) / 50;
            if (idx >= 0 && idx < l->dl_view_count) {
                l->dl_sel = idx; l->out_list = l->dl_view; l->out_count = l->dl_view_count; l->out_idx = idx;
                return YM_LI_PLAY_FILE;
            }
        }
        return YM_LI_NONE;
    }

    /* Chips at y = 84..124 */
    if (y >= 84 && y <= 124) {
        int cx = PAGE_PAD_X;
        for (int i = 0; i < 4; i++) {
            int cw = r_text_w(15, 1, LIB_TABS[i]) + 32;
            if (x >= cx && x <= cx + cw) { l->chip = i; ym_lib_ensure_loaded(l, base_url); return YM_LI_NONE; }
            cx += cw + 8;
        }
    }

    if (l->chip == YM_LC_DOWNLOADS && y >= 134 && y <= 170) {
        int w0 = r_text_w(14, 1, "Все треки") + 28;
        int w1 = r_text_w(14, 1, "Альбомы") + 28;
        if (x >= PAGE_PAD_X && x <= PAGE_PAD_X + w0) { l->dl_sub = 0; rebuild_dl_view(l); return YM_LI_NONE; }
        if (x >= PAGE_PAD_X + w0 + 8 && x <= PAGE_PAD_X + w0 + 8 + w1) { l->dl_sub = 1; return YM_LI_NONE; }
    }

    int list_y = (l->chip == YM_LC_DOWNLOADS) ? 180 : 138;
    if (y >= list_y && y < MINIPLAYER_Y && x >= PAGE_PAD_X && x <= SCREEN_W - PAGE_PAD_X) {
        int row = (y - list_y) / 56;
        if (l->chip == YM_LC_LIKES && l->likes_state == YM_SS_OK) {
            int idx = l->likes_scroll + row;
            if (idx >= 0 && idx < l->likes_count) {
                l->likes_sel = idx; l->out_list = l->likes; l->out_count = l->likes_count; l->out_idx = idx;
                return YM_LI_PLAY;
            }
        } else if (l->chip == YM_LC_PLAYLISTS && l->pl_state == YM_SS_OK) {
            int idx = l->pl_scroll + row;
            if (idx >= 0 && idx < l->pl_count) { l->pl_sel = idx; open_playlist(l, idx); }
        } else if (l->chip == YM_LC_ALBUMS && l->al_state == YM_SS_OK) {
            int idx = l->al_scroll + row;
            if (idx >= 0 && idx < l->al_count) { l->al_sel = idx; open_album(l, idx); }
        } else if (l->chip == YM_LC_DOWNLOADS) {
            if (l->dl_sub == 0) {
                int idx = l->dl_scroll + row;
                if (idx >= 0 && idx < l->dl_view_count) {
                    l->dl_sel = idx; l->out_list = l->dl_view; l->out_count = l->dl_view_count; l->out_idx = idx;
                    return YM_LI_PLAY_FILE;
                }
            } else {
                int idx = l->dl_al_scroll + row;
                if (idx >= 0 && idx < l->dl_album_count) { l->dl_al_sel = idx; open_dl_album(l, idx); }
            }
        }
    }
    return YM_LI_NONE;
}

static void scroll_list(int *sel, int *scroll, int n, int vis, int delta) {
    if (n <= 0) return;
    int max_sc = n > vis ? n - vis : 0;
    *scroll += delta;
    if (*scroll < 0) *scroll = 0;
    if (*scroll > max_sc) *scroll = max_sc;
    if (*sel < *scroll) *sel = *scroll;
    if (*sel >= *scroll + vis) *sel = *scroll + vis - 1;
    if (*sel >= n) *sel = n - 1;
}

void ym_lib_scroll(YmLibrary *l, int delta) {
    if (l->in_detail) {
        scroll_list(&l->detail_sel, &l->detail_scroll, l->detail_count, 5, delta);
    } else if (l->chip == YM_LC_LIKES) {
        scroll_list(&l->likes_sel, &l->likes_scroll, l->likes_count, 5, delta);
    } else if (l->chip == YM_LC_PLAYLISTS) {
        scroll_list(&l->pl_sel, &l->pl_scroll, l->pl_count, 5, delta);
    } else if (l->chip == YM_LC_ALBUMS) {
        scroll_list(&l->al_sel, &l->al_scroll, l->al_count, 5, delta);
    } else if (l->in_dl_album) {
        scroll_list(&l->dl_sel, &l->dl_scroll, l->dl_view_count, 5, delta);
    } else if (l->dl_sub == 1) {
        scroll_list(&l->dl_al_sel, &l->dl_al_scroll, l->dl_album_count, 4, delta);
    } else {
        scroll_list(&l->dl_sel, &l->dl_scroll, l->dl_view_count, 4, delta);
    }
}

static void draw_track_rows(const YmTrack *tr, int count, int sel, int scroll, int y0, int vis, int show_dl_hint) {
    const int x = PAGE_PAD_X, w = SCREEN_W - PAGE_PAD_X * 2;
    r_clip_begin(0, y0, SCREEN_W, MINIPLAYER_Y - y0);
    for (int i = 0; i < vis; i++) {
        int idx = scroll + i;
        if (idx >= count) break;
        const YmTrack *t = &tr[idx];
        int ry = y0 + i * 56;
        int act = (idx == sel);
        if (act) {
            r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG);
            r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT);
        }
        ym_cover_draw(t->id, x + 8, ry + 6, 44);
        char tcut[128], acut[128], dur[24];
        r_text_fit(t->title,  w - 200, 16, 1, tcut, sizeof(tcut));
        r_text_fit(t->artist, w - 200, 14, 0, acut, sizeof(acut));
        r_text_px(x + 68, ry + 10, 16, 1, COL_TEXT, tcut);
        r_text_px(x + 68, ry + 31, 14, 0, COL_TEXT_DIM, acut);
        int sec = t->dur_ms / 1000;
        if (show_dl_hint && act) snprintf(dur, sizeof(dur), "/\\ скачать   %d:%02d", sec / 60, sec % 60);
        else snprintf(dur, sizeof(dur), "%d:%02d", sec / 60, sec % 60);
        r_text_px_right(x + w - 16, ry + 20, 14, 0, COL_TEXT_DIM, dur);
        if (!act) r_hline(x, ry + 55, w, COL_DIVIDER);
    }
    r_clip_end();
}

void ym_lib_draw(const YmLibrary *l) {
    const int x = PAGE_PAD_X, w = SCREEN_W - PAGE_PAD_X * 2;

    if (l->in_detail) {
        ym_cover_draw_scaled(l->detail_cover_id, (float)x, 78.0f, 96.0f, 220, 1.0f);
        char acut[128], arcut[128], meta[48];
        r_text_fit(l->detail_title, 540, 20, 1, acut, sizeof(acut));
        r_text_fit(l->detail_artist, 540, 16, 0, arcut, sizeof(arcut));
        r_text_px(x + 114, 86, 20, 1, COL_TEXT, acut);
        r_text_px(x + 114, 118, 16, 0, COL_TEXT_DIM, arcut);
        if (l->detail_state == YM_SS_OK) {
            snprintf(meta, sizeof(meta), "%d треков", l->detail_count);
            r_text_px(x + 114, 148, 14, 0, COL_TEXT_DIM, meta);
        }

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

        if (l->detail_state == YM_SS_LOADING) {
            r_text_px_center(SCREEN_W / 2, 270, 18, 1, COL_TEXT, "Загрузка треков...");
        } else if (l->detail_count <= 0) {
            r_text_px_center(SCREEN_W / 2, 270, 16, 0, COL_TEXT_DIM, "Нет треков");
        } else {
            r_clip_begin(0, 192, SCREEN_W, MINIPLAYER_Y - 192);
            for (int i = 0; i < 5; i++) {
                int idx = l->detail_scroll + i; if (idx >= l->detail_count) break;
                const YmTrack *t = &l->detail_tr[idx];
                int ry = 192 + i * 50, act = (idx == l->detail_sel);
                if (act) { r_pill(x, ry + 2, w, 46, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 10, 3, 30, 2, COL_TEXT); }
                char num[12], tcut[128], dur[16];
                snprintf(num, sizeof(num), "%d", idx + 1);
                r_text_px_right(x + 38, ry + 16, 15, 1, act ? COL_TEXT : COL_TEXT_DIM, num);
                r_text_fit(t->title, w - 140, 16, 1, tcut, sizeof(tcut));
                r_text_px(x + 54, ry + 15, 16, 1, COL_TEXT, tcut);
                int sec = t->dur_ms / 1000;
                snprintf(dur, sizeof(dur), "%d:%02d", sec / 60, sec % 60);
                r_text_px_right(x + w - 16, ry + 16, 14, 0, COL_TEXT_DIM, dur);
                if (!act) r_hline(x, ry + 49, w, COL_DIVIDER);
            }
            r_clip_end();
        }
        return;
    }

    if (l->chip == YM_LC_DOWNLOADS && l->in_dl_album && l->dl_album_idx >= 0 && l->dl_album_idx < l->dl_album_count) {
        ym_cover_draw_scaled(l->dl_al_cover[l->dl_album_idx], (float)x, 78.0f, 96.0f, 220, 1.0f);
        char acut[128], arcut[128], meta[48];
        r_text_fit(l->dl_albums[l->dl_album_idx], 540, 20, 1, acut, sizeof(acut));
        r_text_fit(l->dl_al_artist[l->dl_album_idx], 540, 16, 0, arcut, sizeof(arcut));
        r_text_px(x + 114, 86, 20, 1, COL_TEXT, acut);
        r_text_px(x + 114, 118, 16, 0, COL_TEXT_DIM, arcut);
        snprintf(meta, sizeof(meta), "%d треков", l->dl_view_count);
        r_text_px(x + 114, 148, 14, 0, COL_TEXT_DIM, meta);

        r_pill(x + w - 144, 104, 144, 42, 21, RGB(0xD8, 0x3A, 0x3A));
        r_text_px_center(x + w - 72, 116, 15, 1, COL_TEXT, "Удалить");
        r_hline(x, 184, w, COL_DIVIDER);

        r_clip_begin(0, 192, SCREEN_W, MINIPLAYER_Y - 192);
        for (int i = 0; i < 5; i++) {
            int idx = l->dl_scroll + i; if (idx >= l->dl_view_count) break;
            const YmTrack *t = &l->dl_view[idx];
            int ry = 192 + i * 50, act = (idx == l->dl_sel);
            if (act) { r_pill(x, ry + 2, w, 46, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 10, 3, 30, 2, COL_TEXT); }
            char num[12], tcut[128], dur[16];
            snprintf(num, sizeof(num), "%d", idx + 1);
            r_text_px_right(x + 38, ry + 16, 15, 1, act ? COL_TEXT : COL_TEXT_DIM, num);
            r_text_fit(t->title, w - 140, 16, 1, tcut, sizeof(tcut));
            r_text_px(x + 54, ry + 15, 16, 1, COL_TEXT, tcut);
            int sec = t->dur_ms / 1000;
            snprintf(dur, sizeof(dur), "%d:%02d", sec / 60, sec % 60);
            r_text_px_right(x + w - 16, ry + 16, 14, 0, COL_TEXT_DIM, dur);
            if (!act) r_hline(x, ry + 49, w, COL_DIVIDER);
        }
        r_clip_end();
        return;
    }

    /* 4 sub-tab chips: Мне нравится | Плейлисты | Альбомы | Скачанное */
    int cx = x, cy = CONTENT_Y + 20;   /* y = 84 */
    for (int i = 0; i < 4; i++) {
        int cw = r_text_w(15, 1, LIB_TABS[i]) + 32;
        if (i == l->chip) {
            r_pill(cx, cy, cw, 40, 20, COL_INVERSE_BG);
            r_text_px(cx + 16, cy + 12, 15, 1, COL_INVERSE_TEXT, LIB_TABS[i]);
        } else {
            r_pill_outline(cx, cy, cw, 40, 20, COL_BG, COL_CHIP_BORDER);
            r_text_px(cx + 16, cy + 12, 15, 1, COL_TEXT_DIM, LIB_TABS[i]);
        }
        cx += cw + 8;
    }

    if (l->chip == YM_LC_LIKES) {
        if (l->likes_state == YM_SS_LOADING)
            r_text_px_center(SCREEN_W / 2, 230, 18, 1, COL_TEXT, "Загрузка любимых треков...");
        else if (l->likes_count <= 0)
            r_text_px_center(SCREEN_W / 2, 230, 16, 0, COL_TEXT_DIM, "Нет любимых треков или нет авторизации");
        else
            draw_track_rows(l->likes, l->likes_count, l->likes_sel, l->likes_scroll, 138, 5, 1);
    } else if (l->chip == YM_LC_PLAYLISTS) {
        if (l->pl_state == YM_SS_LOADING) {
            r_text_px_center(SCREEN_W / 2, 230, 18, 1, COL_TEXT, "Загрузка плейлистов...");
        } else if (l->pl_count <= 0) {
            r_text_px_center(SCREEN_W / 2, 230, 16, 0, COL_TEXT_DIM, "Плейлисты не найдены");
        } else {
            r_clip_begin(0, 138, SCREEN_W, MINIPLAYER_Y - 138);
            for (int i = 0; i < 5; i++) {
                int idx = l->pl_scroll + i; if (idx >= l->pl_count) break;
                const YmPlaylist *p = &l->pls[idx];
                int ry = 138 + i * 56, act = (idx == l->pl_sel);
                if (act) { r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT); }
                ym_cover_draw(p->id, x + 8, ry + 6, 44);
                char tcut[128], sub[64];
                r_text_fit(p->title, w - 160, 16, 1, tcut, sizeof(tcut));
                snprintf(sub, sizeof(sub), "%s · %d треков", p->liked ? "Понравился" : "Мой плейлист", p->track_count);
                r_text_px(x + 68, ry + 10, 16, 1, COL_TEXT, tcut);
                r_text_px(x + 68, ry + 31, 14, 0, COL_TEXT_DIM, sub);
                r_icon_chevron((float)(x + w - 16), (float)(ry + 28), 18.0f, COL_TEXT_DIM);
                if (!act) r_hline(x, ry + 55, w, COL_DIVIDER);
            }
            r_clip_end();
        }
    } else if (l->chip == YM_LC_ALBUMS) {
        if (l->al_state == YM_SS_LOADING) {
            r_text_px_center(SCREEN_W / 2, 230, 18, 1, COL_TEXT, "Загрузка альбомов...");
        } else if (l->al_count <= 0) {
            r_text_px_center(SCREEN_W / 2, 230, 16, 0, COL_TEXT_DIM, "Лайкнутые альбомы не найдены");
        } else {
            r_clip_begin(0, 138, SCREEN_W, MINIPLAYER_Y - 138);
            for (int i = 0; i < 5; i++) {
                int idx = l->al_scroll + i; if (idx >= l->al_count) break;
                const YmAlbum *a = &l->als[idx];
                int ry = 138 + i * 56, act = (idx == l->al_sel);
                if (act) { r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT); }
                ym_cover_draw(a->id, x + 8, ry + 6, 44);
                char tcut[128], sub[128];
                r_text_fit(a->title, w - 160, 16, 1, tcut, sizeof(tcut));
                snprintf(sub, sizeof(sub), "%s · %d треков", a->artist[0] ? a->artist : "Альбом", a->track_count);
                r_text_px(x + 68, ry + 10, 16, 1, COL_TEXT, tcut);
                r_text_px(x + 68, ry + 31, 14, 0, COL_TEXT_DIM, sub);
                r_icon_chevron((float)(x + w - 16), (float)(ry + 28), 18.0f, COL_TEXT_DIM);
                if (!act) r_hline(x, ry + 55, w, COL_DIVIDER);
            }
            r_clip_end();
        }
    } else { /* YM_LC_DOWNLOADS */
        static const char *DL_SUBS[2] = { "Все треки", "Альбомы" };
        int sx = x;
        for (int i = 0; i < 2; i++) {
            int sw = r_text_w(14, 1, DL_SUBS[i]) + 28;
            if (i == l->dl_sub) {
                r_pill(sx, 136, sw, 32, 16, COL_INVERSE_BG);
                r_text_px(sx + 14, 144, 14, 1, COL_INVERSE_TEXT, DL_SUBS[i]);
            } else {
                r_pill_outline(sx, 136, sw, 32, 16, COL_BG, COL_CHIP_BORDER);
                r_text_px(sx + 14, 144, 14, 1, COL_TEXT_DIM, DL_SUBS[i]);
            }
            sx += sw + 8;
        }

        if (l->dl_sub == 0) {
            if (l->dl_view_count <= 0) {
                r_text_px_center(SCREEN_W / 2, 240, 16, 0, COL_TEXT_DIM,
                                 "Нет скачанных треков. Нажмите /\\ на любом треке, чтобы скачать.");
            } else {
                draw_track_rows(l->dl_view, l->dl_view_count, l->dl_sel, l->dl_scroll, 180, 4, 0);
            }
        } else {
            if (l->dl_album_count <= 0) {
                r_text_px_center(SCREEN_W / 2, 240, 16, 0, COL_TEXT_DIM, "Нет скачанных альбомов");
            } else {
                r_clip_begin(0, 180, SCREEN_W, MINIPLAYER_Y - 180);
                for (int i = 0; i < 4; i++) {
                    int idx = l->dl_al_scroll + i; if (idx >= l->dl_album_count) break;
                    int ry = 180 + i * 56, act = (idx == l->dl_al_sel);
                    if (act) { r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG); r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT); }
                    ym_cover_draw(l->dl_al_cover[idx], x + 8, ry + 6, 44);
                    char tcut[128], sub[128];
                    r_text_fit(l->dl_albums[idx], w - 160, 16, 1, tcut, sizeof(tcut));
                    snprintf(sub, sizeof(sub), "%s · %d треков",
                             l->dl_al_artist[idx][0] ? l->dl_al_artist[idx] : "Альбом", l->dl_al_cnt[idx]);
                    r_text_px(x + 68, ry + 10, 16, 1, COL_TEXT, tcut);
                    r_text_px(x + 68, ry + 31, 14, 0, COL_TEXT_DIM, sub);
                    r_icon_chevron((float)(x + w - 16), (float)(ry + 28), 18.0f, COL_TEXT_DIM);
                    if (!act) r_hline(x, ry + 55, w, COL_DIVIDER);
                }
                r_clip_end();
            }
        }
    }
}
