/*
 * win32-main.c
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * The launcher on Windows: what main.c does on POSIX for a build run from its
 * source tree. It finds the source tree from its own location, hands
 * `kitty @ ...` and the wrapped kittens to kitten.exe, parses the command line
 * as kitty's fast path does, and runs kitty's Python code in an embedded
 * interpreter. The single instance socket is not used on Windows yet.
 */

#include <Python.h>
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define FOR_LAUNCHER
#include "cli-parser-data_generated.h"

#ifndef KITTY_LIB_PATH
#define KITTY_LIB_PATH "../.."
#endif

static char *
to_utf8(const wchar_t *w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (n <= 0) return NULL;
    char *ans = malloc((size_t)n);
    if (ans) WideCharToMultiByte(CP_UTF8, 0, w, -1, ans, n, NULL, NULL);
    return ans;
}

static wchar_t *
module_path(void) {
    size_t cap = MAX_PATH;
    while (true) {
        wchar_t *buf = malloc(sizeof(wchar_t) * cap);
        if (!buf) return NULL;
        DWORD n = GetModuleFileNameW(NULL, buf, (DWORD)cap);
        if (n == 0) {
            free(buf);
            return NULL;
        }
        if (n < cap) return buf;
        free(buf);
        if (cap > (size_t)MAXDWORD / 2) return NULL;
        cap *= 2;
    }
}

static wchar_t *
full_path(const wchar_t *p) {
    DWORD n = GetFullPathNameW(p, 0, NULL, NULL);
    if (!n) return NULL;
    wchar_t *ans = malloc(sizeof(wchar_t) * n);
    if (ans && !GetFullPathNameW(p, n, ans, NULL)) {
        free(ans);
        return NULL;
    }
    return ans;
}

// Windows 10 1809 (build 17763) is the first with pseudo consoles and AF_UNIX
// sockets. On an older one the extension module would fail to load with a
// message naming a missing entry point, so say what is needed instead.
#define MINIMUM_WINDOWS_BUILD 17763

static bool
windows_is_new_enough(void) {
    // RtlGetVersion() reports the real version, whatever the manifest says
    typedef LONG(WINAPI * rtl_get_version_func)(OSVERSIONINFOW *);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    rtl_get_version_func rtl_get_version = ntdll ? (rtl_get_version_func)(void *)GetProcAddress(ntdll, "RtlGetVersion") : NULL;
    OSVERSIONINFOW v = {.dwOSVersionInfoSize = sizeof(v)};
    if (!rtl_get_version || rtl_get_version(&v) != 0) return true;  // cannot tell: let it try
    if (v.dwMajorVersion != 10) return v.dwMajorVersion > 10;
    if (v.dwBuildNumber >= MINIMUM_WINDOWS_BUILD) return true;
    wchar_t msg[256];  // holds the fixed text and three numbers
    swprintf(msg, sizeof(msg) / sizeof(msg[0]),
             L"Silkie needs Windows 10 version 1809 (build %d) or later. This is Windows %lu.%lu build %lu.",
             MINIMUM_WINDOWS_BUILD, v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    fwprintf(stderr, L"%ls\n", msg);
    MessageBoxW(NULL, msg, L"Silkie", MB_OK | MB_ICONERROR);
    return false;
}

static bool
is_wrapped_kitten(const char *arg) {
    size_t n = strlen(arg);
    const char *list = " " WRAPPED_KITTENS " ";
    for (const char *p = strstr(list, arg); p; p = strstr(p + 1, arg)) {
        if (p[-1] == ' ' && p[n] == ' ') return true;
    }
    return false;
}

// Runs kitten.exe from the launcher's directory with the given arguments and
// exits with its exit code, as main.c replaces itself with kitten.
static void
run_kitten(const wchar_t *exe_dir, int argc, wchar_t **wargv) {
    size_t len = wcslen(exe_dir) + 32;
    for (int i = 1; i < argc; i++) len += 2 * wcslen(wargv[i]) + 3;
    wchar_t *cmd = malloc(sizeof(wchar_t) * len);
    wchar_t *exe = malloc(sizeof(wchar_t) * (wcslen(exe_dir) + 16));
    if (!cmd || !exe) {
        fprintf(stderr, "Out of memory\n");
        exit(1);
    }
    swprintf(exe, wcslen(exe_dir) + 16, L"%ls\\kitten.exe", exe_dir);
    wchar_t *out = cmd;
    out += swprintf(out, len, L"kitten");
    for (int i = 1; i < argc; i++) {
        const wchar_t *a = wargv[i];
        *out++ = L' ';
        *out++ = L'"';
        for (size_t j = 0; a[j]; j++) {
            size_t bs = 0;
            while (a[j] == L'\\') {
                bs++;
                j++;
            }
            if (!a[j]) {
                for (size_t b = 0; b < 2 * bs; b++) *out++ = L'\\';
                break;
            }
            for (size_t b = 0; b < (a[j] == L'"' ? 2 * bs + 1 : bs); b++) *out++ = L'\\';
            *out++ = a[j];
        }
        *out++ = L'"';
    }
    *out = 0;
    STARTUPINFOW si = {.cb = sizeof(si)};
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        fprintf(stderr, "Failed to run %ls: error %lu\n", exe, (unsigned long)GetLastError());
        exit(1);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    exit((int)code);
}

static int
offset_for_plus_subcommand(int argc, char **argv, const char *name) {
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '+') {
            if (strcmp(a + 1, name) == 0) return i;
            if (a[1] == 0 && i + 1 < argc && strcmp(argv[i + 1], name) == 0) return i + 1;
            return 0;
        }
        if (a[0] != '-') return 0;
    }
    return 0;
}

static wchar_t *
join_path(const wchar_t *a, const wchar_t *b) {
    size_t n = wcslen(a) + wcslen(b) + 2;
    wchar_t *ans = malloc(sizeof(wchar_t) * n);
    if (ans) swprintf(ans, n, L"%ls\\%ls", a, b);
    return ans;
}

static bool
is_dir(const wchar_t *p) {
    DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// The configuration directory: SILKIE_CONFIG_DIRECTORY, else silkie in
// XDG_CONFIG_HOME when that exists, for dotfiles shared with other systems,
// else silkie in the roaming application data folder, made if need be.
static wchar_t *
config_dir(void) {
    const wchar_t *q = _wgetenv(L"SILKIE_CONFIG_DIRECTORY");
    if (q && q[0]) return full_path(q);
    q = _wgetenv(L"XDG_CONFIG_HOME");
    if (q && q[0]) {
        wchar_t *x = join_path(q, L"silkie");
        if (x && is_dir(x)) {
            wchar_t *ans = full_path(x);
            free(x);
            return ans;
        }
        free(x);
    }
    q = _wgetenv(L"APPDATA");
    wchar_t *base = NULL;
    if (q && q[0]) base = _wcsdup(q);
    else if ((q = _wgetenv(L"USERPROFILE")) && q[0]) base = join_path(q, L"AppData\\Roaming");
    if (!base) return NULL;
    wchar_t *ans = join_path(base, L"silkie");
    free(base);
    if (ans && !is_dir(ans) && !CreateDirectoryW(ans, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
        free(ans);
        return NULL;
    }
    return ans;
}

#define SET(dict, key, val)                                      \
    {                                                            \
        PyObject *v_ = (val);                                    \
        if (!v_ || PyDict_SetItemString(dict, key, v_) != 0) {   \
            Py_XDECREF(v_);                                      \
            PyErr_Print();                                       \
            return false;                                        \
        }                                                        \
        Py_DECREF(v_);                                           \
    }

static bool
set_kitty_run_data(const wchar_t *exe_dir, CLISpec *cli_spec) {
    PyObject *d = PyDict_New();
    if (!d) {
        PyErr_Print();
        return false;
    }
    SET(d, "bundle_exe_dir", PyUnicode_FromWideChar(exe_dir, -1));
    SET(d, "live_upgrade_version", PyUnicode_FromString("silkie-live-upgrade-2"));
    SET(d, "from_source", Py_NewRef(Py_True));
    SET(d, "launched_by_launch_services", Py_NewRef(Py_False));
    SET(d, "is_quick_access_terminal_app", Py_NewRef(Py_False));
    PyObject *flags = cli_parse_result_as_python(cli_spec);
    if (!flags) {
        if (PyErr_Occurred()) PyErr_Print();
        Py_DECREF(d);
        return false;
    }
    SET(d, "cli_flags", flags);
    wchar_t *cdir = config_dir();
    if (cdir) {
        PyObject *c = PyUnicode_FromWideChar(cdir, -1);
        free(cdir);
        SET(d, "config_dir", c);
    }
    int ret = PySys_SetObject("kitty_run_data", d);
    Py_DECREF(d);
    if (ret != 0) {
        PyErr_Print();
        return false;
    }
    return true;
}
#undef SET

int
wmain(int argc, wchar_t **wargv) {
    if (!windows_is_new_enough()) return 1;
    wchar_t *exe = module_path();
    if (!exe) {
        fprintf(stderr, "Could not find the launcher's own path\n");
        return 1;
    }
    wchar_t *exe_dir = _wcsdup(exe);
    if (!exe_dir) return 1;
    wchar_t *slash = wcsrchr(exe_dir, L'\\');
    if (slash) *slash = 0;

    char **argv = calloc((size_t)argc + 1, sizeof(char *));
    if (!argv) return 1;
    for (int i = 0; i < argc; i++) {
        if (!(argv[i] = to_utf8(wargv[i]))) {
            fprintf(stderr, "Could not convert the command line to UTF-8\n");
            return 1;
        }
    }
    if (argc > 1 && argv[1][0] == '@') run_kitten(exe_dir, argc, wargv);
    int offset = offset_for_plus_subcommand(argc, argv, "kitten");
    if (offset && argc > offset + 1 && is_wrapped_kitten(argv[offset + 1])) run_kitten(exe_dir, argc - offset, wargv + offset);

    RAII_CLISpec(cli_spec);
    parse_cli_for_kitty(&cli_spec, argc, argv);
    if (cli_spec.errmsg) {
        fprintf(stderr, "%s\n", cli_spec.errmsg);
        return 1;
    }
    if (get_bool_cli_val(&cli_spec, "version")) {
        printf("silkie %s created by Bitaskáld, forked from kitty by Kovid Goyal\n", KITTY_VERSION);
        return 0;
    }

    size_t n = wcslen(exe_dir) + strlen(KITTY_LIB_PATH) + 2;
    wchar_t *lib_rel = malloc(sizeof(wchar_t) * n);
    if (!lib_rel) return 1;
    swprintf(lib_rel, n, L"%ls\\%hs", exe_dir, KITTY_LIB_PATH);
    wchar_t *lib_dir = full_path(lib_rel);
    free(lib_rel);
    if (!lib_dir) return 1;

    PyStatus status;
    PyPreConfig preconfig;
    PyPreConfig_InitPythonConfig(&preconfig);
    preconfig.utf8_mode = 1;
    status = Py_PreInitialize(&preconfig);
    if (PyStatus_Exception(status)) Py_ExitStatusException(status);
    PyConfig config;
    PyConfig_InitPythonConfig(&config);
    config.parse_argv = 0;
    config.optimization_level = 2;
    status = PyConfig_SetArgv(&config, argc, wargv);
    if (PyStatus_Exception(status)) goto fail;
    status = PyConfig_SetString(&config, &config.executable, exe);
    if (PyStatus_Exception(status)) goto fail;
    status = PyConfig_SetString(&config, &config.run_filename, lib_dir);
    if (PyStatus_Exception(status)) goto fail;
    status = Py_InitializeFromConfig(&config);
    if (PyStatus_Exception(status)) goto fail;
    PyConfig_Clear(&config);
    if (!set_kitty_run_data(exe_dir, &cli_spec)) return 1;
    PySys_SetObject("frozen", Py_False);
    // Parts of the shared parser that only main.c uses
    (void)parse_cli_for_panel_kitten;
    (void)output_for_testing;
    (void)get_string_cli_val;
    return Py_RunMain();
fail:
    PyConfig_Clear(&config);
    if (PyStatus_IsExit(status)) return status.exitcode;
    Py_ExitStatusException(status);
}
