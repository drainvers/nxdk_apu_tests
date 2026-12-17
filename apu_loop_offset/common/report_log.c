// SPDX-License-Identifier: MIT
//
// Test log on the hard drive: E:\xemu361\<variant>.txt, overwritten on every
// run. E: (\Device\Harddisk0\Partition1) is mounted here, so the log goes to
// the same place whether the XBE runs from the hard drive, a burned disc or
// a mounted ISO (where D: is read-only). Logging is best effort: if it
// fails, the test still runs and reports on screen.
//
// report() prints a line on screen and in the log; logPrint() writes to the
// log only. Writes go straight to disk (write-through), and log_flush() is
// called at checkpoints, so a crash or hang keeps what was logged so far.

#include <nxdk/mount.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

#define LOG_DIR "E:\\xemu361"

static HANDLE g_log = INVALID_HANDLE_VALUE;
static char g_log_path[64];
static bool g_log_write_failed;

// Returns NULL on success, or a short reason for the screen.
static const char *log_open(const char *name)
{
    if (!nxIsDriveMounted('E') &&
        !nxMountDrive('E', "\\Device\\Harddisk0\\Partition1\\")) {
        return "cannot mount E:";
    }
    if (!CreateDirectoryA(LOG_DIR, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        return "cannot create " LOG_DIR;
    }
    snprintf(g_log_path, sizeof(g_log_path), "%s\\%s.txt", LOG_DIR, name);
    g_log = CreateFileA(g_log_path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (g_log == INVALID_HANDLE_VALUE) {
        return "cannot create the log file";
    }
    return NULL;
}

static void log_write(const char *text)
{
    if (g_log == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD len = strlen(text), written = 0;
    if (!WriteFile(g_log, text, len, &written, NULL) || written != len) {
        g_log_write_failed = true;
        CloseHandle(g_log);
        g_log = INVALID_HANDLE_VALUE;
    }
}

static void logPrint(const char *format, ...)
    __attribute__((format(printf, 1, 2)));

static void logPrint(const char *format, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    log_write(buffer);
}

static void report(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void report(const char *format, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    textPrint("%s", buffer);
    log_write(buffer);
}

static void log_flush(void)
{
    if (g_log != INVALID_HANDLE_VALUE) {
        IO_STATUS_BLOCK iosb;
        NtFlushBuffersFile(g_log, &iosb);
    }
}

static void log_close(void)
{
    if (g_log != INVALID_HANDLE_VALUE) {
        log_flush();
        CloseHandle(g_log);
        g_log = INVALID_HANDLE_VALUE;
    }
}
