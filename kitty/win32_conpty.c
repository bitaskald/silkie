/*
 * win32_conpty.c
 * Copyright (C) 2026 Bitaskáld
 *
 * Distributed under terms of the GPL3 license.
 *
 * Children in Windows pseudo consoles (ConPTY).
 *
 * kitty's I/O thread poll()s every child's pty master. A pseudo console talks
 * over two anonymous pipes, which cannot be polled, so each child gets a
 * connected pair of sockets: kitty owns one end as the child's "master fd",
 * and three threads serve the other:
 *
 *  - the reader copies the console's output pipe to the socket. When the pipe
 *    breaks it shuts the socket down for writing, which kitty reads as the
 *    hangup of a pty;
 *  - the writer copies the socket to the console's input pipe. When kitty
 *    closes its end it closes the pseudo console, which ends the processes
 *    attached to it, as a hangup does on POSIX;
 *  - the waiter closes the pseudo console when the process kitty started
 *    exits, as the kernel hangs up a pty when its session leader exits. Closing
 *    flushes the console's remaining output and breaks the output pipe.
 *
 * The socket blocks the pumps when kitty does not keep up, so output is never
 * dropped: the console host in turn blocks the program writing.
 */

#ifdef _WIN32
// The real Winsock headers, see sys/socket.h
#define KITTY_POSIX_REAL_WINSOCK 1

#include "data-types.h"
#include "win32/process.h"
#include <sys/ioctl.h>

typedef struct ConPty {
    int fd;       // kitty's end of the socket pair, -1 once kitty closed it
    int pump_fd;  // the pumps' end
    HPCON console;
    bool console_closed;
    SRWLOCK lock;  // guards console and console_closed
    HANDLE input_write, output_read;
    HANDLE process, thread;
    pid_t pid;
    struct winsize size;
    bool resumed;
    LONG refs;  // one per pump thread
} ConPty;

static SRWLOCK registry_lock = SRWLOCK_INIT;
static ConPty **registry = NULL;
static size_t registry_count = 0, registry_capacity = 0;

static ConPty *
find_locked(int fd) {
    for (size_t i = 0; i < registry_count; i++)
        if (registry[i]->fd == fd) return registry[i];
    return NULL;
}

static bool
register_conpty(ConPty *c) {
    AcquireSRWLockExclusive(&registry_lock);
    if (registry_count >= registry_capacity) {
        size_t cap = registry_capacity ? registry_capacity * 2 : 16;
        ConPty **n = cap > SIZE_MAX / sizeof(ConPty *) ? NULL : realloc(registry, cap * sizeof(ConPty *));
        if (!n) {
            ReleaseSRWLockExclusive(&registry_lock);
            return false;
        }
        registry = n;
        registry_capacity = cap;
    }
    registry[registry_count++] = c;
    ReleaseSRWLockExclusive(&registry_lock);
    return true;
}

static void
unregister_conpty(ConPty *c) {
    AcquireSRWLockExclusive(&registry_lock);
    for (size_t i = 0; i < registry_count; i++) {
        if (registry[i] == c) {
            registry[i] = registry[--registry_count];
            break;
        }
    }
    ReleaseSRWLockExclusive(&registry_lock);
}

static void
close_console(ConPty *c) {
    AcquireSRWLockExclusive(&c->lock);
    bool do_close = !c->console_closed;
    c->console_closed = true;
    HPCON console = c->console;
    ReleaseSRWLockExclusive(&c->lock);
    // ClosePseudoConsole() waits for the console's output to be read, which the
    // reader thread keeps doing, so it is not called with the lock held.
    if (do_close) ClosePseudoConsole(console);
}

static void
release(ConPty *c) {
    if (InterlockedDecrement(&c->refs) != 0) return;
    unregister_conpty(c);
    close_console(c);
    if (c->input_write) CloseHandle(c->input_write);
    if (c->output_read) CloseHandle(c->output_read);
    if (c->process) CloseHandle(c->process);
    if (c->thread) CloseHandle(c->thread);
    if (c->pump_fd > -1) sock_close(c->pump_fd);
    free(c);
}

// The size of the pumps' copy buffers; any size works, this one matches a pty's
#define PUMP_BUFFER_SIZE (64 * 1024)

static unsigned __stdcall
reader_thread(void *p) {
    ConPty *c = p;
    char *buf = malloc(PUMP_BUFFER_SIZE);
    // Once kitty has closed its end the output is read and dropped: closing the
    // pseudo console waits for its output to be read.
    bool discard = buf == NULL;
    char spill[4096];  // only for draining when the buffer could not be allocated
    char *target = buf ? buf : spill;
    DWORD target_size = buf ? PUMP_BUFFER_SIZE : sizeof(spill);
    while (true) {
        DWORD n = 0;
        if (!ReadFile(c->output_read, target, target_size, &n, NULL) || !n) break;
        const char *q = target;
        while (n && !discard) {
            ssize_t w = sock_write(c->pump_fd, q, n);
            if (w < 0) {
                if (errno == EINTR) continue;
                discard = true;
                break;
            }
            q += w;
            n -= (DWORD)w;
        }
    }
    free(buf);
    kitty_shutdown(c->pump_fd, SHUT_WR);
    release(c);
    return 0;
}

static unsigned __stdcall
writer_thread(void *p) {
    ConPty *c = p;
    char *buf = malloc(PUMP_BUFFER_SIZE);
    while (buf) {
        ssize_t n = sock_read(c->pump_fd, buf, PUMP_BUFFER_SIZE);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        const char *q = buf;
        while (n > 0) {
            DWORD w = 0;
            if (!WriteFile(c->input_write, q, (DWORD)n, &w, NULL)) goto done;
            q += w;
            n -= w;
        }
    }
done:
    free(buf);
    // kitty closed the terminal: hang it up
    close_console(c);
    release(c);
    return 0;
}

static unsigned __stdcall
waiter_thread(void *p) {
    ConPty *c = p;
    WaitForSingleObject(c->process, INFINITE);
    close_console(c);
    release(c);
    return 0;
}

int
kitty_conpty_ioctl(int fd, unsigned long request, void *arg, bool *handled) {
    if (request != TIOCSWINSZ && request != TIOCGWINSZ) return 0;
    AcquireSRWLockShared(&registry_lock);
    ConPty *c = find_locked(fd);
    if (!c) {
        ReleaseSRWLockShared(&registry_lock);
        return 0;
    }
    *handled = true;
    int ret = 0;
    struct winsize *ws = arg;
    if (request == TIOCGWINSZ) *ws = c->size;
    else {
        AcquireSRWLockShared(&c->lock);
        HRESULT hr = c->console_closed ? E_HANDLE : ResizePseudoConsole(c->console, (COORD){.X = (SHORT)ws->ws_col, .Y = (SHORT)ws->ws_row});
        ReleaseSRWLockShared(&c->lock);
        if (SUCCEEDED(hr)) c->size = *ws;
        else {
            errno = hr == E_HANDLE ? EIO : EINVAL;
            ret = -1;
        }
    }
    ReleaseSRWLockShared(&registry_lock);
    return ret;
}

pid_t
kitty_conpty_root_pid(int fd) {
    AcquireSRWLockShared(&registry_lock);
    ConPty *c = find_locked(fd);
    pid_t ans = c ? c->pid : 0;
    ReleaseSRWLockShared(&registry_lock);
    return ans;
}

// Called by sock_close() before kitty's end is closed, so that a new socket
// that reuses the handle value is not taken for this child.
void
kitty_conpty_forget(int fd) {
    AcquireSRWLockExclusive(&registry_lock);
    ConPty *c = find_locked(fd);
    if (c) c->fd = -1;
    ReleaseSRWLockExclusive(&registry_lock);
}

// Command lines {{{
// Appends one argument quoted so that CommandLineToArgvW() and the CRT parse it
// back unchanged.
static bool
append_arg(wchar_t **buf, size_t *len, size_t *cap, const wchar_t *arg) {
    size_t n = wcslen(arg);
    // Worst case every character is a backslash doubled, plus quotes and a space
    if (n > (SIZE_MAX / sizeof(wchar_t) - 4) / 2) return false;
    size_t need = *len + 2 * n + 4;
    if (need > *cap) {
        size_t cap2 = *cap ? *cap : 256;
        while (cap2 < need) cap2 *= 2;
        wchar_t *nb = realloc(*buf, cap2 * sizeof(wchar_t));
        if (!nb) return false;
        *buf = nb;
        *cap = cap2;
    }
    wchar_t *out = *buf + *len;
    if (*len) *out++ = L' ';
    bool needs_quotes = !n || wcspbrk(arg, L" \t\n\v\"") != NULL;
    if (!needs_quotes) {
        memcpy(out, arg, n * sizeof(wchar_t));
        out += n;
    } else {
        *out++ = L'"';
        for (size_t i = 0; i < n; i++) {
            size_t backslashes = 0;
            while (i < n && arg[i] == L'\\') {
                backslashes++;
                i++;
            }
            if (i == n) {
                // Backslashes before the closing quote are doubled
                for (size_t b = 0; b < 2 * backslashes; b++) *out++ = L'\\';
                break;
            }
            if (arg[i] == L'"') {
                for (size_t b = 0; b < 2 * backslashes + 1; b++) *out++ = L'\\';
            } else {
                for (size_t b = 0; b < backslashes; b++) *out++ = L'\\';
            }
            *out++ = arg[i];
        }
        *out++ = L'"';
    }
    *out = 0;
    *len = (size_t)(out - *buf);
    return true;
}

static int
compare_env(const void *a, const void *b) {
    return _wcsicmp(*(const wchar_t *const *)a, *(const wchar_t *const *)b);
}

// A sorted, double NUL terminated UTF-16 environment block
static wchar_t *
environment_block(PyObject *env) {
    Py_ssize_t n = PyTuple_GET_SIZE(env);
    wchar_t **items = calloc((size_t)n + 1, sizeof(wchar_t *));
    if (!items) {
        PyErr_NoMemory();
        return NULL;
    }
    size_t total = 1;
    wchar_t *block = NULL;
    for (Py_ssize_t i = 0; i < n; i++) {
        PyObject *x = PyTuple_GET_ITEM(env, i);
        if (!PyUnicode_Check(x)) {
            PyErr_SetString(PyExc_TypeError, "environment entries must be strings");
            goto end;
        }
        items[i] = PyUnicode_AsWideCharString(x, NULL);
        if (!items[i]) goto end;
        total += wcslen(items[i]) + 1;
    }
    qsort(items, (size_t)n, sizeof(wchar_t *), compare_env);
    block = malloc(total * sizeof(wchar_t));
    if (!block) {
        PyErr_NoMemory();
        goto end;
    }
    wchar_t *p = block;
    for (Py_ssize_t i = 0; i < n; i++) {
        size_t len = wcslen(items[i]);
        memcpy(p, items[i], (len + 1) * sizeof(wchar_t));
        p += len + 1;
    }
    *p = 0;
    if (!n) block[1] = 0;  // an empty block is two NULs
end:
    for (Py_ssize_t i = 0; i < n; i++) PyMem_Free(items[i]);
    free(items);
    return block;
}
// }}}

static PyObject *
spawn_conpty(PyObject *self UNUSED, PyObject *args) {
    PyObject *exe, *cwd, *argv, *env;
    unsigned int cols, rows;
    int start_suspended = 1;
    unsigned int console_flags = 0;
    if (!PyArg_ParseTuple(args, "UUO!O!II|pI", &exe, &cwd, &PyTuple_Type, &argv, &PyTuple_Type, &env, &cols, &rows, &start_suspended, &console_flags)) return NULL;
    if (!PyTuple_GET_SIZE(argv)) {
        PyErr_SetString(PyExc_ValueError, "argv must not be empty");
        return NULL;
    }
    if (cols < 1 || rows < 1 || cols > SHRT_MAX || rows > SHRT_MAX) {
        // COORD holds the size of a console as SHORTs
        PyErr_SetString(PyExc_ValueError, "terminal size out of range for a pseudo console");
        return NULL;
    }
    ConPty *c = calloc(1, sizeof(ConPty));
    if (!c) return PyErr_NoMemory();
    c->fd = -1;
    c->pump_fd = -1;
    InitializeSRWLock(&c->lock);
    c->size = (struct winsize){.ws_row = (unsigned short)rows, .ws_col = (unsigned short)cols};
    wchar_t *cmdline = NULL, *wcwd = NULL, *wexe = NULL, *block = NULL;
    size_t cmd_len = 0, cmd_cap = 0;
    HANDLE input_read = NULL, output_write = NULL, job = NULL;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = NULL;
    int fds[2] = {-1, -1};
    PyObject *ans = NULL;
    HRESULT hr;

#define WIN_FAIL(what)                                                  \
    {                                                                   \
        PyErr_SetFromWindowsErr((int)GetLastError()); \
        (void)(what);                                                   \
        goto end;                                                       \
    }
    if (!CreatePipe(&input_read, &c->input_write, NULL, 0)) WIN_FAIL("CreatePipe");
    if (!CreatePipe(&c->output_read, &output_write, NULL, 0)) WIN_FAIL("CreatePipe");
    hr = CreatePseudoConsole((COORD){.X = (SHORT)cols, .Y = (SHORT)rows}, input_read, output_write, console_flags, &c->console);
    if (FAILED(hr)) {
        PyErr_Format(PyExc_OSError, "CreatePseudoConsole() failed with error: 0x%lx", (unsigned long)hr);
        goto end;
    }
    // The console host has its own copies of its ends of the pipes
    CloseHandle(input_read);
    input_read = NULL;
    CloseHandle(output_write);
    output_write = NULL;

    SIZE_T attrs_size = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attrs_size);
    attrs = malloc(attrs_size);
    if (!attrs) {
        PyErr_NoMemory();
        goto end;
    }
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrs_size)) WIN_FAIL("InitializeProcThreadAttributeList");
    if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, c->console, sizeof(c->console), NULL, NULL))
        WIN_FAIL("UpdateProcThreadAttribute");

    for (Py_ssize_t i = 0; i < PyTuple_GET_SIZE(argv); i++) {
        PyObject *a = PyTuple_GET_ITEM(argv, i);
        // The program kitty resolved replaces argv[0], as execve() runs exe
        wchar_t *w = PyUnicode_AsWideCharString(i ? a : exe, NULL);
        if (!w) goto end;
        bool ok = append_arg(&cmdline, &cmd_len, &cmd_cap, w);
        PyMem_Free(w);
        if (!ok) {
            PyErr_NoMemory();
            goto end;
        }
    }
    if (!(wcwd = PyUnicode_AsWideCharString(cwd, NULL))) goto end;
    if (!(wexe = PyUnicode_AsWideCharString(exe, NULL))) goto end;
    if (!(block = environment_block(env))) goto end;

    STARTUPINFOEXW si = {.StartupInfo = {.cb = sizeof(STARTUPINFOEXW)}, .lpAttributeList = attrs};
    // Keep the child from being handed Silkie's own standard handles, which may
    // be redirected: with the flag and no handles, it takes the pseudo console's.
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    PROCESS_INFORMATION pi = {0};
    // The job holds the child and everything it starts, which is the process
    // group that kill() of a negative pid signals.
    job = CreateJobObjectW(NULL, NULL);
    if (!job) WIN_FAIL("CreateJobObject");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {.BasicLimitInformation = {.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK}};
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    BOOL ok;
    Py_BEGIN_ALLOW_THREADS;
    ok = CreateProcessW(
        NULL, cmdline, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED, block,
        *wcwd ? wcwd : NULL, &si.StartupInfo, &pi);
    Py_END_ALLOW_THREADS;
    if (!ok) {
        PyErr_SetExcFromWindowsErrWithFilenameObject(PyExc_OSError, GetLastError(), exe);
        goto end;
    }
    // Into the job while suspended, so that everything the child starts is in it too
    AssignProcessToJobObject(job, pi.hProcess);
    c->process = pi.hProcess;
    c->thread = pi.hThread;
    c->pid = (pid_t)pi.dwProcessId;

    HANDLE table_handle = NULL;
    if (!DuplicateHandle(GetCurrentProcess(), pi.hProcess, GetCurrentProcess(), &table_handle, 0, FALSE, DUPLICATE_SAME_ACCESS))
        WIN_FAIL("DuplicateHandle");
    if (!kitty_win32_register_child(c->pid, table_handle, job)) {
        CloseHandle(table_handle);
        PyErr_SetFromErrno(PyExc_OSError);
        TerminateProcess(pi.hProcess, 1);
        goto end;
    }
    job = NULL;  // owned by the process table now

    if (kitty_socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
        PyErr_SetFromErrno(PyExc_OSError);
        TerminateProcess(pi.hProcess, 1);
        goto end;
    }
    c->fd = fds[0];
    c->pump_fd = fds[1];
    fds[0] = fds[1] = -1;
    if (kitty_socket_set_nonblocking(c->fd, true) != 0) {
        PyErr_SetFromErrno(PyExc_OSError);
        TerminateProcess(pi.hProcess, 1);
        goto end;
    }
    if (!register_conpty(c)) {
        PyErr_NoMemory();
        TerminateProcess(pi.hProcess, 1);
        goto end;
    }
    int kitty_fd = c->fd;
    c->refs = 3;
    unsigned (__stdcall *threads[3])(void *) = {reader_thread, writer_thread, waiter_thread};
    for (int i = 0; i < 3; i++) {
        HANDLE t = (HANDLE)_beginthreadex(NULL, 0, threads[i], c, 0, NULL);
        if (t) {
            CloseHandle(t);
            continue;
        }
        // The threads already running own the object; the missing ones' references go
        PyErr_SetFromErrno(PyExc_OSError);
        TerminateProcess(pi.hProcess, 1);
        close_console(c);
        for (int j = i; j < 3; j++) release(c);
        c = NULL;
        goto end;
    }
    if (!start_suspended) {
        c->resumed = true;
        ResumeThread(pi.hThread);
    }
    ans = Py_BuildValue("ii", (int)pi.dwProcessId, kitty_fd);
    c = NULL;  // owned by its threads
#undef WIN_FAIL
end:
    if (c) {
        if (c->console) ClosePseudoConsole(c->console);
        if (c->input_write) CloseHandle(c->input_write);
        if (c->output_read) CloseHandle(c->output_read);
        if (c->process) CloseHandle(c->process);
        if (c->thread) CloseHandle(c->thread);
        if (c->fd > -1) sock_close(c->fd);
        if (c->pump_fd > -1) sock_close(c->pump_fd);
        unregister_conpty(c);
        free(c);
    }
    if (input_read) CloseHandle(input_read);
    if (output_write) CloseHandle(output_write);
    if (job) CloseHandle(job);
    if (fds[0] > -1) sock_close(fds[0]);
    if (fds[1] > -1) sock_close(fds[1]);
    if (attrs) {
        DeleteProcThreadAttributeList(attrs);
        free(attrs);
    }
    free(cmdline);
    free(block);
    PyMem_Free(wcwd);
    PyMem_Free(wexe);
    return ans;
}

static PyObject *
conpty_resume(PyObject *self UNUSED, PyObject *args) {
    int fd;
    if (!PyArg_ParseTuple(args, "i", &fd)) return NULL;
    AcquireSRWLockExclusive(&registry_lock);
    ConPty *c = find_locked(fd);
    bool found = c != NULL;
    if (c && !c->resumed) {
        c->resumed = true;
        ResumeThread(c->thread);
    }
    ReleaseSRWLockExclusive(&registry_lock);
    if (!found) {
        PyErr_Format(PyExc_KeyError, "No pseudo console for fd: %d", fd);
        return NULL;
    }
    Py_RETURN_NONE;
}

// The parts of os that Python does not offer on Windows, from the emulation in win32_posix.c
static PyObject *
py_tcgetpgrp(PyObject *self UNUSED, PyObject *args) {
    int fd;
    if (!PyArg_ParseTuple(args, "i", &fd)) return NULL;
    pid_t ans = tcgetpgrp(fd);
    if (ans < 0) return PyErr_SetFromErrno(PyExc_OSError);
    return PyLong_FromLong(ans);
}

static PyObject *
py_killpg(PyObject *self UNUSED, PyObject *args) {
    int pgrp, sig;
    if (!PyArg_ParseTuple(args, "ii", &pgrp, &sig)) return NULL;
    if (killpg(pgrp, sig) != 0) return PyErr_SetFromErrno(PyExc_OSError);
    Py_RETURN_NONE;
}

static PyMethodDef module_methods[] = {
    {"tcgetpgrp", py_tcgetpgrp, METH_VARARGS, "tcgetpgrp(fd): the foreground process of a pseudo console"},
    {"killpg", py_killpg, METH_VARARGS, "killpg(pgrp, sig): signal a process and the processes under it, see kill() in win32_posix.c"},
    {"spawn_conpty", spawn_conpty, METH_VARARGS,
     "spawn_conpty(exe, cwd, argv, env, cols, rows, start_suspended=True) -> (pid, fd)\n\n"
     "Start a program in a new pseudo console. fd is a non-blocking socket that carries the terminal's I/O, as a pty "
     "master does. A child started suspended runs once conpty_resume(fd) is called."},
    {"conpty_resume", conpty_resume, METH_VARARGS, "conpty_resume(fd): let a child started suspended run"},
    {NULL, NULL, 0, NULL} /* Sentinel */
};

bool
init_win32_conpty(PyObject *module) {
    kitty_win32_install_crash_reporter();
    return PyModule_AddFunctions(module, module_methods) == 0;
}

#endif  // _WIN32
