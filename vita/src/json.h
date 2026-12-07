/* YMJson -- tiny read-only JSON pull parser for the YMVita backend replies.
 *
 * The backend returns small, well-formed JSON (FastAPI). Pulling in a full
 * JSON library is unnecessary; this scanner is ~250 lines, has no
 * allocations, and never writes outside the buffers it is handed.
 *
 * It understands the whole grammar (objects, arrays, strings with the usual
 * escapes incl. \uXXXX -> UTF-8, numbers, true/false/null) so that a
 * malformed reply is rejected instead of silently mis-parsed.
 *
 * Usage: walk with js_enter_object/js_enter_array/js_next_key/js_value...
 * or use the two helpers at the bottom (js_find_string / js_find_int) which
 * answer the "give me field X of the top-level object" question.
 */
#ifndef YM_JSON_H
#define YM_JSON_H

#include <stddef.h>

typedef enum {
    JS_NULL = 0,
    JS_BOOL,
    JS_NUMBER,
    JS_STRING,
    JS_OBJECT,
    JS_ARRAY
} JsType;

typedef struct JsVal {
    JsType type;
    const char *start;   /* for containers: at '{' / '['              */
    const char *end;     /* one past the container's closing bracket   */
    const char *str;     /* JS_STRING: decoded, NUL-terminated in buf  */
    double num;
    int boolean;
} JsVal;

/* Parses one JSON value starting at *p (whitespace skipped). On success
 * returns 0, stores the value in *out and advances *p past it.
 * `scratch`/`scratch_size` receive decoded string bytes (only one string is
 * materialized at a time, so make it large enough for the longest field). */
int js_parse(const char **p, JsVal *out, char *scratch, size_t scratch_size);

/* Skips one JSON value (validating it). 0 on success. */
int js_skip(const char **p);

/* Top-level object field lookup. Returns 1 and fills *out when found.
 * `obj` must be a JS_OBJECT value. */
int js_object_get(const JsVal *obj, const char *key, JsVal *out,
                  char *scratch, size_t scratch_size);

/* Array iteration: returns 1 if there is an element at *p, filling *out and
 * advancing *p. Start with the array's JsVal and a local cursor = arr.start. */
int js_array_next(const char **cursor, const JsVal *arr, JsVal *out,
                  char *scratch, size_t scratch_size);

/* ---- convenience for the two shapes this app actually reads ----------- */

/* Finds "key": <string> in the top-level object of `json`. Copies the decoded
 * value into out. Returns 1 when found. */
int js_find_string(const char *json, const char *key, char *out, size_t out_size);

/* Finds "key": <number|bool> in the top-level object. Returns 1 when found. */
int js_find_double(const char *json, const char *key, double *out);

/* Reads a flat array of objects, e.g. {"tracks":[{...},{...}]}, calling
 * cb for each element with the element's text slice. Stops early if cb
 * returns non-zero; the first non-zero cb result is returned (or 0). */
typedef int (*JsElemFn)(void *user, const JsVal *elem);

int js_foreach_in_array(const char *json, const char *array_key,
                        JsElemFn cb, void *user,
                        char *scratch, size_t scratch_size);

#endif /* YM_JSON_H */
