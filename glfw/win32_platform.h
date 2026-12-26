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
// The Win32 backend of Silkie's GLFW. Its event loop, keyboard handling and
// clipboard follow the other backends of this fork rather than upstream
// GLFW's Win32 code: keys are reported as kitty's GLFWkeyevent, the main loop
// runs timers and wakes on glfwPostEmptyEvent() from any thread, and the
// clipboard carries MIME types.

#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <wctype.h>
// Before <windows.h>, which otherwise brings the old winsock.h
#include <winsock2.h>
#include <windows.h>
#include <dwmapi.h>
#include <imm.h>
#include <shellscalingapi.h>

#include "wgl_context.h"
#include "null_joystick.h"

#define _glfw_dlopen(name) LoadLibraryA(name)
#define _glfw_dlclose(handle) FreeLibrary((HMODULE)handle)
#define _glfw_dlsym(handle, name) ((void *)GetProcAddress((HMODULE)handle, name))

#define _GLFW_PLATFORM_WINDOW_STATE _GLFWwindowWin32 win32
#define _GLFW_PLATFORM_LIBRARY_WINDOW_STATE _GLFWlibraryWin32 win32
#define _GLFW_PLATFORM_MONITOR_STATE _GLFWmonitorWin32 win32
#define _GLFW_PLATFORM_CURSOR_STATE _GLFWcursorWin32 win32
#define _GLFW_PLATFORM_TLS_STATE _GLFWtlsWin32 win32
#define _GLFW_PLATFORM_MUTEX_STATE _GLFWmutexWin32 win32

#define _GLFW_WNDCLASSNAME L"SilkieGLFW"
// Posted to the helper window when an FD watch is ready
#define _GLFW_WM_WATCH_READY (WM_APP + 1)

typedef VkFlags VkWin32SurfaceCreateFlagsKHR;
typedef struct VkWin32SurfaceCreateInfoKHR {
    VkStructureType sType;
    const void *pNext;
    VkWin32SurfaceCreateFlagsKHR flags;
    HINSTANCE hinstance;
    HWND hwnd;
} VkWin32SurfaceCreateInfoKHR;
typedef VkResult(APIENTRY *PFN_vkCreateWin32SurfaceKHR)(VkInstance, const VkWin32SurfaceCreateInfoKHR *, const VkAllocationCallbacks *, VkSurfaceKHR *);

// Win32-specific per-window data
typedef struct _GLFWwindowWin32 {
    HWND handle;
    HICON bigIcon, smallIcon;

    bool cursorTracked;
    bool frameAction;
    bool iconified;
    bool maximized;
    bool transparent;
    bool scaleToMonitor;
    bool occluded;
    bool in_size_move;

    // The last received client size and cursor position
    int width, height;
    int lastCursorPosX, lastCursorPosY;
    // Window rectangle and style before switching to borderless full screen
    struct {
        bool active;
        RECT rect;
        LONG style, ex_style;
        bool maximized;
    } fullscreen;
    // The surrogate of a character that arrives as two WM_CHAR messages
    WCHAR high_surrogate;
    // Where the IME's candidate window goes, in client pixels
    struct {
        int left, top, width, height;
        bool focused;
    } ime;
} _GLFWwindowWin32;

// Win32-specific per-monitor data
typedef struct _GLFWmonitorWin32 {
    HMONITOR handle;
    // The adapter and display device names, such as \\.\DISPLAY1
    WCHAR adapterName[32];  // DISPLAY_DEVICEW.DeviceName is 32 WCHARs
    WCHAR displayName[32];
    char publicAdapterName[32 * 4];
    char publicDisplayName[32 * 4];
    bool modesPruned;
    bool modeChanged;
} _GLFWmonitorWin32;

// Win32-specific per-cursor data
typedef struct _GLFWcursorWin32 {
    HCURSOR handle;
    bool owned;  // created by us, so destroyed by us
} _GLFWcursorWin32;

typedef struct _GLFWtlsWin32 {
    bool allocated;
    DWORD index;
} _GLFWtlsWin32;

typedef struct _GLFWmutexWin32 {
    bool allocated;
    CRITICAL_SECTION section;
} _GLFWmutexWin32;

typedef struct _GLFWtimerWin32 {
    unsigned long long id;
    monotonic_t interval, trigger_at;
    bool repeats, enabled;
    GLFWuserdatafun callback, free_callback;
    void *callback_data;
} _GLFWtimerWin32;

typedef struct _GLFWwatchWin32 {
    unsigned long long id;
    int fd, events;
    GLFWfdwatchfun callback;
    void *callback_data;
} _GLFWwatchWin32;

// Win32-specific global data
typedef struct _GLFWlibraryWin32 {
    HINSTANCE instance;
    HWND helperWindowHandle;
    ATOM mainWindowClass;
    HKL us_layout;  // the default layout, for alternate_key
    // Physical key (scancode with the extended bit) to GLFW functional key
    uint32_t keycodes[512];  // scancodes are 9 bits: the byte and the extended flag
    uint32_t restoreClipboardSequence;
    double restoreCursorPosX, restoreCursorPosY;
    _GLFWwindow *disabledCursorWindow;
    RAWINPUT *rawInput;
    size_t rawInputSize;
    UINT mouseTrailSize;
    // The UTF-8 text of the key press being delivered, grown to fit
    char *key_text;
    size_t key_text_capacity;

    // Main loop
    volatile LONG wakeup_pending;
    bool keep_going;
    GLFWtickcallback tick_callback;
    void *tick_callback_data;
    struct {
        _GLFWtimerWin32 *items;
        size_t count, capacity;
        unsigned long long next_id;
    } timers;
    struct {
        _GLFWwatchWin32 *items;
        size_t count, capacity;
        unsigned long long next_id;
        HANDLE thread, ready_event;
        SRWLOCK lock;
        int control[2];  // socket pair that interrupts the poll thread
        volatile LONG generation;
        volatile LONG stop;
    } watches;
    GLFWColorScheme color_scheme;
} _GLFWlibraryWin32;

bool _glfwRegisterWindowClassWin32(void);
void _glfwUnregisterWindowClassWin32(void);
WCHAR *_glfwCreateWideStringFromUTF8Win32(const char *source);
char *_glfwCreateUTF8FromWideStringWin32(const WCHAR *source);
void _glfwInputErrorWin32(int error, const char *description);
void _glfwUpdateKeyNamesWin32(void);
void _glfwPollMonitorsWin32(void);
void _glfwSetVideoModeWin32(_GLFWmonitor *monitor, const GLFWvidmode *desired);
void _glfwRestoreVideoModeWin32(_GLFWmonitor *monitor);
void _glfwGetMonitorContentScaleWin32(HMONITOR handle, float *xscale, float *yscale);
GLFWColorScheme _glfwReadColorSchemeWin32(void);
void _glfwDispatchTimersWin32(void);
void _glfwShutdownWatchesWin32(void);
