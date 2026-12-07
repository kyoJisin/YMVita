#include <string.h>
#include <stdlib.h>
#include <math.h>

#include "json.h"

static const char *ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

/* ---- UTF-8 encode one codepoint --------------------------------------- */
static int put_utf8(unsigned int cp, char *out, size_t room) {
    if (cp < 0x80) {
        if (room < 1) return -1;
        out[0] = (char)cp;
        return 1;
    } else if (cp < 0x800) {
        if (room < 2) return -1;
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp < 0x10000) {
        if (room < 3) return -1;
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    if (room < 4) return -1;
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Decodes a JSON string at *p (pointing at the opening quote) into scratch.
 * Returns 0 on success and advances *p past the closing quote. */
static int parse_string(const char **p, char *scratch, size_t scratch_size) {
    const char *s = *p;
    if (*s != '"') return -1;
    s++;
    size_t n = 0;
    while (*s && *s != '"') {
        char c = *s;
        if (c == '\\') {
            s++;
            switch (*s) {
                case '"':  c = '"';  s++; break;
                case '\\': c = '\\'; s++; break;
                case '/':  c = '/';  s++; break;
                case 'b':  c = '\b'; s++; break;
                case 'f':  c = '\f'; s++; break;
                case 'n':  c = '\n'; s++; break;
                case 'r':  c = '\r'; s++; break;
                case 't':  c = '\t'; s++; break;
                case 'u': {
                    unsigned int cp = 0;
                    for (int i = 0; i < 4; i++) {
                        int h = hexval(s[1 + i]);
                        if (h < 0) return -2;
                        cp = (cp << 4) | (unsigned int)h;
                    }
                    s += 5;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        /* surrogate pair -> combine with the following \uXXXX */
                        if (s[0] == '\\' && s[1] == 'u') {
                            unsigned int lo = 0;
                            int ok = 1;
                            for (int i = 0; i < 4; i++) {
                                int h = hexval(s[2 + i]);
                                if (h < 0) { ok = 0; break; }
                                lo = (lo << 4) | (unsigned int)h;
                            }
                            if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                s += 6;
                            }
                        }
                    }
                    int w = put_utf8(cp, scratch + n, scratch_size - n - 1);
                    if (w < 0) return -3;
                    n += (size_t)w;
                    continue;
                }
                default: return -4;
            }
        } else {
            s++;
        }
        if (n + 1 >= scratch_size) return -3;
        scratch[n++] = c;
    }
    if (*s != '"') return -5;
    scratch[n] = '\0';
    *p = s + 1;
    return 0;
}

/* Skips a container by bracket matching, honouring strings. */
static int skip_container(const char **p) {
    const char *s = *p;
    char open = *s;
    char close = (open == '{') ? '}' : ']';
    int depth = 0;
    while (*s) {
        if (*s == '"') {
            char tmp[4];
            int r = parse_string(&s, tmp, sizeof(tmp));
            /* strings longer than the scratch are legal to skip */
            if (r == -3) {
                /* fall back to a raw scan to the closing quote */
                s++;
                while (*s && *s != '"') { if (*s == '\\' && s[1]) s++; s++; }
                if (*s != '"') return -1;
                s++;
                continue;
            }
            if (r < 0) return r;
            continue;
        }
        if (*s == open) depth++;
        else if (*s == close) {
            depth--;
            if (depth == 0) { *p = s + 1; return 0; }
        }
        s++;
    }
    return -1;
}

int js_skip(const char **p) {
    JsVal v;
    char tmp[128];
    return js_parse(p, &v, tmp, sizeof(tmp));
}

int js_parse(const char **p, JsVal *out, char *scratch, size_t scratch_size) {
    const char *s = ws(*p);
    memset(out, 0, sizeof(*out));

    if (*s == '{' || *s == '[') {
        out->type = (*s == '{') ? JS_OBJECT : JS_ARRAY;
        out->start = s;
        int r = skip_container(&s);
        if (r < 0) return r;
        out->end = s;
        *p = s;
        return 0;
    }
    if (*s == '"') {
        out->type = JS_STRING;
        out->start = s;
        int r = parse_string(&s, scratch, scratch_size);
        if (r < 0) return r;
        out->str = scratch;
        out->end = s;
        *p = s;
        return 0;
    }
    if (strncmp(s, "true", 4) == 0) {
        out->type = JS_BOOL; out->boolean = 1; *p = s + 4; return 0;
    }
    if (strncmp(s, "false", 5) == 0) {
        out->type = JS_BOOL; out->boolean = 0; *p = s + 5; return 0;
    }
    if (strncmp(s, "null", 4) == 0) {
        out->type = JS_NULL; *p = s + 4; return 0;
    }
    /* number */
    {
        char *end = 0;
        double d = strtod(s, &end);
        if (end == s) return -1;
        out->type = JS_NUMBER;
        out->num = d;
        out->start = s;
        *p = end;
        return 0;
    }
}

/* ----------------------------------------------------------------------- */

int js_object_get(const JsVal *obj, const char *key, JsVal *out,
                  char *scratch, size_t scratch_size) {
    if (!obj || obj->type != JS_OBJECT) return 0;
    const char *p = obj->start;
    if (*p != '{') return 0;
    p++;
    char keybuf[256];
    for (;;) {
        p = ws(p);
        if (*p == '}') return 0;
        if (*p == ',') { p = ws(p + 1); }
        if (*p != '"') return 0;
        {
            char k[256];
            size_t i = 0;
            p++;
            while (*p && *p != '"' && i < sizeof(k) - 1) {
                if (*p == '\\' && p[1]) p++;
                k[i++] = *p++;
            }
            k[i] = '\0';
            if (*p != '"') return 0;
            p++;
            (void)keybuf;
            p = ws(p);
            if (*p != ':') return 0;
            p = ws(p + 1);
            if (strcmp(k, key) == 0) {
                return js_parse(&p, out, scratch, scratch_size) == 0;
            }
            if (js_skip(&p) < 0) return 0;
        }
    }
}

int js_array_next(const char **cursor, const JsVal *arr, JsVal *out,
                  char *scratch, size_t scratch_size) {
    if (!arr || arr->type != JS_ARRAY) return 0;
    const char *p = ws(*cursor);
    if (p >= arr->end) return 0;
    if (*p == '[') { p = ws(p + 1); }   /* first element: skip the opener */
    if (p >= arr->end) return 0;
    if (*p == ']') { *cursor = p + 1; return 0; }
    if (*p == ',') { p = ws(p + 1); }
    if (p >= arr->end || *p == ']') { *cursor = p + 1; return 0; }
    if (js_parse(&p, out, scratch, scratch_size) < 0) return 0;
    *cursor = p;
    return 1;
}

/* ----------------------------------------------------------------------- */

static int find_top(const char *json, const char **out_keypos) {
    JsVal root;
    const char *p = json;
    char tmp[16];
    if (js_parse(&p, &root, tmp, sizeof(tmp)) < 0) return 0;
    if (root.type != JS_OBJECT) return 0;
    *out_keypos = root.start;
    return 1;
}

int js_find_string(const char *json, const char *key, char *out, size_t out_size) {
    JsVal root, v;
    const char *p = json;
    char scratch[1024];
    if (js_parse(&p, &root, scratch, sizeof(scratch)) < 0) return 0;
    if (!js_object_get(&root, key, &v, scratch, sizeof(scratch))) return 0;
    if (v.type != JS_STRING) return 0;
    if (out_size) {
        strncpy(out, v.str, out_size - 1);
        out[out_size - 1] = '\0';
    }
    return 1;
}

int js_find_double(const char *json, const char *key, double *out) {
    JsVal root, v;
    const char *p = json;
    char scratch[256];
    if (js_parse(&p, &root, scratch, sizeof(scratch)) < 0) return 0;
    if (!js_object_get(&root, key, &v, scratch, sizeof(scratch))) return 0;
    if (v.type == JS_NUMBER) { *out = v.num; return 1; }
    if (v.type == JS_BOOL)   { *out = v.boolean ? 1.0 : 0.0; return 1; }
    return 0;
}

int js_foreach_in_array(const char *json, const char *array_key,
                        JsElemFn cb, void *user,
                        char *scratch, size_t scratch_size) {
    JsVal root, arr, elem;
    const char *p = json;
    if (js_parse(&p, &root, scratch, scratch_size) < 0) return 0;
    if (!js_object_get(&root, array_key, &arr, scratch, scratch_size)) return 0;
    if (arr.type != JS_ARRAY) return 0;

    const char *cur = arr.start;
    while (js_array_next(&cur, &arr, &elem, scratch, scratch_size)) {
        int r = cb(user, &elem);
        if (r) return r;
    }
    return 0;
}
