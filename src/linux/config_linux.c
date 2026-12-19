/*
 * config_linux.c - hellbender-recomp.ini persistence for the Linux host.
 *
 * Loads [display] and [pad] (also accepting Windows' [hellbender] section for
 * pad=) on startup before chdir(game_dir), lets CLI flags override the active
 * session without clobbering saved values, and writes updated settings back on
 * F10 / F11 / F12 changes.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct {
    int  width;
    int  height;
    char scale[16];     /* sharp | smooth | crt | nearest | integer */
    int  bars_blur;     /* 1 = blur, 0 = black */
    int  fullscreen;    /* 0 or 1 */
    int  pad_enabled;   /* 1 or 0 */
} hb_config_t;

static char g_ini_path[PATH_MAX];

int hb_config_parse_res(const char *s, int *w_out, int *h_out) {
    if (!s || !w_out || !h_out) return 0;
    int w = 0, h = 0;
    char sep = 0, extra = 0;
    int n = sscanf(s, " %d%c%d %c", &w, &sep, &h, &extra);
    if (n != 3 || (sep != 'x' && sep != 'X')) return 0;
    if (w < 320 || w > 3840 || h < 200 || h > 2160) return 0;
    if ((w % 4) != 0 || (h % 4) != 0) return 0;
    *w_out = w;
    *h_out = h;
    return 1;
}

int hb_config_valid_scale(const char *s) {
    if (!s) return 0;
    static const char *const k_scales[] = { "sharp", "smooth", "crt", "nearest", "integer" };
    for (unsigned i = 0; i < sizeof k_scales / sizeof *k_scales; i++)
        if (!strcasecmp(s, k_scales[i])) return 1;
    return 0;
}

void hb_config_defaults(hb_config_t *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof *cfg);
    cfg->width = 640;
    cfg->height = 480;
    snprintf(cfg->scale, sizeof cfg->scale, "%s", "sharp");
    cfg->bars_blur = 1;
    cfg->fullscreen = 0;
    cfg->pad_enabled = 1;
}

static void ensure_path(void) {
    if (g_ini_path[0]) return;
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof cwd)) {
        int n = snprintf(g_ini_path, sizeof g_ini_path, "%.*s/hellbender-recomp.ini",
                         (int)(sizeof g_ini_path - 32), cwd);
        if (n > 0 && (size_t)n < sizeof g_ini_path) return;
    }
    snprintf(g_ini_path, sizeof g_ini_path, "%s", "hellbender-recomp.ini");
}

void hb_config_set_path(const char *path) {
    if (!path || !path[0]) { g_ini_path[0] = 0; return; }
    snprintf(g_ini_path, sizeof g_ini_path, "%s", path);
}

const char *hb_config_path(void) {
    ensure_path();
    return g_ini_path;
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

static int parse_bool(const char *v, int def) {
    if (!v || !v[0]) return def;
    if (!strcasecmp(v, "1") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcasecmp(v, "on")) return 1;
    if (!strcasecmp(v, "0") || !strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcasecmp(v, "off")) return 0;
    return def;
}

int hb_config_load(hb_config_t *cfg) {
    if (!cfg) return 0;
    ensure_path();
    FILE *f = fopen(g_ini_path, "r");
    if (!f) return 0;
    int have_pad = 0;
    char line[512], sec[64] = "";
    while (fgets(line, sizeof line, f)) {
        char *s = trim(line);
        if (!s[0] || s[0] == ';' || s[0] == '#') continue;
        if (s[0] == '[') {
            char *e = strchr(s, ']');
            if (e) {
                *e = 0;
                snprintf(sec, sizeof sec, "%s", trim(s + 1));
            }
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char *key = trim(s);
        char *val = trim(eq + 1);
        if (!strcasecmp(sec, "display")) {
            if (!strcasecmp(key, "resolution")) {
                int w, h;
                if (hb_config_parse_res(val, &w, &h)) cfg->width = w, cfg->height = h;
            } else if (!strcasecmp(key, "scale")) {
                if (hb_config_valid_scale(val)) {
                    for (size_t i = 0; i < sizeof cfg->scale - 1 && val[i]; i++)
                        cfg->scale[i] = (char)tolower((unsigned char)val[i]), cfg->scale[i + 1] = 0;
                }
            } else if (!strcasecmp(key, "bars")) {
                if (!strcasecmp(val, "blur")) cfg->bars_blur = 1;
                else if (!strcasecmp(val, "black")) cfg->bars_blur = 0;
                else cfg->bars_blur = parse_bool(val, cfg->bars_blur);
            } else if (!strcasecmp(key, "fullscreen")) {
                cfg->fullscreen = parse_bool(val, cfg->fullscreen);
            }
        } else if (!strcasecmp(sec, "pad") || (!have_pad && !strcasecmp(sec, "hellbender"))) {
            if (!strcasecmp(key, "pad") || !strcasecmp(key, "enabled")) {
                cfg->pad_enabled = parse_bool(val, cfg->pad_enabled);
                if (!strcasecmp(sec, "pad")) have_pad = 1;  /* [hellbender] is a fallback */
            }
        }
    }
    fclose(f);
    fprintf(stderr, "[config] loaded %s (%dx%d, scale=%s, bars=%s, fullscreen=%d, pad=%d)\n",
            g_ini_path, cfg->width, cfg->height, cfg->scale,
            cfg->bars_blur ? "blur" : "black", cfg->fullscreen, cfg->pad_enabled);
    return 1;
}

/* Keep Windows settings, comments and unknown keys. Emit each set of
 * Linux keys once, even if an older INI contains duplicate sections. */
static void write_section(FILE *f, int section, const hb_config_t *cfg) {
    if (section == 1)
        fprintf(f, "[display]\nresolution=%dx%d\nscale=%s\nbars=%s\nfullscreen=%d\n",
                cfg->width, cfg->height, cfg->scale[0] ? cfg->scale : "sharp",
                cfg->bars_blur ? "blur" : "black", cfg->fullscreen != 0);
    else
        fprintf(f, "[pad]\npad=%d\n", cfg->pad_enabled != 0);
}

static int update_ini(FILE *in, FILE *out, const hb_config_t *cfg) {
    char *line = NULL;
    size_t capacity = 0;
    int section = 0, written = 0;
    while (in && getline(&line, &capacity, in) >= 0) {
        char *copy = strdup(line);
        if (!copy) { free(line); return 0; }
        char *s = trim(copy), *end;
        int keep = 1;
        if (*s == '[' && (end = strchr(s, ']'))) {
            *end = 0;
            s = trim(s + 1);
            section = !strcasecmp(s, "display") ? 1 : !strcasecmp(s, "pad") ? 2 : 0;
            if (section && !(written & section)) {
                write_section(out, section, cfg);
                written |= section;
                keep = 0;
            }
        } else if (section && (end = strchr(s, '='))) {
            *end = 0;
            s = trim(s);
            if (section == 1)
                keep = strcasecmp(s, "resolution") && strcasecmp(s, "scale") &&
                       strcasecmp(s, "bars") && strcasecmp(s, "fullscreen");
            else
                keep = strcasecmp(s, "pad") && strcasecmp(s, "enabled");
        }
        free(copy);
        if (keep) fputs(line, out);
    }
    free(line);
    if (in && (!feof(in) || ferror(in))) return 0;
    for (int k = 1; k <= 2; k++) {
        if (written & k) continue;
        if (in || k == 2) fputc('\n', out);
        write_section(out, k, cfg);
    }
    return !ferror(out);
}

int hb_config_save(const hb_config_t *cfg) {
    if (!cfg) return 0;
    ensure_path();
    char tmp[PATH_MAX + 16], target[PATH_MAX];
    const char *path = realpath(g_ini_path, target) ? target : g_ini_path;
    FILE *in = fopen(path, "r");
    if (!in && errno != ENOENT) goto failed;
    snprintf(tmp, sizeof tmp, "%s.tmp.XXXXXX", path);
    int fd = mkstemp(tmp);
    FILE *out = fd < 0 ? NULL : fdopen(fd, "w");
    if (!out) {
        if (in) fclose(in);
        if (fd >= 0) { close(fd); unlink(tmp); }
        goto failed;
    }
    struct stat st;
    if (in && !fstat(fileno(in), &st)) fchmod(fd, st.st_mode & 0777);
    int ok = update_ini(in, out, cfg);
    if (in) fclose(in);
    if (fclose(out) || !ok || rename(tmp, path)) {
        unlink(tmp);
        goto failed;
    }
    fprintf(stderr, "[config] saved %s (%dx%d, scale=%s, bars=%s, fullscreen=%d, pad=%d)\n",
            g_ini_path, cfg->width, cfg->height, cfg->scale,
            cfg->bars_blur ? "blur" : "black", cfg->fullscreen, cfg->pad_enabled);
    return 1;
failed:
    fprintf(stderr, "[config] cannot update %s\n", g_ini_path);
    return 0;
}
