// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2026-04-27
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

/*
 * ProXPL Standard Library - Process Module
 * Environment variables, current directory, process-level info.
 */

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #include <psapi.h>
  #include <direct.h>
  #define getcwd _getcwd
#else
  #include <unistd.h>
  #include <sys/resource.h>
  #include <sys/types.h>
  #include <sys/wait.h>
  #include <errno.h>
  #include <fcntl.h>
#endif

#include "../../include/common.h"
#include "../../include/vm.h"
#include "../../include/value.h"
#include "../../include/object.h"

extern VM vm;

static void defineModuleFn(ObjModule* module, const char* name, NativeFn fn) {
    ObjString* nameObj = copyString(name, (int)strlen(name));
    push(&vm, OBJ_VAL(nameObj));
    push(&vm, OBJ_VAL(newNative(fn)));
    tableSet(&module->exports, nameObj, peek(&vm, 0));
    pop(&vm);
    pop(&vm);
}

// process.env_get(name) -> string | nil
static Value native_env_get(int argCount, Value* args) {
    if (argCount < 1 || !IS_STRING(args[0])) return NIL_VAL;
    const char* name = AS_CSTRING(args[0]);
    if (!name || name[0] == '\0') return NIL_VAL;
    const char* val = getenv(name);
    if (!val) return NIL_VAL;
    return OBJ_VAL(copyString(val, (int)strlen(val)));
}

// process.env_set(name, value) -> bool
static Value native_env_set(int argCount, Value* args) {
    if (argCount < 2 || !IS_STRING(args[0]) || !IS_STRING(args[1])) return BOOL_VAL(false);
    const char* name = AS_CSTRING(args[0]);
    const char* val = AS_CSTRING(args[1]);
    if (!name || name[0] == '\0' || !val) return BOOL_VAL(false);
#ifdef _WIN32
    errno_t rc = _putenv_s(name, val);
    BOOL ok = SetEnvironmentVariableA(name, val);
    return BOOL_VAL(rc == 0 && ok != 0);
#else
    int rc = setenv(name, val, 1);
    return BOOL_VAL(rc == 0);
#endif
}

// process.cwd() -> string
static Value native_cwd(int argCount, Value* args) {
    (void)argCount; (void)args;
    char* cwd = getcwd(NULL, 0);
    if (!cwd) return NIL_VAL;
    ObjString* res = copyString(cwd, (int)strlen(cwd));
    free(cwd);
    return OBJ_VAL(res);
}

// process.pid() -> number
static Value native_pid(int argCount, Value* args) {
    (void)argCount; (void)args;
#ifdef _WIN32
    return NUMBER_VAL((double)GetCurrentProcessId());
#else
    return NUMBER_VAL((double)getpid());
#endif
}

// process.cpu_count() -> number  (logical cores)
static Value native_cpu_count(int argCount, Value* args) {
    (void)argCount; (void)args;
#ifdef _WIN32
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return NUMBER_VAL((double)si.dwNumberOfProcessors);
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return NUMBER_VAL(n > 0 ? (double)n : 1.0);
#endif
}

// process.memory_usage() -> number  (bytes, current process RSS)
static Value native_memory_usage(int argCount, Value* args) {
    (void)argCount; (void)args;
#ifdef _WIN32
    typedef BOOL (WINAPI *PGPMI)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
    HMODULE hPsapi = LoadLibraryA("psapi.dll");
    if (hPsapi) {
        PGPMI fn = (PGPMI)GetProcAddress(hPsapi, "GetProcessMemoryInfo");
        if (fn) {
            PROCESS_MEMORY_COUNTERS pmc;
            if (fn(GetCurrentProcess(), &pmc, sizeof(pmc))) {
                FreeLibrary(hPsapi);
                return NUMBER_VAL((double)pmc.WorkingSetSize);
            }
        }
        FreeLibrary(hPsapi);
    }
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0) {
#ifdef __APPLE__
        return NUMBER_VAL((double)ru.ru_maxrss);
#else
        return NUMBER_VAL((double)ru.ru_maxrss * 1024.0);
#endif
    }
#endif
    return NUMBER_VAL(0);
}

// process.exit(code) -> never
static Value native_process_exit(int argCount, Value* args) {
    int code = 0;
    if (argCount >= 1 && IS_NUMBER(args[0])) {
        double raw = AS_NUMBER(args[0]);
        if (isfinite(raw) && raw >= (double)INT_MIN && raw <= (double)INT_MAX) {
            code = (int)raw;
        }
    }
    exit(code);
}


// -------------------------------------------------------------------
// Shell-free program execution: process.exec_file / exec_output
//
// These run a program directly with an argument vector -- NO shell is
// involved, so argument values containing spaces, ';', '|', '$()' etc.
// are passed verbatim to the child and cannot be interpreted as shell
// syntax. This is the safe primitive for running external programs
// with data that may be untrusted (cf. Rust's std::process::Command,
// Go's exec.Command). The older string-based entry points
// (sys.exec/sys.execute/os.exec) pass one command string through a
// shell (system()/popen) and are retained for compatibility with
// existing programs that intentionally use shell features; prefer
// exec_file/exec_output whenever the command is constructed from data.
//
//   process.exec_file(program, args)  -> exit code (number), or null
//                                        if the program could not be
//                                        spawned. Child inherits this
//                                        process's stdio. Termination
//                                        by signal yields 128+signo
//                                        on POSIX (shell convention).
//   process.exec_output(program, args) -> captured stdout (string),
//                                        or null on spawn failure or
//                                        output over the safety cap.
//
// `program` is resolved via PATH on POSIX (execvp) / CreateProcess
// search rules on Windows. `args` is a list (or tensor of numbers) of
// argument strings; numbers are formatted with %.17g. A null args
// value means no arguments.
// -------------------------------------------------------------------

#define PROX_EXEC_OUTPUT_MAX (64u * 1024u * 1024u)

typedef struct {
    char** argv; /* NULL-terminated; argv[0] is the program */
    int count;   /* number of arguments excluding argv[0] */
} ProxArgv;

static void proxArgvFree(ProxArgv* a) {
    if (!a || !a->argv) return;
    for (int i = 0; i <= a->count; i++) free(a->argv[i]);
    free(a->argv);
    a->argv = NULL;
    a->count = 0;
}

static char* proxDupRange(const char* s, size_t len) {
    char* copy = (char*)malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

static char* proxValueToArgString(Value v) {
    if (IS_STRING(v)) {
        ObjString* s = AS_STRING(v);
        return proxDupRange(s->chars, (size_t)s->length);
    }
    if (IS_NUMBER(v)) {
        char buf[40];
        snprintf(buf, sizeof(buf), "%.17g", AS_NUMBER(v));
        return proxDupRange(buf, strlen(buf));
    }
    return NULL;
}

static bool proxBuildArgv(Value programVal, Value argsVal, ProxArgv* out) {
    out->argv = NULL;
    out->count = 0;
    if (!IS_STRING(programVal)) return false;
    ObjString* program = AS_STRING(programVal);
    if (program->length == 0) return false;

    int argCount = 0;
    ObjList* list = NULL;
    ObjTensor* tensor = NULL;
    if (IS_NULL(argsVal)) {
        argCount = 0;
    } else if (IS_LIST(argsVal)) {
        list = AS_LIST(argsVal);
        argCount = list->count;
    } else if (IS_TENSOR(argsVal)) {
        tensor = AS_TENSOR(argsVal);
        argCount = tensor->size;
    } else {
        return false;
    }
    if (argCount < 0 || argCount > 100000) return false;

    out->argv = (char**)calloc((size_t)argCount + 2, sizeof(char*));
    if (!out->argv) return false;
    out->count = argCount;

    out->argv[0] = proxDupRange(program->chars, (size_t)program->length);
    if (!out->argv[0]) { proxArgvFree(out); return false; }

    for (int i = 0; i < argCount; i++) {
        char* arg = NULL;
        if (tensor) {
            char buf[40];
            snprintf(buf, sizeof(buf), "%.17g", tensor->data[i]);
            arg = proxDupRange(buf, strlen(buf));
        } else {
            arg = proxValueToArgString(list->items[i]);
        }
        if (!arg) { proxArgvFree(out); return false; }
        out->argv[i + 1] = arg;
    }
    out->argv[argCount + 1] = NULL;
    return true;
}

#ifndef _WIN32

/* Fork+execvp with an error pipe: the write end is close-on-exec, so
 * a successful exec closes it silently while a failed execvp lets the
 * child report errno before _exit. Returns true when exec failed. */
static bool proxReadExecError(int fd) {
    int childErrno = 0;
    size_t got = 0;
    while (got < sizeof(childErrno)) {
        ssize_t n = read(fd, (char*)&childErrno + got, sizeof(childErrno) - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    return got == sizeof(childErrno);
}

static Value proxExecFilePosix(ProxArgv* a) {
    fflush(NULL);
    int errPipe[2];
    if (pipe(errPipe) != 0) return NIL_VAL;
    fcntl(errPipe[1], F_SETFD, FD_CLOEXEC);

    pid_t pid = fork();
    if (pid < 0) {
        close(errPipe[0]); close(errPipe[1]);
        return NIL_VAL;
    }
    if (pid == 0) {
        close(errPipe[0]);
        execvp(a->argv[0], a->argv);
        int e = errno;
        ssize_t ignored = write(errPipe[1], &e, sizeof(e));
        (void)ignored;
        _exit(127);
    }
    close(errPipe[1]);
    bool spawnFailed = proxReadExecError(errPipe[0]);
    close(errPipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) { status = -1; break; }
    }
    if (spawnFailed || status == -1) return NIL_VAL;
    if (WIFEXITED(status)) return NUMBER_VAL((double)WEXITSTATUS(status));
    if (WIFSIGNALED(status)) return NUMBER_VAL((double)(128 + WTERMSIG(status)));
    return NIL_VAL;
}

static Value proxExecOutputPosix(ProxArgv* a) {
    fflush(NULL);
    int outPipe[2];
    int errPipe[2];
    if (pipe(outPipe) != 0) return NIL_VAL;
    if (pipe(errPipe) != 0) { close(outPipe[0]); close(outPipe[1]); return NIL_VAL; }
    fcntl(errPipe[1], F_SETFD, FD_CLOEXEC);

    pid_t pid = fork();
    if (pid < 0) {
        close(outPipe[0]); close(outPipe[1]);
        close(errPipe[0]); close(errPipe[1]);
        return NIL_VAL;
    }
    if (pid == 0) {
        close(outPipe[0]);
        close(errPipe[0]);
        dup2(outPipe[1], STDOUT_FILENO);
        close(outPipe[1]);
        execvp(a->argv[0], a->argv);
        int e = errno;
        ssize_t ignored = write(errPipe[1], &e, sizeof(e));
        (void)ignored;
        _exit(127);
    }
    close(outPipe[1]);
    close(errPipe[1]);

    size_t capacity = 4096;
    size_t length = 0;
    char* buffer = (char*)malloc(capacity);
    bool overflow = false;
    if (buffer) {
        for (;;) {
            if (length == capacity) {
                size_t newCap = capacity * 2;
                if (newCap > (size_t)PROX_EXEC_OUTPUT_MAX + 1) { overflow = true; break; }
                char* grown = (char*)realloc(buffer, newCap);
                if (!grown) { overflow = true; break; }
                buffer = grown;
                capacity = newCap;
            }
            ssize_t n = read(outPipe[0], buffer + length, capacity - length);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            length += (size_t)n;
            if (length > (size_t)PROX_EXEC_OUTPUT_MAX) { overflow = true; break; }
        }
    }
    close(outPipe[0]);
    bool spawnFailed = proxReadExecError(errPipe[0]);
    close(errPipe[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) break;
    }

    if (!buffer || overflow || spawnFailed) {
        free(buffer);
        return NIL_VAL;
    }
    Value result = OBJ_VAL(copyString(buffer, (int)length));
    free(buffer);
    return result;
}

#else /* _WIN32 */

/* Quote one argument for a CreateProcess command line (MSVC rules):
 * wrap in quotes when empty or containing space/tab/quote, escaping
 * backslashes that precede a quote or the closing quote. */
static char* proxQuoteArg(const char* arg) {
    size_t len = strlen(arg);
    bool needsQuotes = (len == 0);
    for (size_t i = 0; i < len && !needsQuotes; i++) {
        if (arg[i] == ' ' || arg[i] == '\t' || arg[i] == '"') needsQuotes = true;
    }
    if (!needsQuotes) return proxDupRange(arg, len);

    char* out = (char*)malloc(len * 2 + 3);
    if (!out) return NULL;
    size_t o = 0;
    size_t backslashes = 0;
    out[o++] = '"';
    for (size_t i = 0; i < len; i++) {
        if (arg[i] == '\\') { backslashes++; continue; }
        if (arg[i] == '"') {
            for (size_t k = 0; k < backslashes * 2 + 1; k++) out[o++] = '\\';
            out[o++] = '"';
        } else {
            for (size_t k = 0; k < backslashes; k++) out[o++] = '\\';
            out[o++] = arg[i];
        }
        backslashes = 0;
    }
    for (size_t k = 0; k < backslashes * 2; k++) out[o++] = '\\';
    out[o++] = '"';
    out[o] = '\0';
    return out;
}

static char* proxBuildCommandLine(ProxArgv* a) {
    size_t total = 0;
    for (int i = 0; i <= a->count; i++) total += strlen(a->argv[i]) * 2 + 8;
    char* joined = (char*)calloc(total + 1, 1);
    if (!joined) return NULL;
    size_t offset = 0;
    for (int i = 0; i <= a->count; i++) {
        char* quoted = proxQuoteArg(a->argv[i]);
        if (!quoted) { free(joined); return NULL; }
        if (i > 0) joined[offset++] = ' ';
        size_t qlen = strlen(quoted);
        memcpy(joined + offset, quoted, qlen);
        offset += qlen;
        free(quoted);
    }
    joined[offset] = '\0';
    return joined;
}

static Value proxExecFileWin(ProxArgv* a) {
    char* cmdline = proxBuildCommandLine(a);
    if (!cmdline) return NIL_VAL;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    free(cmdline);
    if (!ok) return NIL_VAL;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return NUMBER_VAL((double)code);
}

static Value proxExecOutputWin(ProxArgv* a) {
    char* cmdline = proxBuildCommandLine(a);
    if (!cmdline) return NIL_VAL;
    HANDLE readPipe = NULL;
    HANDLE writePipe = NULL;
    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) { free(cmdline); return NIL_VAL; }

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags |= STARTF_USESTDHANDLES;
    si.hStdOutput = writePipe;
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    memset(&pi, 0, sizeof(pi));

    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi);
    free(cmdline);
    CloseHandle(writePipe);
    if (!ok) { CloseHandle(readPipe); return NIL_VAL; }

    size_t capacity = 4096;
    size_t length = 0;
    char* buffer = (char*)malloc(capacity);
    bool overflow = false;
    if (buffer) {
        for (;;) {
            if (length == capacity) {
                size_t newCap = capacity * 2;
                if (newCap > (size_t)PROX_EXEC_OUTPUT_MAX + 1) { overflow = true; break; }
                char* grown = (char*)realloc(buffer, newCap);
                if (!grown) { overflow = true; break; }
                buffer = grown;
                capacity = newCap;
            }
            DWORD n = 0;
            BOOL readOk = ReadFile(readPipe, buffer + length,
                                   (DWORD)(capacity - length), &n, NULL);
            if (!readOk) break;
            if (n == 0) break;
            length += n;
            if (length > (size_t)PROX_EXEC_OUTPUT_MAX) { overflow = true; break; }
        }
    }
    CloseHandle(readPipe);
    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (!buffer || overflow) { free(buffer); return NIL_VAL; }
    Value result = OBJ_VAL(copyString(buffer, (int)length));
    free(buffer);
    return result;
}

#endif

// process.exec_file(program, args) -> number | null
static Value native_exec_file(int argCount, Value* args) {
    if (argCount < 1) return NIL_VAL;
    ProxArgv argv;
    Value argsVal = argCount > 1 ? args[1] : NIL_VAL;
    if (!proxBuildArgv(args[0], argsVal, &argv)) return NIL_VAL;
#ifdef _WIN32
    Value result = proxExecFileWin(&argv);
#else
    Value result = proxExecFilePosix(&argv);
#endif
    proxArgvFree(&argv);
    return result;
}

// process.exec_output(program, args) -> string | null
static Value native_exec_output(int argCount, Value* args) {
    if (argCount < 1) return NIL_VAL;
    ProxArgv argv;
    Value argsVal = argCount > 1 ? args[1] : NIL_VAL;
    if (!proxBuildArgv(args[0], argsVal, &argv)) return NIL_VAL;
#ifdef _WIN32
    Value result = proxExecOutputWin(&argv);
#else
    Value result = proxExecOutputPosix(&argv);
#endif
    proxArgvFree(&argv);
    return result;
}

ObjModule* create_std_process_module(void) {
    ObjString* name = copyString("std.native.process", 18);
    push(&vm, OBJ_VAL(name));
    ObjModule* module = newModule(name);
    push(&vm, OBJ_VAL(module));

    defineModuleFn(module, "env_get",      native_env_get);
    defineModuleFn(module, "env_set",      native_env_set);
    defineModuleFn(module, "cwd",          native_cwd);
    defineModuleFn(module, "pid",          native_pid);
    defineModuleFn(module, "cpu_count",    native_cpu_count);
    defineModuleFn(module, "memory_usage", native_memory_usage);
    defineModuleFn(module, "exit",         native_process_exit);
    defineModuleFn(module, "exec_file",   native_exec_file);
    defineModuleFn(module, "exec_output", native_exec_output);

    pop(&vm); // module
    pop(&vm); // name
    return module;
}
