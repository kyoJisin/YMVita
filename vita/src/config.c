#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>

#include "config.h"

static void set_defaults(YmConfig *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    strcpy(cfg->server, "192.168.1.14:8080");
    cfg->token[0] = '\0';
    cfg->quality = YM_QUALITY_HIGH;
    cfg->last_tab = 0;
}

/* ---- minimal JSON scanner ---------------------------------------------- */

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

/* Reads a JSON string at p (which must point at '"') into out. Returns the
 * position after the closing quote, or NULL on malformed input. */
static const char *read_string(const char *p, char *out, int out_size) {
    if (*p != '"') return 0;
    p++;
    int n = 0;
    while (*p && *p != '"') {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            switch (*p) {
                case 'n': c = '\n'; break;
                case 't': c = '\t'; break;
                case 'r': c = '\r'; break;
                case '"': c = '"';  break;
                case '\\': c = '\\'; break;
                case '/': c = '/';  break;
                case 'u': /* keep it simple: drop the escape, skip 4 hex */
                    p += 4;
                    c = '?';
                    break;
                default: c = *p; break;
            }
        }
        if (n < out_size - 1) out[n++] = c;
        p++;
    }
    if (out_size > 0) out[n] = '\0';
    return *p == '"' ? p + 1 : 0;
}

/* Reads an integer at p. */
static const char *read_int(const char *p, int *out) {
    char *end = 0;
    long v = strtol(p, &end, 10);
    if (end == p) return 0;
    *out = (int)v;
    return end;
}

/* Skips one JSON value (object/array/string/number/literal). */
static const char *skip_value(const char *p) {
    p = skip_ws(p);
    if (*p == '"') {
        char tmp[8];
        return read_string(p, tmp, sizeof(tmp));
    }
    if (*p == '{' || *p == '[') {
        char open = *p, close = (open == '{') ? '}' : ']';
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                char tmp[8];
                const char *q = read_string(p, tmp, sizeof(tmp));
                if (!q) return 0;
                p = q;
                continue;
            }
            if (*p == open) depth++;
            else if (*p == close) {
                depth--;
                if (depth == 0) return p + 1;
            }
            p++;
        }
        return 0;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']') p++;
    return p;
}

static void parse_object(const char *p, YmConfig *cfg) {
    if (*p != '{') return;
    p++;
    while (*p) {
        p = skip_ws(p);
        if (*p == '}') return;
        if (*p == ',') { p++; continue; }
        char key[64];
        p = read_string(p, key, sizeof(key));
        if (!p) return;
        p = skip_ws(p);
        if (*p != ':') return;
        p = skip_ws(p + 1);

        if (strcmp(key, "server") == 0) {
            p = read_string(p, cfg->server, sizeof(cfg->server));
        } else if (strcmp(key, "token") == 0) {
            p = read_string(p, cfg->token, sizeof(cfg->token));
        } else if (strcmp(key, "quality") == 0) {
            p = read_int(p, &cfg->quality);
        } else if (strcmp(key, "last_tab") == 0) {
            p = read_int(p, &cfg->last_tab);
        } else {
            p = skip_value(p);
        }
        if (!p) return;
    }
}

int ym_config_load(YmConfig *cfg) {
    set_defaults(cfg);

    SceUID fd = sceIoOpen(YM_CONFIG_PATH, SCE_O_RDONLY, 0);
    if (fd < 0) return 0;

    static char buf[4096];
    int n = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (n <= 0) return 0;
    buf[n] = '\0';

    parse_object(skip_ws(buf), cfg);
    if (cfg->last_tab < 0 || cfg->last_tab > 3) cfg->last_tab = 0;
    if (cfg->quality < 0 || cfg->quality > 2) cfg->quality = YM_QUALITY_HIGH;
    return 1;
}

static void json_escape(const char *in, char *out, int out_size) {
    int n = 0;
    for (const char *p = in; *p && n < out_size - 2; p++) {
        if (*p == '"' || *p == '\\') {
            if (n < out_size - 3) { out[n++] = '\\'; out[n++] = *p; }
        } else if ((unsigned char)*p < 0x20) {
            /* control chars are not legal raw in JSON */
        } else {
            out[n++] = *p;
        }
    }
    out[n] = '\0';
}

int ym_config_save(const YmConfig *cfg) {
    sceIoMkdir(YM_CONFIG_DIR, 0777);

    char esc_server[YM_SERVER_MAX * 2];
    char esc_token[YM_TOKEN_MAX * 2];
    json_escape(cfg->server, esc_server, sizeof(esc_server));
    json_escape(cfg->token, esc_token, sizeof(esc_token));

    char buf[2048];
    int n = snprintf(buf, sizeof(buf),
                     "{\n"
                     "  \"server\": \"%s\",\n"
                     "  \"token\": \"%s\",\n"
                     "  \"quality\": %d,\n"
                     "  \"last_tab\": %d\n"
                     "}\n",
                     esc_server, esc_token, cfg->quality, cfg->last_tab);
    if (n <= 0 || n >= (int)sizeof(buf)) return -1;

    const char *tmp = YM_CONFIG_PATH ".tmp";
    SceUID fd = sceIoOpen(tmp, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
    if (fd < 0) return (int)fd;
    int written = sceIoWrite(fd, buf, (unsigned int)n);
    sceIoClose(fd);
    if (written != n) {
        sceIoRemove(tmp);
        return -2;
    }
    /* rename: on Vita the target must be gone first */
    sceIoRemove(YM_CONFIG_PATH);
    int rc = sceIoRename(tmp, YM_CONFIG_PATH);
    if (rc < 0) return rc;
    return 0;
}

void ym_config_base_url(const YmConfig *cfg, char *out, int out_size) {
    const char *s = cfg->server;
    while (*s == ' ') s++;
    /* already carries a scheme? */
    if (strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0) {
        snprintf(out, out_size, "%s", s);
        return;
    }
    /* explicit port? (colon after the host part, not IPv6 brackets) */
    int has_port = strchr(s, ':') != 0;
    if (has_port)
        snprintf(out, out_size, "http://%s", s);
    else
        snprintf(out, out_size, "http://%s:8080", s);
}
