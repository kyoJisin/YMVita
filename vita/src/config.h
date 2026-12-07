/* YMConfig -- ux0:data/YandexMusic/config.json read/write.
 *
 * Only the fields the first build needs; the parser is a deliberately small
 * scanner (no json-c on the SDK) that tolerates unknown keys and nesting.
 */
#ifndef YM_CONFIG_H
#define YM_CONFIG_H

#define YM_CONFIG_DIR  "ux0:data/YandexMusic"
#define YM_CONFIG_PATH "ux0:data/YandexMusic/config.json"

#define YM_SERVER_MAX 128
#define YM_TOKEN_MAX  512

typedef enum YmQuality {
    YM_QUALITY_LOW = 0,   /* 64 kbps  */
    YM_QUALITY_MID = 1,   /* 192 kbps */
    YM_QUALITY_HIGH = 2   /* 320 kbps */
} YmQuality;

typedef struct YmConfig {
    char server[YM_SERVER_MAX];  /* "192.168.1.10:8080", no scheme */
    char token[YM_TOKEN_MAX];
    int  quality;                /* ::YmQuality */
    int  last_tab;               /* 0..3, restored on start */
} YmConfig;

/* Fills defaults, then overlays whatever config.json holds. Returns 1 if the
 * file was read, 0 if it was absent/corrupt (defaults stay in place). */
int  ym_config_load(YmConfig *cfg);

/* Writes the config atomically (config.json.tmp -> rename). 0 on success. */
int  ym_config_save(const YmConfig *cfg);

/* "192.168.1.10:8080" -> "http://192.168.1.10:8080"; a bare IP gets :8080. */
void ym_config_base_url(const YmConfig *cfg, char *out, int out_size);

#endif /* YM_CONFIG_H */
