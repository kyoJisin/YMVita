#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ui.h"
#include "render.h"
#include "audio.h"
#include "cover.h"

static const char *TAB_NAMES[YM_TAB_COUNT] = {
    "Главная", "Поиск", "Библиотека", "Настройки"
};

static int tab_pill_w(int i) {
    /* padding 20 + icon 20 + gap 8 + text + padding 20 */
    return 20 + 20 + 8 + r_text_w(16, 1, TAB_NAMES[i]) + 20;
}

static int tab_pill_x(int target) {
    int px = SAFE_MARGIN;
    for (int i = 0; i < target && i < YM_TAB_COUNT; i++) px += tab_pill_w(i) + 8;
    return px;
}

void ui_init(YmApp *app) {
    app->tab = app->cfg.last_tab;
    if (app->tab < 0 || app->tab >= YM_TAB_COUNT) app->tab = 0;
    app->prev_tab = app->tab;
    app->tab_anim = 1.0f;
    app->pill_x = (float)tab_pill_x(app->tab);
    app->pill_w = (float)tab_pill_w(app->tab);
    app->mini_anim = (app->tab == YM_TAB_HOME) ? 0.0f : 1.0f;
    app->lyrics_anim = 0.0f;
    app->ly_x0 = 24.0f; app->ly_y0 = (float)(MINIPLAYER_Y + 16); app->ly_s0 = 56.0f;
    app->wave_card_anim = 0.0f;
    app->glow_phase = 0.0f; app->glow_bass = 0.15f;
    app->glow_c1[0] = 255.0f; app->glow_c1[1] = 120.0f; app->glow_c1[2] = 90.0f;
    app->glow_c2[0] = 120.0f; app->glow_c2[1] = 80.0f;  app->glow_c2[2] = 255.0f;
    app->quality_edit = app->cfg.quality;
    app->wifi_only = 1;
    app->queue_idx = -1;
    ym_search_init(&app->search);
    ym_lib_init(&app->lib);
    ym_lyrics_init(&app->lyrics);
}

int ui_tab_hit(int x, int y) {
    if (y < 0 || y >= HEADER_H) return -1;
    int px = SAFE_MARGIN;
    for (int i = 0; i < YM_TAB_COUNT; i++) {
        int w = tab_pill_w(i);
        if (x >= px && x < px + w) return i;
        px += w + 8;
    }
    return -1;
}

static void draw_header(const YmApp *app) {
    r_fill(0, 0, SCREEN_W, HEADER_H, COL_BG);
    r_hline(0, HEADER_H - 1, SCREEN_W, COL_BORDER);

    /* Smoothly gliding white pill behind the active tab */
    r_pill((int)(app->pill_x + 0.5f), 10, (int)(app->pill_w + 0.5f), 44, 22, COL_INVERSE_BG);

    int x = SAFE_MARGIN;
    for (int i = 0; i < YM_TAB_COUNT; i++) {
        int w = tab_pill_w(i);
        int active = (i == app->tab);
        uint32_t fg = active ? COL_INVERSE_TEXT : COL_TEXT_DIM;
        r_icon_tab(i, (float)(x + 20), 22.0f, 20.0f, fg);
        r_text_px(x + 20 + 20 + 8, 22, 16, 1, fg, TAB_NAMES[i]);
        x += w + 8;
    }
}

static void draw_miniplayer(const YmApp *app, int y_off) {
    const int y = MINIPLAYER_Y + y_off;   /* 456 + y_off, height 88 */
    r_fill(0, y, SCREEN_W, MINIPLAYER_H, COL_PANEL);
    r_hline(0, y, SCREEN_W, COL_BORDER);

    /* Cover 56x56 at (24, y+16); hidden while morphing into lyrics screen */
    const char *cur_id = (app->queue_idx >= 0 && app->queue_idx < app->queue_count)
                         ? app->queue[app->queue_idx].id : NULL;
    if (app->lyrics_anim <= 0.01f) ym_cover_draw(cur_id, 24, y + 16, 56);

    YmAudioStatus au;
    ym_audio_get_status(&au);
    int active = (au.state == YM_AUDIO_PLAYING || au.state == YM_AUDIO_PAUSED ||
                  au.state == YM_AUDIO_BUFFERING || au.state == YM_AUDIO_DONE ||
                  au.state == YM_AUDIO_ERROR);

    /* Title & artist (x=96, width=200) */
    char tbuf[128], abuf[128];
    const char *title = "Нет трека";
    const char *artist = (app->net_state == YM_NET_FAIL) ? "Нет Wi-Fi"
                       : (app->net_state == YM_NET_PENDING) ? "Подключение..."
                       : "Выберите трек";
    if (active) {
        title = au.title[0] ? au.title : "Нет трека";
        if (au.state == YM_AUDIO_BUFFERING) artist = "Буферизация...";
        else if (au.state == YM_AUDIO_ERROR) artist = au.error[0] ? au.error : "Ошибка";
        else artist = au.artist[0] ? au.artist : "";
    }
    r_text_fit(title, 172, 16, 1, tbuf, sizeof(tbuf));
    r_text_fit(artist, 172, 14, 0, abuf, sizeof(abuf));
    r_text_px(96, y + 23, 16, 1, COL_TEXT, tbuf);
    r_text_px(96, y + 45, 14, 0, COL_TEXT_DIM, abuf);

    /* Lyrics toggle icon between track/artist and timecode (cx = 290) */
    if (app->show_lyrics) r_pill(274, y + 28, 32, 32, 16, COL_FOCUS_BG);
    r_icon_lyrics(290.0f, (float)(y + 44), app->show_lyrics ? COL_TEXT : COL_TEXT_DIM);

    /* Progress bar (x=312 .. 736) */
    char t_cur[16], t_dur[16];
    int pos = (app->scrub_active == 1) ? app->scrub_ms : (active && au.position_ms > 0 ? au.position_ms : 0);
    int dur = active && au.duration_ms > 0 ? au.duration_ms : 0;
    snprintf(t_cur, sizeof(t_cur), "%d:%02d", pos / 60000, (pos / 1000) % 60);
    snprintf(t_dur, sizeof(t_dur), "%d:%02d", dur / 60000, (dur / 1000) % 60);
    r_text_px(312, y + 36, 13, 0, app->scrub_active == 1 ? COL_TEXT : COL_TEXT_DIM, t_cur);
    r_text_px_right(736, y + 36, 13, 0, COL_TEXT_DIM, t_dur);

    const int bx = 352, bw = 342, by = y + 42;
    r_pill(bx, by, bw, 4, 2, COL_CHIP_BORDER);
    if (dur > 0 && pos >= 0) {
        int fw = (int)((long long)bw * pos / dur);
        if (fw > bw) fw = bw;
        if (fw > 0) r_pill(bx, by, fw, 4, 2, COL_TEXT);
        if (app->scrub_active == 1) r_disc((float)(bx + fw), (float)(by + 2), 7.0f, COL_TEXT);
    }

    /* Transport buttons: Prev(774), Play/Pause(824), Next(874), Like(918) */
    r_icon_prev(774.0f, (float)(y + 44), 24.0f, COL_TEXT);
    r_disc(824.0f, (float)(y + 44), 24.0f, COL_TEXT);
    if (au.state == YM_AUDIO_PLAYING)
        r_icon_pause(824.0f, (float)(y + 44), 22.0f, COL_BG);
    else
        r_icon_play(826.0f, (float)(y + 44), 22.0f, COL_BG);
    r_icon_next(874.0f, (float)(y + 44), 24.0f, COL_TEXT);
    r_icon_heart(918.0f, (float)(y + 44), 22.0f, app->cur_liked,
                 app->cur_liked ? COL_TEXT : COL_TEXT_DIM);
}

static const char *WAVE_DIV_LBL[4]  = { "Обычный", "Любимое", "Незнакомое", "Популярное" };
static const char *WAVE_MOOD_LBL[5] = { "Любое", "Бодрое", "Весёлое", "Спокойное", "Грустное" };

static void draw_home(const YmApp *app) {
    const int x = PAGE_PAD_X;
    int y = CONTENT_Y + 34;

    YmAudioStatus au;
    ym_audio_get_status(&au);
    int in_wave = app->wave_active &&
                  (au.state == YM_AUDIO_PLAYING || au.state == YM_AUDIO_PAUSED ||
                   au.state == YM_AUDIO_BUFFERING);

    if (in_wave && au.state == YM_AUDIO_PLAYING)
        r_text_px(x, y, 14, 1, COL_TEXT, "В   Э Ф И Р Е   ·   М О Я   В О Л Н А");
    else if (in_wave && au.state == YM_AUDIO_PAUSED)
        r_text_px(x, y, 14, 1, COL_TEXT_DIM, "П А У З А   ·   М О Я   В О Л Н А");
    else
        r_text_px(x, y, 14, 1, COL_TEXT_DIM, "Д Л Я   В А С");

    y += 24;
    r_text_px(x, y, 48, 1, COL_TEXT, "Моя волна");
    y += 60;
    r_text_px(x, y, 18, 0, COL_TEXT_DIM, "Бесконечная музыка, подобранная под ваш вкус");
    y += 38;

    /* Pill CTA button: Запустить / Пауза / Воспроизведение */
    int show_pause = (in_wave && au.state == YM_AUDIO_PLAYING);
    const char *btn_lbl = app->wave_loading ? "Загрузка..."
                        : show_pause ? "Пауза"
                        : (in_wave && au.state == YM_AUDIO_PAUSED) ? "Воспроизведение"
                        : "Запустить";
    int bw = 32 + 22 + 12 + r_text_w(20, 1, btn_lbl) + 32;
    r_pill(x, y, bw, 56, 28, COL_INVERSE_BG);
    if (show_pause) r_icon_pause((float)(x + 32 + 11), (float)(y + 28), 22.0f, COL_INVERSE_TEXT);
    else            r_icon_play((float)(x + 32 + 11),  (float)(y + 28), 22.0f, COL_INVERSE_TEXT);
    r_text_px(x + 32 + 22 + 12, y + 16, 20, 1, COL_INVERSE_TEXT, btn_lbl);
    y += 74;

    /* Wave diversity chips (y = CONTENT_Y + 230 -> 294) */
    int cx = x;
    for (int i = 0; i < 4; i++) {
        int cw = r_text_w(14, 0, WAVE_DIV_LBL[i]) + 28;
        if (i == app->wave_div) {
            r_pill(cx, y, cw, 34, 17, COL_INVERSE_BG);
            r_text_px(cx + 14, y + 9, 14, 0, COL_INVERSE_TEXT, WAVE_DIV_LBL[i]);
        } else {
            r_pill_outline(cx, y, cw, 34, 17, COL_BG, COL_CHIP_BORDER);
            r_text_px(cx + 14, y + 9, 14, 0, COL_TEXT_DIM, WAVE_DIV_LBL[i]);
        }
        cx += cw + 8;
    }
    y += 44;

    /* Mood chip (y = CONTENT_Y + 274 -> 338) */
    char mood_str[64];
    snprintf(mood_str, sizeof(mood_str), "Настроение: %s   (/\\)", WAVE_MOOD_LBL[app->wave_mood % 5]);
    int mw = r_text_w(14, 0, mood_str) + 28;
    r_pill_outline(x, y, mw, 32, 16, COL_PANEL, COL_CHIP_BORDER);
    r_text_px(x + 14, y + 8, 14, 0, COL_TEXT_DIM, mood_str);

    int active = (au.state == YM_AUDIO_PLAYING || au.state == YM_AUDIO_PAUSED ||
                  au.state == YM_AUDIO_BUFFERING || au.state == YM_AUDIO_ERROR);
    const char *cur_id = (app->queue_idx >= 0 && app->queue_idx < app->queue_count)
                         ? app->queue[app->queue_idx].id : NULL;

    /* Inline playback controls on Wave tab (since bottom mini-player is hidden here) */
    if (active) {
        char t_cur[16], t_dur[16];
        int pos = (app->scrub_active == 2) ? app->scrub_ms : (au.position_ms > 0 ? au.position_ms : 0);
        int dur = au.duration_ms > 0 ? au.duration_ms : 0;
        snprintf(t_cur, sizeof(t_cur), "%d:%02d", pos / 60000, (pos / 1000) % 60);
        snprintf(t_dur, sizeof(t_dur), "%d:%02d", dur / 60000, (dur / 1000) % 60);
        r_text_px(x, 434, 13, 0, app->scrub_active == 2 ? COL_TEXT : COL_TEXT_DIM, t_cur);
        r_text_px_right(x + 420, 434, 13, 0, COL_TEXT_DIM, t_dur);
        const int bx = x + 44, bw = 330, by = 440;
        r_pill(bx, by, bw, 4, 2, COL_CHIP_BORDER);
        if (dur > 0 && pos >= 0) {
            int fw = (int)((long long)bw * pos / dur);
            if (fw > bw) fw = bw;
            if (fw > 0) r_pill(bx, by, fw, 4, 2, COL_TEXT);
            if (app->scrub_active == 2) r_disc((float)(bx + fw), (float)(by + 2), 7.0f, COL_TEXT);
        }
        r_icon_prev((float)(x + 22), 486.0f, 24.0f, COL_TEXT);
        r_disc((float)(x + 76), 486.0f, 22.0f, COL_TEXT);
        if (au.state == YM_AUDIO_PLAYING) r_icon_pause((float)(x + 76), 486.0f, 20.0f, COL_BG);
        else                              r_icon_play((float)(x + 78), 486.0f, 20.0f, COL_BG);
        r_icon_next((float)(x + 130), 486.0f, 24.0f, COL_TEXT);
        r_icon_heart((float)(x + 188), 486.0f, 22.0f, app->cur_liked,
                     app->cur_liked ? COL_TEXT : COL_TEXT_DIM);
        if (app->show_lyrics) r_pill(x + 226, 470, 32, 32, 16, COL_FOCUS_BG);
        r_icon_lyrics((float)(x + 242), 486.0f, app->show_lyrics ? COL_TEXT : COL_TEXT_DIM);
    }

    /* Right side: Artist cutout portrait + neon bass-reactive glow when playing */
    if (active && cur_id && app->wave_card_anim > 0.01f) {
        float ca = app->wave_card_anim;
        int ta = (int)(ca * 255.0f + 0.5f);
        char art_id[44], acut[128], tcut[128];
        snprintf(art_id, sizeof(art_id), "art_%s", cur_id);
        int has_art = ym_cover_has(art_id);

        uint32_t c1 = RGB((int)app->glow_c1[0], (int)app->glow_c1[1], (int)app->glow_c1[2]);
        uint32_t c2 = RGB((int)app->glow_c2[0], (int)app->glow_c2[1], (int)app->glow_c2[2]);
        uint32_t c3 = RGB((int)((app->glow_c1[0] + app->glow_c2[0]) * 0.5f),
                          (int)((app->glow_c1[1] + app->glow_c2[1]) * 0.5f),
                          (int)((app->glow_c1[2] + app->glow_c2[2]) * 0.5f));
        r_wave_glow(756.0f, 282.0f, app->glow_phase, app->glow_bass, app->glow_bands, c1, c2, c3, ca);

        r_text_fit(au.artist[0] ? au.artist : "Исполнитель", 420, 48, 1, acut, sizeof(acut));
        r_text_px_center_scale(756, 98, 48, 1, 0.66f, RGBA_C(0xF6, 0xF6, 0xF6, ta), acut);

        if (has_art) {
            ym_cover_draw_scaled(art_id, 608.0f, 134.0f, 296.0f, 296, ca);
            r_pill(608, 338, 296, 92, 14, RGBA_C(0x0E, 0x0E, 0x0E, (int)(ca * 215.0f)));
            if (app->lyrics_anim <= 0.01f)
                ym_cover_draw_scaled(cur_id, 618.0f, 346.0f, 76.0f, 220, ca);
            r_text_fit(au.title[0] ? au.title : "Без названия", 190, 18, 1, tcut, sizeof(tcut));
            r_text_px(704, 360, 18, 1, RGBA_C(0xF2, 0xF2, 0xF2, ta), tcut);
            const char *sub = (au.state == YM_AUDIO_BUFFERING) ? "Буферизация..."
                            : (au.state == YM_AUDIO_ERROR) ? (au.error[0] ? au.error : "Ошибка")
                            : "Сейчас играет";
            r_text_px(704, 388, 14, 0, RGBA_C(0xA8, 0xA8, 0xA8, ta), sub);
        } else {
            if (app->lyrics_anim <= 0.01f)
                ym_cover_draw_scaled(cur_id, 638.0f, 144.0f, 236.0f, 236, ca);
            r_text_fit(au.title[0] ? au.title : "Без названия", 300, 20, 1, tcut, sizeof(tcut));
            r_text_px_center(756, 396, 20, 1, RGBA_C(0xF2, 0xF2, 0xF2, ta), tcut);
        }
    } else {
        r_wave_art(756.0f, (float)(CONTENT_Y + (SCREEN_H - CONTENT_Y) / 2 - 16), app->wave_phase);
    }
}

static void draw_library(const YmApp *app) {
    ym_lib_draw(&app->lib);
}

static void draw_settings(const YmApp *app) {
    const int x = PAGE_PAD_X;
    const int w = SCREEN_W - PAGE_PAD_X * 2;
    const int y0 = CONTENT_Y + 12;   /* 76 */

    char acc_val[96];
    if (app->dev_state == YM_DEV_WAITING) {
        snprintf(acc_val, sizeof(acc_val), "Код: %s  (%d с)", app->dev_code, app->dev_expires_s);
    } else if (app->dev_state == YM_DEV_STARTING) {
        snprintf(acc_val, sizeof(acc_val), "Запрос кода...");
    } else if (app->dev_state == YM_DEV_DONE) {
        snprintf(acc_val, sizeof(acc_val), "Вход выполнен (%s)", app->acct_login);
    } else if (app->acct_state == YM_ACCT_OK) {
        snprintf(acc_val, sizeof(acc_val), "Вход выполнен · %s", app->acct_login);
    } else if (app->acct_state == YM_ACCT_PENDING) {
        snprintf(acc_val, sizeof(acc_val), "Проверка...");
    } else if (app->acct_state == YM_ACCT_NOAUTH) {
        snprintf(acc_val, sizeof(acc_val), "Войти по коду");
    } else {
        snprintf(acc_val, sizeof(acc_val), "Нет связи");
    }

    static const char *Q_LBL[3] = { "Низкое", "Стандартное", "Высокое" };
    int q = app->quality_edit;
    if (q < 0 || q > 2) q = 2;

    const char *about_val = "YMVita 0.3 · Прямой режим";

    const char *labels[5] = {
        "Аккаунт Яндекс",
        "Качество звука",
        "Загрузка только по Wi-Fi",
        "Кэш треков",
        "О приложении"
    };
    const char *vals[5] = { acc_val, Q_LBL[q], "", "Очистить", about_val };

    for (int i = 0; i < 5; i++) {
        int ry = y0 + i * 56;
        int foc = (i == app->settings_sel);
        if (foc) {
            r_pill(x, ry + 2, w, 52, 10, COL_FOCUS_BG);
            r_pill(x + 2, ry + 12, 3, 32, 2, COL_TEXT);
        }
        r_text_px(x + 12, ry + 18, 18, 1, COL_TEXT, labels[i]);

        if (i == 2) {
            r_toggle_switch(x + w - 60, ry + 13, app->wifi_only);
        } else {
            if (vals[i][0]) {
                r_text_px_right(x + w - 34, ry + 19, 16, 0, COL_TEXT_DIM, vals[i]);
            }
            r_icon_chevron((float)(x + w - 16), (float)(ry + 28), 18.0f, COL_TEXT_DIM);
        }
        if (!foc) r_hline(x, ry + 55, w, COL_DIVIDER);
    }

    if (app->dev_state == YM_DEV_WAITING) {
        char info[160];
        snprintf(info, sizeof(info), "Откройте %s и введите код %s (X — отмена)",
                 app->dev_url, app->dev_code);
        r_text_px(x + 12, y0 + 5 * 56 + 16, 15, 0, COL_TEXT, info);
    } else if (app->dev_state == YM_DEV_ERROR) {
        r_text_px(x + 12, y0 + 5 * 56 + 16, 15, 0, COL_TEXT_DIM,
                  "Вход не выполнен: код не подтверждён или нет связи. Нажмите X чтобы повторить.");
    }
}

void ui_draw(YmApp *app) {
    if (app->screen_off) {
        r_clear(RGBA_C(0, 0, 0, 255));
        return;
    }

    /* Advance 60 FPS smooth UI animations */
    float tx = (float)tab_pill_x(app->tab), tw = (float)tab_pill_w(app->tab);
    app->pill_x += (tx - app->pill_x) * 0.24f;
    app->pill_w += (tw - app->pill_w) * 0.24f;
    if (app->tab_anim < 1.0f) {
        app->tab_anim += 0.09f;
        if (app->tab_anim > 1.0f) app->tab_anim = 1.0f;
    }
    float mini_tgt = (app->tab == YM_TAB_HOME && !app->show_lyrics) ? 0.0f : 1.0f;
    app->mini_anim += (mini_tgt - app->mini_anim) * 0.22f;
    if (app->mini_anim < 0.005f && mini_tgt == 0.0f) app->mini_anim = 0.0f;
    if (app->mini_anim > 0.995f && mini_tgt == 1.0f) app->mini_anim = 1.0f;

    float ly_tgt = app->show_lyrics ? 1.0f : 0.0f;
    if (app->lyrics_anim < ly_tgt) {
        app->lyrics_anim += 0.085f;
        if (app->lyrics_anim > 1.0f) app->lyrics_anim = 1.0f;
    } else if (app->lyrics_anim > ly_tgt) {
        app->lyrics_anim -= 0.085f;
        if (app->lyrics_anim < 0.0f) app->lyrics_anim = 0.0f;
    }

    YmAudioStatus au; ym_audio_get_status(&au);
    int au_active = (au.state == YM_AUDIO_PLAYING || au.state == YM_AUDIO_PAUSED ||
                     au.state == YM_AUDIO_BUFFERING || au.state == YM_AUDIO_ERROR);
    float wc_tgt = au_active ? 1.0f : 0.0f;
    app->wave_card_anim += (wc_tgt - app->wave_card_anim) * 0.14f;

    /* Audio-reactive loop: 20-150 Hz bass EMA when playing; 15-20% calm breathing when paused/idle */
    float raw_bass = 0.0f, raw_rms = 0.0f, raw_bands[8];
    ym_audio_get_levels(&raw_bass, &raw_rms);
    ym_audio_get_bands(raw_bands);
    if (au.state == YM_AUDIO_PLAYING) {
        float ema = (raw_bass > app->glow_bass) ? 0.38f : 0.10f;
        app->glow_bass += (raw_bass - app->glow_bass) * ema;
        app->glow_phase += 0.024f + app->glow_bass * 0.058f;
        for (int i = 0; i < 8; i++) {
            float bk = (raw_bands[i] > app->glow_bands[i]) ? 0.42f : 0.14f;
            app->glow_bands[i] += (raw_bands[i] - app->glow_bands[i]) * bk;
        }
    } else {
        app->glow_phase += 0.005f; /* ~20% base speed on pause/idle */
        float breath = 0.16f + 0.05f * sinf(app->glow_phase * 2.2f); /* 15-20% calm breathing */
        app->glow_bass += (breath - app->glow_bass) * 0.05f;
        for (int i = 0; i < 8; i++) {
            float idle_b = 0.06f + 0.03f * sinf(app->glow_phase * 1.5f + (float)i * 0.7f);
            app->glow_bands[i] += (idle_b - app->glow_bands[i]) * 0.06f;
        }
    }

    /* Palette State Machine:
     * - Wave mode: ignore cover colors, map by mood_energy / genre
     * - Regular player mode: use track derivedColors (accent + miniPlayer/average) */
    const YmTrack *cur_tr = (app->queue_idx >= 0 && app->queue_idx < app->queue_count)
                            ? &app->queue[app->queue_idx] : NULL;
    float t1[3] = { 255.0f, 85.0f, 0.0f }, t2[3] = { 230.0f, 46.0f, 0.0f };
    if (app->wave_active) {
        int bucket = 0; /* 1=active/rap/rock, 2=fun/pop/dance, 3=calm/chill/indie, 4=sad */
        if (app->wave_mood >= 1 && app->wave_mood <= 4) {
            bucket = app->wave_mood;
        } else if (cur_tr && cur_tr->genre[0]) {
            const char *g = cur_tr->genre;
            if (strstr(g, "rap") || strstr(g, "hip") || strstr(g, "rock") || strstr(g, "metal") ||
                strstr(g, "punk") || strstr(g, "hard") || strstr(g, "trap") || strstr(g, "phonk") ||
                strstr(g, "alt")) bucket = 1;
            else if (strstr(g, "pop") || strstr(g, "dance") || strstr(g, "disco") || strstr(g, "electr") ||
                     strstr(g, "house") || strstr(g, "edm")) bucket = 2;
            else if (strstr(g, "chill") || strstr(g, "indie") || strstr(g, "ambient") || strstr(g, "lofi") ||
                     strstr(g, "jazz") || strstr(g, "soul") || strstr(g, "rnb") || strstr(g, "folk") ||
                     strstr(g, "class")) bucket = 3;
            else if (strstr(g, "sad") || strstr(g, "dark") || strstr(g, "emo") || strstr(g, "blues") ||
                     strstr(g, "shanson") || strstr(g, "synth")) bucket = 4;
        }
        if (bucket == 2) {
            t1[0] = 174.0f; t1[1] = 234.0f; t1[2] =   0.0f; /* #AEEA00 */
            t2[0] =   0.0f; t2[1] = 200.0f; t2[2] =  83.0f; /* #00C853 */
        } else if (bucket == 3) {
            t1[0] =   0.0f; t1[1] = 191.0f; t1[2] = 165.0f; /* #00BFA5 */
            t2[0] =   0.0f; t2[1] = 145.0f; t2[2] = 234.0f; /* #0091EA */
        } else if (bucket == 4) {
            t1[0] =  41.0f; t1[1] =  98.0f; t1[2] = 255.0f; /* #2962FF */
            t2[0] =  98.0f; t2[1] =   0.0f; t2[2] = 234.0f; /* #6200EA */
        } else {
            t1[0] = 255.0f; t1[1] =  85.0f; t1[2] =   0.0f; /* #FF5500 */
            t2[0] = 230.0f; t2[1] =  46.0f; t2[2] =   0.0f; /* #E62E00 */
        }
    } else if (cur_tr && cur_tr->has_dc) {
        t1[0] = (float)cur_tr->dc_accent[0]; t1[1] = (float)cur_tr->dc_accent[1]; t1[2] = (float)cur_tr->dc_accent[2];
        t2[0] = (float)cur_tr->dc_avg[0];    t2[1] = (float)cur_tr->dc_avg[1];    t2[2] = (float)cur_tr->dc_avg[2];
    } else if (cur_tr) {
        unsigned char ar = 0, ag = 0, ab = 0;
        if (ym_cover_get_accent(cur_tr->id, &ar, &ag, &ab)) {
            t1[0] = (float)ar; t1[1] = (float)ag; t1[2] = (float)ab;
            t2[0] = (float)ar * 0.7f; t2[1] = (float)ag * 0.7f; t2[2] = (float)ab * 0.7f;
        }
    }
    /* Smooth ~1.3s RGB lerp (k = 0.032 per 60 FPS frame) */
    for (int i = 0; i < 3; i++) {
        app->glow_c1[i] += (t1[i] - app->glow_c1[i]) * 0.032f;
        app->glow_c2[i] += (t2[i] - app->glow_c2[i]) * 0.032f;
    }

    r_clear(COL_BG);
    draw_header(app);

    switch (app->tab) {
        case YM_TAB_SEARCH:   ym_search_draw(&app->search); break;
        case YM_TAB_LIBRARY:  draw_library(app);            break;
        case YM_TAB_SETTINGS: draw_settings(app);           break;
        case YM_TAB_HOME:
        default:              draw_home(app);               break;
    }

    /* Smooth tab-switch fade curtain */
    if (app->tab_anim < 1.0f) {
        float inv = 1.0f - app->tab_anim;
        int fa = (int)(inv * inv * 210.0f);
        r_fill(0, CONTENT_Y, SCREEN_W, SCREEN_H - CONTENT_Y, RGBA_C(0x0E, 0x0E, 0x0E, fa));
    }

    if (app->mini_anim > 0.01f) {
        int y_off = (int)((1.0f - app->mini_anim) * (float)MINIPLAYER_H + 0.5f);
        draw_miniplayer(app, y_off);
    }

    if (app->lyrics_anim > 0.001f) {
        const char *cur_id = (app->queue_idx >= 0 && app->queue_idx < app->queue_count)
                             ? app->queue[app->queue_idx].id : NULL;
        ym_lyrics_draw_anim(&app->lyrics, cur_id, au.title, au.artist,
                            app->lyrics_anim, app->ly_x0, app->ly_y0, app->ly_s0);
    }

    if (app->toast_frames > 0 && app->toast[0]) {
        int tw2 = r_text_w(14, 1, app->toast) + 32;
        int tx2 = (SCREEN_W - tw2) / 2;
        r_pill(tx2, MINIPLAYER_Y - 46, tw2, 34, 17, COL_INVERSE_BG);
        r_text_px_center(SCREEN_W / 2, MINIPLAYER_Y - 37, 14, 1, COL_INVERSE_TEXT, app->toast);
    }

    if (app->exit_confirm) {
        r_fill(0, 0, SCREEN_W, SCREEN_H, RGBA_C(0, 0, 0, 180));
        r_pill_outline(280, 182, 400, 180, 18, COL_PANEL, COL_BORDER);
        r_text_px_center(480, 208, 20, 1, COL_TEXT, "Выйти из YMVita?");
        r_text_px_center(480, 242, 14, 0, COL_TEXT_DIM, "Воспроизведение будет остановлено");
        r_pill_outline(312, 290, 156, 44, 22, COL_BG, COL_CHIP_BORDER);
        r_text_px_center(390, 304, 15, 1, COL_TEXT, "Отмена  (O)");
        r_pill(492, 290, 156, 44, 22, COL_INVERSE_BG);
        r_text_px_center(570, 304, 15, 1, COL_INVERSE_TEXT, "Выйти  (X)");
    }
}
