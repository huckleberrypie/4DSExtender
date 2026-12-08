#include "log.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

namespace m4w {
namespace {

CRITICAL_SECTION g_lock;
bool g_ready = false;
FILE *g_file = NULL;

const int kMaxOnce = 32;
char g_once[kMaxOnce][200];
int g_once_count = 0;

// The .ini next to the .asi switches the log on and off:
//
//     [4DSExtender]
//     writelog = 0
//
// A missing file, section or key means "write it", the behaviour the mod had
// before the switch existed.
const char *kIniSection = "4DSExtender";
const char *kIniKey = "writelog";

// The .ini that sits next to the .asi: same folder, same stem. Leaves the
// buffer empty when the module's path is unknown.
void ini_path_of(HMODULE module, char *buffer, int size) {
    buffer[0] = '\0';
    DWORD length = GetModuleFileNameA(module, buffer, size);
    if (length == 0 || length >= (DWORD)size) {
        buffer[0] = '\0';
        return;
    }
    char *dot = strrchr(buffer, '.');
    char *slash = strrchr(buffer, '\\');
    if (dot && (!slash || dot > slash))
        *dot = '\0';
    strcat(buffer, ".ini");
}

bool logging_enabled(const char *ini) {
    if (!ini || !*ini)
        return false;
    return GetPrivateProfileIntA(kIniSection, kIniKey, 0, ini) != 0;
}

void format_time(char *buffer, int size) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    _snprintf(buffer, size, "%02u:%02u:%02u.%03u",
              (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
              (unsigned)st.wMilliseconds);
    buffer[size - 1] = '\0';
}

void write_line(const char *text) {
    char stamp[32];
    format_time(stamp, sizeof(stamp));
    fprintf(g_file, "[%s] %s\n", stamp, text);
    fflush(g_file);
}

} // namespace

void LogInit(HMODULE module) {
    if (g_ready)
        return;

    char path[MAX_PATH];
    DWORD length = GetModuleFileNameA(module, path, sizeof(path));
    if (length == 0 || length >= sizeof(path)) {
        strcpy(path, "four_weights.log");
    } else {
        char *dot = strrchr(path, '.');
        char *slash = strrchr(path, '\\');
        if (dot && (!slash || dot > slash))
            *dot = '\0';
        strcat(path, ".log");
    }

    char ini[MAX_PATH];
    ini_path_of(module, ini, sizeof(ini));
    if (!logging_enabled(ini))
        return;   // switched off: no file, and every Logf is a no-op

    InitializeCriticalSection(&g_lock);
    g_file = fopen(path, "a");
    g_ready = (g_file != NULL);
    if (g_ready) {
        Logf("---- four_weights ----");
        Logf("log: %s", path);
        Logf("ini: %s (writelog on)", *ini ? ini : "none");

        static const char *kEasterEggs[] = {
            "CHARGEMENT DU TERMINAL...",
            "(C)2026 LEKLONN.SYS",
            "When I was a young boy, I carried on."
        };
        LARGE_INTEGER qpc;
        DWORD roll = GetTickCount() ^ (DWORD)(uintptr_t)&roll;
        if (QueryPerformanceCounter(&qpc))
            roll ^= qpc.LowPart;

        for (int i = 0; i < 3; ++i) {
            if (((roll >> (i * 5)) % 20u) == 0u)
                Logf("%s", kEasterEggs[i]);
        }
    }
}

void LogShutdown() {
    if (!g_ready)
        return;
    EnterCriticalSection(&g_lock);
    if (g_file) {
        write_line("---- shutdown ----");
        fclose(g_file);
        g_file = NULL;
    }
    g_ready = false;
    LeaveCriticalSection(&g_lock);
    DeleteCriticalSection(&g_lock);
}

void Logf(const char *format, ...) {
    if (!g_ready || !g_file)
        return;
    char text[1024];
    va_list args;
    va_start(args, format);
    _vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    text[sizeof(text) - 1] = '\0';

    EnterCriticalSection(&g_lock);
    write_line(text);
    LeaveCriticalSection(&g_lock);
}

void LogOnce(const char *format, ...) {
    if (!g_ready || !g_file)
        return;
    char text[200];
    va_list args;
    va_start(args, format);
    _vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    text[sizeof(text) - 1] = '\0';

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_once_count; ++i) {
        if (strcmp(g_once[i], text) == 0) {
            LeaveCriticalSection(&g_lock);
            return;
        }
    }
    if (g_once_count < kMaxOnce)
        strcpy(g_once[g_once_count++], text);
    write_line(text);
    LeaveCriticalSection(&g_lock);
}

} // namespace m4w
