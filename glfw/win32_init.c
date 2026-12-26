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

#include "internal.h"

#include <stdlib.h>
#include <string.h>

// The functional keys by physical key: the scancode, with 0x100 for the keys
// whose scancode has the extended (E0) prefix. Keys that type text are not
// here; their key is the character the layout gives them.
static void
create_key_tables(void) {
    uint32_t *k = _glfw.win32.keycodes;
    memset(_glfw.win32.keycodes, 0, sizeof(_glfw.win32.keycodes));
    k[0x001] = GLFW_FKEY_ESCAPE;
    k[0x00E] = GLFW_FKEY_BACKSPACE;
    k[0x00F] = GLFW_FKEY_TAB;
    k[0x01C] = GLFW_FKEY_ENTER;
    k[0x01D] = GLFW_FKEY_LEFT_CONTROL;
    k[0x02A] = GLFW_FKEY_LEFT_SHIFT;
    k[0x036] = GLFW_FKEY_RIGHT_SHIFT;
    k[0x037] = GLFW_FKEY_KP_MULTIPLY;
    k[0x038] = GLFW_FKEY_LEFT_ALT;
    k[0x03A] = GLFW_FKEY_CAPS_LOCK;
    for (int i = 0; i < 10; i++) k[0x03B + i] = GLFW_FKEY_F1 + i;
    k[0x045] = GLFW_FKEY_PAUSE;
    k[0x046] = GLFW_FKEY_SCROLL_LOCK;
    // The keypad's digits and navigation; which of the two depends on Num Lock, see translate_key()
    k[0x047] = GLFW_FKEY_KP_HOME;
    k[0x048] = GLFW_FKEY_KP_UP;
    k[0x049] = GLFW_FKEY_KP_PAGE_UP;
    k[0x04A] = GLFW_FKEY_KP_SUBTRACT;
    k[0x04B] = GLFW_FKEY_KP_LEFT;
    k[0x04C] = GLFW_FKEY_KP_BEGIN;
    k[0x04D] = GLFW_FKEY_KP_RIGHT;
    k[0x04E] = GLFW_FKEY_KP_ADD;
    k[0x04F] = GLFW_FKEY_KP_END;
    k[0x050] = GLFW_FKEY_KP_DOWN;
    k[0x051] = GLFW_FKEY_KP_PAGE_DOWN;
    k[0x052] = GLFW_FKEY_KP_INSERT;
    k[0x053] = GLFW_FKEY_KP_DELETE;
    k[0x054] = GLFW_FKEY_PRINT_SCREEN;  // Alt+SysRq
    k[0x057] = GLFW_FKEY_F11;
    k[0x058] = GLFW_FKEY_F12;
    k[0x059] = GLFW_FKEY_KP_EQUAL;
    for (int i = 0; i < 11; i++) k[0x064 + i] = GLFW_FKEY_F13 + i;
    k[0x076] = GLFW_FKEY_F24;
    k[0x07E] = GLFW_FKEY_KP_SEPARATOR;
    k[0x11C] = GLFW_FKEY_KP_ENTER;
    k[0x11D] = GLFW_FKEY_RIGHT_CONTROL;
    k[0x135] = GLFW_FKEY_KP_DIVIDE;
    k[0x137] = GLFW_FKEY_PRINT_SCREEN;
    k[0x138] = GLFW_FKEY_RIGHT_ALT;
    k[0x145] = GLFW_FKEY_NUM_LOCK;
    k[0x146] = GLFW_FKEY_PAUSE;  // Ctrl+Break
    k[0x147] = GLFW_FKEY_HOME;
    k[0x148] = GLFW_FKEY_UP;
    k[0x149] = GLFW_FKEY_PAGE_UP;
    k[0x14B] = GLFW_FKEY_LEFT;
    k[0x14D] = GLFW_FKEY_RIGHT;
    k[0x14F] = GLFW_FKEY_END;
    k[0x150] = GLFW_FKEY_DOWN;
    k[0x151] = GLFW_FKEY_PAGE_DOWN;
    k[0x152] = GLFW_FKEY_INSERT;
    k[0x153] = GLFW_FKEY_DELETE;
    k[0x15B] = GLFW_FKEY_LEFT_SUPER;
    k[0x15C] = GLFW_FKEY_RIGHT_SUPER;
    k[0x15D] = GLFW_FKEY_MENU;
    // Media keys, which some keyboards send as extended scancodes
    k[0x110] = GLFW_FKEY_MEDIA_TRACK_PREVIOUS;
    k[0x119] = GLFW_FKEY_MEDIA_TRACK_NEXT;
    k[0x120] = GLFW_FKEY_MUTE_VOLUME;
    k[0x122] = GLFW_FKEY_MEDIA_PLAY_PAUSE;
    k[0x124] = GLFW_FKEY_MEDIA_STOP;
    k[0x12E] = GLFW_FKEY_LOWER_VOLUME;
    k[0x130] = GLFW_FKEY_RAISE_VOLUME;
}

static LRESULT CALLBACK
helper_window_proc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    switch (uMsg) {
        case WM_DISPLAYCHANGE: _glfwPollMonitorsWin32(); break;
        case WM_SETTINGCHANGE:
            if (lParam && wcscmp((const WCHAR *)lParam, L"ImmersiveColorSet") == 0) {
                GLFWColorScheme s = _glfwReadColorSchemeWin32();
                if (s != _glfw.win32.color_scheme) {
                    _glfw.win32.color_scheme = s;
                    _glfwInputColorScheme(s, false);
                }
            }
            break;
        case _GLFW_WM_WATCH_READY: break;  // handled by the main loop after dispatch
    }
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

static bool
create_helper_window(void) {
    WNDCLASSEXW wc = {.cbSize = sizeof(wc), .lpfnWndProc = helper_window_proc, .hInstance = _glfw.win32.instance, .lpszClassName = L"SilkieGLFWHelper"};
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to register the helper window class");
        return false;
    }
    // A top level window (not message-only) so that it receives broadcasts:
    // WM_DISPLAYCHANGE and WM_SETTINGCHANGE. It is never shown.
    _glfw.win32.helperWindowHandle = CreateWindowExW(
        WS_EX_OVERLAPPEDWINDOW, L"SilkieGLFWHelper", L"Silkie GLFW helper", WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 1, 1, NULL, NULL,
        _glfw.win32.instance, NULL);
    if (!_glfw.win32.helperWindowHandle) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to create helper window");
        return false;
    }
    ShowWindow(_glfw.win32.helperWindowHandle, SW_HIDE);
    MSG msg;
    while (PeekMessageW(&msg, _glfw.win32.helperWindowHandle, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

WCHAR *
_glfwCreateWideStringFromUTF8Win32(const char *source) {
    int count = MultiByteToWideChar(CP_UTF8, 0, source, -1, NULL, 0);
    if (!count) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to convert string from UTF-8");
        return NULL;
    }
    WCHAR *target = calloc((size_t)count, sizeof(WCHAR));
    if (!target) return NULL;
    if (!MultiByteToWideChar(CP_UTF8, 0, source, -1, target, count)) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to convert string from UTF-8");
        free(target);
        return NULL;
    }
    return target;
}

char *
_glfwCreateUTF8FromWideStringWin32(const WCHAR *source) {
    int size = WideCharToMultiByte(CP_UTF8, 0, source, -1, NULL, 0, NULL, NULL);
    if (!size) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to convert string to UTF-8");
        return NULL;
    }
    char *target = calloc((size_t)size, 1);
    if (!target) return NULL;
    if (!WideCharToMultiByte(CP_UTF8, 0, source, -1, target, size, NULL, NULL)) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "Win32: Failed to convert string to UTF-8");
        free(target);
        return NULL;
    }
    return target;
}

void
_glfwInputErrorWin32(int error, const char *description) {
    WCHAR *buffer = NULL;
    DWORD err = GetLastError();
    FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK, NULL, err & 0xffff,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPWSTR)&buffer, 0, NULL);
    char *message = buffer ? _glfwCreateUTF8FromWideStringWin32(buffer) : NULL;
    if (buffer) LocalFree(buffer);
    _glfwInputError(error, "%s: %s", description, message ? message : "unknown error");
    free(message);
}

// Whether apps should be dark, from the Personalization setting
GLFWColorScheme
_glfwReadColorSchemeWin32(void) {
    DWORD value = 1, size = sizeof(value);
    LSTATUS s = RegGetValueW(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &value,
        &size);
    if (s != ERROR_SUCCESS) return GLFW_COLOR_SCHEME_NO_PREFERENCE;
    return value ? GLFW_COLOR_SCHEME_LIGHT : GLFW_COLOR_SCHEME_DARK;
}

GLFWAPI GLFWColorScheme
glfwGetCurrentSystemColorTheme(bool query_if_unintialized UNUSED) {
    return _glfw.initialized ? _glfw.win32.color_scheme : _glfwReadColorSchemeWin32();
}

void
_glfwPlatformInputColorScheme(GLFWColorScheme appearance UNUSED) {}

//////////////////////////////////////////////////////////////////////////
//////                       GLFW platform API                      //////
//////////////////////////////////////////////////////////////////////////

int
_glfwPlatformInit(bool *supports_window_occlusion) {
    *supports_window_occlusion = false;
    _glfw.win32.instance = GetModuleHandleW(NULL);
    // Physical pixels everywhere: the launcher's manifest says so too, but a
    // host such as python.exe may not
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    InitializeSRWLock(&_glfw.win32.watches.lock);
    _glfw.win32.watches.control[0] = _glfw.win32.watches.control[1] = -1;
    create_key_tables();
    // The US layout, for the key a key has in the default layout. Not activated.
    _glfw.win32.us_layout = LoadKeyboardLayoutW(L"00000409", KLF_NOTELLSHELL);
    if (!_glfwRegisterWindowClassWin32()) return false;
    if (!create_helper_window()) return false;
    _glfw.win32.color_scheme = _glfwReadColorSchemeWin32();
    _glfwPollMonitorsWin32();
    return true;
}

void
_glfwPlatformTerminate(void) {
    _glfwShutdownWatchesWin32();
    for (size_t i = 0; i < _glfw.win32.timers.count; i++) {
        _GLFWtimerWin32 *t = _glfw.win32.timers.items + i;
        if (t->free_callback) t->free_callback(t->id, t->callback_data);
    }
    free(_glfw.win32.timers.items);
    memset(&_glfw.win32.timers, 0, sizeof(_glfw.win32.timers));
    _glfw_free_clipboard_data(&_glfw.clipboard);
    _glfw_free_clipboard_data(&_glfw.primary);
    if (_glfw.win32.helperWindowHandle) DestroyWindow(_glfw.win32.helperWindowHandle);
    _glfw.win32.helperWindowHandle = NULL;
    _glfwUnregisterWindowClassWin32();
    UnregisterClassW(L"SilkieGLFWHelper", _glfw.win32.instance);
    free(_glfw.win32.rawInput);
    _glfw.win32.rawInput = NULL;
    free(_glfw.win32.key_text);
    _glfw.win32.key_text = NULL;
    _glfw.win32.key_text_capacity = 0;
    _glfwTerminateWGL();
}

const char *
_glfwPlatformGetVersionString(void) {
    return _GLFW_VERSION_NUMBER " Win32 WGL";
}
