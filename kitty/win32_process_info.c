/*
 * win32_process_info.c
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 */

// What Silkie needs to know about other processes on Windows: their working
// directory, command line, environment, executable, memory and parents. The
// working directory and environment are read from the process's parameter
// block, which Windows offers no other way to reach.

#define KITTY_POSIX_REAL_WINSOCK 1
#include "data-types.h"
#include "win32/process.h"
#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <winternl.h>

// Offsets in the 64-bit PEB and RTL_USER_PROCESS_PARAMETERS, which have kept
// their layout since Windows Vista. x64 processes emulated on ARM64 use the
// same 64-bit layout; 32-bit processes keep their working directory in a
// separate 32-bit block, which is not read.
#define PEB_PROCESS_PARAMETERS 0x20
#define PARAMS_CURRENT_DIRECTORY 0x38
#define PARAMS_ENVIRONMENT 0x80
#define PARAMS_ENVIRONMENT_SIZE 0x3F0
// PROCESSINFOCLASS ProcessCommandLineInformation, Windows 8.1 and later
#define PROCESS_COMMAND_LINE_INFORMATION 60

typedef struct {
    USHORT Length, MaximumLength;
    ULONG pad;
    ULONGLONG Buffer;
} UnicodeString64;

static HANDLE
open_process(PyObject *pid_obj, DWORD access) {
    unsigned long pid = PyLong_AsUnsignedLong(pid_obj);
    if (PyErr_Occurred()) return NULL;
    HANDLE h = OpenProcess(access, FALSE, (DWORD)pid);
    if (!h) PyErr_SetFromWindowsErr(0);
    return h;
}

static bool
read_memory(HANDLE h, ULONGLONG address, void *dest, size_t sz) {
    SIZE_T n = 0;
    if (!ReadProcessMemory(h, (LPCVOID)(uintptr_t)address, dest, sz, &n) || n != sz) {
        PyErr_SetFromWindowsErr(0);
        return false;
    }
    return true;
}

static bool
process_parameters(HANDLE h, ULONGLONG *params) {
    PROCESS_BASIC_INFORMATION pbi;
    ULONG len;
    if (NtQueryInformationProcess(h, ProcessBasicInformation, &pbi, sizeof(pbi), &len) < 0) {
        PyErr_SetString(PyExc_OSError, "Could not query the process");
        return false;
    }
    return read_memory(h, (ULONGLONG)(uintptr_t)pbi.PebBaseAddress + PEB_PROCESS_PARAMETERS, params, sizeof(*params));
}

static PyObject *
cwd_of_process(PyObject *self UNUSED, PyObject *pid) {
    HANDLE h = open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ);
    if (!h) return NULL;
    PyObject *ans = NULL;
    ULONGLONG params;
    UnicodeString64 dir;
    if (process_parameters(h, &params) && read_memory(h, params + PARAMS_CURRENT_DIRECTORY, &dir, sizeof(dir))) {
        size_t n = dir.Length / sizeof(WCHAR);
        WCHAR *buf = PyMem_Malloc(sizeof(WCHAR) * (n + 1));
        if (!buf) PyErr_NoMemory();
        else {
            if (read_memory(h, dir.Buffer, buf, n * sizeof(WCHAR))) {
                // The directory ends in a separator, which only a root keeps
                if (n > 3 && buf[n - 1] == L'\\') n--;
                ans = PyUnicode_FromWideChar(buf, (Py_ssize_t)n);
            }
            PyMem_Free(buf);
        }
    }
    CloseHandle(h);
    return ans;
}

static PyObject *
environ_of_process(PyObject *self UNUSED, PyObject *pid) {
    HANDLE h = open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ);
    if (!h) return NULL;
    PyObject *ans = NULL;
    ULONGLONG params, env, size;
    if (process_parameters(h, &params) && read_memory(h, params + PARAMS_ENVIRONMENT, &env, sizeof(env)) &&
        read_memory(h, params + PARAMS_ENVIRONMENT_SIZE, &size, sizeof(size))) {
        WCHAR *buf = size < PY_SSIZE_T_MAX ? PyMem_Malloc((size_t)size + sizeof(WCHAR)) : NULL;
        if (!buf) PyErr_NoMemory();
        else {
            if (read_memory(h, env, buf, (size_t)size)) ans = PyUnicode_FromWideChar(buf, (Py_ssize_t)(size / sizeof(WCHAR)));
            PyMem_Free(buf);
        }
    }
    CloseHandle(h);
    return ans;
}

static PyObject *
cmdline_of_process(PyObject *self UNUSED, PyObject *pid) {
    HANDLE h = open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION);
    if (!h) return NULL;
    ULONG len = 0;
    NtQueryInformationProcess(h, PROCESS_COMMAND_LINE_INFORMATION, NULL, 0, &len);
    PyObject *ans = NULL;
    UNICODE_STRING *s = len ? PyMem_Malloc(len) : NULL;
    if (!s) {
        if (len) PyErr_NoMemory();
        else PyErr_SetString(PyExc_OSError, "Could not read the command line of the process");
    } else if (NtQueryInformationProcess(h, PROCESS_COMMAND_LINE_INFORMATION, s, len, &len) < 0) {
        PyErr_SetString(PyExc_OSError, "Could not read the command line of the process");
    } else {
        WCHAR *cmd = PyMem_Malloc(s->Length + sizeof(WCHAR));
        if (!cmd) PyErr_NoMemory();
        else {
            memcpy(cmd, s->Buffer, s->Length);
            cmd[s->Length / sizeof(WCHAR)] = 0;
            int argc = 0;
            WCHAR **argv = cmd[0] ? CommandLineToArgvW(cmd, &argc) : NULL;
            ans = PyList_New(0);
            for (int i = 0; ans && argv && i < argc; i++) {
                PyObject *a = PyUnicode_FromWideChar(argv[i], -1);
                if (!a || PyList_Append(ans, a) != 0) Py_CLEAR(ans);
                Py_XDECREF(a);
            }
            if (argv) LocalFree(argv);
            PyMem_Free(cmd);
        }
    }
    PyMem_Free(s);
    CloseHandle(h);
    return ans;
}

static PyObject *
abspath_of_process(PyObject *self UNUSED, PyObject *pid) {
    HANDLE h = open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION);
    if (!h) return NULL;
    PyObject *ans = NULL;
    for (DWORD cap = MAX_PATH;; cap *= 2) {
        WCHAR *buf = PyMem_Malloc(sizeof(WCHAR) * cap);
        if (!buf) {
            PyErr_NoMemory();
            break;
        }
        DWORD n = cap;
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) {
            ans = PyUnicode_FromWideChar(buf, n);
            PyMem_Free(buf);
            break;
        }
        PyMem_Free(buf);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || cap > (1u << 20)) {
            PyErr_SetFromWindowsErr(0);
            break;
        }
    }
    CloseHandle(h);
    return ans;
}

static PyObject *
memory_of_process(PyObject *self UNUSED, PyObject *pid) {
    HANDLE h = open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION);
    if (!h) return NULL;
    PROCESS_MEMORY_COUNTERS_EX pmc = {.cb = sizeof(pmc)};
    BOOL ok = GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc));
    CloseHandle(h);
    if (!ok) return PyErr_SetFromWindowsErr(0);
    // The memory the process has committed for itself, as the other platforms
    // report memory that is not shared
    return PyLong_FromSize_t(pmc.PrivateUsage);
}

// Every process as (pid, parent pid), from one snapshot
static PyObject *
process_tree(PyObject *self UNUSED, PyObject *args UNUSED) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return PyErr_SetFromWindowsErr(0);
    PyObject *ans = PyList_New(0);
    PROCESSENTRY32W pe = {.dwSize = sizeof(pe)};
    for (BOOL more = Process32FirstW(snap, &pe); ans && more; more = Process32NextW(snap, &pe)) {
        PyObject *t = Py_BuildValue("kk", (unsigned long)pe.th32ProcessID, (unsigned long)pe.th32ParentProcessID);
        if (!t || PyList_Append(ans, t) != 0) Py_CLEAR(ans);
        Py_XDECREF(t);
    }
    CloseHandle(snap);
    return ans;
}

static PyMethodDef module_methods[] = {
    {"cwd_of_process", (PyCFunction)cwd_of_process, METH_O, ""},
    {"abspath_of_process", (PyCFunction)abspath_of_process, METH_O, ""},
    {"cmdline_of_process", (PyCFunction)cmdline_of_process, METH_O, ""},
    {"environ_of_process", (PyCFunction)environ_of_process, METH_O, ""},
    {"memory_of_process", (PyCFunction)memory_of_process, METH_O, ""},
    {"process_tree", (PyCFunction)process_tree, METH_NOARGS, ""},
    {NULL, NULL, 0, NULL} /* Sentinel */
};

bool
init_win32_process_info(PyObject *module) {
    return PyModule_AddFunctions(module, module_methods) == 0;
}
