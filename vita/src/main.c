/* YMVita -- Yandex Music player for PS Vita (vita2d + SceImeDialog + audio). */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include "render.h"
#include "config.h"
#include "net.h"
#include "ui.h"
#include "audio.h"
#include "search.h"
#include "json.h"
#include "ime.h"
#include "cover.h"
#include "downloads.h"
#include "ym_api.h"

#define YM_LOG_PATH "ux0:data/YandexMusic/ymvita.log"

static YmApp g_app;
static SceUID g_log_fd = -1;
static volatile int g_dev_cancel = 0;

static void log_open(void) {
    sceIoMkdir(YM_CONFIG_DIR, 0777);
    g_log_fd = sceIoOpen(YM_LOG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
}

static void logf_(const char *fmt, ...) {
    if (g_log_fd < 0) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 3, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 3) n = (int)sizeof(buf) - 3;
    buf[n++] = '\n';
    sceIoWrite(g_log_fd, buf, (unsigned int)n);
}

void ym_logf(const char *fmt, ...) {
    char buf[480];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    logf_("%s", buf);
}

static void audio_log_bridge(const char *msg) {
    if (g_log_fd < 0 || !msg) return;
    sceIoWrite(g_log_fd, msg, (unsigned int)strlen(msg));
    sceIoWrite(g_log_fd, "\n", 1);
}

static void show_toast(YmApp *app, const char *msg) {
    strncpy(app->toast, msg ? msg : "", sizeof(app->toast) - 1);
    app->toast[sizeof(app->toast) - 1] = '\0';
    app->toast_frames = 120;
}

static void spawn(const char *name, SceKernelThreadEntry fn) {
    SceUID t = sceKernelCreateThread(name, fn, 0x10000100, 0x80000, 0, 0, NULL);
    if (t < 0) { logf_("ERR thread %s 0x%08X", name, (unsigned)t); return; }
    sceKernelStartThread(t, 0, NULL);
}

typedef struct WaveFbArg { char type[24]; char tid[32]; int sec; } WaveFbArg;
static int wave_fb_thread(unsigned int args, void *argp) {
    (void)args;
    WaveFbArg a; memcpy(&a, argp, sizeof(a));
    ym_api_wave_feedback(a.type, a.tid, a.sec);
    sceKernelExitDeleteThread(0);
    return 0;
}
static void wave_fb_spawn(const char *type, const char *tid, int sec) {
    WaveFbArg a; memset(&a, 0, sizeof(a));
    strncpy(a.type, type ? type : "", sizeof(a.type) - 1);
    strncpy(a.tid, tid ? tid : "", sizeof(a.tid) - 1);
    a.sec = sec;
    SceUID t = sceKernelCreateThread("ym_wfb", wave_fb_thread, 0x10000100, 0x40000, 0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, sizeof(a), &a);
}

static int wave_prefetch_thread(unsigned int args, void *arg);
static int wave_next_thread(unsigned int args, void *arg);

static void queue_play_index(YmApp *app, int idx) {
    if (idx < 0 || idx >= app->queue_count) return;
    app->queue_idx = idx;
    app->cur_liked = 0;
    const YmTrack *t = &app->queue[idx];
    int r;
    if (app->queue_local || ym_dl_exists(t->id)) {
        char fp[160]; ym_dl_path(t->id, fp, sizeof(fp));
        r = ym_audio_play_file(fp, t->title, t->artist, t->dur_ms);
    } else {
        r = ym_audio_play(app->base_url, t->id, t->title, t->artist, t->dur_ms);
    }
    logf_("play [%d/%d] %s \"%s\" local=%d rc=%d err=%s", idx + 1, app->queue_count,
          t->id, t->title, app->queue_local, r, ym_audio_error());
    if (app->show_lyrics) ym_lyrics_load(&app->lyrics, app->base_url, t->id);
    if (app->wave_active) {
        wave_fb_spawn("trackStarted", t->id, -1);
        if (app->queue_idx >= app->queue_count - 2 && !app->wave_loading) {
            app->wave_loading = 1;
            spawn("ym_wpre", wave_prefetch_thread);
        }
    }
}

static void queue_set_and_play(YmApp *app, const YmTrack *tr, int count, int idx, int is_wave) {
    if (count <= 0) return;
    if (count > YM_MAX_RESULTS) count = YM_MAX_RESULTS;
    memcpy(app->queue, tr, (size_t)count * sizeof(YmTrack));
    app->queue_count = count;
    app->wave_active = is_wave ? 1 : 0;
    app->queue_local = 0;
    if (idx < 0 || idx >= count) idx = 0;
    queue_play_index(app, idx);
}

static void queue_next(YmApp *app) {
    if (app->queue_count <= 0) return;
    if (app->wave_active) {
        if (app->queue_idx >= 0 && app->queue_idx < app->queue_count) {
            YmAudioStatus st; ym_audio_get_status(&st);
            wave_fb_spawn("skip", app->queue[app->queue_idx].id, st.position_ms > 0 ? st.position_ms / 1000 : 0);
        }
        if (app->queue_idx + 1 < app->queue_count) {
            queue_play_index(app, app->queue_idx + 1);
        } else if (!app->wave_loading) {
            app->wave_loading = 1;
            spawn("ym_wnext", wave_next_thread);
        }
        return;
    }
    queue_play_index(app, (app->queue_idx + 1) % app->queue_count);
}

static void queue_prev(YmApp *app) {
    if (app->queue_count <= 0) return;
    queue_play_index(app, (app->queue_idx + app->queue_count - 1) % app->queue_count);
}

/* ---- background HTTP workers ------------------------------------------- */

static void acct_fetch(YmApp *app) {
    app->acct_state = YM_ACCT_PENDING;
    if (!ym_net_is_online()) {
        app->net_state = YM_NET_FAIL;
        app->acct_state = YM_ACCT_FAIL;
        logf_("acct: offline");
        return;
    }
    app->net_state = YM_NET_OK;
    if (!ym_api_has_token()) {
        app->acct_state = YM_ACCT_NOAUTH;
        logf_("acct: no token");
        return;
    }
    app->acct_login[0] = '\0'; app->acct_plus = 0;
    int rc = ym_api_me(app->acct_login, sizeof(app->acct_login), &app->acct_plus);
    if (rc == 0) {
        app->acct_state = YM_ACCT_OK;
        logf_("acct: ok login=%s plus=%d", app->acct_login, app->acct_plus);
    } else if (rc == YM_HTTP_ERR_STATUS) {
        app->acct_state = YM_ACCT_NOAUTH;
        logf_("acct: unauthorised (rc=%d)", rc);
    } else {
        app->acct_state = YM_ACCT_FAIL;
        logf_("acct: fail rc=%d", rc);
    }
}

static int acct_thread(unsigned int args, void *arg) {
    (void)args; (void)arg;
    acct_fetch(&g_app);
    sceKernelExitDeleteThread(0);
    return 0;
}

static int device_thread(unsigned int args, void *arg) {
    (void)args; (void)arg;
    YmApp *app = &g_app;
    g_dev_cancel = 0;
    app->dev_state = YM_DEV_STARTING;
    int interval = 5, expires = 300;
    int rc = ym_api_device_start(app->dev_session, sizeof(app->dev_session),
                                 app->dev_code, sizeof(app->dev_code),
                                 app->dev_url, sizeof(app->dev_url),
                                 &interval, &expires);
    if (rc != 0) {
        logf_("device: start failed rc=%d", rc);
        app->dev_state = YM_DEV_ERROR;
        sceKernelExitDeleteThread(0);
        return 0;
    }
    if (interval < 2) interval = 2;
    logf_("device: code=%s url=%s interval=%d", app->dev_code, app->dev_url, interval);
    app->dev_state = YM_DEV_WAITING;

    int waited_ms = 0;
    unsigned long long t_end = (unsigned long long)expires * 1000ULL, t_ms = 0;
    while (!g_dev_cancel && t_ms < t_end) {
        sceKernelDelayThread(250 * 1000);
        t_ms += 250; waited_ms += 250;
        app->dev_expires_s = (int)((t_end - t_ms) / 1000);
        if (waited_ms < interval * 1000) continue;
        waited_ms = 0;
        char tok[YM_TOKEN_MAX]; tok[0] = '\0';
        int pr = ym_api_device_poll(app->dev_session, tok, sizeof(tok));
        if (pr == 1 && tok[0]) {
            logf_("device: success");
            strncpy(app->cfg.token, tok, sizeof(app->cfg.token) - 1);
            app->cfg.token[sizeof(app->cfg.token) - 1] = '\0';
            ym_config_save(&app->cfg);
            ym_api_set_token(app->cfg.token);
            app->dev_state = YM_DEV_DONE;
            acct_fetch(app);
            sceKernelExitDeleteThread(0);
            return 0;
        }
        if (pr < 0) break;
    }
    app->dev_state = g_dev_cancel ? YM_DEV_IDLE : YM_DEV_ERROR;
    sceKernelExitDeleteThread(0);
    return 0;
}

static int wave_thread(unsigned int args, void *arg) {
    (void)args; (void)arg;
    YmApp *app = &g_app;
    YmTrack tmp[YM_MAX_RESULTS];
    int n = ym_api_wave_start(app->wave_div, app->wave_mood, tmp, YM_MAX_RESULTS);
    logf_("wave: %d tracks (div=%d mood=%d)", n, app->wave_div, app->wave_mood);
    if (n > 0) queue_set_and_play(app, tmp, n, 0, 1);
    else show_toast(app, ym_api_has_token() ? "Ошибка загрузки волны" : "Нужна авторизация");
    app->wave_loading = 0;
    sceKernelExitDeleteThread(0);
    return 0;
}

static int wave_prefetch_thread(unsigned int args, void *arg) {
    (void)args; (void)arg;
    YmApp *app = &g_app;
    const char *last_id = (app->queue_count > 0) ? app->queue[app->queue_count - 1].id : "";
    YmTrack tmp[YM_MAX_RESULTS];
    int n = ym_api_wave_next(last_id, tmp, 10);
    logf_("wave prefetch: +%d tracks", n);
    if (n > 0 && app->wave_active) {
        if (app->queue_count + n > YM_MAX_RESULTS) {
            int drop = app->queue_idx > 2 ? app->queue_idx - 2 : 0;
            if (drop > 0) {
                memmove(app->queue, app->queue + drop, (size_t)(app->queue_count - drop) * sizeof(YmTrack));
                app->queue_count -= drop;
                app->queue_idx -= drop;
            }
        }
        int room = YM_MAX_RESULTS - app->queue_count;
        if (n > room) n = room;
        if (n > 0) {
            memcpy(app->queue + app->queue_count, tmp, (size_t)n * sizeof(YmTrack));
            app->queue_count += n;
        }
    }
    app->wave_loading = 0;
    sceKernelExitDeleteThread(0);
    return 0;
}

static int wave_next_thread(unsigned int args, void *arg) {
    (void)args; (void)arg;
    YmApp *app = &g_app;
    const char *last_id = (app->queue_idx >= 0 && app->queue_idx < app->queue_count)
                          ? app->queue[app->queue_idx].id : "";
    YmTrack tmp[YM_MAX_RESULTS];
    int n = ym_api_wave_next(last_id, tmp, YM_MAX_RESULTS);
    logf_("wave next: %d tracks", n);
    if (n > 0) queue_set_and_play(app, tmp, n, 0, 1);
    app->wave_loading = 0;
    sceKernelExitDeleteThread(0);
    return 0;
}

static void start_wave(YmApp *app) {
    if (app->wave_loading) return;
    app->wave_loading = 1;
    spawn("ym_wave", wave_thread);
}

static void wave_toggle_or_start(YmApp *app) {
    if (app->wave_loading) return;
    YmAudioStatus st; ym_audio_get_status(&st);
    if (app->wave_active && (st.state == YM_AUDIO_PLAYING || st.state == YM_AUDIO_PAUSED)) {
        ym_audio_toggle();
    } else if (!app->wave_active || st.state != YM_AUDIO_BUFFERING) {
        start_wave(app);
    }
}

static void handle_lib_event(YmApp *app, int ev) {
    if (ev == YM_LI_PLAY) {
        queue_set_and_play(app, app->lib.out_list, app->lib.out_count, app->lib.out_idx, 0);
    } else if (ev == YM_LI_PLAY_FILE) {
        int c = app->lib.out_count;
        if (c > YM_MAX_RESULTS) c = YM_MAX_RESULTS;
        memcpy(app->queue, app->lib.out_list, (size_t)c * sizeof(YmTrack));
        app->queue_count = c;
        app->wave_active = 0;
        app->queue_local = 1;
        queue_play_index(app, app->lib.out_idx);
    } else if (ev == YM_LI_DOWNLOAD && app->lib.out_idx >= 0 && app->lib.out_idx < app->lib.out_count) {
        int dr = ym_dl_start(app->base_url, &app->lib.out_list[app->lib.out_idx]);
        if (dr == 0) show_toast(app, "Скачивание...");
        else if (dr == 1) show_toast(app, "Уже скачано");
        else show_toast(app, "Дождитесь текущей загрузки");
    } else if (ev == YM_LI_DEL_ALBUM) {
        show_toast(app, "Альбом удалён");
    } else if (ev == YM_LI_DL_LIST) {
        int dr = ym_dl_start_album(app->base_url, app->lib.detail_tr, app->lib.detail_count);
        if (dr == 0) show_toast(app, "Скачивание...");
        else if (dr == 1) show_toast(app, "Уже скачано");
        else show_toast(app, "Дождитесь текущей загрузки");
    }
}

static int like_post_thread(unsigned int args, void *arg) {
    (void)args; (void)arg;
    YmApp *app = &g_app;
    if (app->queue_idx < 0 || app->queue_idx >= app->queue_count) {
        sceKernelExitDeleteThread(0); return 0;
    }
    int rc = ym_api_like_track(app->queue[app->queue_idx].id);
    logf_("like %s -> rc=%d", app->queue[app->queue_idx].id, rc);
    sceKernelExitDeleteThread(0);
    return 0;
}

static void play_demo_tracks(YmApp *app) {
    static const YmTrack demos[4] = {
        { "demo",   "Демо (синусы)",             "YMVita test", "Demo", 0, 1 },
        { "track1", "I Am Alive - Main Theme",   "YMVita test", "Demo", 0, 1 },
        { "track2", "I Am Alive - Desolate Park","YMVita test", "Demo", 0, 1 },
        { "track3", "Watson",                    "YMVita test", "Demo", 0, 1 },
    };
    queue_set_and_play(app, demos, 4, 0, 0);
}

static void open_ime_for(YmApp *app, int target) {
    int rc;
    if (target == YM_IME_SEARCH) {
        rc = ym_ime_open("Поиск музыки", app->search.query, 64, 1);
    } else {
        rc = ym_ime_open("Сервер бэкенда (IP:порт)", app->cfg.server, 64, 0);
    }
    if (rc == 0) {
        app->ime_target = target;
        logf_("ime: opened target=%d", target);
    } else {
        logf_("ime: open failed rc=0x%08X", (unsigned)rc);
        show_toast(app, "Не удалось открыть клавиатуру");
    }
}

static void settings_activate(YmApp *app, int row) {
    if (row == 0) {
        if (app->dev_state == YM_DEV_WAITING) g_dev_cancel = 1;
        else if (app->dev_state != YM_DEV_STARTING) spawn("ym_dev", device_thread);
    } else if (row == 1) {
        app->quality_edit = (app->quality_edit + 1) % 3;
        app->cfg.quality = app->quality_edit;
        ym_audio_set_quality(app->cfg.quality);
        ym_config_save(&app->cfg);
    } else if (row == 2) {
        app->wifi_only = !app->wifi_only;
    } else if (row == 3) {
        show_toast(app, "Кэш очищен");
    } else if (row == 4) {
        show_toast(app, "YMVita 0.3 · Прямой режим без ПК");
    }
}

static void switch_tab(YmApp *app, int t) {
    if (t != app->tab) {
        app->prev_tab = app->tab;
        app->tab_dir = (t > app->tab) ? 1 : -1;
        app->tab_anim = 0.0f;
        app->tab = t;
    }
    if (t == YM_TAB_LIBRARY) ym_lib_ensure_loaded(&app->lib, app->base_url);
}

static void scroll_active_list(YmApp *app, int delta) {
    if (app->tab == YM_TAB_SEARCH) ym_search_scroll(&app->search, delta);
    else if (app->tab == YM_TAB_LIBRARY) ym_lib_scroll(&app->lib, delta);
}

static void toggle_lyrics(YmApp *app) {
    if (!app->show_lyrics) {
        if (app->tab == YM_TAB_HOME && app->mini_anim < 0.5f) {
            const char *cur_id = (app->queue_idx >= 0 && app->queue_idx < app->queue_count)
                                 ? app->queue[app->queue_idx].id : NULL;
            char art_id[44]; art_id[0] = '\0';
            if (cur_id) snprintf(art_id, sizeof(art_id), "art_%s", cur_id);
            if (art_id[0] && ym_cover_has(art_id)) {
                app->ly_x0 = 618.0f; app->ly_y0 = 334.0f; app->ly_s0 = 76.0f;
            } else {
                app->ly_x0 = 638.0f; app->ly_y0 = 128.0f; app->ly_s0 = 236.0f;
            }
        } else {
            app->ly_x0 = 24.0f; app->ly_y0 = (float)(MINIPLAYER_Y + 16); app->ly_s0 = 56.0f;
        }
    }
    app->show_lyrics = !app->show_lyrics;
    if (app->show_lyrics && app->queue_idx >= 0 && app->queue_idx < app->queue_count) {
        ym_lyrics_load(&app->lyrics, app->base_url, app->queue[app->queue_idx].id);
    }
}

static void handle_tap(YmApp *app, int x, int y) {
    if (app->exit_confirm) {
        if (y >= 286 && y <= 340) {
            if (x >= 308 && x <= 472) { app->exit_confirm = 0; return; }
            if (x >= 488 && x <= 652) { logf_("exit confirm tap -> exit"); app->running = 0; return; }
        }
        return;
    }
    if (y >= MINIPLAYER_Y && app->mini_anim > 0.5f) {
        if (x >= 268 && x <= 312) { toggle_lyrics(app); return; }
        if (x >= 340 && x <= 706) {
            YmAudioStatus st; ym_audio_get_status(&st);
            if (st.duration_ms > 0) {
                float f = (float)(x - 352) / 342.0f;
                if (f < 0.0f) f = 0.0f;
                if (f > 1.0f) f = 1.0f;
                int tgt = (int)(f * (float)st.duration_ms);
                logf_("seek tap x=%d -> %d ms", x, tgt);
                ym_audio_seek(tgt);
            }
            return;
        }
        if (x >= 752 && x < 798) { queue_prev(app); return; }
        if (x >= 798 && x < 850) {
            YmAudioStatus st; ym_audio_get_status(&st);
            if (st.state == YM_AUDIO_PLAYING || st.state == YM_AUDIO_PAUSED) ym_audio_toggle();
            else if (app->queue_count > 0) queue_play_index(app, app->queue_idx >= 0 ? app->queue_idx : 0);
            else start_wave(app);
            return;
        }
        if (x >= 850 && x < 896) { queue_next(app); return; }
        if (x >= 896 && x <= 944 && app->queue_idx >= 0) {
            app->cur_liked = !app->cur_liked;
            if (app->cur_liked) spawn("ym_like", like_post_thread);
            return;
        }
        return;
    }

    if (app->show_lyrics) {
        if (y < 48 && x >= SCREEN_W - 160) { app->show_lyrics = 0; return; }
        int seek_ms = 0;
        if (ym_lyrics_tap(&app->lyrics, x, y, &seek_ms)) {
            logf_("lyrics tap -> seek %d ms", seek_ms);
            ym_audio_seek(seek_ms);
        }
        return;
    }

    int hit_tab = ui_tab_hit(x, y);
    if (hit_tab >= 0) { switch_tab(app, hit_tab); return; }

    if (app->tab == YM_TAB_HOME) {
        if (y >= CONTENT_Y + 150 && y <= CONTENT_Y + 220 && x >= PAGE_PAD_X && x <= 440) {
            wave_toggle_or_start(app);
        } else if (x >= 620 && x <= 896 && y >= 110 && y <= 390) {
            wave_toggle_or_start(app);
        } else if (y >= CONTENT_Y + 226 && y <= CONTENT_Y + 268 && x >= PAGE_PAD_X) {
            static const char *DIVS[4] = { "Обычный", "Любимое", "Незнакомое", "Популярное" };
            int cx = PAGE_PAD_X;
            for (int i = 0; i < 4; i++) {
                int cw = r_text_w(14, 0, DIVS[i]) + 28;
                if (x >= cx && x <= cx + cw) {
                    app->wave_div = i;
                    if (app->wave_active) start_wave(app);
                    break;
                }
                cx += cw + 8;
            }
        } else if (y >= CONTENT_Y + 270 && y <= CONTENT_Y + 312 && x >= PAGE_PAD_X && x <= 420) {
            app->wave_mood = (app->wave_mood + 1) % 5;
            if (app->wave_active) start_wave(app);
        } else if (y >= 420 && y <= 460 && x >= PAGE_PAD_X + 36 && x <= PAGE_PAD_X + 382) {
            YmAudioStatus st; ym_audio_get_status(&st);
            if (st.duration_ms > 0) {
                float f = (float)(x - (PAGE_PAD_X + 44)) / 330.0f;
                if (f < 0.0f) f = 0.0f; else if (f > 1.0f) f = 1.0f;
                ym_audio_seek((int)(f * (float)st.duration_ms));
            }
        } else if (y >= 460 && y <= 516 && x >= PAGE_PAD_X) {
            int rx = x - PAGE_PAD_X;
            if (rx < 50) queue_prev(app);
            else if (rx < 104) {
                YmAudioStatus st; ym_audio_get_status(&st);
                if (st.state == YM_AUDIO_PLAYING || st.state == YM_AUDIO_PAUSED) ym_audio_toggle();
                else if (app->queue_count > 0) queue_play_index(app, app->queue_idx >= 0 ? app->queue_idx : 0);
                else start_wave(app);
            } else if (rx < 160) queue_next(app);
            else if (rx < 216 && app->queue_idx >= 0) {
                app->cur_liked = !app->cur_liked;
                if (app->cur_liked) spawn("ym_like", like_post_thread);
            } else if (rx < 276) {
                toggle_lyrics(app);
            }
        }
    } else if (app->tab == YM_TAB_SEARCH) {
        int ev = ym_search_touch(&app->search, x, y);
        if (ev == YM_SI_OPEN_IME) open_ime_for(app, YM_IME_SEARCH);
        else if (ev == YM_SI_PLAY) queue_set_and_play(app, app->search.out_list, app->search.out_count, app->search.out_idx, 0);
        else if (ev == YM_SI_DL_ALBUM) {
            int dr = ym_dl_start_album(app->base_url, app->search.detail_tr, app->search.detail_count);
            if (dr == 0) show_toast(app, "Скачивание альбома...");
            else if (dr == 1) show_toast(app, "Альбом уже скачан");
            else show_toast(app, "Дождитесь текущей загрузки");
        }
    } else if (app->tab == YM_TAB_LIBRARY) {
        int ev = ym_lib_touch(&app->lib, x, y, app->base_url);
        if (ev != YM_LI_NONE) handle_lib_event(app, ev);
    } else if (app->tab == YM_TAB_SETTINGS) {
        if (y >= CONTENT_Y + 12 && y < CONTENT_Y + 12 + 5 * 56) {
            int r = (y - (CONTENT_Y + 12)) / 56;
            app->settings_sel = r;
            settings_activate(app, r);
        }
    }
}

static int calc_scrub_ms(int x, int bx, int bw) {
    YmAudioStatus st; ym_audio_get_status(&st);
    if (st.duration_ms <= 0) return -1;
    float f = (float)(x - bx) / (float)bw;
    if (f < 0.0f) f = 0.0f; else if (f > 1.0f) f = 1.0f;
    return (int)(f * (float)st.duration_ms);
}

static void handle_touch(YmApp *app) {
    static int t_x0 = 0, t_y0 = 0, t_last_y = 0, t_dragged = 0;
    static float t_accum = 0.0f, t_vel = 0.0f;
    SceTouchData td;
    memset(&td, 0, sizeof(td));
    int got = sceTouchPeek(SCE_TOUCH_PORT_FRONT, &td, 1);
    int down = (got > 0 && td.reportNum > 0);

    if (down) {
        int x = td.report[0].x / 2;
        int y = td.report[0].y / 2;
        if (!app->touch_held) {
            app->touch_held = 1;
            t_x0 = x; t_y0 = y; t_last_y = y;
            t_dragged = 0; t_accum = 0.0f; t_vel = 0.0f;
            /* Check if touch started on either progress bar for live scrubbing */
            if (app->mini_anim > 0.5f && y >= MINIPLAYER_Y && x >= 340 && x <= 706) {
                int ms = calc_scrub_ms(x, 352, 342);
                if (ms >= 0) { app->scrub_active = 1; app->scrub_ms = ms; }
            } else if (!app->show_lyrics && app->tab == YM_TAB_HOME && app->mini_anim <= 0.5f &&
                       y >= 420 && y <= 460 && x >= PAGE_PAD_X + 36 && x <= PAGE_PAD_X + 382) {
                int ms = calc_scrub_ms(x, PAGE_PAD_X + 44, 330);
                if (ms >= 0) { app->scrub_active = 2; app->scrub_ms = ms; }
            }
        } else if (app->scrub_active) {
            int ms = (app->scrub_active == 1) ? calc_scrub_ms(x, 352, 342)
                                              : calc_scrub_ms(x, PAGE_PAD_X + 44, 330);
            if (ms >= 0) app->scrub_ms = ms;
        } else {
            int dy = y - t_last_y;
            t_last_y = y;
            if (abs(y - t_y0) > 14 || abs(x - t_x0) > 14) t_dragged = 1;
            if (t_dragged && app->show_lyrics && t_x0 >= 320 && t_y0 < MINIPLAYER_Y) {
                ym_lyrics_scroll_px(&app->lyrics, (float)dy);
                t_vel = t_vel * 0.5f + (float)dy * 0.5f;
            } else if (t_dragged && !app->show_lyrics && t_y0 >= CONTENT_Y && t_y0 < MINIPLAYER_Y) {
                t_accum += (float)dy;
                t_vel = t_vel * 0.5f + (float)dy * 0.5f;
                while (t_accum <= -44.0f) { scroll_active_list(app,  1); t_accum += 44.0f; }
                while (t_accum >=  44.0f) { scroll_active_list(app, -1); t_accum -= 44.0f; }
            }
        }
    } else {
        if (app->touch_held) {
            app->touch_held = 0;
            if (app->scrub_active) {
                int tgt = app->scrub_ms;
                app->scrub_active = 0;
                logf_("scrub release -> seek %d ms", tgt);
                ym_audio_seek(tgt);
            } else if (!t_dragged) {
                handle_tap(app, t_x0, t_y0);
                t_vel = 0.0f;
            }
        } else if (t_vel > 1.5f || t_vel < -1.5f) {
            if (app->show_lyrics) {
                ym_lyrics_scroll_px(&app->lyrics, t_vel);
                t_vel *= 0.88f;
            } else {
                t_accum += t_vel;
                t_vel *= 0.86f;
                while (t_accum <= -44.0f) { scroll_active_list(app,  1); t_accum += 44.0f; }
                while (t_accum >=  44.0f) { scroll_active_list(app, -1); t_accum -= 44.0f; }
            }
        }
    }
}

static void handle_buttons(YmApp *app, unsigned int pressed) {
    if (app->exit_confirm) {
        if (pressed & SCE_CTRL_CROSS)  { logf_("exit confirm X -> exit"); app->running = 0; }
        if (pressed & SCE_CTRL_CIRCLE) { app->exit_confirm = 0; }
        return;
    }
    const unsigned int sh_l = SCE_CTRL_LTRIGGER | SCE_CTRL_L1;
    const unsigned int sh_r = SCE_CTRL_RTRIGGER | SCE_CTRL_R1;
    if (pressed & sh_r) switch_tab(app, (app->tab + 1) % YM_TAB_COUNT);
    if (pressed & sh_l) switch_tab(app, (app->tab + YM_TAB_COUNT - 1) % YM_TAB_COUNT);

    if (pressed & SCE_CTRL_START) {
        YmAudioStatus st; ym_audio_get_status(&st);
        if (st.state == YM_AUDIO_PLAYING || st.state == YM_AUDIO_PAUSED) ym_audio_toggle();
        else if (app->queue_count > 0) queue_play_index(app, app->queue_idx >= 0 ? app->queue_idx : 0);
    }
    if (pressed & SCE_CTRL_SQUARE) queue_next(app);
    if (pressed & SCE_CTRL_SELECT) {
        app->screen_off = !app->screen_off;
        logf_("SELECT -> screen_off=%d", app->screen_off);
        return;
    }
    if (app->screen_off) return;

    if (app->show_lyrics) {
        if (pressed & SCE_CTRL_CIRCLE) { app->show_lyrics = 0; return; }
        if (pressed & SCE_CTRL_DOWN)   ym_lyrics_step(&app->lyrics,  1);
        if (pressed & SCE_CTRL_UP)     ym_lyrics_step(&app->lyrics, -1);
        if (pressed & SCE_CTRL_CROSS) {
            int seek_ms = 0;
            if (ym_lyrics_seek_selected(&app->lyrics, &seek_ms)) ym_audio_seek(seek_ms);
        }
        return;
    }

    if (app->tab == YM_TAB_SEARCH) {
        unsigned int sc = 0; int handled_o = 0;
        int ev = ym_search_input(&app->search, pressed, &sc, &handled_o);
        if (ev == YM_SI_OPEN_IME) open_ime_for(app, YM_IME_SEARCH);
        else if (ev == YM_SI_PLAY) queue_set_and_play(app, app->search.out_list, app->search.out_count, app->search.out_idx, 0);
        else if (ev == YM_SI_DL_ALBUM) {
            int dr = ym_dl_start_album(app->base_url, app->search.detail_tr, app->search.detail_count);
            if (dr == 0) show_toast(app, "Скачивание альбома...");
            else if (dr == 1) show_toast(app, "Альбом уже скачан");
            else show_toast(app, "Дождитесь текущей загрузки");
        }
        if (handled_o) return;
    } else if (app->tab == YM_TAB_HOME) {
        if (pressed & SCE_CTRL_CROSS) wave_toggle_or_start(app);
        if (pressed & SCE_CTRL_RIGHT) { app->wave_div = (app->wave_div + 1) % 4; if (app->wave_active) start_wave(app); }
        if (pressed & SCE_CTRL_LEFT)  { app->wave_div = (app->wave_div + 3) % 4; if (app->wave_active) start_wave(app); }
        if (pressed & SCE_CTRL_TRIANGLE) { app->wave_mood = (app->wave_mood + 1) % 5; if (app->wave_active) start_wave(app); }
    } else if (app->tab == YM_TAB_LIBRARY) {
        int handled_o = 0;
        int ev = ym_lib_input(&app->lib, pressed, app->base_url, &handled_o);
        if (ev != YM_LI_NONE) handle_lib_event(app, ev);
        if (handled_o) return;
    } else if (app->tab == YM_TAB_SETTINGS) {
        if (pressed & SCE_CTRL_DOWN) app->settings_sel = (app->settings_sel + 1) % 5;
        if (pressed & SCE_CTRL_UP)   app->settings_sel = (app->settings_sel + 4) % 5;
        if (pressed & SCE_CTRL_CROSS) settings_activate(app, app->settings_sel);
        if (app->settings_sel == 1 && (pressed & (SCE_CTRL_LEFT | SCE_CTRL_RIGHT))) {
            settings_activate(app, 1);
        }
    }

    if (pressed & SCE_CTRL_CIRCLE) {
        app->exit_confirm = 1;
    }
}

static int exit_watchdog(unsigned int args, void *argp) {
    (void)args; (void)argp;
    sceKernelDelayThread(3 * 1000 * 1000);
    logf_("exit: WATCHDOG forcing exit");
    sceKernelExitProcess(0);
    return 0;
}

int main(void) {
    log_open();
    logf_("YMVita 0.2.0 starting (vita2d + SceImeDialog)");

    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);

    ym_ime_init();
    r_startup();

    memset(&g_app, 0, sizeof(g_app));
    int had_config = ym_config_load(&g_app.cfg);
    if (!had_config) ym_config_save(&g_app.cfg);
    ui_init(&g_app);
    ym_config_base_url(&g_app.cfg, g_app.base_url, sizeof(g_app.base_url));
    g_app.running = 1;

    int nrc = ym_net_init(10000);
    ym_api_init(g_app.cfg.token);
    ym_cover_init(g_app.base_url);
    logf_("net init rc=%d online=%d token=%d", nrc, ym_net_is_online(), ym_api_has_token());

    if (ym_audio_init() == 0) {
        ym_audio_set_logger(audio_log_bridge);
        ym_audio_set_quality(g_app.cfg.quality);
        logf_("audio engine initialised");
    }

    g_app.net_state = ym_net_is_online() ? YM_NET_OK : YM_NET_FAIL;
    spawn("ym_acct", acct_thread);

    unsigned int vcount = 0;
    while (g_app.running) {
        if (ym_ime_active()) {
            char buf[128];
            int ir = ym_ime_poll(buf, sizeof(buf));
            if (ir != 0) {
                int tgt = g_app.ime_target;
                g_app.ime_target = YM_IME_NONE;
                if (ir == 1 && buf[0]) {
                    if (tgt == YM_IME_SEARCH) {
                        ym_search_run(&g_app.search, g_app.base_url, buf);
                    }
                }
            }
        } else {
            static unsigned int hold_btn = 0;
            static int hold_frames = 0, hold_cd = 0;
            SceCtrlData pad;
            memset(&pad, 0, sizeof(pad));
            unsigned int buttons = (sceCtrlPeekBufferPositive(0, &pad, 1) >= 0) ? pad.buttons : 0;
            unsigned int pressed = buttons & ~g_app.buttons;
            g_app.buttons = buttons;

            /* Accelerating D-pad Up/Down repeat when held */
            unsigned int vdir = buttons & (SCE_CTRL_UP | SCE_CTRL_DOWN);
            if (vdir == SCE_CTRL_UP || vdir == SCE_CTRL_DOWN) {
                if (vdir != hold_btn) { hold_btn = vdir; hold_frames = 0; hold_cd = 18; }
                else {
                    hold_frames++;
                    if (--hold_cd <= 0) {
                        pressed |= hold_btn;
                        hold_cd = (hold_frames < 45) ? 8 : (hold_frames < 95) ? 5 : (hold_frames < 150) ? 3 : 2;
                    }
                }
            } else { hold_btn = 0; hold_frames = 0; hold_cd = 0; }

            if (pressed) handle_buttons(&g_app, pressed);
            if (!g_app.screen_off) handle_touch(&g_app);
        }

        /* Auto-advance queue + keep Vita awake (every 50s) during playback / pocket mode */
        YmAudioStatus au;
        ym_audio_get_status(&au);
        if (g_app.show_lyrics) ym_lyrics_tick(&g_app.lyrics, au.position_ms);
        {
            static unsigned long long last_tick = 0;
            unsigned long long now = sceKernelGetProcessTimeWide();
            if ((g_app.screen_off || au.state == YM_AUDIO_PLAYING || au.state == YM_AUDIO_BUFFERING) &&
                (last_tick == 0 || (now - last_tick) >= 50000000ULL)) {
                sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
                last_tick = now;
            }
        }
        if (g_app.wave_active && au.state == YM_AUDIO_PLAYING) g_app.wave_phase += 0.05f;
        if (au.state == YM_AUDIO_DONE && g_app.queue_count > 0 && g_app.queue_idx >= 0) {
            if (g_app.wave_active) {
                wave_fb_spawn("trackFinished", g_app.queue[g_app.queue_idx].id,
                              au.duration_ms > 0 ? au.duration_ms / 1000 : 0);
                if (g_app.queue_idx + 1 < g_app.queue_count) {
                    queue_play_index(&g_app, g_app.queue_idx + 1);
                } else if (!g_app.wave_loading) {
                    g_app.wave_loading = 1;
                    spawn("ym_wnext", wave_next_thread);
                }
            } else if (g_app.queue_count > 1) {
                queue_next(&g_app);
            }
        }
        if (g_app.toast_frames > 0) g_app.toast_frames--;
        int dl_ok = 0;
        if (ym_dl_poll_done(&dl_ok)) {
            show_toast(&g_app, dl_ok ? "Трек скачан" : "Ошибка скачивания");
            if (dl_ok) ym_lib_refresh_downloads(&g_app.lib);
        }

        ym_cover_tick();
        {
            static int black_frames = 0;
            if (g_app.screen_off) {
                if (black_frames < 2) {
                    r_frame_begin();
                    ui_draw(&g_app);
                    r_frame_end_and_present();
                    black_frames++;
                } else {
                    sceKernelDelayThread(100 * 1000);
                }
            } else {
                black_frames = 0;
                r_frame_begin();
                ui_draw(&g_app);
                r_frame_end_and_present();
            }
        }
        vcount++;
    }

    logf_("render loop exited after %u frames", vcount);
    SceUID wd = sceKernelCreateThread("ym_wd", exit_watchdog, 0x10000100, 0x4000, 0, 0, NULL);
    if (wd >= 0) sceKernelStartThread(wd, 0, NULL);
    g_dev_cancel = 1;
    logf_("exit: audio fini");
    ym_audio_fini();
    ym_api_fini();
    logf_("exit: net shutdown");
    ym_net_shutdown();
    logf_("exit: cover + ime + vita2d shutdown");
    ym_cover_fini();
    ym_ime_shutdown();
    r_shutdown();
    logf_("exit: done");
    if (g_log_fd >= 0) { sceIoClose(g_log_fd); g_log_fd = -1; }
    sceKernelExitProcess(0);
    return 0;
}
