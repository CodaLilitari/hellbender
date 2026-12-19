/* MSVC x86. Link with src/runtime/pad.c, winmm.lib and user32.lib.
 * Stub only the presenter and registration. Exercise the same script, lookup
 * and WINMM signatures the game uses, without a window or a controller. */
#include <windows.h>
#include <assert.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
#include "hellbender.h"
#include "present/present.h"

static MMRESULT (WINAPI *basic)(UINT, LPJOYINFO);
static MMRESULT (WINAPI *extended)(UINT, LPJOYINFOEX);

void native32_redirect(const char *name, void *fn) {
    if (!strcmp(name, "joyGetPos")) basic = (MMRESULT (WINAPI *)(UINT, LPJOYINFO))fn;
    if (!strcmp(name, "joyGetPosEx")) extended = (MMRESULT (WINAPI *)(UINT, LPJOYINFOEX))fn;
}
int present_pad_read(present_pad *p) { (void)p; return 0; }
void *present_window(void) { return NULL; }

int main(void) {
    char *args[] = { "--fake-pad", "0", "30000", "0x1200", "-1", "0.5", "0", "0", "0", "0" };
    int i = 0;
    JOYINFO pos = {0};
    JOYINFOEX ex = {sizeof ex, JOY_RETURNALL};
    assert(pad_arg(10, args, &i) && i == 9);
    pad_redirect();
    assert(basic && extended);
    assert(basic(0, &pos) == JOYERR_NOERROR);
    assert(extended(0, &ex) == JOYERR_NOERROR);
    assert(ex.dwXpos == 0 && ex.dwYpos == 49150);
    assert(ex.dwXpos == pos.wXpos && ex.dwYpos == pos.wYpos);
    assert(ex.dwButtons == (JOY_BUTTON1 | JOY_BUTTON4) && ex.dwButtons == pos.wButtons);
    assert(ex.dwButtonNumber == 2 && ex.dwPOV == JOY_POVCENTERED);
    assert(ex.dwZpos == 32767 && ex.dwRpos == 32767 && ex.dwUpos == 32767 && ex.dwVpos == 32767);
    puts("Basic and extended joystick redirects agree");
    return 0;
}
