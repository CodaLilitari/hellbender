/*
 * Hellbender - the native Linux host.
 *
 * The same lifted C as the Windows build (src/recomp/gen), on pcrecomp's
 * runtime/win32hle instead of runtime/native32: every Win32 call the game
 * makes is answered by win32hle (files, the .ini, MFC's windows, drawn Win95
 * dialogs/controls/menus/PropertySheets, GDI on an SDL2 window, Smacker
 * movies, BIN/CUE Redbook CD audio, WINMM joystick/gamepad, DirectPlay 1.0
 * TCP/UDP multiplayer, and waveOut), so there is no Windows and no Wine.
 *
 *   build-linux/hellbender --run                 # Quick Configuration dialog
 *   build-linux/hellbender --run --res 1280x960 --scale sharp --fullscreen
 *   build-linux/hellbender --run --headless --start menu --watchdog 60 ...
 */
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <signal.h>
#include <unistd.h>
#include <limits.h>
#include <pthread.h>
#include <execinfo.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <SDL.h>

#include "win32hle.h"
#include "pe_loader.h"
#include "host.h"

#define IMAGE_BASE   0x00400000u
#define GUEST_EXE    "C:\\HELLBEND.EXE"
#define VGA_PROBE_FN 0x00439EB0u   /* the startup's VGA probe, and the flag it sets */
#define VGA_FLAG     0x0050D740u

#define WM_SIZE       0x0005u
#define WM_PAINT      0x000Fu
#define WM_KEYDOWN    0x0100u
#define WM_SYSKEYDOWN 0x0104u
#define WM_COMMAND    0x0111u
#define WS_VISIBLE    0x10000000u
#define ID_FULLSCR    32787u          /* Hellbender's F4 / View -> Full Screen command */

/* ---- cross-module Linux host interfaces (config_linux.c, pad_linux.c, filedlg_linux.c) ---- */

typedef struct {
    int  width;
    int  height;
    char scale[16];
    int  bars_blur;
    int  fullscreen;
    int  pad_enabled;
} hb_config_t;

extern int         hb_config_parse_res(const char *s, int *w_out, int *h_out);
extern int         hb_config_valid_scale(const char *s);
extern void        hb_config_defaults(hb_config_t *cfg);
extern int         hb_config_load(hb_config_t *cfg);
extern int         hb_config_save(const hb_config_t *cfg);

extern int         pad_linux_arg(int argc, char **argv, int *i);
extern int         pad_linux_cli_disabled(void);
extern int         pad_linux_enabled(void);
extern void        pad_linux_set_enabled(int on);
extern int         pad_linux_active(void);
extern void        pad_linux_init(uint32_t t0, int headless);
extern void        pad_linux_poll(void);
extern void        pad_linux_shutdown(void);

extern void        filedlg_linux_set_save(const char *name, int explicit_override);
extern void        filedlg_linux_init(int headless);
extern void        hb_GetOpenFileNameA(void);
extern void        hb_GetSaveFileNameA(void);

/* ---- host state ---------------------------------------------------------- */

int g_headless;
static unsigned g_watchdog_s;
static int g_w = 640, g_h = 480;
static uint32_t *g_screen;
static hb_config_t g_cfg_saved, g_cfg;
static int g_menu_bar_shown = -1;
static int g_smack_active;
static int g_cdda_on;
static char g_cue_path[PATH_MAX];
static char g_mp_host[128];
static char g_mp_bind[128];
static uint16_t g_mp_port;
static int g_mp_configured;

static recomp_func_t hle_fn(const win32hle_shim *t, const char *name) {
    for (; t->name; t++) if (!strcmp(t->name, name)) return t->fn;
    return NULL;
}

/* win32hle's own answers, under ours. */
static recomp_func_t g_hle_ini, g_hle_ini_int, g_hle_create, g_hle_show, g_hle_move, g_hle_setpos, g_hle_clientrect,
                     g_hle_invalidate, g_hle_redraw, g_hle_dialog, g_hle_dialog_indirect, g_hle_bitblt, g_hle_stretchblt,
                     g_hle_stretchdib, g_hle_setmenu, g_hle_getmenu, g_hle_dispatch, g_hle_sendmsg,
                     g_hle_translate_accel, g_hle_smack_open, g_hle_smack_close;
static volatile uint32_t g_wnd;    /* the game's frame */
static volatile uint32_t g_view;   /* MFC's view, where it draws */

/* A shim of win32hle's, called from one of ours with arguments of our own. */
static uint32_t call_shim(recomp_func_t fn, int n, const uint32_t *a) {
    g_esp -= 4u + 4u * (uint32_t)n;
    MEM32(g_esp) = 0;
    for (int i = 0; i < n; i++) MEM32(g_esp + 4u + 4u * (uint32_t)i) = a[i];
    fn();                                             /* pops them (stdcall) */
    return g_eax;
}

/* Menu bar visibility: shown only when windowed, no Smacker movie is playing,
 * and the main frame is visible (WS_VISIBLE) with a menu attached. Suppresses
 * the bar behind Quick Configuration (while g_wnd is hidden) and during FMVs. */
static void update_menu_bar_visibility(void) {
    int fs = 0;
    hle_screen_settings(NULL, &fs);
    int vis = g_wnd && (hle_window_style(g_wnd) & WS_VISIBLE);
    uint32_t menu = 0;
    if (vis && g_hle_getmenu) {
        uint32_t a[1] = { g_wnd };
        uint32_t saved_eax = g_eax;
        menu = call_shim(g_hle_getmenu, 1, a);
        g_eax = saved_eax;
    }
    int show = (!fs && !g_smack_active && vis && menu != 0) ? 1 : 0;
    if (show != g_menu_bar_shown) {
        g_menu_bar_shown = show;
        hle_ui_paint_menu_bar_visible(show);
    }
}

/* ---- what the game needs answered its own way ---------------------------- */

static void hb_GetVersion(void) { RET(0xC3B60004u, 0); }   /* Windows 95, as host.c */

/* Message boxes go to the log and answer the safe way: Cancel, No, Abort. */
static void hb_MessageBoxA(void) {                          /* (hwnd, text, caption, type) */
    uint32_t type = A32(3) & 0xFu, r = 1;                   /* IDOK */
    if (type == 1 || type == 5 || type == 3) r = 2;         /* OKCANCEL, RETRYCANCEL, YESNOCANCEL: IDCANCEL */
    else if (type == 4) r = 7;                              /* YESNO: IDNO */
    else if (type == 2) r = 3;                              /* ABORTRETRYIGNORE: IDABORT */
    fprintf(stderr, "[messagebox] %s: %s -> %u\n", ASTR(2) ? ASTR(2) : "", ASTR(1) ? ASTR(1) : "", r);
    RET(r, 4);
}

/* [CD-ROM] names where the game's files are:
 * startupPodName / gamePodName -> C:\SYSTEM\*.POD or C:\*.POD,
 * CDROMPath -> C:\system\Story when <game_dir>/system/Story exists (matching
 * Windows src/runtime/host.c so Smacker movies play), else empty. */
static void hb_GetPrivateProfileStringA(void) {             /* (sec, key, def, out, n, file) */
    const char *sec = ASTR(0), *key = A32(1) ? ASTR(1) : NULL, *want = NULL;
    uint32_t out = A32(3), n = A32(4);
    if (sec && key && out && n && !strcasecmp(sec, "CD-ROM")) {
        if (!strcasecmp(key, "startupPodName")) want = "STARTUP.POD";
        else if (!strcasecmp(key, "gamePodName")) want = "GAME.POD";
        else if (!strcasecmp(key, "CDROMPath")) {
            char h[PATH_MAX];
            if (hle_host_path("C:\\system\\Story", h, sizeof h)) {
                const char *val = "system\\Story";
                snprintf((char *)hle_ptr(out), n, "%s", val);
                fprintf(stderr, "[ini] [CD-ROM] CDROMPath = %s\n", val);
                RET((uint32_t)(strlen(val) < n ? strlen(val) : n - 1), 6);
            }
            MEM8(out) = 0;
            fprintf(stderr, "[ini] [CD-ROM] CDROMPath = (empty: system/Story absent)\n");
            RET(0, 6);
        }
    }
    if (want) {
        static const char *const dirs[] = { "C:\\SYSTEM\\", "C:\\" };
        char g[64], h[PATH_MAX];
        for (int i = 0; i < 2; i++) {
            snprintf(g, sizeof g, "%s%s", dirs[i], want);
            if (!hle_host_path(g, h, sizeof h)) continue;
            snprintf((char *)hle_ptr(out), n, "%s", g);
            fprintf(stderr, "[ini] [CD-ROM] %s = %s\n", key, g);
            RET((uint32_t)(strlen(g) < n ? strlen(g) : n - 1), 6);
        }
    }
    g_hle_ini();
}

/* [Graphics] autoFullScreen is 0 (fullscreen is handled by SDL via F11 / F4).
 * [Help] showQuickHelpFlag is suppressed only in --headless runs so automated
 * flight scripts are not blocked; interactive runs match Windows.
 * [Control] joystickActive is forced to 1 when a gamepad or --fake-pad is active. */
static void hb_GetPrivateProfileIntA(void) {                /* (sec, key, def, file) */
    char sec[48], key[48];
    snprintf(sec, sizeof sec, "%s", A32(0) ? ASTR(0) : "");
    snprintf(key, sizeof key, "%s", A32(1) ? ASTR(1) : "");
    g_hle_ini_int();
    if (!strcasecmp(key, "autoFullScreen")) g_eax = 0;
    if (g_headless && !strcasecmp(key, "showQuickHelpFlag")) g_eax = 0;
    if (!strcasecmp(key, "joystickActive") && pad_linux_active()) g_eax = 1;
    fprintf(stderr, "[ini] [%s] %s = %u\n", sec, key, g_eax);
}

/* The game's windows, in the log: the frame (no parent) and MFC's view. */
static void hb_CreateWindowExA(void) {
    uint32_t parent = A32(8), st = A32(3);
    int w = (int)A32(6), h = (int)A32(7);
    g_hle_create();
    const char *cls = g_eax ? hle_window_class(g_eax) : NULL;
    fprintf(stderr, "[window] class %s %dx%d style %08X parent %08X -> %08X\n", cls ? cls : "?", w, h, st, parent, g_eax);
    if (g_eax && !g_wnd && !parent && (!cls || strcmp(cls, "#32770") != 0)) {
        g_wnd = g_eax;
        update_menu_bar_visibility();
    }
    if (g_eax && parent && cls && !strcmp(cls, "AfxFrameOrView40s")) g_view = g_eax;
}

static void hb_SetMenu(void) {                              /* (hwnd, hmenu) */
    uint32_t h = A32(0);
    g_hle_setmenu();
    if (h && h == g_wnd) update_menu_bar_visibility();
}

/* Intercept F4 / View -> Full Screen (WM_COMMAND 32787) before it reaches
 * Hellbender's DirectDraw exclusive fullscreen handler, matching Windows host.c. */
static void toggle_fullscreen_cmd(void) {
    int fs = 0;
    hle_screen_settings(NULL, &fs);
    hle_screen_fullscreen(!fs);
    update_menu_bar_visibility();
}

static void hb_TranslateAcceleratorA(void) {                /* (hwnd, haccel, MSG*) */
    uint32_t t = A32(1), mp = A32(2);
    if (t && t != 0x1C000005u && mp) {
        uint32_t m = MEM32(mp + 4), k = MEM32(mp + 8);
        if ((m == WM_KEYDOWN || m == WM_SYSKEYDOWN) && k == 0x73u /* VK_F4 */ &&
            !(hle_input_vk(0x10) & 0x80) && !(hle_input_vk(0x11) & 0x80) && !(hle_input_vk(0x12) & 0x80)) {
            toggle_fullscreen_cmd();
            RET(1, 3);
        }
    }
    g_hle_translate_accel();
}

static void hb_DispatchMessageA(void) {                     /* (const MSG*) */
    uint32_t mp = A32(0);
    if (mp && MEM32(mp + 4) == WM_COMMAND && (MEM32(mp + 8) & 0xFFFFu) == ID_FULLSCR) {
        toggle_fullscreen_cmd();
        RET(0, 1);
    }
    g_hle_dispatch();
}

static void hb_SendMessageA(void) {                         /* (hwnd, msg, wParam, lParam) */
    if (A32(1) == WM_COMMAND && (A32(2) & 0xFFFFu) == ID_FULLSCR) {
        toggle_fullscreen_cmd();
        RET(0, 4);
    }
    g_hle_sendmsg();
}

/* Hidden view paint forwarding (until frame is shown after Quick Configuration). */
static int shown(uint32_t h) {
    for (; h; h = hle_window_parent(h)) if (!(hle_window_style(h) & WS_VISIBLE)) return 0;
    return 1;
}
static void hb_InvalidateRect(void) {                       /* (hwnd, rect, erase) */
    uint32_t h = A32(0);
    g_hle_invalidate();
    if (h && h == g_view && !shown(h)) hle_post_message(h, WM_PAINT, 0, 0);
}
static void hb_RedrawWindow(void) {                         /* (hwnd, rect, rgn, flags) */
    uint32_t h = A32(0), fl = A32(3);
    g_hle_redraw();
    uint32_t r = g_eax;
    if (h && h == g_view && (fl & 1u) && !shown(h)) {
        if (fl & 0x100u) hle_send(h, WM_PAINT, 0, 0);
        else hle_post_message(h, WM_PAINT, 0, 0);
    }
    g_eax = r;
}

static void hb_ret0_2(void) { RET(0, 2); }        /* DragAcceptFiles */
static void hb_ret1_2(void) { RET(1, 2); }        /* SetWindowContextHelpId; SetMapMode, SetStretchBltMode */
static void hb_arg0_1(void) { RET(A32(0), 1); }   /* GetLastActivePopup */
static void hb_ret0_0(void) { RET(0, 0); }        /* CommDlgExtendedError */
static void hb_ret0_1(void) { RET(0, 1); }        /* IsIconic */
static void hb_ret1_1(void) { RET(1, 1); }        /* GetMapMode: MM_TEXT */

/* Dynamic g_w x g_h geometry for the frame and MFC view. */
static void hb_ShowWindow(void) {                     /* (hwnd, cmd) */
    uint32_t h = A32(0), cmd = A32(1);
    const char *cls = h ? hle_window_class(h) : NULL;
    fprintf(stderr, "[show] %08X %u\n", h, cmd);
    if (cmd == 3 && (!cls || strcmp(cls, "#32770") != 0)) {
        uint32_t a[6] = { h, 0, 0, (uint32_t)g_w, (uint32_t)g_h, 1 };
        call_shim(g_hle_move, 6, a);
    }
    g_hle_show();
    if (h && h == g_wnd) {
        uint32_t r = g_eax;
        update_menu_bar_visibility();
        g_eax = r;
    }
}

static void hb_SmackOpen(void) {
    g_hle_smack_open();
    if (g_eax) {
        uint32_t r = g_eax;
        g_smack_active++;
        update_menu_bar_visibility();
        g_eax = r;
    }
}

static void hb_SmackClose(void) {
    uint32_t h = A32(0);
    g_hle_smack_close();
    if (h && g_smack_active > 0) {
        uint32_t r = g_eax;
        g_smack_active--;
        update_menu_bar_visibility();
        g_eax = r;
    }
}

static void hb_MoveWindow(void) {                     /* (hwnd, x, y, w, h, repaint) */
    if (A32(0) && A32(0) == g_wnd) {
        MEM32(g_esp + 8) = 0;
        MEM32(g_esp + 12) = 0;
        MEM32(g_esp + 16) = (uint32_t)g_w;
        MEM32(g_esp + 20) = (uint32_t)g_h;
    }
    g_hle_move();
}

static void hb_SetWindowPos(void) {                   /* (hwnd, after, x, y, cx, cy, flags) */
    if (A32(0) && A32(0) == g_wnd && (A32(6) & 3u) != 3u) {
        MEM32(g_esp + 12) = 0;
        MEM32(g_esp + 16) = 0;
        MEM32(g_esp + 20) = (uint32_t)g_w;
        MEM32(g_esp + 24) = (uint32_t)g_h;
        MEM32(g_esp + 28) = A32(6) & ~3u;
    }
    g_hle_setpos();
}

static void hb_GetClientRect(void) {                  /* (hwnd, &RECT) */
    uint32_t h = A32(0), r = A32(1);
    if (h && h == g_view && r) {
        MEM32(r) = 0;
        MEM32(r + 4) = 0;
        MEM32(r + 8) = (uint32_t)g_w;
        MEM32(r + 12) = (uint32_t)g_h;
        RET(1, 2);
    }
    g_hle_clientrect();
}

/* Match Windows host.c's view_side: MFC's view always hears WM_SIZE = g_w x g_h. */
static uint32_t on_proc_filter(uint32_t hwnd, uint32_t msg, uint32_t wParam, uint32_t lParam) {
    (void)wParam;
    if (hwnd && hwnd == g_view && msg == WM_SIZE)
        return ((uint32_t)(g_h & 0xFFFF) << 16) | (uint32_t)(g_w & 0xFFFF);
    return lParam;
}

/* How it draws: the first blits of each kind and size, in the log. */
static void blitlog(const char *f, uint32_t d, int w, int h, int sw, int sh) {
    static struct { const char *f; int w, h, sw, sh; } seen[32];
    static int n;
    for (int i = 0; i < n; i++)
        if (seen[i].f == f && seen[i].w == w && seen[i].h == h && seen[i].sw == sw && seen[i].sh == sh) return;
    if (n < 32) seen[n].f = f, seen[n].w = w, seen[n].h = h, seen[n].sw = sw, seen[n].sh = sh, n++;
    fprintf(stderr, "[blit] %s to %08X %dx%d from %dx%d\n", f, d, w, h, sw, sh);
}
static void hb_BitBlt(void) {
    blitlog("BitBlt", A32(0), (int)A32(3), (int)A32(4), (int)A32(3), (int)A32(4));
    g_hle_bitblt();
}
static void hb_StretchBlt(void) {
    blitlog("StretchBlt", A32(0), (int)A32(3), (int)A32(4), (int)A32(8), (int)A32(9));
    g_hle_stretchblt();
}
static void hb_StretchDIBits(void) {
    blitlog("StretchDIBits", A32(0), (int)A32(3), (int)A32(4), (int)A32(7), (int)A32(8));
    g_hle_stretchdib();
}

/* MFC's dialogs: Quick Configuration (265) defaults to --start dialog (real
 * drawn dialog, matching Windows). Passing --start menu|new|restore|... auto-
 * clicks the requested button for scripted/headless flows. */
#define QUICK_CONFIGURATION 265u
static uint32_t g_start = 0;                          /* dialog by default */
static void hb_CreateDialogIndirectParamA(void) {     /* (hinst, template, parent, proc, lParam) */
    uint32_t t = A32(1), id = hle_dialog_resource_id(t);
    char cap[96] = "";
    if (t) {
        const uint8_t *p = (const uint8_t *)hle_ptr(t);
        p += p[0] == 1 && p[1] == 0 && p[2] == 0xFF && p[3] == 0xFF ? 26 : 18;
        for (int k = 0; k < 2; k++) {
            if (p[0] == 0xFF && p[1] == 0xFF) p += 4;
            else { while (p[0] | p[1]) p += 2; p += 2; }
        }
        for (int i = 0; i < 95 && (p[0] | p[1]); i++, p += 2)
            cap[i] = p[1] || p[0] > 0x7E ? '?' : (char)p[0], cap[i + 1] = 0;
    }
    g_hle_dialog_indirect();
    uint32_t dlg = g_eax;
    fprintf(stderr, "[dialog] %u \"%s\" -> %08X\n", id, cap, dlg);
    hle_ui_paint_invalidate();
    if (id == QUICK_CONFIGURATION && dlg && g_start) {
        fprintf(stderr, "[dialog] Quick Configuration: button %u pressed (--start)\n", g_start);
        hle_post_message(dlg, WM_COMMAND, g_start, hle_dialog_item(dlg, g_start));
    }
    g_eax = dlg;
}
static void hb_DialogBoxParamA(void) {                /* (hinst, name, parent, proc, lParam) */
    uint32_t id = A32(1);
    fprintf(stderr, "[dialog] %u\n", id);
    g_hle_dialog();
    fprintf(stderr, "[dialog] %u -> %d\n", id, (int)g_eax);
    hle_ui_paint_invalidate();
}

/* ---- --wav FILE: waveOut + movie/CDDA stream tap with exact RIFF flush --- */

static recomp_func_t g_hle_waveopen, g_hle_wavewrite;
static pthread_mutex_t g_wav_mx = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_wav;
static uint8_t g_wav_fmt[16];
static int g_wav_fmt_ready;
static uint32_t g_wav_data, g_wav_said, g_wav_out;
static int g_wav_raw_ok;
static volatile int g_in_waveout_write;

static void wav_init_default_fmt_locked(void) {
    if (g_wav_fmt_ready) return;
    /* Hellbender's standard mix format: PCM, 2ch, 11025 Hz, 22050 B/s, align 2, 8-bit */
    uint16_t tag = 1, ch = 2, align = 2, bits = 8;
    uint32_t rate = 11025, avg = 22050;
    memcpy(g_wav_fmt + 0,  &tag,   2);
    memcpy(g_wav_fmt + 2,  &ch,    2);
    memcpy(g_wav_fmt + 4,  &rate,  4);
    memcpy(g_wav_fmt + 8,  &avg,   4);
    memcpy(g_wav_fmt + 12, &align, 2);
    memcpy(g_wav_fmt + 14, &bits,  2);
    g_wav_fmt_ready = 1;
}

static void wav_header_locked(void) {
    uint32_t fsize = 16, riff = 4u + 8u + fsize + 8u + g_wav_data;
    fseek(g_wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, g_wav);
    fwrite(&riff, 4, 1, g_wav);
    fwrite("WAVEfmt ", 1, 8, g_wav);
    fwrite(&fsize, 4, 1, g_wav);
    fwrite(g_wav_fmt, 16, 1, g_wav);
    fwrite("data", 1, 4, g_wav);
    fwrite(&g_wav_data, 4, 1, g_wav);
    fseek(g_wav, 0, SEEK_END);
    fflush(g_wav);
}

static void wav_close(void) {
    pthread_mutex_lock(&g_wav_mx);
    if (g_wav) {
        if (g_wav_data > 0) wav_header_locked();
        fflush(g_wav);
        fclose(g_wav);
        g_wav = NULL;
        uint32_t bps = 0;
        memcpy(&bps, g_wav_fmt + 8, 4);
        fprintf(stderr, "[snd] wav closed: %u bytes (%.2f s)\n",
                g_wav_data, bps ? (double)g_wav_data / (double)bps : 0.0);
    }
    pthread_mutex_unlock(&g_wav_mx);
}

/* Capture non-waveOut audio streams (Smacker movies & CDDA) resampled cleanly
 * into the active WAV format so RIFF/data headers and PCM format remain valid. */
static void on_audio_stream_tap(int id, int rate, int channels, const int16_t *pcm, int frames) {
    (void)id;
    if (g_in_waveout_write || !pcm || frames <= 0 || rate <= 0 || channels <= 0) return;
    pthread_mutex_lock(&g_wav_mx);
    if (!g_wav) { pthread_mutex_unlock(&g_wav_mx); return; }
    wav_init_default_fmt_locked();

    uint16_t dst_ch = 2, dst_bits = 8;
    uint32_t dst_rate = 11025, dst_bps = 22050;
    memcpy(&dst_ch,   g_wav_fmt + 2,  2);
    memcpy(&dst_rate, g_wav_fmt + 4,  4);
    memcpy(&dst_bps,  g_wav_fmt + 8,  4);
    memcpy(&dst_bits, g_wav_fmt + 14, 2);
    if (!dst_rate || !dst_ch || (dst_bits != 8 && dst_bits != 16)) {
        pthread_mutex_unlock(&g_wav_mx);
        return;
    }

    int out_frames = (int)(((int64_t)frames * (int64_t)dst_rate + rate / 2) / rate);
    if (out_frames <= 0) { pthread_mutex_unlock(&g_wav_mx); return; }

    if (!g_wav_data) wav_header_locked();
    uint8_t buf[2048];
    uint32_t frame_bytes = (uint32_t)dst_ch * (uint32_t)(dst_bits / 8);
    int pos = 0;
    while (pos < out_frames) {
        int chunk = (int)(sizeof buf / frame_bytes);
        if (chunk > out_frames - pos) chunk = out_frames - pos;
        for (int i = 0; i < chunk; i++) {
            int sf = (int)(((int64_t)(pos + i) * rate) / (int64_t)dst_rate);
            if (sf >= frames) sf = frames - 1;
            int16_t l = pcm[sf * channels];
            int16_t r = pcm[sf * channels + (channels > 1 ? 1 : 0)];
            if (dst_bits == 8) {
                if (dst_ch == 1) {
                    int m = ((int)l + (int)r) / 2;
                    buf[i] = (uint8_t)((m >> 8) + 128);
                } else {
                    buf[i * 2 + 0] = (uint8_t)((l >> 8) + 128);
                    buf[i * 2 + 1] = (uint8_t)((r >> 8) + 128);
                }
            } else {
                if (dst_ch == 1) {
                    int16_t m = (int16_t)(((int)l + (int)r) / 2);
                    memcpy(buf + i * 2, &m, 2);
                } else {
                    memcpy(buf + i * 4 + 0, &l, 2);
                    memcpy(buf + i * 4 + 2, &r, 2);
                }
            }
        }
        uint32_t nbytes = (uint32_t)chunk * frame_bytes;
        fwrite(buf, 1, nbytes, g_wav);
        g_wav_data += nbytes;
        pos += chunk;
    }
    if (dst_bps && g_wav_data - g_wav_said >= dst_bps) {
        wav_header_locked();
        g_wav_said = g_wav_data;
    }
    pthread_mutex_unlock(&g_wav_mx);
}

static void hb_waveOutOpen(void) {                        /* (&hwo, dev, &WAVEFORMATEX, cb, inst, flags) */
    uint32_t ph = A32(0), f = A32(2), fl = A32(5);
    g_hle_waveopen();
    uint32_t r = g_eax;
    if (f) fprintf(stderr, "[snd] waveOutOpen %u Hz, %u-bit, %u channel(s), flags %X -> %u\n",
                   MEM32(f + 4), MEM16(f + 14), MEM16(f + 2), fl, r);
    if (!r && f && ph && !(fl & 1u)) {
        pthread_mutex_lock(&g_wav_mx);
        g_wav_out = MEM32(ph);
        if (!g_wav_data) {
            memcpy(g_wav_fmt, hle_ptr(f), 16);
            g_wav_fmt_ready = 1;
            g_wav_raw_ok = 1;
        } else {
            g_wav_raw_ok = (memcmp(g_wav_fmt, hle_ptr(f), 16) == 0);
        }
        pthread_mutex_unlock(&g_wav_mx);
    }
    g_eax = r;
}

static void hb_waveOutWrite(void) {                       /* (hwo, &WAVEHDR, size) */
    uint32_t hwo = A32(0), wh = A32(1);
    int raw = 0;
    if (g_wav && hwo == g_wav_out && g_wav_raw_ok && wh && MEM32(wh)) {
        pthread_mutex_lock(&g_wav_mx);
        if (g_wav && g_wav_raw_ok) {
            wav_init_default_fmt_locked();
            if (!g_wav_data) wav_header_locked();
            uint32_t len = MEM32(wh + 4);
            fwrite(hle_ptr(MEM32(wh)), 1, len, g_wav);
            g_wav_data += len;
            raw = 1;
            uint32_t bps = 0;
            memcpy(&bps, g_wav_fmt + 8, 4);
            if (bps && g_wav_data - g_wav_said >= bps) {
                wav_header_locked();
                g_wav_said = g_wav_data;
            }
        }
        pthread_mutex_unlock(&g_wav_mx);
    }
    g_in_waveout_write = raw;
    g_hle_wavewrite();
    g_in_waveout_write = 0;
}

static const win32hle_shim g_shims[] = {
    { "GetVersion", hb_GetVersion }, { "MessageBoxA", hb_MessageBoxA },
    { "GetPrivateProfileStringA", hb_GetPrivateProfileStringA }, { "GetPrivateProfileIntA", hb_GetPrivateProfileIntA },
    { "CreateWindowExA", hb_CreateWindowExA }, { "ShowWindow", hb_ShowWindow },
    { "MoveWindow", hb_MoveWindow }, { "SetWindowPos", hb_SetWindowPos }, { "GetClientRect", hb_GetClientRect },
    { "SetMenu", hb_SetMenu }, { "TranslateAcceleratorA", hb_TranslateAcceleratorA },
    { "DispatchMessageA", hb_DispatchMessageA }, { "SendMessageA", hb_SendMessageA },
    { "InvalidateRect", hb_InvalidateRect }, { "RedrawWindow", hb_RedrawWindow },
    { "BitBlt", hb_BitBlt }, { "StretchBlt", hb_StretchBlt }, { "StretchDIBits", hb_StretchDIBits },
    { "CreateDialogIndirectParamA", hb_CreateDialogIndirectParamA }, { "DialogBoxParamA", hb_DialogBoxParamA },
    { "DragAcceptFiles", hb_ret0_2 }, { "SetWindowContextHelpId", hb_ret1_2 },
    { "GetLastActivePopup", hb_arg0_1 }, { "IsIconic", hb_ret0_1 }, { "GetMapMode", hb_ret1_1 },
    { "SetMapMode", hb_ret1_2 }, { "SetStretchBltMode", hb_ret1_2 }, { "CommDlgExtendedError", hb_ret0_0 },
    { "GetOpenFileNameA", hb_GetOpenFileNameA }, { "GetSaveFileNameA", hb_GetSaveFileNameA },
    { "waveOutOpen", hb_waveOutOpen }, { "waveOutWrite", hb_waveOutWrite },
    { "smackw32.dll#22", hb_SmackOpen }, { "SmackOpen", hb_SmackOpen },
    { "smackw32.dll#14", hb_SmackClose }, { "SmackClose", hb_SmackClose },
    { 0, 0 }
};

/* ---- F10 Settings Menu & Presenter Hooks --------------------------------- */

enum {
    F10_SCALE_SHARP = 101,
    F10_SCALE_SMOOTH,
    F10_SCALE_CRT,
    F10_SCALE_NEAREST,
    F10_SCALE_INTEGER,
    F10_BARS_BLUR = 201,
    F10_BARS_BLACK,
    F10_FULLSCREEN = 301,
    F10_RES_640 = 401,
    F10_RES_960,
    F10_RES_1280,
    F10_RES_1600,
    F10_PAD_TOGGLE = 501,
    F10_RESUME = 601
};

static const struct { int id; const char *name; const char *label; } k_f10_scales[] = {
    { F10_SCALE_SHARP,   "sharp",   "Sharp bilinear" },
    { F10_SCALE_SMOOTH,  "smooth",  "Smooth" },
    { F10_SCALE_CRT,     "crt",     "CRT scanlines" },
    { F10_SCALE_NEAREST, "nearest", "Nearest" },
    { F10_SCALE_INTEGER, "integer", "Integer" }
};
static const struct { int id; int w, h; const char *label; } k_f10_res[] = {
    { F10_RES_640,  640,  480,  "640x480 (classic)" },
    { F10_RES_960,  960,  720,  "960x720" },
    { F10_RES_1280, 1280, 960,  "1280x960 (2x)" },
    { F10_RES_1600, 1600, 1200, "1600x1200" }
};

static hle_menu_item_t g_f10_scale[5];
static hle_menu_item_t g_f10_bars[2];
static hle_menu_item_t g_f10_res[4];
static hle_menu_item_t g_f10_root[7];

static void on_settings_changed(const char *scale, int bars, int fullscreen) {
    if (scale && hb_config_valid_scale(scale) && strcmp(scale, g_cfg.scale)) {
        snprintf(g_cfg.scale, sizeof g_cfg.scale, "%s", scale);
        snprintf(g_cfg_saved.scale, sizeof g_cfg_saved.scale, "%s", scale);
    }
    /* F11/F12 report all fields, including unrelated CLI overrides. */
    if (g_cfg.bars_blur != (bars != 0))
        g_cfg_saved.bars_blur = g_cfg.bars_blur = bars != 0;
    if (g_cfg.fullscreen != (fullscreen != 0))
        g_cfg_saved.fullscreen = g_cfg.fullscreen = fullscreen != 0;
    update_menu_bar_visibility();
    if (!g_headless) hb_config_save(&g_cfg_saved);
}

static void on_f10_chosen(int id) {
    for (unsigned k = 0; k < sizeof k_f10_scales / sizeof *k_f10_scales; k++) {
        if (id == k_f10_scales[k].id) {
            hle_screen_scale(k_f10_scales[k].name);
            snprintf(g_cfg.scale, sizeof g_cfg.scale, "%s", k_f10_scales[k].name);
            snprintf(g_cfg_saved.scale, sizeof g_cfg_saved.scale, "%s", k_f10_scales[k].name);
            hb_config_save(&g_cfg_saved);
            return;
        }
    }
    if (id == F10_BARS_BLUR || id == F10_BARS_BLACK) {
        int blur = (id == F10_BARS_BLUR);
        hle_screen_bars(blur);
        g_cfg.bars_blur = blur;
        g_cfg_saved.bars_blur = blur;
        hb_config_save(&g_cfg_saved);
        return;
    }
    if (id == F10_FULLSCREEN) {
        int fs = 0;
        hle_screen_settings(NULL, &fs);
        hle_screen_fullscreen(!fs);
        return;
    }
    for (unsigned k = 0; k < sizeof k_f10_res / sizeof *k_f10_res; k++) {
        if (id == k_f10_res[k].id) {
            g_cfg_saved.width = k_f10_res[k].w;
            g_cfg_saved.height = k_f10_res[k].h;
            hb_config_save(&g_cfg_saved);
            fprintf(stderr, "[config] resolution set to %dx%d (takes effect on restart)\n",
                    g_cfg_saved.width, g_cfg_saved.height);
            return;
        }
    }
    if (id == F10_PAD_TOGGLE) {
        int on = !pad_linux_enabled();
        pad_linux_set_enabled(on);
        g_cfg.pad_enabled = on;
        g_cfg_saved.pad_enabled = on;
        hb_config_save(&g_cfg_saved);
        return;
    }
}

static void open_f10_menu(void) {
    int bars = 1, fs = 0;
    const char *cur_scale = hle_screen_settings(&bars, &fs);
    for (unsigned k = 0; k < 5; k++) {
        g_f10_scale[k] = (hle_menu_item_t){
            k_f10_scales[k].label, NULL, k_f10_scales[k].id,
            cur_scale && !strcmp(cur_scale, k_f10_scales[k].name), NULL, 0
        };
    }
    g_f10_bars[0] = (hle_menu_item_t){ "Blurred", NULL, F10_BARS_BLUR,  bars != 0, NULL, 0 };
    g_f10_bars[1] = (hle_menu_item_t){ "Black",   NULL, F10_BARS_BLACK, bars == 0, NULL, 0 };
    for (unsigned k = 0; k < 4; k++) {
        g_f10_res[k] = (hle_menu_item_t){
            k_f10_res[k].label, NULL, k_f10_res[k].id,
            (g_cfg_saved.width == k_f10_res[k].w && g_cfg_saved.height == k_f10_res[k].h), NULL, 0
        };
    }
    g_f10_root[0] = (hle_menu_item_t){ "Scaling",            "F12",      0,              0, g_f10_scale, 5 };
    g_f10_root[1] = (hle_menu_item_t){ "Sidebars",           NULL,       0,              0, g_f10_bars,  2 };
    g_f10_root[2] = (hle_menu_item_t){ "Fullscreen",         "F11 / F4", F10_FULLSCREEN, fs != 0, NULL, 0 };
    g_f10_root[3] = (hle_menu_item_t){ "Resolution (next run)", NULL,    0,              0, g_f10_res,   4 };
    g_f10_root[4] = (hle_menu_item_t){ "Gamepad as joystick", NULL,      F10_PAD_TOGGLE, pad_linux_enabled(), NULL, 0 };
    g_f10_root[5] = (hle_menu_item_t){ NULL,                 NULL,       0,              0, NULL, 0 };
    g_f10_root[6] = (hle_menu_item_t){ "Resume",             "Esc",      F10_RESUME,     0, NULL, 0 };
    hle_screen_menu(g_f10_root, 7, on_f10_chosen);
}

static int on_screen_key(int sdl_scancode, int down) {
    if (sdl_scancode == SDL_SCANCODE_F10) {
        if (down && !hle_screen_menu_open()) open_f10_menu();
        return 1;
    }
    /* All other keys pass to screen.c (F11/F12/Alt+Enter) and user32's
     * hle_input_key (which updates g_keys[] and routes through hle_ui_paint_handle_key). */
    return 0;
}

static int want_cursor(void) {
    return hle_ui_paint_has_dialog() || hle_cursor_shown();
}

static void on_screen_poll(void) {
    pad_linux_poll();
    if (g_cdda_on) hle_cdda_tick();
    update_menu_bar_visibility();
    hle_ui_paint_flush();
}

static void on_host_exit(int code) {
    (void)code;
    wav_close();
    if (g_cdda_on) hle_cdda_close();
    pad_linux_shutdown();
}

/* ---- faults, the watchdog, scripted keys and shots ----------------------- */

static __thread recomp_ehframe_t *t_frames;
void recomp_eh_push(recomp_ehframe_t *f) { f->prev = t_frames; t_frames = f; }
void recomp_eh_pop(recomp_ehframe_t *f) {
    for (recomp_ehframe_t *p = t_frames; p; p = p->prev)
        if (p == f) { t_frames = f->prev; return; }
}

void recomp_not_lifted(uint32_t va) {
    fprintf(stderr, "\n[not-lifted] sub_%08X  (called from 0x%08X)\n", va, g_cur_func);
    hle_exit(2);
}

static void on_fault(int sig, siginfo_t *si, void *uc) {
    static volatile int once;
    (void)uc;
    if (sig == SIGSEGV && (uintptr_t)si->si_addr - 0xA0000u < 0x10000u && g_cur_func == VGA_PROBE_FN &&
        mmap((void *)0xA0000, 0x1000, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != MAP_FAILED) {
        static const char msg[] = "[vga] the 0xA0000 probe faulted, as on NT: no direct VGA\n";
        MEM32(VGA_FLAG) = 0;
        if (write(2, msg, sizeof msg - 1)) {}
        return;
    }
    if (__sync_lock_test_and_set(&once, 1)) _exit(3);
    fprintf(stderr, "\n=== fault: signal %d, address %p ===\n  in lifted sub_%08X, last import %s\n", sig, si->si_addr,
            g_cur_func, g_cur_import ? g_cur_import : "(none)");
    void *frames[32];
    backtrace_symbols_fd(frames, backtrace(frames, 32), 2);
    _exit(3);
}

#define MAX_EVENTS 256
typedef struct { double t; uint32_t vk, ms; char text[32], file[PATH_MAX]; } ev_t;
static ev_t g_ev[MAX_EVENTS];
static int g_nev;
static uint32_t g_t0;

static int g_log_windows;
static void windows_log(void) {
    for (uint32_t h = 0x00010000u; h < 0x00011000u; h += 0x10) {
        int l, t, r, b;
        if (!hle_is_window(h) || !hle_window_screen_rect(h, &l, &t, &r, &b)) continue;
        fprintf(stderr, "[windows] %08X parent %08X style %08X %-18s %d,%d %dx%d\n", h, hle_window_parent(h),
                hle_window_style(h), hle_window_class(h) ? hle_window_class(h) : "?", l, t, r - l, b - t);
    }
}

static void shot(const char *file) {
    mach_enter();
    update_menu_bar_visibility();
    hle_ui_paint_flush();
    if (g_log_windows) windows_log();
    const uint8_t *px = (const uint8_t *)g_screen;
    int sw = g_w, sh = g_h, spitch = g_w * 4, sbpp = 32;
    hle_ui_present_frame(&px, &sw, &sh, &spitch, &sbpp, NULL);
    FILE *f = fopen(file, "wb");
    if (!f) {
        mach_leave();
        fprintf(stderr, "[shot] cannot write %s\n", file);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", sw, sh);
    for (int y = 0; y < sh; y++) {
        const uint32_t *row = (const uint32_t *)(px + (size_t)y * (size_t)spitch);
        for (int x = 0; x < sw; x++) {
            uint8_t rgb[3] = { (uint8_t)(row[x] >> 16), (uint8_t)(row[x] >> 8), (uint8_t)row[x] };
            fwrite(rgb, 1, 3, f);
        }
    }
    fclose(f);
    mach_leave();
    fprintf(stderr, "[shot] %dx%d -> %s\n", sw, sh, file);
}

static uint32_t scan_of(uint32_t vk) {
    static const uint8_t scan[256] = {
        [0x08] = 0x0E, [0x09] = 0x0F, [0x0D] = 0x1C, [0x10] = 0x2A, [0x11] = 0x1D, [0x12] = 0x38, [0x13] = 0x45,
        [0x1B] = 0x01, [0x20] = 0x39, [0x21] = 0x49, [0x22] = 0x51, [0x23] = 0x4F, [0x24] = 0x47, [0x25] = 0x4B,
        [0x26] = 0x48, [0x27] = 0x4D, [0x28] = 0x50, [0x2D] = 0x52, [0x2E] = 0x53,
        ['1'] = 2, ['2'] = 3, ['3'] = 4, ['4'] = 5, ['5'] = 6, ['6'] = 7, ['7'] = 8, ['8'] = 9, ['9'] = 10, ['0'] = 11,
        ['Q'] = 0x10, ['W'] = 0x11, ['E'] = 0x12, ['R'] = 0x13, ['T'] = 0x14, ['Y'] = 0x15, ['U'] = 0x16, ['I'] = 0x17,
        ['O'] = 0x18, ['P'] = 0x19, ['A'] = 0x1E, ['S'] = 0x1F, ['D'] = 0x20, ['F'] = 0x21, ['G'] = 0x22, ['H'] = 0x23,
        ['J'] = 0x24, ['K'] = 0x25, ['L'] = 0x26, ['Z'] = 0x2C, ['X'] = 0x2D, ['C'] = 0x2E, ['V'] = 0x2F, ['B'] = 0x30,
        ['N'] = 0x31, ['M'] = 0x32,
        [0x70] = 0x3B, [0x71] = 0x3C, [0x72] = 0x3D, [0x73] = 0x3E, [0x74] = 0x3F, [0x75] = 0x40, [0x76] = 0x41,
        [0x77] = 0x42, [0x78] = 0x43, [0x79] = 0x44, [0x7A] = 0x57, [0x7B] = 0x58,
        [0xBA] = 0x27, [0xBB] = 0x0D, [0xBC] = 0x33, [0xBD] = 0x0C, [0xBE] = 0x34, [0xBF] = 0x35, [0xC0] = 0x29,
        [0xDB] = 0x1A, [0xDC] = 0x2B, [0xDD] = 0x1B, [0xDE] = 0x28 };
    return scan[vk & 0xFFu];
}

static void key(uint32_t vk, int down) {
    mach_enter();
    if (down) fprintf(stderr, "[key] 0x%02X at %u ms, focus %08X\n", vk, hle_ticks_ms() - g_t0, hle_focus_window());
    hle_input_key(down, vk, scan_of(vk));
    mach_leave();
}

static void *script_event(void *arg) {
    const ev_t *e = (const ev_t *)arg;
    uint32_t at = (uint32_t)(e->t * 1000.0);
    while (hle_ticks_ms() - g_t0 < at) usleep(20000);
    if (e->file[0]) { shot(e->file); return NULL; }
    for (const char *c = e->text; *c; c++) {
        uint32_t vk = (uint32_t)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
        key(vk, 1); usleep(120000); key(vk, 0); usleep(180000);
    }
    if (e->text[0]) return NULL;
    key(e->vk, 1);
    usleep(e->ms * 1000u);
    key(e->vk, 0);
    return NULL;
}

static void *watchdog(void *unused) {
    (void)unused;
    sleep(g_watchdog_s);
    fprintf(stderr, "\n[watchdog] %u s: in sub_%08X, last import %s, %u indirect calls\n", g_watchdog_s, g_cur_func,
            g_cur_import ? g_cur_import : "(none)", g_icall_count);
    wav_close();
    hle_exit(4);
    return NULL;
}

static void start_thread(void *(*fn)(void *), void *arg) {
    pthread_t t;
    pthread_create(&t, NULL, fn, arg);
    pthread_detach(t);
}

static void absolute(const char *p, char *out) {
    char cwd[PATH_MAX];
    int n = p[0] == '/' ? snprintf(out, PATH_MAX, "%s", p)
                        : snprintf(out, PATH_MAX, "%s/%s", getcwd(cwd, sizeof cwd) ? cwd : ".", p);
    if (n < 0 || n >= PATH_MAX) out[0] = 0;
}

/* Script times become 32-bit milliseconds in script_event. Reject a partial
 * event rather than leaving text in the next key's slot. */
static int parse_event(ev_t *ev, const char *s, int key) {
    char *end;
    errno = 0;
    if (key) {
        unsigned long vk = strtoul(s, &end, 0);
        if (errno || end == s || *end != '@' || vk == 0 || vk > 255) return 0;
        ev->vk = (uint32_t)vk;
        ev->ms = 150;
        s = end + 1;
    } else {
        size_t n = strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789");
        if (!n || n >= sizeof ev->text || s[n] != '@') return 0;
        memcpy(ev->text, s, n);
        ev->text[n] = '\0';
        s += n + 1;
    }
    ev->t = strtod(s, &end);
    if (errno || end == s || !isfinite(ev->t) || ev->t < 0 || ev->t > UINT32_MAX / 1000.0) return 0;
    if (key && *end == ':') {
        s = end + 1;
        unsigned long ms = strtoul(s, &end, 10);
        if (errno || !isdigit((unsigned char)*s) || ms > UINT32_MAX / 1000u) return 0;
        ev->ms = (uint32_t)ms;
    }
    return *end == '\0';
}

static int set_start(const char *name) {
    static const struct { const char *name; uint32_t id; } starts[] = {
        { "dialog", 0 }, { "menu", 1240 }, { "new", 6006 }, { "multiplayer", 6007 },
        { "restore", 6008 }, { "demo", 6009 }, { "close", 1238 }
    };
    for (unsigned k = 0; k < sizeof starts / sizeof *starts; k++)
        if (!strcmp(name, starts[k].name)) { g_start = starts[k].id; return 1; }
    return 0;
}

static void usage(void) {
    printf("usage: hellbender [--run] [--game DIR] [--exe PATH] [--headless] [--mute]\n"
           "                  [--res WxH] [--scale sharp|smooth|crt|nearest|integer]\n"
           "                  [--bars blur|black] [--fullscreen|--windowed]\n"
           "                  [--start dialog|menu|new|multiplayer|restore|demo|close] [--save NAME]\n"
           "                  [--cue FILE.cue] [--mp-host HOST] [--mp-port PORT] [--mp-bind ADDR]\n"
           "                  [--no-pad] [--fake-pad S MS BUTTONS LX LY RX RY LT RT]\n"
           "                  [--wav out.wav] [--watchdog S] [--shot S out.ppm]\n"
           "                  [--key VK@S[:MS]] [--type TEXT@S] [--windows] [--trace]\n");
}

int main(int argc, char **argv) {
    const char *game = "game", *exe = NULL;
    int run = 0;
    setvbuf(stderr, NULL, _IONBF, 0);

    /* Load saved settings before chdir(game_dir); CLI flags override active session only. */
    hb_config_defaults(&g_cfg_saved);
    hb_config_load(&g_cfg_saved);
    g_cfg = g_cfg_saved;

    /* Environment defaults for multiplayer host/port/bind (bind defaults to 127.0.0.1). */
    const char *env_mp_host = getenv("HB_MP_HOST");
    const char *env_mp_port = getenv("HB_MP_PORT");
    const char *env_mp_bind = getenv("HB_MP_BIND");
    if (env_mp_host && env_mp_host[0]) {
        snprintf(g_mp_host, sizeof g_mp_host, "%s", env_mp_host);
        g_mp_configured = 1;
    }
    if (env_mp_port && env_mp_port[0]) {
        unsigned long p = strtoul(env_mp_port, NULL, 10);
        if (p > 0 && p <= 65535) g_mp_port = (uint16_t)p, g_mp_configured = 1;
    }
    if (env_mp_bind && env_mp_bind[0]) {
        snprintf(g_mp_bind, sizeof g_mp_bind, "%s", env_mp_bind);
    }

    for (int i = 1; i < argc; i++) {
        if (pad_linux_arg(argc, argv, &i)) continue;
        if (!strcmp(argv[i], "--run")) run = 1;
        else if (!strcmp(argv[i], "--headless")) g_headless = 1;
        else if (!strcmp(argv[i], "--mute")) hle_dsound_set_master(0.0f);
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--exe") && i + 1 < argc) exe = argv[++i];
        else if (!strcmp(argv[i], "--res") && i + 1 < argc) {
            if (!hb_config_parse_res(argv[++i], &g_cfg.width, &g_cfg.height)) {
                fprintf(stderr, "invalid --res (expect WxH, 320x200..3840x2160, multiples of 4)\n");
                return 1;
            }
        } else if (!strcmp(argv[i], "--scale") && i + 1 < argc) {
            const char *sc = argv[++i];
            if (!hb_config_valid_scale(sc)) {
                fprintf(stderr, "invalid --scale (expect sharp|smooth|crt|nearest|integer)\n");
                return 1;
            }
            for (size_t j = 0; j < sizeof g_cfg.scale - 1 && sc[j]; j++)
                g_cfg.scale[j] = (char)tolower((unsigned char)sc[j]), g_cfg.scale[j + 1] = 0;
        } else if (!strcmp(argv[i], "--bars") && i + 1 < argc) {
            const char *br = argv[++i];
            if (!strcasecmp(br, "blur")) g_cfg.bars_blur = 1;
            else if (!strcasecmp(br, "black")) g_cfg.bars_blur = 0;
            else { fprintf(stderr, "invalid --bars (expect blur|black)\n"); return 1; }
        } else if (!strcmp(argv[i], "--fullscreen")) g_cfg.fullscreen = 1;
        else if (!strcmp(argv[i], "--windowed")) g_cfg.fullscreen = 0;
        else if (!strcmp(argv[i], "--start") && i + 1 < argc && set_start(argv[i + 1])) i++;
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) filedlg_linux_set_save(argv[++i], 1);
        else if (!strcmp(argv[i], "--cue") && i + 1 < argc) absolute(argv[++i], g_cue_path);
        else if (!strcmp(argv[i], "--mp-host") && i + 1 < argc) {
            snprintf(g_mp_host, sizeof g_mp_host, "%s", argv[++i]);
            g_mp_configured = 1;
        } else if (!strcmp(argv[i], "--mp-port") && i + 1 < argc) {
            unsigned long p = strtoul(argv[++i], NULL, 10);
            if (p == 0 || p > 65535) { fprintf(stderr, "invalid --mp-port\n"); return 1; }
            g_mp_port = (uint16_t)p;
            g_mp_configured = 1;
        } else if (!strcmp(argv[i], "--mp-bind") && i + 1 < argc) {
            snprintf(g_mp_bind, sizeof g_mp_bind, "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--wav") && i + 1 < argc) {
            char path[PATH_MAX];
            absolute(argv[++i], path);
            if (!(g_wav = fopen(path, "wb"))) fprintf(stderr, "cannot write %s\n", path);
        } else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = (unsigned)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--trace")) win32hle_trace = 1;
        else if (!strcmp(argv[i], "--windows")) g_log_windows = 1;
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc && g_nev < MAX_EVENTS) {
            g_ev[g_nev].t = atof(argv[++i]);
            absolute(argv[++i], g_ev[g_nev++].file);
        } else if ((!strcmp(argv[i], "--key") || !strcmp(argv[i], "--type")) &&
                   i + 1 < argc && g_nev < MAX_EVENTS) {
            if (!parse_event(&g_ev[g_nev], argv[i + 1], !strcmp(argv[i], "--key"))) {
                fprintf(stderr, "invalid %s event: %s\n", argv[i], argv[i + 1]);
                return 1;
            }
            i++;
            g_nev++;
        } else {
            usage();
            return !strcmp(argv[i], "--help") || !strcmp(argv[i], "-h") ? 0 : 1;
        }
    }

    if (!pad_linux_cli_disabled())
        pad_linux_set_enabled(g_cfg.pad_enabled);

    g_w = g_cfg.width;
    g_h = g_cfg.height;
    g_screen = (uint32_t *)calloc((size_t)g_w * (size_t)g_h, sizeof(uint32_t));
    if (!g_screen) { fprintf(stderr, "out of memory allocating %dx%d screen\n", g_w, g_h); return 1; }

    char game_full[PATH_MAX], exe_full[PATH_MAX], tried[PATH_MAX + 16];
    if (!realpath(game, game_full)) { fprintf(stderr, "no game folder at %s (README)\n", game); return 1; }
    if (!exe) {
        snprintf(tried, sizeof tried, "%s/HELLBEND.EXE", game_full);
        if (access(tried, R_OK)) snprintf(tried, sizeof tried, "%s/hellbend.exe", game_full);
        exe = tried;
    }
    if (!realpath(exe, exe_full)) { fprintf(stderr, "no %s (README)\n", exe); return 1; }
    hle_set_drive('C', game_full);

    atexit(wav_close);
    hle_on_exit = on_host_exit;
    if (g_wav) hle_audio_stream_tap = on_audio_stream_tap;

    signal(SIGPIPE, SIG_IGN);
    { void *f[1]; backtrace(f, 1); }                     /* loads libgcc now, not in the fault handler */
    {
        static uint8_t alt[1 << 16];
        stack_t ss = { .ss_sp = alt, .ss_size = sizeof alt };
        sigaltstack(&ss, NULL);
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_sigaction = on_fault;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigaction(SIGSEGV, &sa, NULL);
        sigaction(SIGBUS, &sa, NULL);
        sigaction(SIGFPE, &sa, NULL);
        sigaction(SIGILL, &sa, NULL);
    }

    g_hle_ini             = hle_fn(win32hle_kernel32_ext, "GetPrivateProfileStringA");
    g_hle_ini_int         = hle_fn(win32hle_kernel32_ext, "GetPrivateProfileIntA");
    g_hle_create          = hle_fn(win32hle_user32, "CreateWindowExA");
    g_hle_show            = hle_fn(win32hle_user32, "ShowWindow");
    g_hle_move            = hle_fn(win32hle_user32, "MoveWindow");
    g_hle_setpos          = hle_fn(win32hle_user32, "SetWindowPos");
    g_hle_clientrect      = hle_fn(win32hle_user32, "GetClientRect");
    g_hle_setmenu         = hle_fn(win32hle_user32, "SetMenu");
    g_hle_getmenu         = hle_fn(win32hle_user32, "GetMenu");
    g_hle_translate_accel = hle_fn(win32hle_user32, "TranslateAcceleratorA");
    g_hle_dispatch        = hle_fn(win32hle_user32, "DispatchMessageA");
    g_hle_sendmsg         = hle_fn(win32hle_user32, "SendMessageA");
    g_hle_invalidate      = hle_fn(win32hle_user32, "InvalidateRect");
    g_hle_redraw          = hle_fn(win32hle_user32, "RedrawWindow");
    g_hle_dialog          = hle_fn(win32hle_user32, "DialogBoxParamA");
    g_hle_dialog_indirect = hle_fn(win32hle_user32, "CreateDialogIndirectParamA");
    g_hle_bitblt          = hle_fn(win32hle_gdidc,  "BitBlt");
    g_hle_stretchblt      = hle_fn(win32hle_gdidc,  "StretchBlt");
    g_hle_stretchdib      = hle_fn(win32hle_gdi32,  "StretchDIBits");
    g_hle_waveopen        = hle_fn(win32hle_winmm,  "waveOutOpen");
    g_hle_wavewrite       = hle_fn(win32hle_winmm,  "waveOutWrite");
    g_hle_smack_open      = hle_fn(win32hle_smack,  "smackw32.dll#22");
    g_hle_smack_close     = hle_fn(win32hle_smack,  "smackw32.dll#14");

    /* Register Hellbender overrides and opt-in title subsystems before core win32hle. */
    win32hle_register(g_shims);
    hle_comctl32_ps_register();
    hle_smack_register();
    hle_dplay1_register();
    recomp_host_init();
    filedlg_linux_init(g_headless);

    if (g_mp_configured) {
        hle_dplay1_set_config(g_mp_host[0] ? g_mp_host : NULL, g_mp_port);
        fprintf(stderr, "[mp] config host=%s port=%u\n",
                g_mp_host[0] ? g_mp_host : "(default)", (unsigned)g_mp_port);
    }
    if (g_mp_bind[0]) {
        hle_dplay1_set_bind(g_mp_bind);
        fprintf(stderr, "[mp] bind=%s\n", g_mp_bind);
    }

    printf("Hellbender recomp host (native Linux)\n  lifted functions in dispatch: %u\n  %dx%d, scale=%s, bars=%s, %s\n",
           recomp_dispatch_count, g_w, g_h, g_cfg.scale, g_cfg.bars_blur ? "blur" : "black",
           g_cfg.fullscreen ? "fullscreen" : "windowed");

    pe_image img;
    if (recomp_pe_map(exe_full, &img) != 0 || img.base != IMAGE_BASE) {
        fprintf(stderr, "cannot map %s at 0x%08X\n", exe_full, IMAGE_BASE);
        return 1;
    }
    hle_module_add(GUEST_EXE, img.base, img.resource_rva, img.resource_size, 1);
    int unresolved = recomp_pe_bind(&img, hle_resolve_or_stub);
    printf("  mapped %s: 0x%08X-0x%08X, %d imports not implemented yet\n",
           exe_full, img.base, img.base + img.span, unresolved);

    /* The game's command line is its own, not the host's: MFC opens any word
     * of it that is not a flag as a saved game (docs/bringup.md, 8). */
    hle_set_command_line("\"" GUEST_EXE "\"");
    if (!run) {
        printf("\n(dry run: image mapped and bound; --run enters 0x%08X)\n", img.entry);
        return 0;
    }
    if (chdir(game_full) != 0) { fprintf(stderr, "cannot enter %s\n", game_full); return 1; }

    /* Redbook CDDA: explicit --cue or auto-detect *.cue in game folder; else .MOD fallback. */
    if (g_cue_path[0]) {
        g_cdda_on = hle_cdda_open(g_cue_path);
        fprintf(stderr, "[cdda] --cue %s -> %s\n", g_cue_path, g_cdda_on ? "active" : "no audio tracks (.MOD fallback)");
    } else if (hle_cdda_find(game_full)) {
        g_cdda_on = 1;
        fprintf(stderr, "[cdda] auto-detected .cue in %s\n", game_full);
    }

    /* Configure screen, GDI surface, Win95 UI compositor, and presenter hooks. */
    hle_gdi_window_surface((uint8_t *)g_screen, g_w, g_h, g_w * 4, 32);
    hle_set_screen_size(g_w, g_h);
    hle_ui_paint_enable(1);
    hle_ui_paint_menu_bar_visible(0);
    g_menu_bar_shown = 0;

    hle_screen_scale(g_cfg.scale);
    hle_screen_bars(g_cfg.bars_blur);
    hle_screen_confine(0);
    hle_screen_settings_hook = on_settings_changed;
    hle_screen_key_hook      = on_screen_key;
    hle_screen_cursor_hook   = want_cursor;
    hle_screen_poll_hook     = on_screen_poll;
    hle_proc_filter          = on_proc_filter;

    if (hle_screen_open("Hellbender", g_cfg.fullscreen, g_headless) != 0) return 1;
    g_t0 = hle_ticks_ms();
    pad_linux_init(g_t0, g_headless);

    if (g_watchdog_s) start_thread(watchdog, NULL);
    for (int i = 0; i < g_nev; i++) start_thread(script_event, &g_ev[i]);

    printf("  entering 0x%08X\n\n", img.entry);
    fflush(stdout);
    uint32_t rc = hle_call_guest(img.entry, 0, NULL);
    printf("\nentry returned eax=%08X\n", rc);
    wav_close();
    hle_exit((int)rc);
    return 0;
}
