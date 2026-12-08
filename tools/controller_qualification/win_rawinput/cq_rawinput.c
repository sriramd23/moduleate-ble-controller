/*
 * cq_rawinput.c - T15-PREP-22OCT device-filtered mouse Raw Input logger.
 *
 *   cq_rawinput --help
 *   cq_rawinput --list                       (read-only: enumerate mice)
 *   cq_rawinput --device <exact path> --out <new file> --duration-s <1..10800>
 *
 * Uses the installed Windows SDK structures/constants (winuser.h); API per
 * docs/controller-qualification-api-notes-2026-10-22.md. Registers ONLY usage
 * page 0x01 / usage 0x02 (generic mouse) with RIDEV_INPUTSINK|RIDEV_DEVNOTIFY
 * on a message-only window: no keyboard registration, no hooks, no
 * RIDEV_NOLEGACY/CAPTUREMOUSE (normal input is not suppressed), no SendInput.
 * Only WM_INPUT whose RAWINPUTHEADER.hDevice equals the handle resolved from
 * the exact (case-sensitive) device path is stored; other devices are counted
 * in END only. Output: HQ1 key=value lines, exclusive create (CREATE_NEW).
 * Times are QueryPerformanceCounter ticks at message processing (host clock).
 *
 * Optional --heartbeat-file <new path> (operational status, never evidence,
 * never written into the HQ1 log, never changes the exit status): a small JSON
 * file replaced atomically (temp + MoveFileEx) about every second from the
 * message loop (its existing bounded wait is capped; no Sleep in the loop).
 * Its final state (COMPLETED + exit status) is written only after END is
 * flushed and the log closed. Without the option nothing changes.
 */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "cq_fmt.h"

#if !defined(_M_X64)
#error "cq_rawinput is built and reviewed for x64 only"
#endif
_Static_assert(sizeof(void *) == 8, "x64 ABI");

#define CQ_MAX_DURATION_S 10800u
#define CQ_PATH_MAX       1024u
#define CQ_LINE_MAX       2048u
#define CQ_HB_INTERVAL_MS 1000u
#define CQ_CLOSE_WAIT_MS  4500u /* the system ends the process ~5 s after CTRL_CLOSE */

static HANDLE s_out = INVALID_HANDLE_VALUE;
static HANDLE s_stop;
static HANDLE s_done; /* set once END is flushed and the log closed */
static unsigned long long s_seq;
static unsigned long long s_errors;
static unsigned long long s_bytes;
static bool s_write_failed;
static volatile LONG s_ctrl_type = -1; /* last console control event, -1 none */
static const wchar_t *s_hb_path;       /* NULL: no heartbeat (original behaviour) */
static wchar_t s_hb_tmp[CQ_PATH_MAX + 8u];
static unsigned long long s_hb_seq, s_hb_failures;
static ULONGLONG s_hb_t0;

static void out_line(const char *fmt, ...)
{
    char line[CQ_LINE_MAX];
    int n, m;
    DWORD written = 0;
    va_list ap;
    LARGE_INTEGER q;
    if (s_write_failed) {
        return;
    }
    if (!QueryPerformanceCounter(&q)) {
        s_write_failed = true;
        fprintf(stderr, "error: QueryPerformanceCounter failed\n");
        return;
    }
    n = snprintf(line, sizeof line, "HQ1 seq=%llu qpc=%lld ", ++s_seq, q.QuadPart);
    va_start(ap, fmt);
    m = (n < 0) ? -1 : vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    if (m < 0 || (size_t)(n + m) + 2u > sizeof line) {
        s_write_failed = true;
        fprintf(stderr, "error: record formatting overflow\n");
        return;
    }
    line[n + m] = '\n';
    if (!WriteFile(s_out, line, (DWORD)(n + m + 1), &written, NULL) ||
        written != (DWORD)(n + m + 1)) {
        s_write_failed = true;
        fprintf(stderr, "error: WriteFile failed (%lu)\n", GetLastError());
    }
    s_bytes += written;
}

static void out_err(const char *where, DWORD code)
{
    s_errors++;
    out_line("k=ERR where=%s code=%lu", where, (unsigned long)code);
}

/* Device path (UTF-16) for a handle; false on any API failure. */
static bool device_path(HANDLE h, wchar_t *buf, UINT cap)
{
    UINT size = 0;
    if (GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, NULL, &size) != 0 || size == 0 ||
        size >= cap) {
        return false;
    }
    size = cap;
    return GetRawInputDeviceInfoW(h, RIDI_DEVICENAME, buf, &size) != (UINT)-1;
}

/* Enumerates mice. list: print; else counts exact matches of want. */
static int enumerate(const wchar_t *want, HANDLE *match, unsigned *matches)
{
    UINT n = 0, i, got;
    RAWINPUTDEVICELIST *list;
    *matches = 0u;
    if (GetRawInputDeviceList(NULL, &n, sizeof(RAWINPUTDEVICELIST)) != 0) {
        fprintf(stderr, "error: GetRawInputDeviceList count failed (%lu)\n", GetLastError());
        return -1;
    }
    list = (RAWINPUTDEVICELIST *)calloc(n ? n : 1u, sizeof(*list));
    if (list == NULL) {
        return -1;
    }
    got = GetRawInputDeviceList(list, &n, sizeof(RAWINPUTDEVICELIST));
    if (got == (UINT)-1) {
        fprintf(stderr, "error: GetRawInputDeviceList failed (%lu)\n", GetLastError());
        free(list);
        return -1;
    }
    for (i = 0; i < got; i++) {
        wchar_t path[CQ_PATH_MAX];
        char enc[CQ_PATH_MAX * 9u];
        RID_DEVICE_INFO info;
        UINT isz = sizeof info;
        if (list[i].dwType != RIM_TYPEMOUSE) {
            continue;
        }
        if (!device_path(list[i].hDevice, path, CQ_PATH_MAX)) {
            fprintf(stderr, "warning: device path query failed for one mouse (%lu)\n",
                    GetLastError());
            continue;
        }
        if (want == NULL) {
            info.cbSize = sizeof info;
            if (cq_pct_encode_utf16(path, enc, sizeof enc) < 0) {
                continue;
            }
            if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICEINFO, &info, &isz) ==
                (UINT)-1) {
                printf("MOUSE path=%s info=unavailable\n", enc);
            } else {
                printf("MOUSE path=%s id=%lu buttons=%lu rate=%lu hwheel=%d\n", enc,
                       info.mouse.dwId, info.mouse.dwNumberOfButtons, info.mouse.dwSampleRate,
                       info.mouse.fHasHorizontalWheel ? 1 : 0);
            }
        } else if (wcscmp(path, want) == 0) {
            (*matches)++;
            *match = list[i].hDevice;
        }
    }
    free(list);
    return 0;
}

static HANDLE s_selected;
static const wchar_t *s_want;
static unsigned long long s_ignored_other;

static void on_input(HRAWINPUT hri)
{
    union {
        RAWINPUT ri;
        BYTE bytes[sizeof(RAWINPUT) + 64];
    } buf;
    UINT size = 0;
    const RAWMOUSE *m;
    unsigned bd = 0, bu = 0;
    if (GetRawInputData(hri, RID_INPUT, NULL, &size, sizeof(RAWINPUTHEADER)) != 0 ||
        size > sizeof buf || size < sizeof(RAWINPUTHEADER) + sizeof(RAWMOUSE)) {
        out_err("GetRawInputData_size", GetLastError());
        return;
    }
    if (GetRawInputData(hri, RID_INPUT, &buf, &size, sizeof(RAWINPUTHEADER)) != size) {
        out_err("GetRawInputData", GetLastError());
        return;
    }
    if (buf.ri.header.dwType != RIM_TYPEMOUSE || s_selected == NULL ||
        buf.ri.header.hDevice != s_selected) {
        s_ignored_other++; /* never stored: other devices do not contaminate */
        return;
    }
    m = &buf.ri.data.mouse;
    if (m->usButtonFlags & RI_MOUSE_LEFT_BUTTON_DOWN) bd |= 1u;
    if (m->usButtonFlags & RI_MOUSE_RIGHT_BUTTON_DOWN) bd |= 2u;
    if (m->usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_DOWN) bd |= 4u;
    if (m->usButtonFlags & RI_MOUSE_LEFT_BUTTON_UP) bu |= 1u;
    if (m->usButtonFlags & RI_MOUSE_RIGHT_BUTTON_UP) bu |= 2u;
    if (m->usButtonFlags & RI_MOUSE_MIDDLE_BUTTON_UP) bu |= 4u;
    if (m->usButtonFlags & RI_MOUSE_WHEEL) {
        out_line("k=MOUSE flags=0x%04X bflags=0x%04X bd=0x%X bu=0x%X wheel=%d dx=%ld dy=%ld "
                 "abs=%d", m->usFlags, m->usButtonFlags, bd, bu, (int)(SHORT)m->usButtonData,
                 m->lLastX, m->lLastY, (m->usFlags & MOUSE_MOVE_ABSOLUTE) ? 1 : 0);
    } else {
        out_line("k=MOUSE flags=0x%04X bflags=0x%04X bd=0x%X bu=0x%X wheel=- dx=%ld dy=%ld "
                 "abs=%d hwheel=%d", m->usFlags, m->usButtonFlags, bd, bu, m->lLastX, m->lLastY,
                 (m->usFlags & MOUSE_MOVE_ABSOLUTE) ? 1 : 0,
                 (m->usButtonFlags & RI_MOUSE_HWHEEL) ? (int)(SHORT)m->usButtonData : 0);
    }
}

static void on_device_change(WPARAM w, HANDLE h)
{
    if (w == GIDC_REMOVAL) {
        if (h == s_selected) {
            s_selected = NULL;
            out_line("k=REMOVAL");
        }
        return;
    }
    if (w == GIDC_ARRIVAL && h != s_selected && s_selected == NULL) {
        wchar_t path[CQ_PATH_MAX];
        HANDLE match = NULL;
        unsigned matches = 0;
        if (!device_path(h, path, CQ_PATH_MAX) || wcscmp(path, s_want) != 0) {
            return; /* another device */
        }
        /* Revalidate: exactly one present device with this exact path. */
        if (enumerate(s_want, &match, &matches) != 0 || matches != 1u || match != h) {
            out_err(matches > 1u ? "AMBIGUOUS_DEVICE" : "REVALIDATION_FAILED", matches);
            return;
        }
        s_selected = h;
        out_line("k=ARRIVAL revalidated=1");
    }
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_INPUT) {
        on_input((HRAWINPUT)l);
        return DefWindowProcW(hwnd, msg, w, l); /* required cleanup */
    }
    if (msg == WM_INPUT_DEVICE_CHANGE) {
        on_device_change(w, (HANDLE)l);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

/* Operational heartbeat (see header). Failures are counted only. */
static bool heartbeat(const char *state, int exit_status)
{
    char buf[1024], ex[16];
    FILETIME ft;
    SYSTEMTIME st;
    ULARGE_INTEGER u;
    HANDLE h;
    DWORD w = 0;
    int n;
    bool ok;
    if (s_hb_path == NULL) {
        return true;
    }
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    if (!FileTimeToSystemTime(&ft, &st)) {
        memset(&st, 0, sizeof st);
    }
    if (exit_status < 0) {
        (void)snprintf(ex, sizeof ex, "null");
    } else {
        (void)snprintf(ex, sizeof ex, "%d", exit_status);
    }
    n = snprintf(buf, sizeof buf,
                 "{\"schema\":\"CQHB1\",\"recorder\":\"cq_rawinput\",\"pid\":%lu,\"seq\":%llu,"
                 "\"utc\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\",\"utc_epoch_ms\":%llu,"
                 "\"elapsed_s\":%.3f,\"state\":\"%s\",\"interval_s\":%.3f,\"records\":%llu,"
                 "\"bytes\":%llu,\"errors\":%llu,\"ignored_other\":%llu,"
                 "\"selected_present\":%s,\"write_failed\":%s,\"console_ctrl_event\":%ld,"
                 "\"heartbeat_write_failures\":%llu,\"exit_status\":%s,"
                 "\"note\":\"operational status only; not capture evidence\"}\n",
                 (unsigned long)GetCurrentProcessId(), ++s_hb_seq, (unsigned)st.wYear,
                 (unsigned)st.wMonth, (unsigned)st.wDay, (unsigned)st.wHour,
                 (unsigned)st.wMinute, (unsigned)st.wSecond, (unsigned)st.wMilliseconds,
                 (u.QuadPart - 116444736000000000ull) / 10000ull,
                 (double)(GetTickCount64() - s_hb_t0) / 1000.0, state,
                 (double)CQ_HB_INTERVAL_MS / 1000.0, s_seq, s_bytes, s_errors, s_ignored_other,
                 s_selected != NULL ? "true" : "false", s_write_failed ? "true" : "false",
                 (long)s_ctrl_type, s_hb_failures, ex);
    if (n < 0 || (size_t)n >= sizeof buf) {
        s_hb_failures++;
        return false;
    }
    h = CreateFileW(s_hb_tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        s_hb_failures++;
        return false;
    }
    ok = WriteFile(h, buf, (DWORD)n, &w, NULL) && w == (DWORD)n;
    if (!CloseHandle(h)) {
        ok = false;
    }
    if (ok && !MoveFileExW(s_hb_tmp, s_hb_path, MOVEFILE_REPLACE_EXISTING)) {
        ok = false;
    }
    if (!ok) {
        s_hb_failures++;
    }
    return ok;
}

/* Final heartbeat: outside the message loop, so a short retry is acceptable. */
static void heartbeat_final(const char *state, int exit_status)
{
    int i;
    for (i = 0; i < 20 && !heartbeat(state, exit_status); i++) {
        Sleep(50);
    }
}

static int exit_early(int code)
{
    heartbeat_final("EXITED", code);
    return code;
}

static BOOL WINAPI ctrl_handler(DWORD type)
{
    InterlockedExchange(&s_ctrl_type, (LONG)type);
    SetEvent(s_stop); /* stop request only; no keyboard capture */
    if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) {
        /* Returning ends the process at once: first give the main thread a
         * bounded chance to write and flush END (the system keeps its own
         * close timeout). CTRL_C/CTRL_BREAK return at once as before. */
        WaitForSingleObject(s_done, CQ_CLOSE_WAIT_MS);
    }
    return TRUE;
}

static void usage(void)
{
    printf("cq_rawinput --list | --device <exact path> --out <new file> --duration-s <1..%u> [--stop-file <new flag>] [--heartbeat-file <new status file>]\n"
           "Records only the selected mouse; no keyboard capture, no injection.\n"
           "The optional heartbeat file is operational status only, not evidence.\n",
           CQ_MAX_DURATION_S);
}

int wmain(int argc, wchar_t **argv)
{
    const wchar_t *dev = NULL, *out = NULL, *stop_file = NULL, *hb = NULL;
    unsigned long dur = 0;
    int i, exit_code;
    ULONGLONG hb_next = 0;
    HANDLE match = NULL;
    unsigned matches = 0;
    WNDCLASSEXW wc = {0};
    HWND hwnd = NULL;
    RAWINPUTDEVICE rid;
    LARGE_INTEGER f;
    ULONGLONG deadline;
    char enc[CQ_PATH_MAX * 9u];
    const char *reason = "duration";

    if (argc == 2 && wcscmp(argv[1], L"--help") == 0) {
        usage();
        return 0;
    }
    if (argc == 2 && wcscmp(argv[1], L"--list") == 0) {
        return enumerate(NULL, &match, &matches) == 0 ? 0 : 1;
    }
    for (i = 1; i + 1 < argc; i += 2) {
        if (wcscmp(argv[i], L"--device") == 0) dev = argv[i + 1];
        else if (wcscmp(argv[i], L"--out") == 0) out = argv[i + 1];
        else if (wcscmp(argv[i], L"--stop-file") == 0) stop_file = argv[i + 1];
        else if (wcscmp(argv[i], L"--heartbeat-file") == 0) hb = argv[i + 1];
        else if (wcscmp(argv[i], L"--duration-s") == 0) {
            wchar_t *end;
            dur = wcstoul(argv[i + 1], &end, 10);
            if (*argv[i + 1] < L'0' || *argv[i + 1] > L'9' || *end != 0) dur = 0;
        }
        else break;
    }
    if (i != argc || dev == NULL || out == NULL || dur == 0 || dur > CQ_MAX_DURATION_S ||
        wcslen(dev) >= CQ_PATH_MAX || cq_pct_encode_utf16(dev, enc, sizeof enc) < 0) {
        usage();
        return 2;
    }
    if (stop_file != NULL) {
        DWORD a = GetFileAttributesW(stop_file);
        DWORD e = GetLastError();
        if (a != INVALID_FILE_ATTRIBUTES || e != ERROR_FILE_NOT_FOUND) {
            fprintf(stderr, "error: stop flag must be absent in an existing accessible directory\n");
            return 2;
        }
    }
    if (hb != NULL) {
        DWORD a = GetFileAttributesW(hb);
        DWORD e = GetLastError();
        DWORD at, et;
        if (wcslen(hb) >= CQ_PATH_MAX ||
            wcscpy_s(s_hb_tmp, sizeof s_hb_tmp / sizeof s_hb_tmp[0], hb) != 0 ||
            wcscat_s(s_hb_tmp, sizeof s_hb_tmp / sizeof s_hb_tmp[0], L".tmp") != 0) {
            usage();
            return 2;
        }
        at = GetFileAttributesW(s_hb_tmp);
        et = GetLastError();
        if (a != INVALID_FILE_ATTRIBUTES || e != ERROR_FILE_NOT_FOUND ||
            at != INVALID_FILE_ATTRIBUTES || et != ERROR_FILE_NOT_FOUND ||
            _wcsicmp(hb, out) == 0 || (stop_file != NULL && _wcsicmp(hb, stop_file) == 0)) {
            fprintf(stderr, "error: heartbeat file (and its .tmp) must be absent in an existing "
                            "accessible directory and differ from --out/--stop-file\n");
            return 2;
        }
        s_hb_path = hb;
        s_hb_t0 = GetTickCount64();
    }
    if (enumerate(dev, &match, &matches) != 0 || matches != 1u) {
        fprintf(stderr, "error: exact device path matched %u devices (need exactly 1)\n",
                matches);
        return exit_early(3);
    }
    /* Permit progress inspection, never another writer or deletion. */
    s_out = CreateFileW(out, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (s_out == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "error: cannot create new output file (%lu)\n", GetLastError());
        return exit_early(4);
    }
    s_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"cq_rawinput_sink";
    if (s_stop == NULL || s_done == NULL || !RegisterClassExW(&wc) ||
        (hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL,
                                wc.hInstance, NULL)) == NULL ||
        !SetConsoleCtrlHandler(ctrl_handler, TRUE)) {
        fprintf(stderr, "error: window/event setup failed (%lu)\n", GetLastError());
        CloseHandle(s_out);
        return exit_early(5);
    }
    s_want = dev;
    s_selected = match;
    if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) {
        fprintf(stderr, "error: QueryPerformanceFrequency failed\n");
        CloseHandle(s_out);
        return exit_early(5);
    }
    out_line("k=START schema=1 tool=cq_rawinput qpf=%lld duration_s=%lu path=%s", f.QuadPart,
             dur, enc);
    rid.usUsagePage = 0x01; /* HID_USAGE_PAGE_GENERIC */
    rid.usUsage = 0x02;     /* HID_USAGE_GENERIC_MOUSE */
    rid.dwFlags = RIDEV_INPUTSINK | RIDEV_DEVNOTIFY;
    rid.hwndTarget = hwnd;
    if (!RegisterRawInputDevices(&rid, 1, sizeof rid)) {
        out_err("RegisterRawInputDevices", GetLastError());
        reason = "register_failed";
        deadline = 0;
    } else {
        deadline = GetTickCount64() + (ULONGLONG)dur * 1000u;
    }
    while (deadline != 0 && !s_write_failed) {
        ULONGLONG now = GetTickCount64();
        DWORD r;
        MSG msg;
        if (now >= deadline) {
            break;
        }
        if (s_hb_path != NULL && now >= hb_next) {
            (void)heartbeat("CAPTURING", -1);
            hb_next = now + CQ_HB_INTERVAL_MS;
        }
        if (stop_file != NULL) {
            DWORD a = GetFileAttributesW(stop_file);
            DWORD e = GetLastError();
            if (a != INVALID_FILE_ATTRIBUTES) {
                if (a & FILE_ATTRIBUTE_DIRECTORY) {
                    out_err("stop_flag_is_directory", ERROR_DIRECTORY);
                    reason = "stop_failed";
                } else {
                    reason = "stop";
                }
                break;
            }
            if (e != ERROR_FILE_NOT_FOUND) {
                out_err("stop_flag_read", e);
                reason = "stop_failed";
                break;
            }
        }
        DWORD wait_ms = (DWORD)(deadline - now);
        if (stop_file != NULL && wait_ms > 250u) wait_ms = 250u;
        if (s_hb_path != NULL && wait_ms > (DWORD)(hb_next - now)) {
            wait_ms = (DWORD)(hb_next - now); /* wake for the next heartbeat; no Sleep */
        }
        r = MsgWaitForMultipleObjects(1, &s_stop, FALSE, wait_ms, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0) {
            reason = "stop";
            break;
        }
        if (r == WAIT_FAILED) {
            out_err("MsgWaitForMultipleObjects", GetLastError());
            reason = "wait_failed";
            break;
        }
        /* Bound work even under continuous input so stop/deadline are honored. */
        unsigned drained = 0;
        while (drained++ < 256u && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    rid.dwFlags = RIDEV_REMOVE;
    rid.hwndTarget = NULL;
    if (deadline != 0 && !RegisterRawInputDevices(&rid, 1, sizeof rid)) {
        out_err("RegisterRawInputDevices_remove", GetLastError());
    }
    if (s_write_failed) {
        reason = "write_failed";
    }
    out_line("k=END reason=%s errors=%llu ignored_other=%llu selected_present=%d", reason,
             s_errors, s_ignored_other, s_selected != NULL ? 1 : 0);
    if (!FlushFileBuffers(s_out)) {
        fprintf(stderr, "error: FlushFileBuffers failed (%lu)\n", GetLastError());
        out_err("FlushFileBuffers_after_END", GetLastError());
        s_write_failed = true;
    }
    if (!CloseHandle(s_out)) s_write_failed = true;
    exit_code = (s_write_failed || s_errors != 0u) ? 6 : 0;
    /* END is flushed and the log closed: only now may the heartbeat say COMPLETED. */
    heartbeat_final(s_write_failed ? "EXITED" : "COMPLETED", exit_code);
    SetConsoleCtrlHandler(ctrl_handler, FALSE);
    CloseHandle(s_stop);
    DestroyWindow(hwnd);
    SetEvent(s_done); /* releases a close/logoff/shutdown handler waiting above */
    return exit_code;
}
