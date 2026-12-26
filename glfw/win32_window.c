//========================================================================
// GLFW 3.4 Win32 - www.glfw.org
//------------------------------------------------------------------------
// Copyright (c) 2002-2006 Marcus Geelnard
// Copyright (c) 2006-2019 Camilla Löwy <elmindreda@glfw.org>
// Copyright (c) 2026 Bitaskáld
//
// This software is provided 'as-is', without any express or implied
// warranty. In no event will the authors be held liable for any damages
// arising from the use of this software.
//
// Permission is granted to anyone to use this software for any purpose,
// including commercial applications, and to alter it and redistribute it
// freely, subject to the following restrictions:
//
// 1. The origin of this software must not be misrepresented; you must not
//    claim that you wrote the original software. If you use this software
//    in a product, an acknowledgment in the product documentation would
//    be appreciated but is not required.
//
// 2. Altered source versions must be plainly marked as such, and must not
//    be misrepresented as being the original software.
//
// 3. This notice may not be removed or altered from any source
//    distribution.
//
//========================================================================
//
// Windows, input and the event loop on Win32.
//
// Keys are reported as the other backends of this fork report them: key is
// the character the key types in the current layout with no modifiers, or a
// GLFW functional key; shifted_key what it types with the modifiers held;
// alternate_key what it types in the US layout; text the text it produces,
// left empty when Ctrl, Alt or the Windows key is held (AltGr, which Windows
// reports as Ctrl+Alt, produces text and reports neither). Text comes from
// ToUnicodeEx() in WM_KEYDOWN rather than from WM_CHAR, so messages are not
// translated except for the IME and for characters injected as VK_PACKET.

#include "internal.h"

#include <stdlib.h>
#include <string.h>
#include <windowsx.h>
#include <shellapi.h>

#define LIVE_RESIZE_TIMER_ID 1

// Window styles {{{
static DWORD
window_style(const _GLFWwindow *window) {
    DWORD style = WS_CLIPSIBLINGS | WS_CLIPCHILDREN;
    if (window->monitor || window->win32.fullscreen.active) style |= WS_POPUP;
    else {
        style |= WS_SYSMENU | WS_MINIMIZEBOX;
        if (window->decorated) {
            style |= WS_CAPTION;
            if (window->resizable) style |= WS_MAXIMIZEBOX | WS_THICKFRAME;
        } else style |= WS_POPUP;
    }
    return style;
}

static DWORD
window_ex_style(const _GLFWwindow *window) {
    DWORD style = WS_EX_APPWINDOW;
    if (window->monitor || window->floating) style |= WS_EX_TOPMOST;
    return style;
}

static UINT
window_dpi(const _GLFWwindow *window) {
    UINT dpi = window->win32.handle ? GetDpiForWindow(window->win32.handle) : 0;
    return dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

// The size of the window for a client area of the given size
static void
full_window_size(DWORD style, DWORD ex_style, int content_width, int content_height, int *full_width, int *full_height, UINT dpi) {
    RECT rect = {0, 0, content_width, content_height};
    AdjustWindowRectExForDpi(&rect, style, FALSE, ex_style, dpi);
    *full_width = rect.right - rect.left;
    *full_height = rect.bottom - rect.top;
}

static void
update_window_styles(const _GLFWwindow *window) {
    DWORD style = GetWindowLongW(window->win32.handle, GWL_STYLE);
    style &= ~(WS_OVERLAPPEDWINDOW | WS_POPUP);
    style |= window_style(window);
    RECT rect;
    GetClientRect(window->win32.handle, &rect);
    AdjustWindowRectExForDpi(&rect, style, FALSE, window_ex_style(window), window_dpi(window));
    ClientToScreen(window->win32.handle, (POINT *)&rect.left);
    ClientToScreen(window->win32.handle, (POINT *)&rect.right);
    SetWindowLongW(window->win32.handle, GWL_STYLE, style);
    SetWindowPos(
        window->win32.handle, HWND_TOP, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
        SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER);
}

static void
apply_dark_titlebar(_GLFWwindow *window) {
    // DWMWA_USE_IMMERSIVE_DARK_MODE is 20 from Windows 10 20H1; 1809 to 1909
    // know the same attribute as 19, and refuse 20
    BOOL dark = _glfw.win32.color_scheme == GLFW_COLOR_SCHEME_DARK;
    if (FAILED(DwmSetWindowAttribute(window->win32.handle, 20, &dark, sizeof(dark))))
        DwmSetWindowAttribute(window->win32.handle, 19, &dark, sizeof(dark));
}
// }}}

// Keyboard {{{
static int
key_mods(void) {
    int mods = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= GLFW_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= GLFW_MOD_CONTROL;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= GLFW_MOD_ALT;
    if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) mods |= GLFW_MOD_SUPER;
    if (GetKeyState(VK_CAPITAL) & 1) mods |= GLFW_MOD_CAPS_LOCK;
    if (GetKeyState(VK_NUMLOCK) & 1) mods |= GLFW_MOD_NUM_LOCK;
    return mods;
}

// Do not change the kernel's dead key state: for asking what a key would type
#define TOUNICODE_NO_STATE_CHANGE 0x4

static uint32_t
codepoint_from_utf16(const WCHAR *buf, int n) {
    if (n <= 0) return 0;
    uint32_t c = buf[0];
    if (IS_HIGH_SURROGATE(buf[0]) && n > 1 && IS_LOW_SURROGATE(buf[1])) c = 0x10000 + (((uint32_t)buf[0] - 0xD800) << 10) + (buf[1] - 0xDC00);
    return c;
}

// What the key types with the given keyboard state, as a single code point,
// asked without disturbing a pending dead key
static uint32_t
key_char(UINT vk, UINT scancode, const BYTE *state, HKL layout) {
    WCHAR buf[16];  // a key types a handful of UTF-16 units at most; only the first character is used
    int n = ToUnicodeEx(vk, scancode, state, buf, (int)arraysz(buf), TOUNICODE_NO_STATE_CHANGE, layout);
    if (n == 0) return 0;
    // A dead key gives its spacing character
    uint32_t c = codepoint_from_utf16(buf, n < 0 ? 1 : n);
    if (c < 32 || c == 127) return 0;
    return c;
}

static bool
set_key_text(const WCHAR *buf, int n) {
    int size = WideCharToMultiByte(CP_UTF8, 0, buf, n, NULL, 0, NULL, NULL);
    if (size < 0) size = 0;
    if ((size_t)size + 1 > _glfw.win32.key_text_capacity) {
        size_t cap = (size_t)size + 64;
        char *t = realloc(_glfw.win32.key_text, cap);
        if (!t) return false;
        _glfw.win32.key_text = t;
        _glfw.win32.key_text_capacity = cap;
    }
    if (size) WideCharToMultiByte(CP_UTF8, 0, buf, n, _glfw.win32.key_text, size, NULL, NULL);
    _glfw.win32.key_text[size] = 0;
    return true;
}

// The text the key press produces, from the real keyboard state, which also
// feeds the kernel's dead key handling. Returns -1 for a dead key, which
// produces nothing yet.
static int
key_text(UINT vk, UINT scancode, HKL layout) {
    BYTE state[256];  // GetKeyboardState() fills one byte per virtual key
    if (!GetKeyboardState(state)) return 0;
    // Ask first how much text there is, without changing the dead key state
    int cap = 16;
    WCHAR *buf = NULL;
    while (true) {
        WCHAR *nb = realloc(buf, sizeof(WCHAR) * (size_t)cap);
        if (!nb) {
            free(buf);
            return 0;
        }
        buf = nb;
        int n = ToUnicodeEx(vk, scancode, state, buf, cap, TOUNICODE_NO_STATE_CHANGE, layout);
        if (n < cap || cap > (1 << 20)) break;
        cap *= 2;
    }
    int n = ToUnicodeEx(vk, scancode, state, buf, cap, 0, layout);
    if (n < 0) {
        free(buf);
        return -1;
    }
    // Control characters are not text, the key and its modifiers report them
    int j = 0;
    for (int i = 0; i < n; i++)
        if (buf[i] >= 32 && buf[i] != 127) buf[j++] = buf[i];
    bool ok = set_key_text(buf, j);
    free(buf);
    return ok ? j : 0;
}

// The GLFW functional key of a physical key, or 0 for one that types text
static uint32_t
functional_key(UINT vk, UINT scancode) {
    switch (vk) {
        case VK_MEDIA_PLAY_PAUSE: return GLFW_FKEY_MEDIA_PLAY_PAUSE;
        case VK_MEDIA_STOP: return GLFW_FKEY_MEDIA_STOP;
        case VK_MEDIA_NEXT_TRACK: return GLFW_FKEY_MEDIA_TRACK_NEXT;
        case VK_MEDIA_PREV_TRACK: return GLFW_FKEY_MEDIA_TRACK_PREVIOUS;
        case VK_VOLUME_MUTE: return GLFW_FKEY_MUTE_VOLUME;
        case VK_VOLUME_DOWN: return GLFW_FKEY_LOWER_VOLUME;
        case VK_VOLUME_UP: return GLFW_FKEY_RAISE_VOLUME;
        case VK_APPS: return GLFW_FKEY_MENU;
        case VK_SNAPSHOT: return GLFW_FKEY_PRINT_SCREEN;
        case VK_PAUSE: return GLFW_FKEY_PAUSE;
        // Num Lock on: the keypad's digits; Windows reports them by virtual key
        case VK_NUMPAD0: return GLFW_FKEY_KP_0;
        case VK_NUMPAD1: return GLFW_FKEY_KP_1;
        case VK_NUMPAD2: return GLFW_FKEY_KP_2;
        case VK_NUMPAD3: return GLFW_FKEY_KP_3;
        case VK_NUMPAD4: return GLFW_FKEY_KP_4;
        case VK_NUMPAD5: return GLFW_FKEY_KP_5;
        case VK_NUMPAD6: return GLFW_FKEY_KP_6;
        case VK_NUMPAD7: return GLFW_FKEY_KP_7;
        case VK_NUMPAD8: return GLFW_FKEY_KP_8;
        case VK_NUMPAD9: return GLFW_FKEY_KP_9;
        case VK_DECIMAL: return GLFW_FKEY_KP_DECIMAL;
    }
    if (vk >= VK_F13 && vk <= VK_F24) return GLFW_FKEY_F13 + (vk - VK_F13);
    return scancode < arraysz(_glfw.win32.keycodes) ? _glfw.win32.keycodes[scancode] : 0;
}

static void
deliver_key(_GLFWwindow *window, UINT vk, UINT scancode, int action, int mods, bool with_text) {
    HKL layout = GetKeyboardLayout(0);
    GLFWkeyevent ev = {.action = action, .native_key = (int)vk, .native_key_id = scancode};
    uint32_t fkey = functional_key(vk, scancode);
    BYTE state[256] = {0};
    if (fkey) ev.key = fkey;
    else {
        ev.key = key_char(vk, scancode, state, layout);
        if (!ev.key) return;  // a key that types nothing, such as an unmapped OEM key
        // With the modifiers as they are, for shifted_key: only Shift and the
        // lock keys can change what a key types besides AltGr
        BYTE shifted[256] = {0};
        if (mods & GLFW_MOD_SHIFT) shifted[VK_SHIFT] = shifted[VK_LSHIFT] = 0x80;
        if (mods & GLFW_MOD_CAPS_LOCK) shifted[VK_CAPITAL] = 1;
        uint32_t s = key_char(vk, scancode, shifted, layout);
        if (s && s != ev.key) ev.shifted_key = s;
        if (_glfw.win32.us_layout && _glfw.win32.us_layout != layout) {
            UINT us_vk = MapVirtualKeyExW(scancode & 0xff, MAPVK_VSC_TO_VK_EX, _glfw.win32.us_layout);
            uint32_t a = us_vk ? key_char(us_vk, scancode, state, _glfw.win32.us_layout) : 0;
            if (a && a != ev.key) ev.alternate_key = a;
        }
    }
    ev.text = "";
    if (with_text && (action == GLFW_PRESS || action == GLFW_REPEAT)) {
        int n = key_text(vk, scancode, layout);
        if (n < 0) return;  // a dead key: the next key gets the composed text
        bool altgr = (mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT)) == (GLFW_MOD_CONTROL | GLFW_MOD_ALT) && (GetKeyState(VK_RMENU) & 0x8000);
        if (n > 0 && altgr) {
            // AltGr: the text is the key's, and Ctrl+Alt are not modifiers
            mods &= ~(GLFW_MOD_CONTROL | GLFW_MOD_ALT);
            uint32_t c = 0;
            int len = MultiByteToWideChar(CP_UTF8, 0, _glfw.win32.key_text, -1, NULL, 0);
            WCHAR w[3] = {0};
            if (len > 0 && len <= 3) {
                MultiByteToWideChar(CP_UTF8, 0, _glfw.win32.key_text, -1, w, 3);
                c = codepoint_from_utf16(w, len - 1);
            }
            if (c && !fkey) ev.shifted_key = c != ev.key ? c : ev.shifted_key;
        }
        if (n > 0 && !(mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER))) ev.text = _glfw.win32.key_text;
    }
    ev.mods = mods;
    _glfwInputKeyboard(window, &ev);
}

static void
deliver_text(_GLFWwindow *window, const WCHAR *buf, int n, GLFWIMEState ime_state, int cursor) {
    if (!set_key_text(buf, n)) return;
    GLFWkeyevent ev = {.action = GLFW_PRESS, .ime_state = ime_state, .text = _glfw.win32.key_text, .mods = key_mods()};
    if (ime_state == GLFW_IME_NONE) {
        ev.key = codepoint_from_utf16(buf, n);
        if (!ev.key) return;
    }
    if (cursor >= 0) {
        ev.has_ime_cursor = true;
        // The IME gives the cursor in UTF-16 units: count code points before it
        uint32_t cp = 0;
        for (int i = 0; i < cursor && i < n; i++)
            if (!IS_LOW_SURROGATE(buf[i])) cp++;
        ev.ime_cursor = cp;
    }
    _glfwInputKeyboard(window, &ev);
}

// Whether the left Control key event is the one Windows sends before AltGr
static bool
is_altgr_fake_control(WPARAM wParam, LPARAM lParam, UINT msg) {
    if (wParam != VK_CONTROL || (HIWORD(lParam) & KF_EXTENDED)) return false;
    MSG next;
    const DWORD time = GetMessageTime();
    if (!PeekMessageW(&next, NULL, 0, 0, PM_NOREMOVE)) return false;
    bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
    bool next_matches = down ? (next.message == WM_KEYDOWN || next.message == WM_SYSKEYDOWN) : (next.message == WM_KEYUP || next.message == WM_SYSKEYUP);
    return next_matches && next.wParam == VK_MENU && (HIWORD(next.lParam) & KF_EXTENDED) && next.time == time;
}

static void
handle_key_message(_GLFWwindow *window, UINT msg, WPARAM wParam, LPARAM lParam) {
    const int action = (HIWORD(lParam) & KF_UP) ? GLFW_RELEASE : ((HIWORD(lParam) & KF_REPEAT) ? GLFW_REPEAT : GLFW_PRESS);
    UINT vk = (UINT)wParam;
    UINT scancode = (HIWORD(lParam) & (KF_EXTENDED | 0xff));
    if (!scancode) scancode = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (is_altgr_fake_control(wParam, lParam, msg)) return;
    // Generic modifier virtual keys: the scancode tells left from right
    if (vk == VK_SHIFT && action == GLFW_RELEASE) {
        // With both Shift keys held, releasing the first sends no event:
        // release both when either goes
        const int mods = key_mods();
        deliver_key(window, VK_LSHIFT, 0x02A, GLFW_RELEASE, mods, false);
        deliver_key(window, VK_RSHIFT, 0x036, GLFW_RELEASE, mods, false);
        return;
    }
    if (vk == VK_SNAPSHOT) {
        // Windows sends only the release of Print Screen
        const int mods = key_mods();
        deliver_key(window, vk, scancode, GLFW_PRESS, mods, false);
        deliver_key(window, vk, scancode, GLFW_RELEASE, mods, false);
        return;
    }
    deliver_key(window, vk, scancode, action, key_mods(), true);
}
// }}}

// IME {{{
static void
update_ime_position(_GLFWwindow *window) {
    HIMC imc = ImmGetContext(window->win32.handle);
    if (!imc) return;
    COMPOSITIONFORM cf = {.dwStyle = CFS_POINT, .ptCurrentPos = {window->win32.ime.left, window->win32.ime.top + window->win32.ime.height}};
    ImmSetCompositionWindow(imc, &cf);
    CANDIDATEFORM cand = {
        .dwIndex = 0,
        .dwStyle = CFS_EXCLUDE,
        .ptCurrentPos = {window->win32.ime.left, window->win32.ime.top},
        .rcArea = {
            window->win32.ime.left, window->win32.ime.top, window->win32.ime.left + window->win32.ime.width,
            window->win32.ime.top + window->win32.ime.height}};
    ImmSetCandidateWindow(imc, &cand);
    ImmReleaseContext(window->win32.handle, imc);
}

static bool
handle_ime_composition(_GLFWwindow *window, LPARAM lParam) {
    HIMC imc = ImmGetContext(window->win32.handle);
    if (!imc) return false;
    bool handled = false;
    if (lParam & GCS_RESULTSTR) {
        LONG size = ImmGetCompositionStringW(imc, GCS_RESULTSTR, NULL, 0);
        if (size >= 0) {
            WCHAR *buf = malloc((size_t)size + sizeof(WCHAR));
            if (buf) {
                ImmGetCompositionStringW(imc, GCS_RESULTSTR, buf, (DWORD)size);
                // Clear the pre-edit first, then commit
                deliver_text(window, L"", 0, GLFW_IME_PREEDIT_CHANGED, -1);
                deliver_text(window, buf, (int)(size / sizeof(WCHAR)), GLFW_IME_COMMIT_TEXT, -1);
                free(buf);
            }
        }
        handled = true;
    }
    if (lParam & GCS_COMPSTR) {
        LONG size = ImmGetCompositionStringW(imc, GCS_COMPSTR, NULL, 0);
        if (size >= 0) {
            WCHAR *buf = malloc((size_t)size + sizeof(WCHAR));
            if (buf) {
                ImmGetCompositionStringW(imc, GCS_COMPSTR, buf, (DWORD)size);
                int cursor = (lParam & GCS_CURSORPOS) ? (int)ImmGetCompositionStringW(imc, GCS_CURSORPOS, NULL, 0) : -1;
                deliver_text(window, buf, (int)(size / sizeof(WCHAR)), GLFW_IME_PREEDIT_CHANGED, cursor);
                free(buf);
            }
        }
        handled = true;
    }
    ImmReleaseContext(window->win32.handle, imc);
    return handled;
}

void
_glfwPlatformUpdateIMEState(_GLFWwindow *w, const GLFWIMEUpdateEvent *ev) {
    switch (ev->type) {
        case GLFW_IME_UPDATE_FOCUS:
            w->win32.ime.focused = ev->focused;
            if (!ev->focused) {
                HIMC imc = ImmGetContext(w->win32.handle);
                if (imc) {
                    ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
                    ImmReleaseContext(w->win32.handle, imc);
                }
            }
            break;
        case GLFW_IME_UPDATE_CURSOR_POSITION:
            w->win32.ime.left = ev->cursor.left;
            w->win32.ime.top = ev->cursor.top;
            w->win32.ime.width = ev->cursor.width;
            w->win32.ime.height = ev->cursor.height;
            update_ime_position(w);
            break;
    }
}
// }}}

// Mouse {{{
static void
update_clip_rect(_GLFWwindow *window) {
    if (window) {
        RECT clip;
        GetClientRect(window->win32.handle, &clip);
        ClientToScreen(window->win32.handle, (POINT *)&clip.left);
        ClientToScreen(window->win32.handle, (POINT *)&clip.right);
        ClipCursor(&clip);
    } else ClipCursor(NULL);
}

static bool
cursor_in_content_area(_GLFWwindow *window) {
    POINT pos;
    if (!GetCursorPos(&pos)) return false;
    if (WindowFromPoint(pos) != window->win32.handle) return false;
    RECT area;
    GetClientRect(window->win32.handle, &area);
    ClientToScreen(window->win32.handle, (POINT *)&area.left);
    ClientToScreen(window->win32.handle, (POINT *)&area.right);
    return PtInRect(&area, pos);
}

static void
update_cursor_image(_GLFWwindow *window) {
    if (window->cursorMode == GLFW_CURSOR_NORMAL) {
        if (window->cursor) SetCursor(window->cursor->win32.handle);
        else SetCursor(LoadCursorW(NULL, IDC_ARROW));
    } else SetCursor(NULL);
}

static void
mouse_button(_GLFWwindow *window, int button, int action) {
    bool any_down = false;
    for (int i = 0; i <= GLFW_MOUSE_BUTTON_LAST; i++)
        if (window->mouseButtons[i] == GLFW_PRESS && i != button) any_down = true;
    // Keep getting the button's events when the pointer leaves the window
    if (action == GLFW_PRESS && !any_down) SetCapture(window->win32.handle);
    _glfwInputMouseClick(window, button, action, key_mods());
    if (action == GLFW_RELEASE && !any_down) ReleaseCapture();
}

static void
scroll(_GLFWwindow *window, double dx, double dy) {
    // Wheel units: WHEEL_DELTA (120) is a notch, touchpads send fractions of one.
    // Up and left are positive, as on the other backends.
    GLFWScrollEvent ev = {
        .x_offset = dx, .y_offset = dy, .unscaled = {.x = dx, .y = dy}, .offset_type = GLFW_SCROLL_OFFEST_V120, .keyboard_modifiers = key_mods(),
        .timestamp = monotonic()};
    _glfwInputScroll(window, &ev);
}
// }}}

static void
size_changed(_GLFWwindow *window, int width, int height) {
    if (width == window->win32.width && height == window->win32.height) return;
    window->win32.width = width;
    window->win32.height = height;
    _glfwInputFramebufferSize(window, width, height);
    _glfwInputWindowSize(window, width, height);
}

static void
run_tick_from_modal_loop(void) {
    // Windows runs its own message loop while a window is being moved or
    // resized; keep the terminal's ticks and timers going from inside it
    _glfwDispatchTimersWin32();
    if (InterlockedExchange(&_glfw.win32.wakeup_pending, 0) && _glfw.win32.tick_callback) _glfw.win32.tick_callback(_glfw.win32.tick_callback_data);
}

static LRESULT CALLBACK
window_proc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    _GLFWwindow *window = (_GLFWwindow *)GetPropW(hWnd, L"GLFW");
    if (!window) return DefWindowProcW(hWnd, uMsg, wParam, lParam);
    switch (uMsg) {
        case WM_MOUSEACTIVATE:
            // Activation from a click on the title bar begins a move or size
            if (HIWORD(lParam) == WM_LBUTTONDOWN && LOWORD(lParam) != HTCLIENT) window->win32.frameAction = true;
            break;
        case WM_CAPTURECHANGED:
            if (lParam == 0 && window->win32.frameAction) {
                if (window->cursorMode == GLFW_CURSOR_DISABLED) update_clip_rect(window);
                window->win32.frameAction = false;
            }
            break;
        case WM_SETFOCUS:
            _glfwInputWindowFocus(window, true);
            if (window->win32.frameAction) break;
            if (window->cursorMode == GLFW_CURSOR_DISABLED) update_clip_rect(window);
            return 0;
        case WM_KILLFOCUS:
            if (window->cursorMode == GLFW_CURSOR_DISABLED) update_clip_rect(NULL);
            if (window->monitor && window->autoIconify) _glfwPlatformIconifyWindow(window);
            _glfwInputWindowFocus(window, false);
            return 0;
        case WM_SYSCOMMAND:
            switch (wParam & 0xfff0) {
                case SC_SCREENSAVE:
                case SC_MONITORPOWER:
                    if (window->monitor) return 0;  // no screen saver over a full screen window
                    break;
                case SC_KEYMENU:
                    // Alt and F10 go to the terminal, not to the window menu
                    if (lParam != ' ') return 0;
                    break;
            }
            break;
        case WM_CLOSE: _glfwInputWindowCloseRequest(window); return 0;
        case WM_INPUTLANGCHANGE: break;
        case WM_IME_SETCONTEXT:
            // Silkie draws the pre-edit text in the terminal itself
            lParam &= ~ISC_SHOWUICOMPOSITIONWINDOW;
            return DefWindowProcW(hWnd, uMsg, wParam, lParam);
        case WM_IME_STARTCOMPOSITION: update_ime_position(window); return 0;
        case WM_IME_COMPOSITION:
            if (handle_ime_composition(window, lParam)) return 0;
            break;
        case WM_IME_ENDCOMPOSITION: deliver_text(window, L"", 0, GLFW_IME_PREEDIT_CHANGED, -1); return 0;
        case WM_CHAR:
        case WM_SYSCHAR: {
            // Only characters injected as VK_PACKET get here, see the main loop
            WCHAR c = (WCHAR)wParam;
            if (IS_HIGH_SURROGATE(c)) {
                window->win32.high_surrogate = c;
                return 0;
            }
            WCHAR buf[2];  // one UTF-16 character, two units for one beyond the BMP
            int n = 0;
            if (IS_LOW_SURROGATE(c) && window->win32.high_surrogate) buf[n++] = window->win32.high_surrogate;
            window->win32.high_surrogate = 0;
            buf[n++] = c;
            deliver_text(window, buf, n, GLFW_IME_NONE, -1);
            return 0;
        }
        case WM_UNICHAR:
            if (wParam == UNICODE_NOCHAR) return TRUE;
            {
                WCHAR buf[2];
                int n = 0;
                if (wParam >= 0x10000) {
                    buf[n++] = (WCHAR)(0xD800 + ((wParam - 0x10000) >> 10));
                    buf[n++] = (WCHAR)(0xDC00 + ((wParam - 0x10000) & 0x3ff));
                } else buf[n++] = (WCHAR)wParam;
                deliver_text(window, buf, n, GLFW_IME_NONE, -1);
            }
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (wParam == VK_PROCESSKEY) break;  // the IME has it
            if (uMsg == WM_SYSKEYDOWN && wParam == VK_F4 && (GetKeyState(VK_MENU) & 0x8000)) break;  // Alt+F4 closes the window
            handle_key_message(window, uMsg, wParam, lParam);
            return 0;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (wParam == VK_PROCESSKEY) break;
            handle_key_message(window, uMsg, wParam, lParam);
            return 0;
        case WM_LBUTTONDOWN: mouse_button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS); return 0;
        case WM_LBUTTONUP: mouse_button(window, GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE); return 0;
        case WM_RBUTTONDOWN: mouse_button(window, GLFW_MOUSE_BUTTON_RIGHT, GLFW_PRESS); return 0;
        case WM_RBUTTONUP: mouse_button(window, GLFW_MOUSE_BUTTON_RIGHT, GLFW_RELEASE); return 0;
        case WM_MBUTTONDOWN: mouse_button(window, GLFW_MOUSE_BUTTON_MIDDLE, GLFW_PRESS); return 0;
        case WM_MBUTTONUP: mouse_button(window, GLFW_MOUSE_BUTTON_MIDDLE, GLFW_RELEASE); return 0;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
            mouse_button(window, GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? GLFW_MOUSE_BUTTON_4 : GLFW_MOUSE_BUTTON_5, uMsg == WM_XBUTTONDOWN ? GLFW_PRESS : GLFW_RELEASE);
            return TRUE;
        case WM_MOUSEMOVE: {
            const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
            if (!window->win32.cursorTracked) {
                TRACKMOUSEEVENT tme = {.cbSize = sizeof(tme), .dwFlags = TME_LEAVE, .hwndTrack = window->win32.handle};
                TrackMouseEvent(&tme);
                window->win32.cursorTracked = true;
                _glfwInputCursorEnter(window, true);
            }
            if (window->cursorMode == GLFW_CURSOR_DISABLED) {
                const int dx = x - window->win32.lastCursorPosX, dy = y - window->win32.lastCursorPosY;
                if (_glfw.win32.disabledCursorWindow == window)
                    _glfwInputCursorPos(window, window->virtualCursorPosX + dx, window->virtualCursorPosY + dy);
            } else _glfwInputCursorPos(window, x, y);
            window->win32.lastCursorPosX = x;
            window->win32.lastCursorPosY = y;
            return 0;
        }
        case WM_MOUSELEAVE:
            window->win32.cursorTracked = false;
            _glfwInputCursorEnter(window, false);
            return 0;
        case WM_MOUSEWHEEL: scroll(window, 0, (SHORT)HIWORD(wParam)); return 0;
        case WM_MOUSEHWHEEL: scroll(window, -(SHORT)HIWORD(wParam), 0); return 0;
        case WM_ENTERSIZEMOVE:
        case WM_ENTERMENULOOP:
            if (window->win32.frameAction) break;
            window->win32.in_size_move = true;
            if (uMsg == WM_ENTERSIZEMOVE) _glfwInputLiveResize(window, true);
            SetTimer(hWnd, LIVE_RESIZE_TIMER_ID, USER_TIMER_MINIMUM, NULL);
            if (window->cursorMode == GLFW_CURSOR_DISABLED) update_clip_rect(NULL);
            break;
        case WM_EXITSIZEMOVE:
        case WM_EXITMENULOOP:
            if (window->win32.frameAction) break;
            window->win32.in_size_move = false;
            KillTimer(hWnd, LIVE_RESIZE_TIMER_ID);
            if (uMsg == WM_EXITSIZEMOVE) _glfwInputLiveResize(window, false);
            if (window->cursorMode == GLFW_CURSOR_DISABLED) update_clip_rect(window);
            break;
        case WM_TIMER:
            if (wParam == LIVE_RESIZE_TIMER_ID) {
                run_tick_from_modal_loop();
                return 0;
            }
            break;
        case WM_SIZE: {
            const int width = LOWORD(lParam), height = HIWORD(lParam);
            const bool iconified = wParam == SIZE_MINIMIZED;
            const bool maximized = wParam == SIZE_MAXIMIZED || (window->win32.maximized && wParam != SIZE_RESTORED);
            if (_glfw.win32.disabledCursorWindow == window) update_clip_rect(window);
            if (window->win32.iconified != iconified) {
                window->win32.iconified = iconified;
                _glfwInputWindowIconify(window, iconified);
            }
            if (window->win32.maximized != maximized) {
                window->win32.maximized = maximized;
                _glfwInputWindowMaximize(window, maximized);
            }
            if (!iconified) size_changed(window, width, height);
            if (window->win32.in_size_move) run_tick_from_modal_loop();
            return 0;
        }
        case WM_MOVE: {
            if (_glfw.win32.disabledCursorWindow == window) update_clip_rect(window);
            _glfwInputWindowPos(window, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        }
        case WM_SIZING:
            if (window->numer == GLFW_DONT_CARE || window->denom == GLFW_DONT_CARE) break;
            {
                RECT *area = (RECT *)lParam;
                int xoff, yoff;
                full_window_size(window_style(window), window_ex_style(window), 0, 0, &xoff, &yoff, window_dpi(window));
                const float ratio = (float)window->numer / (float)window->denom;
                if (wParam == WMSZ_LEFT || wParam == WMSZ_BOTTOMLEFT || wParam == WMSZ_RIGHT || wParam == WMSZ_BOTTOMRIGHT)
                    area->bottom = area->top + yoff + (int)((area->right - area->left - xoff) / ratio);
                else if (wParam == WMSZ_TOPLEFT || wParam == WMSZ_TOPRIGHT)
                    area->top = area->bottom - yoff - (int)((area->right - area->left - xoff) / ratio);
                else if (wParam == WMSZ_TOP || wParam == WMSZ_BOTTOM)
                    area->right = area->left + xoff + (int)((area->bottom - area->top - yoff) * ratio);
            }
            return TRUE;
        case WM_GETMINMAXINFO: {
            MINMAXINFO *mmi = (MINMAXINFO *)lParam;
            if (window->monitor) break;
            int xoff, yoff;
            full_window_size(window_style(window), window_ex_style(window), 0, 0, &xoff, &yoff, window_dpi(window));
            if (window->minwidth != GLFW_DONT_CARE && window->minheight != GLFW_DONT_CARE) {
                mmi->ptMinTrackSize.x = window->minwidth + xoff;
                mmi->ptMinTrackSize.y = window->minheight + yoff;
            }
            if (window->maxwidth != GLFW_DONT_CARE && window->maxheight != GLFW_DONT_CARE) {
                mmi->ptMaxTrackSize.x = window->maxwidth + xoff;
                mmi->ptMaxTrackSize.y = window->maxheight + yoff;
            }
            return 0;
        }
        case WM_PAINT:
            _glfwInputWindowDamage(window);
            ValidateRect(hWnd, NULL);
            return 0;
        case WM_ERASEBKGND: return TRUE;
        case WM_NCACTIVATE:
        case WM_NCPAINT:
            // Undecorated windows must not show a frame when activated
            if (!window->decorated) return TRUE;
            break;
        case WM_DPICHANGED: {
            const float xscale = HIWORD(wParam) / (float)USER_DEFAULT_SCREEN_DPI;
            const float yscale = LOWORD(wParam) / (float)USER_DEFAULT_SCREEN_DPI;
            // Resize to the rectangle Windows suggests, which keeps the size in
            // logical units, unless the window is full screen
            if (!window->monitor && !window->win32.fullscreen.active && window->win32.scaleToMonitor) {
                RECT *suggested = (RECT *)lParam;
                SetWindowPos(
                    hWnd, HWND_TOP, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top,
                    SWP_NOACTIVATE | SWP_NOZORDER);
            }
            _glfwInputWindowContentScale(window, xscale, yscale);
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                update_cursor_image(window);
                return TRUE;
            }
            break;
        case WM_SETTINGCHANGE:
            if (lParam && wcscmp((const WCHAR *)lParam, L"ImmersiveColorSet") == 0) apply_dark_titlebar(window);
            break;
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

bool
_glfwRegisterWindowClassWin32(void) {
    WNDCLASSEXW wc = {
        .cbSize = sizeof(wc),
        .style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC,
        .lpfnWndProc = window_proc,
        .hInstance = _glfw.win32.instance,
        .hCursor = LoadCursorW(NULL, IDC_ARROW),
        .lpszClassName = _GLFW_WNDCLASSNAME,
    };
    // The executable's icon, when it has one
    wc.hIcon = LoadImageW(GetModuleHandleW(NULL), L"GLFW_ICON", IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    if (!wc.hIcon) wc.hIcon = LoadImageW(NULL, IDI_APPLICATION, IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    _glfw.win32.mainWindowClass = RegisterClassExW(&wc);
    if (!_glfw.win32.mainWindowClass) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to register window class");
        return false;
    }
    return true;
}

void
_glfwUnregisterWindowClassWin32(void) {
    if (_glfw.win32.mainWindowClass) UnregisterClassW(_GLFW_WNDCLASSNAME, _glfw.win32.instance);
    _glfw.win32.mainWindowClass = 0;
}

static bool
create_native_window(_GLFWwindow *window, const _GLFWwndconfig *wndconfig, const _GLFWfbconfig *fbconfig) {
    DWORD style = window_style(window), ex_style = window_ex_style(window);
    int xpos = CW_USEDEFAULT, ypos = CW_USEDEFAULT, full_width, full_height;
    window->win32.scaleToMonitor = wndconfig->scaleToMonitor;
    window->win32.transparent = fbconfig->transparent;
    // The DPI of the monitor the window will open on: the primary one
    HMONITOR mh = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    UINT dpi = USER_DEFAULT_SCREEN_DPI, ydpi;
    GetDpiForMonitor(mh, MDT_EFFECTIVE_DPI, &dpi, &ydpi);
    if (window->monitor) {
        MONITORINFO mi = {.cbSize = sizeof(mi)};
        GetMonitorInfoW(window->monitor->win32.handle, &mi);
        xpos = mi.rcMonitor.left;
        ypos = mi.rcMonitor.top;
        full_width = mi.rcMonitor.right - mi.rcMonitor.left;
        full_height = mi.rcMonitor.bottom - mi.rcMonitor.top;
    } else {
        int w = wndconfig->width, h = wndconfig->height;
        if (wndconfig->scaleToMonitor) {
            w = MulDiv(w, (int)dpi, USER_DEFAULT_SCREEN_DPI);
            h = MulDiv(h, (int)dpi, USER_DEFAULT_SCREEN_DPI);
        }
        full_window_size(style, ex_style, w, h, &full_width, &full_height, dpi);
        if (wndconfig->maximized) style |= WS_MAXIMIZE;
    }
    WCHAR *title = _glfwCreateWideStringFromUTF8Win32(wndconfig->title ? wndconfig->title : "");
    if (!title) return false;
    window->win32.handle = CreateWindowExW(
        ex_style, _GLFW_WNDCLASSNAME, title, style, xpos, ypos, full_width, full_height, NULL, NULL, _glfw.win32.instance, NULL);
    free(title);
    if (!window->win32.handle) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to create window");
        return false;
    }
    SetPropW(window->win32.handle, L"GLFW", window);
    apply_dark_titlebar(window);
    // The size asked for is of the content, at the DPI the window really has
    if (!window->monitor) {
        UINT real_dpi = GetDpiForWindow(window->win32.handle);
        if (real_dpi && real_dpi != dpi) {
            int w = wndconfig->width, h = wndconfig->height;
            if (wndconfig->scaleToMonitor) {
                w = MulDiv(w, (int)real_dpi, USER_DEFAULT_SCREEN_DPI);
                h = MulDiv(h, (int)real_dpi, USER_DEFAULT_SCREEN_DPI);
            }
            full_window_size(style, ex_style, w, h, &full_width, &full_height, real_dpi);
            SetWindowPos(window->win32.handle, NULL, 0, 0, full_width, full_height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    RECT rect;
    GetClientRect(window->win32.handle, &rect);
    window->win32.width = rect.right;
    window->win32.height = rect.bottom;
    // Files dropped from Explorer
    DragAcceptFiles(window->win32.handle, TRUE);
    return true;
}

//////////////////////////////////////////////////////////////////////////
//////                       GLFW platform API                      //////
//////////////////////////////////////////////////////////////////////////

int
_glfwPlatformCreateWindow(
    _GLFWwindow *window, const _GLFWwndconfig *wndconfig, const _GLFWctxconfig *ctxconfig, const _GLFWfbconfig *fbconfig,
    const GLFWLayerShellConfig *lsc UNUSED) {
    if (!create_native_window(window, wndconfig, fbconfig)) return false;
    if (ctxconfig->client != GLFW_NO_API) {
        if (ctxconfig->source != GLFW_NATIVE_CONTEXT_API) {
            _glfwInputError(GLFW_API_UNAVAILABLE, "Win32: Only WGL contexts are supported");
            return false;
        }
        if (!_glfwInitWGL()) return false;
        if (!_glfwCreateContextWGL(window, ctxconfig, fbconfig)) return false;
    }
    if (window->monitor) {
        _glfwPlatformShowWindow(window, false);
        _glfwPlatformFocusWindow(window);
        _glfwInputMonitorWindow(window->monitor, window);
    }
    return true;
}

void
_glfwPlatformDestroyWindow(_GLFWwindow *window) {
    if (window->monitor) _glfwInputMonitorWindow(window->monitor, NULL);
    if (window->context.destroy) window->context.destroy(window);
    if (_glfw.win32.disabledCursorWindow == window) {
        _glfw.win32.disabledCursorWindow = NULL;
        update_clip_rect(NULL);
    }
    if (window->win32.handle) {
        RemovePropW(window->win32.handle, L"GLFW");
        DestroyWindow(window->win32.handle);
        window->win32.handle = NULL;
    }
    if (window->win32.bigIcon) DestroyIcon(window->win32.bigIcon);
    if (window->win32.smallIcon) DestroyIcon(window->win32.smallIcon);
}

void
_glfwPlatformSetWindowTitle(_GLFWwindow *window, const char *title) {
    WCHAR *wide = _glfwCreateWideStringFromUTF8Win32(title);
    if (!wide) return;
    SetWindowTextW(window->win32.handle, wide);
    free(wide);
}

static HICON
create_icon(const GLFWimage *image, int xhot, int yhot, bool icon) {
    BITMAPV5HEADER bi = {
        .bV5Size = sizeof(bi), .bV5Width = image->width, .bV5Height = -image->height, .bV5Planes = 1, .bV5BitCount = 32, .bV5Compression = BI_BITFIELDS,
        .bV5RedMask = 0x00ff0000, .bV5GreenMask = 0x0000ff00, .bV5BlueMask = 0x000000ff, .bV5AlphaMask = 0xff000000};
    unsigned char *target = NULL;
    HDC dc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, (void **)&target, NULL, 0);
    ReleaseDC(NULL, dc);
    if (!color) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to create RGBA bitmap");
        return NULL;
    }
    HBITMAP mask = CreateBitmap(image->width, image->height, 1, 1, NULL);
    if (!mask) {
        DeleteObject(color);
        return NULL;
    }
    const unsigned char *source = image->pixels;
    for (int i = 0; i < image->width * image->height; i++) {
        // RGBA to BGRA
        target[0] = source[2];
        target[1] = source[1];
        target[2] = source[0];
        target[3] = source[3];
        target += 4;
        source += 4;
    }
    ICONINFO ii = {.fIcon = icon, .xHotspot = (DWORD)xhot, .yHotspot = (DWORD)yhot, .hbmMask = mask, .hbmColor = color};
    HICON handle = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    if (!handle) _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, icon ? "Win32: Failed to create icon" : "Win32: Failed to create cursor");
    return handle;
}

static const GLFWimage *
closest_image(int count, const GLFWimage *images, int width, int height) {
    const GLFWimage *closest = NULL;
    int least = INT_MAX;
    for (int i = 0; i < count; i++) {
        const int diff = abs(images[i].width * images[i].height - width * height);
        if (diff < least) {
            closest = images + i;
            least = diff;
        }
    }
    return closest;
}

void
_glfwPlatformSetWindowIcon(_GLFWwindow *window, int count, const GLFWimage *images) {
    HICON big_icon = NULL, small_icon = NULL;
    if (count) {
        const UINT dpi = window_dpi(window);
        big_icon = create_icon(closest_image(count, images, GetSystemMetricsForDpi(SM_CXICON, dpi), GetSystemMetricsForDpi(SM_CYICON, dpi)), 0, 0, true);
        small_icon = create_icon(closest_image(count, images, GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi)), 0, 0, true);
    } else {
        big_icon = (HICON)GetClassLongPtrW(window->win32.handle, GCLP_HICON);
        small_icon = (HICON)GetClassLongPtrW(window->win32.handle, GCLP_HICONSM);
    }
    SendMessageW(window->win32.handle, WM_SETICON, ICON_BIG, (LPARAM)big_icon);
    SendMessageW(window->win32.handle, WM_SETICON, ICON_SMALL, (LPARAM)small_icon);
    if (window->win32.bigIcon) DestroyIcon(window->win32.bigIcon);
    if (window->win32.smallIcon) DestroyIcon(window->win32.smallIcon);
    if (count) {
        window->win32.bigIcon = big_icon;
        window->win32.smallIcon = small_icon;
    } else window->win32.bigIcon = window->win32.smallIcon = NULL;
}

bool
_glfwPlatformSetLayerShellConfig(_GLFWwindow *window UNUSED, const GLFWLayerShellConfig *value UNUSED) {
    return false;
}

const GLFWLayerShellConfig *
_glfwPlatformGetLayerShellConfig(_GLFWwindow *window UNUSED) {
    static const GLFWLayerShellConfig none = {0};
    return &none;
}

GLFWAPI bool
glfwIsLayerShellSupported(void) {
    return false;
}

void
_glfwPlatformGetWindowPos(_GLFWwindow *window, int *xpos, int *ypos) {
    POINT pos = {0, 0};
    ClientToScreen(window->win32.handle, &pos);
    if (xpos) *xpos = pos.x;
    if (ypos) *ypos = pos.y;
}

void
_glfwPlatformSetWindowPos(_GLFWwindow *window, int xpos, int ypos) {
    RECT rect = {xpos, ypos, xpos, ypos};
    AdjustWindowRectExForDpi(&rect, window_style(window), FALSE, window_ex_style(window), window_dpi(window));
    SetWindowPos(window->win32.handle, NULL, rect.left, rect.top, 0, 0, SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSIZE);
}

void
_glfwPlatformGetWindowSize(_GLFWwindow *window, int *width, int *height) {
    RECT area;
    GetClientRect(window->win32.handle, &area);
    if (width) *width = area.right;
    if (height) *height = area.bottom;
}

void
_glfwPlatformSetWindowSize(_GLFWwindow *window, int width, int height) {
    if (window->monitor) return;
    RECT rect = {0, 0, width, height};
    AdjustWindowRectExForDpi(&rect, window_style(window), FALSE, window_ex_style(window), window_dpi(window));
    SetWindowPos(
        window->win32.handle, HWND_TOP, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOMOVE | SWP_NOZORDER);
}

void
_glfwPlatformSetWindowSizeLimits(_GLFWwindow *window, int minwidth UNUSED, int minheight UNUSED, int maxwidth UNUSED, int maxheight UNUSED) {
    RECT area;
    GetWindowRect(window->win32.handle, &area);
    MoveWindow(window->win32.handle, area.left, area.top, area.right - area.left, area.bottom - area.top, TRUE);
}

void
_glfwPlatformSetWindowAspectRatio(_GLFWwindow *window, int numer, int denom) {
    if (numer == GLFW_DONT_CARE || denom == GLFW_DONT_CARE) return;
    RECT area;
    GetWindowRect(window->win32.handle, &area);
    int xoff, yoff;
    full_window_size(window_style(window), window_ex_style(window), 0, 0, &xoff, &yoff, window_dpi(window));
    area.bottom = area.top + yoff + (int)((area.right - area.left - xoff) * (float)denom / (float)numer);
    MoveWindow(window->win32.handle, area.left, area.top, area.right - area.left, area.bottom - area.top, TRUE);
}

void
_glfwPlatformSetWindowSizeIncrements(_GLFWwindow *window UNUSED, int widthincr UNUSED, int heightincr UNUSED) {
    // Windows has no notion of size increments
}

void
_glfwPlatformGetFramebufferSize(_GLFWwindow *window, int *width, int *height) {
    _glfwPlatformGetWindowSize(window, width, height);
}

void
_glfwPlatformGetWindowFrameSize(_GLFWwindow *window, int *left, int *top, int *right, int *bottom) {
    int width, height;
    _glfwPlatformGetWindowSize(window, &width, &height);
    RECT rect = {0, 0, width, height};
    AdjustWindowRectExForDpi(&rect, window_style(window), FALSE, window_ex_style(window), window_dpi(window));
    if (left) *left = -rect.left;
    if (top) *top = -rect.top;
    if (right) *right = rect.right - width;
    if (bottom) *bottom = rect.bottom - height;
}

void
_glfwPlatformGetWindowContentScale(_GLFWwindow *window, float *xscale, float *yscale) {
    const float s = window_dpi(window) / (float)USER_DEFAULT_SCREEN_DPI;
    if (xscale) *xscale = s;
    if (yscale) *yscale = s;
}

_GLFWmonitor *
_glfwPlatformGetWindowCurrentMonitor(_GLFWwindow *window) {
    HMONITOR h = MonitorFromWindow(window->win32.handle, MONITOR_DEFAULTTONEAREST);
    for (int i = 0; i < _glfw.monitorCount; i++)
        if (_glfw.monitors[i]->win32.handle == h) return _glfw.monitors[i];
    return NULL;
}

void
_glfwPlatformGetWindowDisplayInfo(_GLFWwindow *window, GLFWdisplayinfo *info) {
    info->color = GLFW_DISPLAY_COLOR_RGB;
    info->scale = window_dpi(window) / (float)USER_DEFAULT_SCREEN_DPI;
    _GLFWmonitor *m = _glfwPlatformGetWindowCurrentMonitor(window);
    if (!m) return;
    DEVMODEW dm = {.dmSize = sizeof(dm)};
    if (EnumDisplaySettingsW(m->win32.adapterName, ENUM_CURRENT_SETTINGS, &dm)) {
        if (dm.dmBitsPerPel >= 24) info->bits = info->red_bits = info->green_bits = info->blue_bits = (int)(dm.dmBitsPerPel >= 32 ? 8 : dm.dmBitsPerPel / 3);
        // Windows reports 1 for "the hardware's default" rather than a rate
        if (dm.dmDisplayFrequency > 1) info->period_us = 1000000u / dm.dmDisplayFrequency;
        if (m->widthMM > 0 && !m->physicalSizeAssumed) info->ppi = dm.dmPelsWidth * 25.4f / m->widthMM;
    }
}

monotonic_t
_glfwPlatformGetDoubleClickInterval(_GLFWwindow *window UNUSED) {
    return ms_to_monotonic_t((long long)GetDoubleClickTime());
}

unsigned
_glfwPlatformGetPointerInputClasses(void) {
    return 0;
}

void
_glfwPlatformGetKeyboardRepeatDelay(monotonic_t *delay, monotonic_t *interval) {
    // SPI_GETKEYBOARDDELAY is 0 to 3: 250ms to 1s. SPI_GETKEYBOARDSPEED is 0 to
    // 31: about 2.5 to 30 repeats a second.
    int d = 1;
    DWORD s = 31;
    SystemParametersInfoW(SPI_GETKEYBOARDDELAY, 0, &d, 0);
    SystemParametersInfoW(SPI_GETKEYBOARDSPEED, 0, &s, 0);
    if (delay) *delay = ms_to_monotonic_t(250ll * (d + 1));
    if (interval) *interval = ms_to_monotonic_t((long long)(1000.0 / (2.5 + s * (27.5 / 31.0))));
}

void
_glfwPlatformIconifyWindow(_GLFWwindow *window) {
    ShowWindow(window->win32.handle, SW_MINIMIZE);
}

void
_glfwPlatformRestoreWindow(_GLFWwindow *window) {
    ShowWindow(window->win32.handle, SW_RESTORE);
}

void
_glfwPlatformMaximizeWindow(_GLFWwindow *window) {
    if (IsWindowVisible(window->win32.handle)) ShowWindow(window->win32.handle, SW_MAXIMIZE);
    else SetWindowLongW(window->win32.handle, GWL_STYLE, GetWindowLongW(window->win32.handle, GWL_STYLE) | WS_MAXIMIZE);
}

void
_glfwPlatformShowWindow(_GLFWwindow *window, bool move_to_active_screen UNUSED) {
    ShowWindow(window->win32.handle, window->focusOnShow ? SW_SHOW : SW_SHOWNA);
}

void
_glfwPlatformHideWindow(_GLFWwindow *window) {
    ShowWindow(window->win32.handle, SW_HIDE);
}

void
_glfwPlatformRequestWindowAttention(_GLFWwindow *window) {
    FLASHWINFO fi = {.cbSize = sizeof(fi), .hwnd = window->win32.handle, .dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG};
    FlashWindowEx(&fi);
}

int
_glfwPlatformWindowBell(_GLFWwindow *window UNUSED) {
    return MessageBeep(MB_OK) ? true : false;
}

unsigned
_glfwPlatformSupportedGestures(void) {
    return 0;
}

void
_glfwPlatformFocusWindow(_GLFWwindow *window) {
    BringWindowToTop(window->win32.handle);
    SetForegroundWindow(window->win32.handle);
    SetFocus(window->win32.handle);
}

void
_glfwPlatformSetWindowMonitor(_GLFWwindow *window, _GLFWmonitor *monitor, int xpos, int ypos, int width, int height, int refreshRate UNUSED) {
    // Full screen is borderless on the monitor, without a change of video mode
    if (window->monitor == monitor) {
        if (!monitor) {
            RECT rect = {xpos, ypos, xpos + width, ypos + height};
            AdjustWindowRectExForDpi(&rect, window_style(window), FALSE, window_ex_style(window), window_dpi(window));
            SetWindowPos(
                window->win32.handle, HWND_TOP, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                SWP_NOCOPYBITS | SWP_NOACTIVATE | SWP_NOZORDER);
        }
        return;
    }
    if (window->monitor) _glfwInputMonitorWindow(window->monitor, NULL);
    _glfwInputWindowMonitor(window, monitor);
    update_window_styles(window);
    if (window->monitor) {
        MONITORINFO mi = {.cbSize = sizeof(mi)};
        GetMonitorInfoW(window->monitor->win32.handle, &mi);
        SetWindowPos(
            window->win32.handle, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_FRAMECHANGED);
        _glfwInputMonitorWindow(window->monitor, window);
    } else {
        RECT rect = {xpos, ypos, xpos + width, ypos + height};
        AdjustWindowRectExForDpi(&rect, window_style(window), FALSE, window_ex_style(window), window_dpi(window));
        SetWindowPos(
            window->win32.handle, window->floating ? HWND_TOPMOST : HWND_NOTOPMOST, rect.left, rect.top, rect.right - rect.left,
            rect.bottom - rect.top, SWP_NOCOPYBITS | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
}

bool
_glfwPlatformIsFullscreen(_GLFWwindow *window, unsigned int flags UNUSED) {
    return window->win32.fullscreen.active;
}

bool
_glfwPlatformToggleFullscreen(_GLFWwindow *window, unsigned int flags UNUSED) {
    HWND h = window->win32.handle;
    if (!window->win32.fullscreen.active) {
        window->win32.fullscreen.style = GetWindowLongW(h, GWL_STYLE);
        window->win32.fullscreen.ex_style = GetWindowLongW(h, GWL_EXSTYLE);
        window->win32.fullscreen.maximized = IsZoomed(h);
        GetWindowRect(h, &window->win32.fullscreen.rect);
        MONITORINFO mi = {.cbSize = sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
        window->win32.fullscreen.active = true;
        SetWindowLongW(h, GWL_STYLE, (window->win32.fullscreen.style & ~(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZE)) | WS_POPUP);
        SetWindowPos(
            h, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
            SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        return true;
    }
    window->win32.fullscreen.active = false;
    SetWindowLongW(h, GWL_STYLE, window->win32.fullscreen.style);
    SetWindowLongW(h, GWL_EXSTYLE, window->win32.fullscreen.ex_style);
    const RECT *r = &window->win32.fullscreen.rect;
    SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    if (window->win32.fullscreen.maximized) ShowWindow(h, SW_MAXIMIZE);
    return false;
}

int
_glfwPlatformWindowFocused(_GLFWwindow *window) {
    return window->win32.handle == GetActiveWindow();
}

int
_glfwPlatformWindowOccluded(_GLFWwindow *window UNUSED) {
    return false;
}

int
_glfwPlatformWindowIconified(_GLFWwindow *window) {
    return IsIconic(window->win32.handle);
}

int
_glfwPlatformWindowVisible(_GLFWwindow *window) {
    return IsWindowVisible(window->win32.handle);
}

int
_glfwPlatformWindowMaximized(_GLFWwindow *window) {
    return IsZoomed(window->win32.handle);
}

int
_glfwPlatformWindowHovered(_GLFWwindow *window) {
    return cursor_in_content_area(window);
}

int
_glfwPlatformFramebufferTransparent(_GLFWwindow *window UNUSED) {
    // The framebuffer's alpha is not composited with the desktop yet
    return false;
}

void
_glfwPlatformSetWindowResizable(_GLFWwindow *window, bool enabled UNUSED) {
    update_window_styles(window);
}

void
_glfwPlatformSetWindowDecorated(_GLFWwindow *window, bool enabled UNUSED) {
    update_window_styles(window);
}

void
_glfwPlatformSetWindowFloating(_GLFWwindow *window, bool enabled) {
    const HWND after = enabled ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(window->win32.handle, after, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
}

void
_glfwPlatformSetWindowMousePassthrough(_GLFWwindow *window, bool enabled) {
    LONG ex = GetWindowLongW(window->win32.handle, GWL_EXSTYLE);
    if (enabled) ex |= WS_EX_TRANSPARENT | WS_EX_LAYERED;
    else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongW(window->win32.handle, GWL_EXSTYLE, ex);
    if (enabled) {
        BYTE alpha = 255;
        DWORD flags = 0;
        GetLayeredWindowAttributes(window->win32.handle, NULL, &alpha, &flags);
        SetLayeredWindowAttributes(window->win32.handle, 0, alpha, LWA_ALPHA);
    }
}

float
_glfwPlatformGetWindowOpacity(_GLFWwindow *window) {
    BYTE alpha;
    DWORD flags;
    if ((GetWindowLongW(window->win32.handle, GWL_EXSTYLE) & WS_EX_LAYERED) && GetLayeredWindowAttributes(window->win32.handle, NULL, &alpha, &flags)) {
        if (flags & LWA_ALPHA) return alpha / 255.f;
    }
    return 1.f;
}

void
_glfwPlatformSetWindowOpacity(_GLFWwindow *window, float opacity) {
    LONG ex = GetWindowLongW(window->win32.handle, GWL_EXSTYLE);
    if (opacity < 1.f || (ex & WS_EX_TRANSPARENT)) {
        const BYTE alpha = (BYTE)(255 * opacity);
        SetWindowLongW(window->win32.handle, GWL_EXSTYLE, ex | WS_EX_LAYERED);
        SetLayeredWindowAttributes(window->win32.handle, 0, alpha, LWA_ALPHA);
    } else SetWindowLongW(window->win32.handle, GWL_EXSTYLE, ex & ~WS_EX_LAYERED);
}

int
_glfwPlatformSetWindowBlur(_GLFWwindow *window UNUSED, int value UNUSED) {
    return 0;
}

float
_glfwPlatformGetWindowHDRHeadroom(_GLFWwindow *window UNUSED) {
    return 1.f;
}

bool
_glfwPlatformGetWindowHDRDefault(_GLFWwindow *window UNUSED) {
    return false;
}

bool
_glfwPlatformIsWindowOutputDeep(_GLFWwindow *window UNUSED) {
    return false;
}

void
_glfwPlatformSetWindowHDRActive(_GLFWwindow *window UNUSED, bool active UNUSED) {}

float
_glfwPlatformSetWindowHDRRange(_GLFWwindow *window UNUSED, float peak UNUSED) {
    return 1.f;
}

bool
_glfwPlatformSetWindowHDRPrimaries(_GLFWwindow *window UNUSED, GLFWcolorprimaries primaries UNUSED) {
    return false;
}

bool
_glfwPlatformGetWindowPreferredColorDescription(_GLFWwindow *window UNUSED, GLFWcolordescription *desc UNUSED) {
    return false;
}

bool
_glfwPlatformSetWindowColorDescription(_GLFWwindow *window UNUSED, const GLFWcolordescription *desc, GLFWcolorintent intent UNUSED) {
    return desc == NULL;
}

bool
_glfwPlatformGrabKeyboard(bool grab UNUSED) {
    return false;
}

void
_glfwPlatformChangeCursorTheme(void) {}

void
_glfwPlatformTitlebarSettingsChanged(void) {}

void
_glfwPlatformSetRawMouseMotion(_GLFWwindow *window UNUSED, bool enabled UNUSED) {}

bool
_glfwPlatformRawMouseMotionSupported(void) {
    return false;
}

// Cursors {{{
void
_glfwPlatformGetCursorPos(_GLFWwindow *window, double *xpos, double *ypos) {
    POINT pos;
    if (GetCursorPos(&pos)) {
        ScreenToClient(window->win32.handle, &pos);
        if (xpos) *xpos = pos.x;
        if (ypos) *ypos = pos.y;
    }
}

void
_glfwPlatformSetCursorPos(_GLFWwindow *window, double xpos, double ypos) {
    POINT pos = {(int)xpos, (int)ypos};
    window->win32.lastCursorPosX = pos.x;
    window->win32.lastCursorPosY = pos.y;
    ClientToScreen(window->win32.handle, &pos);
    SetCursorPos(pos.x, pos.y);
}

void
_glfwPlatformSetCursorMode(_GLFWwindow *window, int mode) {
    if (mode == GLFW_CURSOR_DISABLED) {
        if (_glfwPlatformWindowFocused(window)) {
            _glfw.win32.disabledCursorWindow = window;
            _glfwPlatformGetCursorPos(window, &_glfw.win32.restoreCursorPosX, &_glfw.win32.restoreCursorPosY);
            _glfwCenterCursorInContentArea(window);
            update_clip_rect(window);
        }
    } else if (_glfw.win32.disabledCursorWindow == window) {
        _glfw.win32.disabledCursorWindow = NULL;
        update_clip_rect(NULL);
        _glfwPlatformSetCursorPos(window, _glfw.win32.restoreCursorPosX, _glfw.win32.restoreCursorPosY);
    }
    if (cursor_in_content_area(window)) update_cursor_image(window);
}

int
_glfwPlatformCreateCursor(_GLFWcursor *cursor, const GLFWimage *image, int xhot, int yhot, int count, float scale) {
    // The image made for the scale of the primary monitor, or the first one
    const GLFWimage *best = image;
    if (count > 1) {
        float s = 1;
        _glfwGetMonitorContentScaleWin32(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), &s, NULL);
        best = closest_image(count, image, (int)(image->width * s / (scale > 0 ? scale : 1)), (int)(image->height * s / (scale > 0 ? scale : 1)));
        xhot = (int)(xhot * best->width / (float)image->width);
        yhot = (int)(yhot * best->height / (float)image->height);
    }
    cursor->win32.handle = (HCURSOR)create_icon(best, xhot, yhot, false);
    cursor->win32.owned = true;
    return cursor->win32.handle != NULL;
}

int
_glfwPlatformCreateStandardCursor(_GLFWcursor *cursor, GLFWCursorShape shape) {
    LPCWSTR id;
    switch (shape) {
        case GLFW_TEXT_CURSOR:
        case GLFW_VERTICAL_TEXT_CURSOR: id = IDC_IBEAM; break;
        case GLFW_POINTER_CURSOR:
        case GLFW_GRAB_CURSOR:
        case GLFW_GRABBING_CURSOR: id = IDC_HAND; break;
        case GLFW_HELP_CURSOR: id = IDC_HELP; break;
        case GLFW_WAIT_CURSOR: id = IDC_WAIT; break;
        case GLFW_PROGRESS_CURSOR: id = IDC_APPSTARTING; break;
        case GLFW_CROSSHAIR_CURSOR:
        case GLFW_CELL_CURSOR: id = IDC_CROSS; break;
        case GLFW_MOVE_CURSOR: id = IDC_SIZEALL; break;
        case GLFW_E_RESIZE_CURSOR:
        case GLFW_W_RESIZE_CURSOR:
        case GLFW_EW_RESIZE_CURSOR: id = IDC_SIZEWE; break;
        case GLFW_N_RESIZE_CURSOR:
        case GLFW_S_RESIZE_CURSOR:
        case GLFW_NS_RESIZE_CURSOR: id = IDC_SIZENS; break;
        case GLFW_NE_RESIZE_CURSOR:
        case GLFW_SW_RESIZE_CURSOR:
        case GLFW_NESW_RESIZE_CURSOR: id = IDC_SIZENESW; break;
        case GLFW_NW_RESIZE_CURSOR:
        case GLFW_SE_RESIZE_CURSOR:
        case GLFW_NWSE_RESIZE_CURSOR: id = IDC_SIZENWSE; break;
        case GLFW_NOT_ALLOWED_CURSOR:
        case GLFW_NO_DROP_CURSOR: id = IDC_NO; break;
        default: id = IDC_ARROW; break;
    }
    cursor->win32.handle = LoadImageW(NULL, id, IMAGE_CURSOR, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
    cursor->win32.owned = false;
    if (!cursor->win32.handle) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to create standard cursor");
        return false;
    }
    return true;
}

void
_glfwPlatformDestroyCursor(_GLFWcursor *cursor) {
    if (cursor->win32.handle && cursor->win32.owned) DestroyIcon((HICON)cursor->win32.handle);
    cursor->win32.handle = NULL;
}

void
_glfwPlatformSetCursor(_GLFWwindow *window, _GLFWcursor *cursor UNUSED) {
    if (cursor_in_content_area(window)) update_cursor_image(window);
}
// }}}

// Keys {{{
const char *
_glfwPlatformGetNativeKeyName(int native_key) {
    static char *name = NULL;  // returned to the caller, valid until the next call
    UINT scancode = MapVirtualKeyW((UINT)native_key, MAPVK_VK_TO_VSC_EX);
    WCHAR buf[64];  // GetKeyNameTextW() truncates to the buffer; key names are short
    LONG lparam = (LONG)(((scancode & 0xff) << 16) | ((scancode & 0xe000) ? (1 << 24) : 0));
    int n = GetKeyNameTextW(lparam, buf, (int)arraysz(buf));
    if (n <= 0) return NULL;
    free(name);
    name = _glfwCreateUTF8FromWideStringWin32(buf);
    return name;
}

int
_glfwPlatformGetNativeKeyForKey(uint32_t key) {
    if (GLFW_FKEY_FIRST <= key && key <= GLFW_FKEY_LAST) {
        for (UINT sc = 0; sc < arraysz(_glfw.win32.keycodes); sc++) {
            if (_glfw.win32.keycodes[sc] == key) {
                UINT vk = MapVirtualKeyW(sc & 0x100 ? (0xe000 | (sc & 0xff)) : sc, MAPVK_VSC_TO_VK_EX);
                if (vk) return (int)vk;
            }
        }
        return 0;
    }
    // A character: the virtual key that types it in the current layout
    if (key > 0xffff) return 0;
    SHORT r = VkKeyScanExW((WCHAR)key, GetKeyboardLayout(0));
    return r == -1 ? 0 : (r & 0xff);
}
// }}}

// Clipboard {{{
static bool
open_clipboard(void) {
    // Another program may hold the clipboard for a moment
    for (int tries = 0; tries < 20; tries++) {
        if (OpenClipboard(_glfw.win32.helperWindowHandle)) return true;
        Sleep(5);
    }
    _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to open the clipboard");
    return false;
}

static bool
is_text_mime(const char *mime) {
    return strcmp(mime, "text/plain") == 0 || strncmp(mime, "text/plain;", 11) == 0;
}

static UINT
format_for_mime(const char *mime) {
    if (is_text_mime(mime)) return CF_UNICODETEXT;
    if (strcmp(mime, "image/png") == 0) return RegisterClipboardFormatW(L"PNG");
    WCHAR *w = _glfwCreateWideStringFromUTF8Win32(mime);
    if (!w) return 0;
    UINT f = RegisterClipboardFormatW(w);
    free(w);
    return f;
}

typedef struct {
    char *data;
    size_t sz, cap;
} Buffer;

static bool
buffer_append(Buffer *b, const char *data, size_t sz) {
    if (b->sz + sz > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->sz + sz) {
            if (cap > SIZE_MAX / 2) return false;
            cap *= 2;
        }
        char *n = realloc(b->data, cap);
        if (!n) return false;
        b->data = n;
        b->cap = cap;
    }
    memcpy(b->data + b->sz, data, sz);
    b->sz += sz;
    return true;
}

static bool
clipboard_data(const _GLFWClipboardData *cd, const char *mime, Buffer *out) {
    GLFWDataChunk chunk = cd->get_data(mime, NULL, cd->ctype);
    void *iter = chunk.iter;
    if (!iter) return true;
    bool ok = true;
    while (true) {
        chunk = cd->get_data(mime, iter, cd->ctype);
        if (!chunk.sz) break;
        if (ok) ok = buffer_append(out, chunk.data, chunk.sz);
        if (chunk.free) chunk.free((void *)chunk.free_data);
    }
    cd->get_data(NULL, iter, cd->ctype);
    return ok;
}

static HGLOBAL
global_copy(const void *data, size_t sz) {
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, sz ? sz : 1);
    if (!h) return NULL;
    void *p = GlobalLock(h);
    if (!p) {
        GlobalFree(h);
        return NULL;
    }
    if (sz) memcpy(p, data, sz);
    GlobalUnlock(h);
    return h;
}

static HGLOBAL
text_for_clipboard(const char *utf8, size_t sz) {
    // UTF-8 with LF line ends to UTF-16 with CRLF, NUL terminated
    if (sz > INT_MAX) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)sz, NULL, 0);
    size_t newlines = 0;
    for (size_t i = 0; i < sz; i++)
        if (utf8[i] == '\n' && (i == 0 || utf8[i - 1] != '\r')) newlines++;
    WCHAR *w = malloc(sizeof(WCHAR) * ((size_t)n + 1));
    WCHAR *out = malloc(sizeof(WCHAR) * ((size_t)n + newlines + 1));
    if (!w || !out) {
        free(w);
        free(out);
        return NULL;
    }
    if (n) MultiByteToWideChar(CP_UTF8, 0, utf8, (int)sz, w, n);
    size_t j = 0;
    for (int i = 0; i < n; i++) {
        if (w[i] == L'\n' && (i == 0 || w[i - 1] != L'\r')) out[j++] = L'\r';
        out[j++] = w[i];
    }
    out[j++] = 0;
    free(w);
    HGLOBAL h = global_copy(out, j * sizeof(WCHAR));
    free(out);
    return h;
}

void
_glfwPlatformSetClipboard(GLFWClipboardType t) {
    if (t != GLFW_CLIPBOARD) return;  // Windows has no primary selection
    if (!open_clipboard()) return;
    EmptyClipboard();
    const _GLFWClipboardData *cd = &_glfw.clipboard;
    for (size_t i = 0; i < cd->num_mime_types; i++) {
        const char *mime = cd->mime_types[i];
        UINT format = format_for_mime(mime);
        if (!format) continue;
        Buffer b = {0};
        if (!clipboard_data(cd, mime, &b)) {
            free(b.data);
            continue;
        }
        HGLOBAL h = format == CF_UNICODETEXT ? text_for_clipboard(b.data ? b.data : "", b.sz) : global_copy(b.data, b.sz);
        free(b.data);
        if (h && !SetClipboardData(format, h)) GlobalFree(h);
        // The data of a text type is the text whatever its MIME type says
        if (format == CF_UNICODETEXT) {
            for (size_t j = i + 1; j < cd->num_mime_types; j++)
                if (is_text_mime(cd->mime_types[j])) i = j;
        }
    }
    CloseClipboard();
}

static void
write_text_from_clipboard(GLFWclipboardwritedatafun write_data, void *object) {
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (!h) return;
    const WCHAR *w = GlobalLock(h);
    if (!w) return;
    // Up to the terminating NUL, which the global block may be larger than
    size_t max = GlobalSize(h) / sizeof(WCHAR), n = 0;
    while (n < max && w[n]) n++;
    WCHAR *copy = malloc(sizeof(WCHAR) * (n + 1));
    if (copy) {
        size_t j = 0;
        for (size_t i = 0; i < n; i++) {
            if (w[i] == L'\r' && i + 1 < n && w[i + 1] == L'\n') continue;  // CRLF to LF
            copy[j++] = w[i];
        }
        copy[j] = 0;
        char *u = _glfwCreateUTF8FromWideStringWin32(copy);
        free(copy);
        if (u) {
            write_data(object, u, strlen(u));
            free(u);
        }
    }
    GlobalUnlock(h);
}

void
_glfwPlatformGetClipboard(GLFWClipboardType clipboard_type, const char *mime_type, GLFWclipboardwritedatafun write_data, void *object) {
    if (clipboard_type != GLFW_CLIPBOARD) return;
    if (!open_clipboard()) return;
    if (mime_type == NULL) {
        // The MIME types available: text, PNG, and formats registered under a MIME type name
        bool text = false;
        UINT png = RegisterClipboardFormatW(L"PNG");
        for (UINT f = EnumClipboardFormats(0); f; f = EnumClipboardFormats(f)) {
            if (f == CF_UNICODETEXT || f == CF_TEXT || f == CF_OEMTEXT) {
                if (!text) write_data(object, "text/plain", strlen("text/plain"));
                text = true;
            } else if (f == png) write_data(object, "image/png", strlen("image/png"));
            else if (f >= 0xC000) {
                WCHAR name[256];  // registered format names are at most 255 characters
                int n = GetClipboardFormatNameW(f, name, (int)arraysz(name));
                if (n > 0 && wcschr(name, L'/') && !wcschr(name, L' ')) {
                    char *u = _glfwCreateUTF8FromWideStringWin32(name);
                    if (u) {
                        write_data(object, u, strlen(u));
                        free(u);
                    }
                }
            }
        }
    } else if (is_text_mime(mime_type)) {
        write_text_from_clipboard(write_data, object);
    } else {
        UINT format = format_for_mime(mime_type);
        HANDLE h = format ? GetClipboardData(format) : NULL;
        if (h) {
            const char *p = GlobalLock(h);
            if (p) {
                write_data(object, p, GlobalSize(h));
                GlobalUnlock(h);
            }
        }
    }
    CloseClipboard();
}
// }}}

// Drag and drop {{{
// Files dropped from Explorer arrive as WM_DROPFILES; the richer drag and
// drop protocol of the other backends is not implemented on Windows yet.
void
_glfwPlatformRequestDropUpdate(_GLFWwindow *window UNUSED) {}

ssize_t
_glfwPlatformReadAvailableDropData(GLFWwindow *w UNUSED, GLFWDropEvent *ev UNUSED, char *buffer UNUSED, size_t sz UNUSED) {
    return -ENOTSUP;
}

void
_glfwPlatformEndDrop(GLFWwindow *w UNUSED, GLFWDragOperationType op UNUSED) {}

int
_glfwPlatformRequestDropData(_GLFWwindow *window UNUSED, const char *mime UNUSED) {
    return ENOTSUP;
}

int
_glfwPlatformStartDrag(_GLFWwindow *window UNUSED, const GLFWimage *thumbnail UNUSED) {
    return ENOTSUP;
}

void
_glfwPlatformCancelDrag(_GLFWwindow *window UNUSED) {}

void
_glfwPlatformFreeDragSourceData(void) {}

int
_glfwPlatformDragDataReady(const char *mime_type UNUSED, const char *data UNUSED, size_t sz UNUSED, int type UNUSED) {
    return ENOTSUP;
}

int
_glfwPlatformChangeDragImage(const GLFWimage *thumbnail UNUSED) {
    return ENOTSUP;
}
// }}}

// Event loop {{{
static monotonic_t
next_timer_due(void) {
    monotonic_t ans = MONOTONIC_T_MAX;
    for (size_t i = 0; i < _glfw.win32.timers.count; i++) {
        const _GLFWtimerWin32 *t = _glfw.win32.timers.items + i;
        if (t->enabled && t->trigger_at < ans) ans = t->trigger_at;
    }
    return ans;
}

void
_glfwDispatchTimersWin32(void) {
    const monotonic_t now = monotonic();
    // Callbacks may add, change and remove timers: collect the due ones first
    size_t n = 0;
    for (size_t i = 0; i < _glfw.win32.timers.count; i++)
        if (_glfw.win32.timers.items[i].enabled && _glfw.win32.timers.items[i].trigger_at <= now) n++;
    if (!n) return;
    unsigned long long *due = malloc(n * sizeof(unsigned long long));
    if (!due) return;
    n = 0;
    for (size_t i = 0; i < _glfw.win32.timers.count; i++) {
        _GLFWtimerWin32 *t = _glfw.win32.timers.items + i;
        if (t->enabled && t->trigger_at <= now) due[n++] = t->id;
    }
    for (size_t k = 0; k < n; k++) {
        for (size_t i = 0; i < _glfw.win32.timers.count; i++) {
            _GLFWtimerWin32 *t = _glfw.win32.timers.items + i;
            if (t->id != due[k]) continue;
            if (t->repeats) t->trigger_at = now + t->interval;
            else t->enabled = false;
            t->callback(t->id, t->callback_data);
            break;
        }
    }
    free(due);
}

static void dispatch_watches(void);

static DWORD
timeout_ms(monotonic_t timeout) {
    // A timeout of zero polls; negative waits until something happens
    monotonic_t due = next_timer_due();
    monotonic_t now = monotonic();
    monotonic_t wait = timeout < 0 ? MONOTONIC_T_MAX : timeout;
    if (due != MONOTONIC_T_MAX) {
        monotonic_t until = due > now ? due - now : 0;
        if (until < wait) wait = until;
    }
    if (wait == MONOTONIC_T_MAX) return INFINITE;
    // Round up, so that a timer is not found not yet due on waking
    long long ms = (wait + 999999) / 1000000;
    return ms >= INFINITE ? INFINITE - 1 : (DWORD)ms;
}

static void
wait_for_events(monotonic_t timeout) {
    if (InterlockedCompareExchange(&_glfw.win32.wakeup_pending, 0, 0)) timeout = 0;
    DWORD ms = timeout_ms(timeout);
    HANDLE handles[1];  // the FD watch event, the only handle waited for besides messages
    DWORD count = 0;
    if (_glfw.win32.watches.ready_event) handles[count++] = _glfw.win32.watches.ready_event;
    if (ms) MsgWaitForMultipleObjectsEx(count, handles, ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    _glfwPlatformPollEvents();
}

void
_glfwPlatformPollEvents(void) {
    MSG msg;
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            for (_GLFWwindow *window = _glfw.windowListHead; window; window = window->next) _glfwInputWindowCloseRequest(window);
            continue;
        }
        // Only the IME and characters injected as VK_PACKET need WM_CHAR,
        // other keys are handled in WM_KEYDOWN, see the top of this file
        if ((msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) && (msg.wParam == VK_PROCESSKEY || msg.wParam == VK_PACKET))
            TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    _glfwDispatchTimersWin32();
    dispatch_watches();
}

void
_glfwPlatformWaitEvents(void) {
    wait_for_events(-1);
}

void
_glfwPlatformWaitEventsTimeout(monotonic_t timeout) {
    wait_for_events(timeout);
}

void
_glfwPlatformPostEmptyEvent(void) {
    InterlockedExchange(&_glfw.win32.wakeup_pending, 1);
    PostMessageW(_glfw.win32.helperWindowHandle, WM_NULL, 0, 0);
}

void
_glfwPlatformRunMainLoop(GLFWtickcallback tick_callback, void *data) {
    _glfw.win32.keep_going = true;
    _glfw.win32.tick_callback = tick_callback;
    _glfw.win32.tick_callback_data = data;
    while (_glfw.win32.keep_going) {
        _glfwPlatformWaitEvents();
        if (InterlockedExchange(&_glfw.win32.wakeup_pending, 0)) tick_callback(data);
    }
    _glfw.win32.tick_callback = NULL;
}

void
_glfwPlatformStopMainLoop(void) {
    if (_glfw.win32.keep_going) {
        _glfw.win32.keep_going = false;
        _glfwPlatformPostEmptyEvent();
    }
}

unsigned long long
_glfwPlatformAddTimer(monotonic_t interval, bool repeats, GLFWuserdatafun callback, void *callback_data, GLFWuserdatafun free_callback) {
    if (_glfw.win32.timers.count >= _glfw.win32.timers.capacity) {
        size_t cap = _glfw.win32.timers.capacity ? _glfw.win32.timers.capacity * 2 : 16;
        _GLFWtimerWin32 *n = realloc(_glfw.win32.timers.items, cap * sizeof(_GLFWtimerWin32));
        if (!n) {
            _glfwInputError(GLFW_OUT_OF_MEMORY, "Win32: Out of memory adding a timer");
            return 0;
        }
        _glfw.win32.timers.items = n;
        _glfw.win32.timers.capacity = cap;
    }
    _GLFWtimerWin32 *t = _glfw.win32.timers.items + _glfw.win32.timers.count++;
    *t = (_GLFWtimerWin32){
        .id = ++_glfw.win32.timers.next_id, .interval = interval, .trigger_at = monotonic() + interval, .repeats = repeats, .enabled = true,
        .callback = callback, .callback_data = callback_data, .free_callback = free_callback};
    return t->id;
}

void
_glfwPlatformUpdateTimer(unsigned long long timer_id, monotonic_t interval, monotonic_t tolerance UNUSED, bool enabled) {
    for (size_t i = 0; i < _glfw.win32.timers.count; i++) {
        _GLFWtimerWin32 *t = _glfw.win32.timers.items + i;
        if (t->id != timer_id) continue;
        t->interval = interval;
        t->enabled = enabled;
        if (enabled) t->trigger_at = monotonic() + interval;
        break;
    }
}

void
_glfwPlatformRemoveTimer(unsigned long long timer_id) {
    for (size_t i = 0; i < _glfw.win32.timers.count; i++) {
        _GLFWtimerWin32 *t = _glfw.win32.timers.items + i;
        if (t->id != timer_id) continue;
        _GLFWtimerWin32 removed = *t;
        remove_i_from_array(_glfw.win32.timers.items, i, _glfw.win32.timers.count);
        if (removed.free_callback) removed.free_callback(removed.id, removed.callback_data);
        break;
    }
}
// }}}

// FD watches {{{
// Sockets are watched by a thread that WSAPoll()s them, so there is no limit
// on how many: MsgWaitForMultipleObjects() waits for at most 63 handles. When
// sockets are ready the thread records them, sets the ready event the main
// loop waits for and waits itself until the main loop has run the callbacks.
// A socket pair interrupts its poll when the set of watches changes.

typedef struct {
    unsigned long long id;
    int fd, revents;
} ReadyWatch;

static struct {
    ReadyWatch *items;
    size_t count, capacity;
    CONDITION_VARIABLE consumed;
    bool pending;
} ready = {.consumed = CONDITION_VARIABLE_INIT};

// A connected pair of loopback TCP sockets. The accepted connection is checked
// to come from the client socket, so another process cannot take its place.
static bool
loopback_pair(SOCKET pair[2]) {
    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), client = INVALID_SOCKET, server = INVALID_SOCKET;
    if (listener == INVALID_SOCKET) return false;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int len = sizeof(addr);
    bool ok = bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0 && getsockname(listener, (struct sockaddr *)&addr, &len) == 0 &&
              listen(listener, 1) == 0;
    if (ok) {
        client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        ok = client != INVALID_SOCKET && connect(client, (struct sockaddr *)&addr, sizeof(addr)) == 0;
    }
    while (ok) {
        struct sockaddr_in peer, local;
        int pl = sizeof(peer), ll = sizeof(local);
        server = accept(listener, (struct sockaddr *)&peer, &pl);
        if (server == INVALID_SOCKET) {
            ok = false;
            break;
        }
        if (getsockname(client, (struct sockaddr *)&local, &ll) == 0 && peer.sin_port == local.sin_port && peer.sin_addr.s_addr == local.sin_addr.s_addr) break;
        closesocket(server);
        server = INVALID_SOCKET;
    }
    closesocket(listener);
    if (!ok) {
        if (client != INVALID_SOCKET) closesocket(client);
        return false;
    }
    u_long one = 1;
    ioctlsocket(server, FIONBIO, &one);
    ioctlsocket(client, FIONBIO, &one);
    pair[0] = server;
    pair[1] = client;
    return true;
}

static void
interrupt_watch_thread(void) {
    if (_glfw.win32.watches.control[1] > -1) send((SOCKET)(intptr_t)_glfw.win32.watches.control[1], "w", 1, 0);
}

static DWORD WINAPI
watch_thread(LPVOID unused UNUSED) {
    WSAPOLLFD *fds = NULL;
    unsigned long long *ids = NULL;
    size_t cap = 0;
    SRWLOCK *lock = &_glfw.win32.watches.lock;
    while (!InterlockedCompareExchange(&_glfw.win32.watches.stop, 0, 0)) {
        AcquireSRWLockExclusive(lock);
        while (ready.pending && !_glfw.win32.watches.stop) SleepConditionVariableSRW(&ready.consumed, lock, INFINITE, 0);
        size_t n = _glfw.win32.watches.count + 1;
        if (n > cap) {
            WSAPOLLFD *nf = realloc(fds, n * sizeof(WSAPOLLFD));
            unsigned long long *ni = nf ? realloc(ids, n * sizeof(unsigned long long)) : NULL;
            if (nf) fds = nf;
            if (ni) ids = ni;
            if (!nf || !ni) {
                ReleaseSRWLockExclusive(lock);
                Sleep(10);  // out of memory: try again shortly rather than spin
                continue;
            }
            cap = n;
        }
        fds[0] = (WSAPOLLFD){.fd = (SOCKET)(intptr_t)_glfw.win32.watches.control[0], .events = POLLRDNORM};
        ids[0] = 0;
        size_t m = 1;
        for (size_t i = 0; i < _glfw.win32.watches.count; i++) {
            const _GLFWwatchWin32 *w = _glfw.win32.watches.items + i;
            short events = 0;
            if (w->events & POLLIN) events |= POLLRDNORM;
            if (w->events & POLLOUT) events |= POLLWRNORM;
            fds[m] = (WSAPOLLFD){.fd = (SOCKET)(intptr_t)w->fd, .events = events};
            ids[m++] = w->id;
        }
        ReleaseSRWLockExclusive(lock);
        int r = WSAPoll(fds, (ULONG)m, -1);
        if (r <= 0) continue;
        if (fds[0].revents) {
            char buf[64];  // only drained
            while (recv(fds[0].fd, buf, sizeof(buf), 0) > 0);
        }
        AcquireSRWLockExclusive(lock);
        for (size_t i = 1; i < m; i++) {
            if (!fds[i].revents) continue;
            if (ready.count >= ready.capacity) {
                size_t c = ready.capacity ? ready.capacity * 2 : 16;
                ReadyWatch *nr = realloc(ready.items, c * sizeof(ReadyWatch));
                if (!nr) break;
                ready.items = nr;
                ready.capacity = c;
            }
            int revents = 0;
            if (fds[i].revents & (POLLRDNORM | POLLRDBAND)) revents |= POLLIN;
            if (fds[i].revents & POLLWRNORM) revents |= POLLOUT;
            if (fds[i].revents & POLLERR) revents |= POLLERR;
            if (fds[i].revents & POLLHUP) revents |= POLLHUP;
            if (fds[i].revents & POLLNVAL) revents |= POLLNVAL;
            ready.items[ready.count++] = (ReadyWatch){.id = ids[i], .fd = (int)(intptr_t)fds[i].fd, .revents = revents};
        }
        if (ready.count) {
            ready.pending = true;
            SetEvent(_glfw.win32.watches.ready_event);
            PostMessageW(_glfw.win32.helperWindowHandle, _GLFW_WM_WATCH_READY, 0, 0);
        }
        ReleaseSRWLockExclusive(lock);
    }
    free(fds);
    free(ids);
    return 0;
}

static bool
start_watch_thread(void) {
    if (_glfw.win32.watches.thread) return true;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    SOCKET pair[2];
    if (!loopback_pair(pair)) return false;
    _glfw.win32.watches.control[0] = (int)(intptr_t)pair[0];
    _glfw.win32.watches.control[1] = (int)(intptr_t)pair[1];
    _glfw.win32.watches.ready_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    _glfw.win32.watches.thread = CreateThread(NULL, 0, watch_thread, NULL, 0, NULL);
    return _glfw.win32.watches.thread != NULL;
}

static void
dispatch_watches(void) {
    if (!_glfw.win32.watches.thread) return;
    AcquireSRWLockExclusive(&_glfw.win32.watches.lock);
    size_t n = ready.count;
    ReadyWatch *items = NULL;
    if (n) {
        items = malloc(n * sizeof(ReadyWatch));
        if (items) memcpy(items, ready.items, n * sizeof(ReadyWatch));
        else n = 0;
    }
    if (items || !ready.count) {
        ready.count = 0;
        ready.pending = false;
        WakeAllConditionVariable(&ready.consumed);
    }
    ReleaseSRWLockExclusive(&_glfw.win32.watches.lock);
    for (size_t k = 0; k < n; k++) {
        // The watch may have been removed by an earlier callback
        for (size_t i = 0; i < _glfw.win32.watches.count; i++) {
            const _GLFWwatchWin32 w = _glfw.win32.watches.items[i];
            if (w.id == items[k].id) {
                w.callback(w.fd, items[k].revents, w.callback_data);
                break;
            }
        }
    }
    free(items);
}

unsigned long long
_glfwPlatformAddFDWatch(int fd, int events, GLFWfdwatchfun callback, void *callback_data) {
    if (!start_watch_thread()) {
        _glfwInputError(GLFW_PLATFORM_ERROR, "Win32: Failed to start the thread that watches sockets");
        return 0;
    }
    AcquireSRWLockExclusive(&_glfw.win32.watches.lock);
    unsigned long long id = 0;
    if (_glfw.win32.watches.count >= _glfw.win32.watches.capacity) {
        size_t cap = _glfw.win32.watches.capacity ? _glfw.win32.watches.capacity * 2 : 16;
        _GLFWwatchWin32 *n = realloc(_glfw.win32.watches.items, cap * sizeof(_GLFWwatchWin32));
        if (n) {
            _glfw.win32.watches.items = n;
            _glfw.win32.watches.capacity = cap;
        }
    }
    if (_glfw.win32.watches.count < _glfw.win32.watches.capacity) {
        id = ++_glfw.win32.watches.next_id;
        _glfw.win32.watches.items[_glfw.win32.watches.count++] =
            (_GLFWwatchWin32){.id = id, .fd = fd, .events = events, .callback = callback, .callback_data = callback_data};
    }
    ReleaseSRWLockExclusive(&_glfw.win32.watches.lock);
    if (!id) _glfwInputError(GLFW_OUT_OF_MEMORY, "Win32: Out of memory adding a watch");
    interrupt_watch_thread();
    return id;
}

void
_glfwPlatformRemoveFDWatch(unsigned long long watch_id) {
    AcquireSRWLockExclusive(&_glfw.win32.watches.lock);
    for (size_t i = 0; i < _glfw.win32.watches.count; i++) {
        if (_glfw.win32.watches.items[i].id == watch_id) {
            remove_i_from_array(_glfw.win32.watches.items, i, _glfw.win32.watches.count);
            break;
        }
    }
    ReleaseSRWLockExclusive(&_glfw.win32.watches.lock);
    interrupt_watch_thread();
}

void
_glfwShutdownWatchesWin32(void) {
    if (_glfw.win32.watches.thread) {
        InterlockedExchange(&_glfw.win32.watches.stop, 1);
        AcquireSRWLockExclusive(&_glfw.win32.watches.lock);
        WakeAllConditionVariable(&ready.consumed);
        ReleaseSRWLockExclusive(&_glfw.win32.watches.lock);
        interrupt_watch_thread();
        WaitForSingleObject(_glfw.win32.watches.thread, INFINITE);
        CloseHandle(_glfw.win32.watches.thread);
        CloseHandle(_glfw.win32.watches.ready_event);
        closesocket((SOCKET)(intptr_t)_glfw.win32.watches.control[0]);
        closesocket((SOCKET)(intptr_t)_glfw.win32.watches.control[1]);
        WSACleanup();
    }
    free(_glfw.win32.watches.items);
    free(ready.items);
    memset(&ready, 0, sizeof(ready));
    _glfw.win32.watches.items = NULL;
    _glfw.win32.watches.count = _glfw.win32.watches.capacity = 0;
    _glfw.win32.watches.thread = NULL;
    _glfw.win32.watches.control[0] = _glfw.win32.watches.control[1] = -1;
}
// }}}

// Vulkan {{{
void
_glfwPlatformGetRequiredInstanceExtensions(char **extensions) {
    if (!_glfw.vk.KHR_surface || !_glfw.vk.KHR_win32_surface) return;
    extensions[0] = "VK_KHR_surface";
    extensions[1] = "VK_KHR_win32_surface";
}

int
_glfwPlatformGetPhysicalDevicePresentationSupport(VkInstance instance UNUSED, VkPhysicalDevice device UNUSED, uint32_t queuefamily UNUSED) {
    return false;
}

VkResult
_glfwPlatformCreateWindowSurface(VkInstance instance UNUSED, _GLFWwindow *window UNUSED, const VkAllocationCallbacks *allocator UNUSED, VkSurfaceKHR *surface UNUSED) {
    return VK_ERROR_EXTENSION_NOT_PRESENT;
}
// }}}

GLFWAPI HWND
glfwGetWin32Window(GLFWwindow *handle) {
    _GLFWwindow *window = (_GLFWwindow *)handle;
    _GLFW_REQUIRE_INIT_OR_RETURN(NULL);
    return window->win32.handle;
}
