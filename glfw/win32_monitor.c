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
// Monitors. The process is per monitor DPI aware, so every coordinate and
// size here is in physical pixels.

#include "internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    HMONITOR *items;
    size_t count, capacity;
} MonitorList;

static BOOL CALLBACK
collect_monitor(HMONITOR handle, HDC dc UNUSED, RECT *rect UNUSED, LPARAM data) {
    MonitorList *l = (MonitorList *)data;
    if (l->count >= l->capacity) {
        size_t cap = l->capacity ? l->capacity * 2 : 8;
        HMONITOR *n = realloc(l->items, cap * sizeof(HMONITOR));
        if (!n) return FALSE;
        l->items = n;
        l->capacity = cap;
    }
    l->items[l->count++] = handle;
    return TRUE;
}

static _GLFWmonitor *
create_monitor(HMONITOR handle) {
    MONITORINFOEXW mi = {.cbSize = sizeof(mi)};
    if (!GetMonitorInfoW(handle, (MONITORINFO *)&mi)) return NULL;
    // The display device of the monitor, for its name
    DISPLAY_DEVICEW display = {.cb = sizeof(display)};
    char *name = NULL;
    if (EnumDisplayDevicesW(mi.szDevice, 0, &display, 0)) name = _glfwCreateUTF8FromWideStringWin32(display.DeviceString);
    if (!name) name = _glfwCreateUTF8FromWideStringWin32(mi.szDevice);
    int widthMM = 0, heightMM = 0;
    HDC dc = CreateDCW(L"DISPLAY", mi.szDevice, NULL, NULL);
    if (dc) {
        widthMM = GetDeviceCaps(dc, HORZSIZE);
        heightMM = GetDeviceCaps(dc, VERTSIZE);
        DeleteDC(dc);
    }
    _GLFWmonitor *monitor = _glfwAllocMonitor(name, widthMM, heightMM);
    free(name);
    if (!monitor) return NULL;
    if (widthMM <= 0 || heightMM <= 0) {
        // Windows gave no size: make one up from 96 DPI and say that it is made up
        monitor->widthMM = (int)((mi.rcMonitor.right - mi.rcMonitor.left) * 25.4f / 96.f);
        monitor->heightMM = (int)((mi.rcMonitor.bottom - mi.rcMonitor.top) * 25.4f / 96.f);
        monitor->physicalSizeAssumed = true;
    }
    monitor->win32.handle = handle;
    wcsncpy(monitor->win32.adapterName, mi.szDevice, arraysz(monitor->win32.adapterName) - 1);
    wcsncpy(monitor->win32.displayName, display.DeviceName, arraysz(monitor->win32.displayName) - 1);
    WideCharToMultiByte(CP_UTF8, 0, mi.szDevice, -1, monitor->win32.publicAdapterName, sizeof(monitor->win32.publicAdapterName), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, display.DeviceName, -1, monitor->win32.publicDisplayName, sizeof(monitor->win32.publicDisplayName), NULL, NULL);
    return monitor;
}

static bool
same_device(_GLFWmonitor *m, HMONITOR handle) {
    MONITORINFOEXW mi = {.cbSize = sizeof(mi)};
    if (!GetMonitorInfoW(handle, (MONITORINFO *)&mi)) return false;
    return wcscmp(m->win32.adapterName, mi.szDevice) == 0;
}

void
_glfwPollMonitorsWin32(void) {
    MonitorList found = {0};
    EnumDisplayMonitors(NULL, NULL, collect_monitor, (LPARAM)&found);
    // Monitors still present keep their objects, updated with the new handle
    bool *kept = calloc(found.count ? found.count : 1, sizeof(bool));
    if (!kept) {
        free(found.items);
        return;
    }
    for (int i = _glfw.monitorCount - 1; i >= 0; i--) {
        _GLFWmonitor *m = _glfw.monitors[i];
        bool present = false;
        for (size_t j = 0; j < found.count; j++) {
            if (!kept[j] && same_device(m, found.items[j])) {
                kept[j] = present = true;
                m->win32.handle = found.items[j];
                break;
            }
        }
        if (!present) _glfwInputMonitor(m, GLFW_DISCONNECTED, 0);
    }
    for (size_t j = 0; j < found.count; j++) {
        if (kept[j]) continue;
        _GLFWmonitor *m = create_monitor(found.items[j]);
        if (!m) continue;
        MONITORINFO mi = {.cbSize = sizeof(mi)};
        bool primary = GetMonitorInfoW(found.items[j], &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY);
        _glfwInputMonitor(m, GLFW_CONNECTED, primary ? _GLFW_INSERT_FIRST : _GLFW_INSERT_LAST);
    }
    free(kept);
    free(found.items);
}

void
_glfwGetMonitorContentScaleWin32(HMONITOR handle, float *xscale, float *yscale) {
    UINT xdpi = USER_DEFAULT_SCREEN_DPI, ydpi = USER_DEFAULT_SCREEN_DPI;
    if (GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &xdpi, &ydpi) != S_OK) xdpi = ydpi = USER_DEFAULT_SCREEN_DPI;
    if (xscale) *xscale = xdpi / (float)USER_DEFAULT_SCREEN_DPI;
    if (yscale) *yscale = ydpi / (float)USER_DEFAULT_SCREEN_DPI;
}

//////////////////////////////////////////////////////////////////////////
//////                       GLFW platform API                      //////
//////////////////////////////////////////////////////////////////////////

void
_glfwPlatformFreeMonitor(_GLFWmonitor *monitor UNUSED) {}

void
_glfwPlatformGetMonitorPos(_GLFWmonitor *monitor, int *xpos, int *ypos) {
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    if (!GetMonitorInfoW(monitor->win32.handle, &mi)) return;
    if (xpos) *xpos = mi.rcMonitor.left;
    if (ypos) *ypos = mi.rcMonitor.top;
}

void
_glfwPlatformGetMonitorContentScale(_GLFWmonitor *monitor, float *xscale, float *yscale) {
    _glfwGetMonitorContentScaleWin32(monitor->win32.handle, xscale, yscale);
}

void
_glfwPlatformGetMonitorWorkarea(_GLFWmonitor *monitor, int *xpos, int *ypos, int *width, int *height) {
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    if (!GetMonitorInfoW(monitor->win32.handle, &mi)) return;
    if (xpos) *xpos = mi.rcWork.left;
    if (ypos) *ypos = mi.rcWork.top;
    if (width) *width = mi.rcWork.right - mi.rcWork.left;
    if (height) *height = mi.rcWork.bottom - mi.rcWork.top;
}

MonitorGeometry
_glfwPlatformGetMonitorGeometry(_GLFWmonitor *monitor) {
    MonitorGeometry ans = {0};
    if (!monitor) return ans;
    MONITORINFO mi = {.cbSize = sizeof(mi)};
    if (!GetMonitorInfoW(monitor->win32.handle, &mi)) return ans;
    ans.full = (GeometryRect){mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top};
    ans.workarea = (GeometryRect){mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top};
    return ans;
}

static void
mode_from_devmode(const DEVMODEW *dm, GLFWvidmode *mode) {
    mode->width = (int)dm->dmPelsWidth;
    mode->height = (int)dm->dmPelsHeight;
    mode->refreshRate = (int)dm->dmDisplayFrequency;
    _glfwSplitBPP((int)dm->dmBitsPerPel, &mode->redBits, &mode->greenBits, &mode->blueBits);
}

GLFWvidmode *
_glfwPlatformGetVideoModes(_GLFWmonitor *monitor, int *count) {
    GLFWvidmode *result = NULL;
    int size = 0;
    *count = 0;
    for (DWORD i = 0;; i++) {
        DEVMODEW dm = {.dmSize = sizeof(dm)};
        if (!EnumDisplaySettingsW(monitor->win32.adapterName, i, &dm)) break;
        if (dm.dmBitsPerPel < 15) continue;  // paletted modes
        GLFWvidmode mode;
        mode_from_devmode(&dm, &mode);
        bool duplicate = false;
        for (int j = 0; j < *count; j++) {
            if (_glfwCompareVideoModes(result + j, &mode) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) continue;
        if (*count == size) {
            int nsize = size ? size * 2 : 128;
            GLFWvidmode *n = realloc(result, sizeof(GLFWvidmode) * (size_t)nsize);
            if (!n) break;
            result = n;
            size = nsize;
        }
        result[(*count)++] = mode;
    }
    if (!*count) {
        // Windows lists no modes for some virtual displays: report the current one
        GLFWvidmode mode;
        if (_glfwPlatformGetVideoMode(monitor, &mode)) {
            result = calloc(1, sizeof(GLFWvidmode));
            if (result) {
                result[0] = mode;
                *count = 1;
            }
        }
    }
    return result;
}

bool
_glfwPlatformGetVideoMode(_GLFWmonitor *monitor, GLFWvidmode *mode) {
    DEVMODEW dm = {.dmSize = sizeof(dm)};
    if (!EnumDisplaySettingsW(monitor->win32.adapterName, ENUM_CURRENT_SETTINGS, &dm)) {
        _glfwInputError(GLFW_PLATFORM_ERROR, "Win32: Failed to query display settings");
        return false;
    }
    mode_from_devmode(&dm, mode);
    return true;
}

bool
_glfwPlatformGetGammaRamp(_GLFWmonitor *monitor, GLFWgammaramp *ramp) {
    WORD values[3][256];  // GetDeviceGammaRamp() always uses 256 entries per channel
    HDC dc = CreateDCW(L"DISPLAY", monitor->win32.adapterName, NULL, NULL);
    if (!dc) return false;
    BOOL ok = GetDeviceGammaRamp(dc, values);
    DeleteDC(dc);
    if (!ok) return false;
    _glfwAllocGammaArrays(ramp, 256);
    memcpy(ramp->red, values[0], sizeof(values[0]));
    memcpy(ramp->green, values[1], sizeof(values[1]));
    memcpy(ramp->blue, values[2], sizeof(values[2]));
    return true;
}

void
_glfwPlatformSetGammaRamp(_GLFWmonitor *monitor, const GLFWgammaramp *ramp) {
    if (ramp->size != 256) {
        _glfwInputError(GLFW_PLATFORM_ERROR, "Win32: Gamma ramp size must be 256");
        return;
    }
    WORD values[3][256];
    memcpy(values[0], ramp->red, sizeof(values[0]));
    memcpy(values[1], ramp->green, sizeof(values[1]));
    memcpy(values[2], ramp->blue, sizeof(values[2]));
    HDC dc = CreateDCW(L"DISPLAY", monitor->win32.adapterName, NULL, NULL);
    if (!dc) return;
    SetDeviceGammaRamp(dc, values);
    DeleteDC(dc);
}
