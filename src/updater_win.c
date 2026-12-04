/*
 * The Windows side of the self-update (updater.c): ask once at launch, download in the background, then close
 * the app so the installer can replace its files. Everything runs on one worker thread (message boxes need no
 * window of ours).
 */
#include <windows.h>
#include <stdio.h>

#include "updater.h"

static char g_app[48];
static HWND g_wnd;

static void wide(const char *s, wchar_t *w, int n)
{
    if (n <= 0)
        return;
    if (!MultiByteToWideChar(CP_ACP, 0, s, -1, w, n))
        w[0] = 0;
}

static DWORD WINAPI worker(LPVOID unused)
{
    upd_t u;
    char err[256] = "", page[200];
    wchar_t msg[600], w[300];
    (void)unused;
    if (!upd_check(g_app, &u))
        return 0;
    _snwprintf(msg, sizeof msg / sizeof *msg,
               L"%hs %hs is out (you have v%hs).\n\nUpdate now? It downloads in the background, then %hs closes "
               L"and the installer starts.",
               u.app, u.tag, upd_version(), u.app);
    msg[sizeof msg / sizeof *msg - 1] = 0;
    if (MessageBoxW(NULL, msg, L"Update available", MB_YESNO | MB_ICONINFORMATION | MB_SETFOREGROUND) != IDYES)
        return 0;
    if (upd_install(&u, err, sizeof err) == 0) {
        PostMessageW(g_wnd, WM_CLOSE, 0, 0); /* a running recording is asked about first; the installer waits for the exit */
        return 0;
    }
    wide(err, w, sizeof w / sizeof *w);
    _snwprintf(msg, sizeof msg / sizeof *msg, L"%ls\n\nOpen the download page instead?", w);
    msg[sizeof msg / sizeof *msg - 1] = 0;
    if (MessageBoxW(NULL, msg, L"Update failed", MB_YESNO | MB_ICONWARNING | MB_SETFOREGROUND) == IDYES) {
        upd_page(&u, page, sizeof page);
        wide(page, w, sizeof w / sizeof *w);
        ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
    }
    return 0;
}

void upd_win_start(void *wnd, const char *app)
{
    HANDLE h;
    g_wnd = (HWND)wnd;
    snprintf(g_app, sizeof g_app, "%s", app);
    h = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    if (h)
        CloseHandle(h);
}
