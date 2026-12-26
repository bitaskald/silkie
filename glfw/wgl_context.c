//========================================================================
// GLFW 3.4 WGL - www.glfw.org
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
// OpenGL contexts through WGL.
//
// opengl32.dll is loaded at run time. SILKIE_OPENGL_LIBRARY names another
// one to use, such as Mesa's software renderer for machines without a GPU
// driver; an opengl32.dll next to the executable is used too. Such a library
// is not the one GDI talks to, so its own pixel format and buffer swap entry
// points are called rather than GDI's.

#include "internal.h"

#include <stdlib.h>
#include <string.h>

// Pixel formats {{{
static int
pixel_format_attrib(HDC dc, int format, int attrib) {
    int value = 0;
    if (!wglGetPixelFormatAttribivARB(dc, format, 0, 1, &attrib, &value)) return 0;
    return value;
}

static int
describe_pixel_format(HDC dc, int format, PIXELFORMATDESCRIPTOR *pfd) {
    if (_glfw.wgl.replacement && _glfw.wgl.DescribePixelFormat) return _glfw.wgl.DescribePixelFormat(dc, format, sizeof(*pfd), pfd);
    return DescribePixelFormat(dc, format, sizeof(*pfd), pfd);
}

static BOOL
set_pixel_format(HDC dc, int format, const PIXELFORMATDESCRIPTOR *pfd) {
    if (_glfw.wgl.replacement && _glfw.wgl.SetPixelFormat) return _glfw.wgl.SetPixelFormat(dc, format, pfd);
    return SetPixelFormat(dc, format, pfd);
}

// How far a format is from the one wanted: lower is better, -1 if it cannot be used
static long long
score_format(HDC dc, int n, const _GLFWfbconfig *desired) {
    int red, green, blue, alpha, depth, stencil, samples = 0, srgb = 0, accel, doublebuffer, floatfmt = 0;
    if (_glfw.wgl.ARB_pixel_format) {
        if (!pixel_format_attrib(dc, n, WGL_SUPPORT_OPENGL_ARB) || !pixel_format_attrib(dc, n, WGL_DRAW_TO_WINDOW_ARB)) return -1;
        int type = pixel_format_attrib(dc, n, WGL_PIXEL_TYPE_ARB);
        if (type == WGL_TYPE_RGBA_FLOAT_ARB) floatfmt = 1;
        else if (type != WGL_TYPE_RGBA_ARB) return -1;
        accel = pixel_format_attrib(dc, n, WGL_ACCELERATION_ARB) != WGL_NO_ACCELERATION_ARB;
        red = pixel_format_attrib(dc, n, WGL_RED_BITS_ARB);
        green = pixel_format_attrib(dc, n, WGL_GREEN_BITS_ARB);
        blue = pixel_format_attrib(dc, n, WGL_BLUE_BITS_ARB);
        alpha = pixel_format_attrib(dc, n, WGL_ALPHA_BITS_ARB);
        depth = pixel_format_attrib(dc, n, WGL_DEPTH_BITS_ARB);
        stencil = pixel_format_attrib(dc, n, WGL_STENCIL_BITS_ARB);
        doublebuffer = pixel_format_attrib(dc, n, WGL_DOUBLE_BUFFER_ARB);
        if (_glfw.wgl.ARB_multisample) samples = pixel_format_attrib(dc, n, WGL_SAMPLES_ARB);
        if (_glfw.wgl.ARB_framebuffer_sRGB || _glfw.wgl.EXT_framebuffer_sRGB)
            srgb = pixel_format_attrib(dc, n, WGL_FRAMEBUFFER_SRGB_CAPABLE_ARB);
    } else {
        PIXELFORMATDESCRIPTOR pfd;
        if (!describe_pixel_format(dc, n, &pfd)) return -1;
        if (!(pfd.dwFlags & PFD_DRAW_TO_WINDOW) || !(pfd.dwFlags & PFD_SUPPORT_OPENGL) || pfd.iPixelType != PFD_TYPE_RGBA) return -1;
        accel = !((pfd.dwFlags & PFD_GENERIC_FORMAT) && !(pfd.dwFlags & PFD_GENERIC_ACCELERATED));
        red = pfd.cRedBits;
        green = pfd.cGreenBits;
        blue = pfd.cBlueBits;
        alpha = pfd.cAlphaBits;
        depth = pfd.cDepthBits;
        stencil = pfd.cStencilBits;
        doublebuffer = (pfd.dwFlags & PFD_DOUBLEBUFFER) != 0;
    }
    if (desired->doublebuffer != (doublebuffer != 0)) return -1;
    if (floatfmt && !desired->floatColor) return -1;
    long long score = 0;
    if (!accel) score += 1000000;  // software formats only when nothing else will do
    // Color: at least what was asked for, as close as possible. Deep color asks for 10 bits.
    int want = desired->deepColor ? 10 : (desired->redBits > 0 ? desired->redBits : 8);
    int got[3] = {red, green, blue};
    for (int i = 0; i < 3; i++) {
        if (got[i] < 8) return -1;
        score += got[i] >= want ? (got[i] - want) * 10 : (want - got[i]) * 1000;
    }
    if (desired->alphaBits > 0 && alpha < desired->alphaBits) score += 5000;
    else if (desired->alphaBits <= 0 && alpha) score += 5;
    if (desired->transparent && !alpha) score += 100000;
    score += (depth > desired->depthBits ? depth - desired->depthBits : (desired->depthBits - depth) * 100);
    score += (stencil > desired->stencilBits ? stencil - desired->stencilBits : (desired->stencilBits - stencil) * 100);
    if (desired->samples > 0) score += samples >= desired->samples ? samples - desired->samples : (desired->samples - samples) * 100;
    else score += samples * 10;
    if (desired->sRGB && !srgb) score += 2000;
    return score;
}

static int
choose_pixel_format(_GLFWwindow *window, const _GLFWctxconfig *ctxconfig UNUSED, const _GLFWfbconfig *fbconfig) {
    HDC dc = window->context.wgl.dc;
    int count;
    if (_glfw.wgl.ARB_pixel_format) count = pixel_format_attrib(dc, 1, WGL_NUMBER_PIXEL_FORMATS_ARB);
    else count = describe_pixel_format(dc, 1, &(PIXELFORMATDESCRIPTOR){0});
    if (count <= 0) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to count pixel formats");
        return 0;
    }
    int best = 0;
    long long best_score = -1;
    for (int n = 1; n <= count; n++) {
        long long s = score_format(dc, n, fbconfig);
        if (s < 0) continue;
        if (best_score < 0 || s < best_score) {
            best_score = s;
            best = n;
        }
    }
    if (!best) _glfwInputError(GLFW_FORMAT_UNAVAILABLE, "WGL: Failed to find a suitable pixel format");
    return best;
}
// }}}

static void
makeContextCurrentWGL(_GLFWwindow *window) {
    if (window) {
        if (wglMakeCurrent(window->context.wgl.dc, window->context.wgl.handle)) _glfwPlatformSetTls(&_glfw.contextSlot, window);
        else {
            _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to make context current");
            _glfwPlatformSetTls(&_glfw.contextSlot, NULL);
        }
    } else {
        if (!wglMakeCurrent(NULL, NULL)) _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to clear current context");
        _glfwPlatformSetTls(&_glfw.contextSlot, NULL);
    }
}

static void
swapBuffersWGL(_GLFWwindow *window) {
    if (_glfw.wgl.replacement && _glfw.wgl.SwapBuffers) _glfw.wgl.SwapBuffers(window->context.wgl.dc);
    else SwapBuffers(window->context.wgl.dc);
}

static void
swapIntervalWGL(int interval) {
    _GLFWwindow *window = _glfwPlatformGetTls(&_glfw.contextSlot);
    if (!window) return;
    window->context.wgl.interval = interval;
    if (_glfw.wgl.EXT_swap_control) wglSwapIntervalEXT(interval);
}

static int
extensionSupportedWGL(const char *extension) {
    const char *extensions = NULL;
    if (_glfw.wgl.GetExtensionsStringARB) extensions = wglGetExtensionsStringARB(wglGetCurrentDC());
    else if (_glfw.wgl.GetExtensionsStringEXT) extensions = wglGetExtensionsStringEXT();
    if (!extensions) return false;
    return _glfwStringInExtensionString(extension, extensions);
}

static GLFWglproc
getProcAddressWGL(const char *procname) {
    PROC proc = wglGetProcAddress(procname);
    // wglGetProcAddress() returns 1, 2, 3 or -1 for failure on some drivers
    if ((uintptr_t)proc > 3 && (intptr_t)proc != -1) {
        GLFWglproc ans;
        memcpy(&ans, &proc, sizeof(ans));
        return ans;
    }
    // OpenGL 1.1 functions are exported by opengl32.dll itself
    FARPROC p = GetProcAddress(_glfw.wgl.instance, procname);
    GLFWglproc ans;
    memcpy(&ans, &p, sizeof(ans));
    return ans;
}

static void
destroyContextWGL(_GLFWwindow *window) {
    if (window->context.wgl.handle) {
        wglDeleteContext(window->context.wgl.handle);
        window->context.wgl.handle = NULL;
    }
}

static HMODULE
load_opengl_library(void) {
    HMODULE h = NULL;
    const WCHAR *names[2] = {0};
    WCHAR *env = NULL;
    DWORD n = GetEnvironmentVariableW(L"SILKIE_OPENGL_LIBRARY", NULL, 0);
    if (n) {
        env = calloc(n, sizeof(WCHAR));
        if (env && GetEnvironmentVariableW(L"SILKIE_OPENGL_LIBRARY", env, n)) names[0] = env;
    }
    if (names[0]) {
        h = LoadLibraryExW(names[0], NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!h) _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to load the library SILKIE_OPENGL_LIBRARY names");
        else _glfw.wgl.replacement = true;
    }
    free(env);
    if (!h) {
        // The executable's directory comes first in the search order, so a
        // copy placed there replaces the system's
        h = LoadLibraryW(L"opengl32.dll");
        if (h) {
            WCHAR sysdir[MAX_PATH + 1], path[MAX_PATH + 1];  // GetSystemDirectoryW() and paths compared with it
            UINT sl = GetSystemDirectoryW(sysdir, MAX_PATH + 1);
            DWORD pl = GetModuleFileNameW(h, path, MAX_PATH + 1);
            _glfw.wgl.replacement = !(sl && pl && sl < pl && _wcsnicmp(sysdir, path, sl) == 0 && path[sl] == L'\\');
        }
    }
    return h;
}

bool
_glfwInitWGL(void) {
    if (_glfw.wgl.instance) return true;
    _glfw.wgl.instance = load_opengl_library();
    if (!_glfw.wgl.instance) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to load opengl32.dll");
        return false;
    }
#define LOAD(name, sym) *(FARPROC *)&_glfw.wgl.name = GetProcAddress(_glfw.wgl.instance, sym)
    LOAD(CreateContext, "wglCreateContext");
    LOAD(DeleteContext, "wglDeleteContext");
    LOAD(GetProcAddress, "wglGetProcAddress");
    LOAD(GetCurrentDC, "wglGetCurrentDC");
    LOAD(GetCurrentContext, "wglGetCurrentContext");
    LOAD(MakeCurrent, "wglMakeCurrent");
    LOAD(ShareLists, "wglShareLists");
    LOAD(ChoosePixelFormat, "wglChoosePixelFormat");
    LOAD(DescribePixelFormat, "wglDescribePixelFormat");
    LOAD(SetPixelFormat, "wglSetPixelFormat");
    LOAD(SwapBuffers, "wglSwapBuffers");
#undef LOAD
    if (!_glfw.wgl.CreateContext || !_glfw.wgl.MakeCurrent || !_glfw.wgl.GetProcAddress) {
        _glfwInputError(GLFW_PLATFORM_ERROR, "WGL: opengl32.dll lacks the WGL functions");
        return false;
    }

    // A dummy context on the helper window, to get the extension functions
    HDC dc = GetDC(_glfw.win32.helperWindowHandle);
    PIXELFORMATDESCRIPTOR pfd = {
        .nSize = sizeof(pfd),
        .nVersion = 1,
        .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER,
        .iPixelType = PFD_TYPE_RGBA,
        .cColorBits = 24,
    };
    int format = _glfw.wgl.replacement && _glfw.wgl.ChoosePixelFormat ? _glfw.wgl.ChoosePixelFormat(dc, &pfd) : ChoosePixelFormat(dc, &pfd);
    if (!format || !set_pixel_format(dc, format, &pfd)) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to set pixel format for dummy context");
        ReleaseDC(_glfw.win32.helperWindowHandle, dc);
        return false;
    }
    HGLRC rc = wglCreateContext(dc);
    if (!rc) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to create dummy context");
        ReleaseDC(_glfw.win32.helperWindowHandle, dc);
        return false;
    }
    HDC pdc = wglGetCurrentDC();
    HGLRC prc = wglGetCurrentContext();
    if (!wglMakeCurrent(dc, rc)) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to make dummy context current");
        wglMakeCurrent(pdc, prc);
        wglDeleteContext(rc);
        ReleaseDC(_glfw.win32.helperWindowHandle, dc);
        return false;
    }
#define LOADX(name, sym) *(PROC *)&_glfw.wgl.name = wglGetProcAddress(sym)
    LOADX(GetExtensionsStringEXT, "wglGetExtensionsStringEXT");
    LOADX(GetExtensionsStringARB, "wglGetExtensionsStringARB");
    LOADX(CreateContextAttribsARB, "wglCreateContextAttribsARB");
    LOADX(SwapIntervalEXT, "wglSwapIntervalEXT");
    LOADX(GetPixelFormatAttribivARB, "wglGetPixelFormatAttribivARB");
#undef LOADX
    _glfw.wgl.ARB_multisample = extensionSupportedWGL("WGL_ARB_multisample");
    _glfw.wgl.ARB_framebuffer_sRGB = extensionSupportedWGL("WGL_ARB_framebuffer_sRGB");
    _glfw.wgl.EXT_framebuffer_sRGB = extensionSupportedWGL("WGL_EXT_framebuffer_sRGB");
    _glfw.wgl.ARB_create_context = extensionSupportedWGL("WGL_ARB_create_context");
    _glfw.wgl.ARB_create_context_profile = extensionSupportedWGL("WGL_ARB_create_context_profile");
    _glfw.wgl.EXT_create_context_es2_profile = extensionSupportedWGL("WGL_EXT_create_context_es2_profile");
    _glfw.wgl.ARB_create_context_robustness = extensionSupportedWGL("WGL_ARB_create_context_robustness");
    _glfw.wgl.ARB_create_context_no_error = extensionSupportedWGL("WGL_ARB_create_context_no_error");
    _glfw.wgl.EXT_swap_control = extensionSupportedWGL("WGL_EXT_swap_control");
    _glfw.wgl.EXT_colorspace = extensionSupportedWGL("WGL_EXT_colorspace");
    _glfw.wgl.ARB_pixel_format = extensionSupportedWGL("WGL_ARB_pixel_format") && _glfw.wgl.GetPixelFormatAttribivARB;
    _glfw.wgl.ARB_pixel_format_float = extensionSupportedWGL("WGL_ARB_pixel_format_float");
    _glfw.wgl.ARB_context_flush_control = extensionSupportedWGL("WGL_ARB_context_flush_control");
    wglMakeCurrent(pdc, prc);
    wglDeleteContext(rc);
    ReleaseDC(_glfw.win32.helperWindowHandle, dc);
    return true;
}

void
_glfwTerminateWGL(void) {
    if (_glfw.wgl.instance) FreeLibrary(_glfw.wgl.instance);
    _glfw.wgl.instance = NULL;
}

#define SET_ATTRIB(a, v)                                       \
    {                                                          \
        attribs[index++] = a;                                  \
        attribs[index++] = v;                                  \
    }

bool
_glfwCreateContextWGL(_GLFWwindow *window, const _GLFWctxconfig *ctxconfig, const _GLFWfbconfig *fbconfig) {
    HGLRC share = ctxconfig->share ? ctxconfig->share->context.wgl.handle : NULL;
    window->context.wgl.dc = GetDC(window->win32.handle);
    if (!window->context.wgl.dc) {
        _glfwInputError(GLFW_PLATFORM_ERROR, "WGL: Failed to retrieve DC for window");
        return false;
    }
    int format = choose_pixel_format(window, ctxconfig, fbconfig);
    if (!format) return false;
    PIXELFORMATDESCRIPTOR pfd;
    if (!describe_pixel_format(window->context.wgl.dc, format, &pfd)) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to retrieve PFD for selected pixel format");
        return false;
    }
    if (!set_pixel_format(window->context.wgl.dc, format, &pfd)) {
        _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to set selected pixel format");
        return false;
    }
    if (ctxconfig->client == GLFW_OPENGL_API && ctxconfig->forward && !_glfw.wgl.ARB_create_context) {
        _glfwInputError(GLFW_VERSION_UNAVAILABLE, "WGL: A forward compatible OpenGL context requested but WGL_ARB_create_context is unavailable");
        return false;
    }
    if (ctxconfig->client == GLFW_OPENGL_API && ctxconfig->profile && !_glfw.wgl.ARB_create_context_profile) {
        _glfwInputError(GLFW_VERSION_UNAVAILABLE, "WGL: OpenGL profile requested but WGL_ARB_create_context_profile is unavailable");
        return false;
    }
    if (_glfw.wgl.ARB_create_context) {
        int attribs[40];  // every attribute below, set at most once, in pairs, with the terminator
        int index = 0, mask = 0, flags = 0;
        if (ctxconfig->client == GLFW_OPENGL_API) {
            if (ctxconfig->forward) flags |= WGL_CONTEXT_FORWARD_COMPATIBLE_BIT_ARB;
            if (ctxconfig->profile == GLFW_OPENGL_CORE_PROFILE) mask |= WGL_CONTEXT_CORE_PROFILE_BIT_ARB;
            else if (ctxconfig->profile == GLFW_OPENGL_COMPAT_PROFILE) mask |= WGL_CONTEXT_COMPATIBILITY_PROFILE_BIT_ARB;
        } else mask |= WGL_CONTEXT_ES2_PROFILE_BIT_EXT;
        if (ctxconfig->debug) flags |= WGL_CONTEXT_DEBUG_BIT_ARB;
        if (ctxconfig->robustness && _glfw.wgl.ARB_create_context_robustness) {
            if (ctxconfig->robustness == GLFW_NO_RESET_NOTIFICATION) SET_ATTRIB(WGL_CONTEXT_RESET_NOTIFICATION_STRATEGY_ARB, WGL_NO_RESET_NOTIFICATION_ARB)
            else if (ctxconfig->robustness == GLFW_LOSE_CONTEXT_ON_RESET) SET_ATTRIB(WGL_CONTEXT_RESET_NOTIFICATION_STRATEGY_ARB, WGL_LOSE_CONTEXT_ON_RESET_ARB)
            flags |= WGL_CONTEXT_ROBUST_ACCESS_BIT_ARB;
        }
        if (ctxconfig->release && _glfw.wgl.ARB_context_flush_control) {
            if (ctxconfig->release == GLFW_RELEASE_BEHAVIOR_NONE) SET_ATTRIB(WGL_CONTEXT_RELEASE_BEHAVIOR_ARB, WGL_CONTEXT_RELEASE_BEHAVIOR_NONE_ARB)
            else if (ctxconfig->release == GLFW_RELEASE_BEHAVIOR_FLUSH) SET_ATTRIB(WGL_CONTEXT_RELEASE_BEHAVIOR_ARB, WGL_CONTEXT_RELEASE_BEHAVIOR_FLUSH_ARB)
        }
        if (ctxconfig->noerror && _glfw.wgl.ARB_create_context_no_error) SET_ATTRIB(WGL_CONTEXT_OPENGL_NO_ERROR_ARB, true)
        if (ctxconfig->major != 1 || ctxconfig->minor != 0) {
            SET_ATTRIB(WGL_CONTEXT_MAJOR_VERSION_ARB, ctxconfig->major)
            SET_ATTRIB(WGL_CONTEXT_MINOR_VERSION_ARB, ctxconfig->minor)
        }
        if (flags) SET_ATTRIB(WGL_CONTEXT_FLAGS_ARB, flags)
        if (mask) SET_ATTRIB(WGL_CONTEXT_PROFILE_MASK_ARB, mask)
        attribs[index++] = 0;
        attribs[index++] = 0;
        window->context.wgl.handle = wglCreateContextAttribsARB(window->context.wgl.dc, share, attribs);
        if (!window->context.wgl.handle) {
            const DWORD error = GetLastError();
            if (error == (0xc0070000 | ERROR_INVALID_VERSION_ARB))
                _glfwInputError(GLFW_VERSION_UNAVAILABLE, "WGL: Driver does not support OpenGL version %i.%i", ctxconfig->major, ctxconfig->minor);
            else if (error == (0xc0070000 | ERROR_INVALID_PROFILE_ARB))
                _glfwInputError(GLFW_VERSION_UNAVAILABLE, "WGL: Driver does not support the requested OpenGL profile");
            else if (error == (0xc0070000 | ERROR_INCOMPATIBLE_DEVICE_CONTEXTS_ARB))
                _glfwInputError(GLFW_INVALID_VALUE, "WGL: The share context is not compatible with the requested context");
            else _glfwInputErrorWin32(GLFW_VERSION_UNAVAILABLE, "WGL: Failed to create OpenGL context");
            return false;
        }
    } else {
        window->context.wgl.handle = wglCreateContext(window->context.wgl.dc);
        if (!window->context.wgl.handle) {
            _glfwInputErrorWin32(GLFW_VERSION_UNAVAILABLE, "WGL: Failed to create OpenGL context");
            return false;
        }
        if (share && !wglShareLists(share, window->context.wgl.handle)) {
            _glfwInputErrorWin32(GLFW_PLATFORM_ERROR, "WGL: Failed to enable sharing with specified OpenGL context");
            return false;
        }
    }
    window->context.makeCurrent = makeContextCurrentWGL;
    window->context.swapBuffers = swapBuffersWGL;
    window->context.swapInterval = swapIntervalWGL;
    window->context.extensionSupported = extensionSupportedWGL;
    window->context.getProcAddress = getProcAddressWGL;
    window->context.destroy = destroyContextWGL;
    return true;
}
#undef SET_ATTRIB
