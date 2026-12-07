#include <string.h>
#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/ime_dialog.h>

#include "ime.h"

static int g_apputil_inited = 0;
static int g_ime_open = 0;
static SceWChar16 g_title16[SCE_IME_DIALOG_MAX_TITLE_LENGTH + 1];
static SceWChar16 g_init16[SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1];
static SceWChar16 g_buf16[SCE_IME_DIALOG_MAX_TEXT_LENGTH + 1];

static void utf8_to_utf16(const char *src, SceWChar16 *dst, size_t cap) {
    size_t o = 0;
    if (!src || !cap) { if (cap) dst[0] = 0; return; }
    const unsigned char *s = (const unsigned char *)src;
    while (*s && o + 1 < cap) {
        uint32_t cp;
        if (s[0] < 0x80) { cp = s[0]; s += 1; }
        else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
            cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F); s += 2;
        } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
            cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
            s += 3;
        } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
            cp = '?'; s += 4;
        } else { cp = '?'; s += 1; }
        dst[o++] = (SceWChar16)(cp <= 0xFFFF ? cp : '?');
    }
    dst[o] = 0;
}

static void utf16_to_utf8(const SceWChar16 *src, char *dst, size_t cap) {
    size_t o = 0;
    if (!cap) return;
    if (!src) { dst[0] = '\0'; return; }
    while (*src && o + 1 < cap) {
        uint32_t cp = *src++;
        if (cp < 0x80) {
            dst[o++] = (char)cp;
        } else if (cp < 0x800 && o + 2 < cap) {
            dst[o++] = (char)(0xC0 | (cp >> 6));
            dst[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (o + 3 < cap) {
            dst[o++] = (char)(0xE0 | (cp >> 12));
            dst[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[o++] = (char)(0x80 | (cp & 0x3F));
        } else break;
    }
    dst[o] = '\0';
}

void ym_ime_init(void) {
    SceAppUtilInitParam init_p;
    SceAppUtilBootParam boot_p;
    memset(&init_p, 0, sizeof(init_p));
    memset(&boot_p, 0, sizeof(boot_p));
    if (sceAppUtilInit(&init_p, &boot_p) >= 0) g_apputil_inited = 1;

    SceCommonDialogConfigParam cfg;
    sceCommonDialogConfigParamInit(&cfg);
    sceCommonDialogSetConfigParam(&cfg);
}

void ym_ime_shutdown(void) {
    if (g_ime_open) {
        sceImeDialogAbort();
        sceImeDialogTerm();
        g_ime_open = 0;
    }
    if (g_apputil_inited) {
        sceAppUtilShutdown();
        g_apputil_inited = 0;
    }
}

int ym_ime_open(const char *title_utf8, const char *initial_utf8,
                int max_chars, int is_search) {
    if (g_ime_open) return -1;
    if (max_chars <= 0 || max_chars > 256) max_chars = 64;

    utf8_to_utf16(title_utf8 ? title_utf8 : "", g_title16, SCE_IME_DIALOG_MAX_TITLE_LENGTH);
    utf8_to_utf16(initial_utf8 ? initial_utf8 : "", g_init16, SCE_IME_DIALOG_MAX_TEXT_LENGTH);
    memset(g_buf16, 0, sizeof(g_buf16));

    SceImeDialogParam p;
    sceImeDialogParamInit(&p);
    p.supportedLanguages = SCE_IME_LANGUAGE_RUSSIAN | SCE_IME_LANGUAGE_ENGLISH;
    p.languagesForced    = SCE_FALSE;
    p.type               = is_search ? SCE_IME_TYPE_DEFAULT : SCE_IME_TYPE_URL;
    p.option             = 0;
    p.dialogMode         = SCE_IME_DIALOG_DIALOG_MODE_WITH_CANCEL;
    p.textBoxMode        = SCE_IME_DIALOG_TEXTBOX_MODE_WITH_CLEAR;
    p.enterLabel         = is_search ? SCE_IME_ENTER_LABEL_SEARCH : SCE_IME_ENTER_LABEL_DEFAULT;
    p.title              = g_title16;
    p.maxTextLength      = (SceUInt32)max_chars;
    p.initialText        = g_init16;
    p.inputTextBuffer    = g_buf16;

    int rc = sceImeDialogInit(&p);
    if (rc < 0) return rc;
    g_ime_open = 1;
    return 0;
}

int ym_ime_active(void) { return g_ime_open; }

int ym_ime_poll(char *out_utf8, size_t out_cap) {
    if (!g_ime_open) return 0;
    SceCommonDialogStatus st = sceImeDialogGetStatus();
    if (st != SCE_COMMON_DIALOG_STATUS_FINISHED) return 0;

    SceImeDialogResult res;
    memset(&res, 0, sizeof(res));
    sceImeDialogGetResult(&res);
    sceImeDialogTerm();
    g_ime_open = 0;

    if (res.button == SCE_IME_DIALOG_BUTTON_ENTER) {
        utf16_to_utf8(g_buf16, out_utf8, out_cap);
        return 1;
    }
    return -1;
}
