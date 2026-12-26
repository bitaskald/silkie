/*
 * win32_sound.c
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 */

// The bell's sound on Windows

#include "data-types.h"
#include <stdlib.h>
#include "win32/process.h"
#include <mmsystem.h>

void
win32_play_sound_file(const char *path) {
    WCHAR *wpath = kitty_win32_utf8_to_wide(path);
    if (!wpath) return;
    // Asynchronous, so the I/O and render threads do not wait for the sound;
    // a sound already playing is replaced, as successive bells should be
    if (!PlaySoundW(wpath, NULL, SND_FILENAME | SND_ASYNC | SND_NODEFAULT)) MessageBeep(MB_OK);
    free(wpath);
}
