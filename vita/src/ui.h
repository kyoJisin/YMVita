/* YMVita -- UI state + 4-screen layout (960x544, Vita Yandex Music design). */
#ifndef YM_UI_H
#define YM_UI_H

#include "config.h"
#include "search.h"
#include "library.h"
#include "lyrics.h"

#define YM_TAB_COUNT    4
#define YM_TAB_HOME     0
#define YM_TAB_SEARCH   1
#define YM_TAB_LIBRARY  2
#define YM_TAB_SETTINGS 3

#define YM_NET_UNKNOWN  0
#define YM_NET_PENDING  1
#define YM_NET_OK       2
#define YM_NET_FAIL     3

#define YM_ACCT_UNKNOWN 0
#define YM_ACCT_PENDING 1
#define YM_ACCT_OK      2
#define YM_ACCT_NOAUTH  3
#define YM_ACCT_FAIL    4

#define YM_DEV_IDLE     0
#define YM_DEV_STARTING 1
#define YM_DEV_WAITING  2
#define YM_DEV_DONE     3
#define YM_DEV_ERROR    4

#define YM_IME_NONE     0
#define YM_IME_SEARCH   1
#define YM_IME_SERVER   2

typedef struct YmApp {
    YmConfig cfg;
    YmSearch search;
    YmLibrary lib;
    YmLyrics lyrics;
    int show_lyrics;
    int screen_off;
    int exit_confirm;           /* 1 = show exit confirmation modal */
    char base_url[192];

    int tab;                    /* 0..3 */
    int prev_tab;
    int tab_dir;                /* +1 right, -1 left */
    float tab_anim;             /* 0..1 */
    float pill_x, pill_w;       /* smoothly sliding header pill */
    float mini_anim;            /* 0=hidden (Wave), 1=visible */
    float lyrics_anim;          /* 0=closed, 1=open */
    float ly_x0, ly_y0, ly_s0;  /* morph origin rect for cover */
    float wave_card_anim;       /* 0..1 artist card fade-in on Wave */
    float glow_phase;           /* smooth orbital time for neon blobs */
    float glow_bass;            /* smoothed bass / pause-breath level */
    float glow_bands[8];        /* smoothed 8-band frequency spectrum */
    float glow_c1[3];           /* current lerped track accent RGB */
    float glow_c2[3];           /* current lerped mood/collection RGB */
    int quality_edit;           /* 0..2 */
    int wifi_only;              /* Settings toggle */
    int settings_sel;           /* 0..4 */

    /* Home / Wave + Playback Queue */
    volatile int wave_loading;
    volatile int wave_active;   /* 1 = current playback is from Моя волна */
    int wave_div;               /* 0=default, 1=favorite, 2=discover, 3=popular */
    int wave_mood;              /* 0=all, 1=active, 2=fun, 3=calm, 4=sad */
    float wave_phase;
    YmTrack queue[YM_MAX_RESULTS];
    int queue_count;
    int queue_idx;
    int queue_local;            /* 1 = playing local files from ux0: */
    int cur_liked;

    /* Network / Account / Device auth */
    volatile int net_state;
    volatile int health_code;
    volatile int health_len;
    char health_body[512];

    volatile int acct_state;
    char acct_login[64];
    volatile int acct_plus;

    volatile int dev_state;
    char dev_code[32];
    char dev_url[96];
    char dev_session[96];
    volatile int dev_expires_s;

    int ime_target;
    unsigned int buttons;
    unsigned int pressed;
    int touch_held;
    int scrub_active;           /* 0=none, 1=miniplayer bar, 2=wave bar */
    int scrub_ms;               /* preview seek timestamp while dragging */
    char toast[128];
    int  toast_frames;
    int  running;
} YmApp;

void ui_init(YmApp *app);
void ui_draw(YmApp *app);
int  ui_tab_hit(int x, int y);

#endif /* YM_UI_H */
