/*
 * HauppaugeRecorder for Windows: live preview and recording for the Hauppauge
 * HD PVR, plain Win32 so it runs on any Windows 7+ PC (x64, x86, ARM64)
 * without a runtime.
 *
 * The control bar under the preview selects the video and audio inputs, the
 * encoder bitrate and the folder, and starts/stops recording the box's own
 * H.264 transport stream (.ts).
 *
 * With the helper wintv-capture.exe next to it, the Device box also offers the
 * Hauppauge WinTV USB tuner (HVR-950Q): a TV channel, cable or antenna, and an
 * MPEG-2 bitrate, recording .mpg with the line 21 captions inside.
 */
#define COBJMACROS
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_core.h"
#include "upscale.h"
#include "updater.h"
#include "hdpvr.h"

enum {
    ID_INPUT = 100,
    ID_PAL,
    ID_AUDIO,
    ID_WIDE,
    ID_PREVIEW,
    ID_X264,
    ID_QUALITY,
    ID_FOLDER,
    ID_RECORD,
    ID_MONITOR,
    ID_VOLUME,
    ID_TIME,
    ID_STATUS,
    ID_METER_L,
    ID_METER_R,
    ID_LBL_INPUT,
    ID_LBL_AUDIO,
    ID_LBL_QUALITY,
    ID_LBL_SAVE,
    ID_LBL_L,
    ID_LBL_R,
    ID_LBL_STOP,
    ID_STOPAFTER,
    ID_DEVICE,
    ID_TVSRC,
    ID_CHANNEL,
    ID_CABLE,
    ID_BITRATE,
    ID_LBL_CHAN,
    ID_LBL_MBPS,
    IDM_RECORD = 200,
    IDM_SNAPSHOT,
    IDM_RCLICK_SNAP,
    IDM_CHOOSE_FOLDER,
    IDM_OPEN_FOLDER,
    IDM_EXIT,
    IDM_FULLSCREEN,
    IDM_UPSCALE,
    IDM_UPSCALE_LAST = IDM_UPSCALE + UPSCALE_CHOICES - 1,
    IDM_ESCAPE,
    IDM_PICTURE,
    TIMER_FRAME = 1,
    TIMER_UI = 2,
    TIMER_TV = 3,
    WM_APP_RECDONE = WM_APP + 1,
};
#define NLABELS 9 /* 7 and 8: Channel, Mbit/s (WinTV) */

static struct {
    HINSTANCE inst;
    HWND wnd, preview;
    HWND input, pal, audio, wide, previewchk, x264chk, quality, folder_btn, record, monitor, volume, time, status,
        meter[2];
    HWND labels[NLABELS];
    HWND stopafter, device, tvsrc, channel, cable, bitrate;
    int tv; /* 1: the WinTV tuner is the device, 0: the HD PVR */
    HFONT font, time_font, badge_font, msg_font;
    HBRUSH bar_brush;
    HMENU menu, upscale_menu;
    int dpi;
    app_t *app;
    uint32_t *frame;
    uint64_t seq;
    int w, h;
    char folder[1024];
    int finishing, asked_driver,
        rclick_snap; /* right-click the picture saves a snapshot (View menu; not remembered, like the rest) */
    double level[2];
    int fullscreen;
    WINDOWPLACEMENT placement;
    char message[300]; /* "Saved ..." for a few seconds */
    DWORD message_until;
} G;

static int S(int v)
{
    return MulDiv(v, G.dpi, 96);
}

static void utf8_to_w(const char *s, wchar_t *w, int len)
{
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, len)) w[0] = 0;
}

static void w_to_utf8(const wchar_t *w, char *s, int len)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, w, -1, s, len, NULL, NULL)) s[0] = 0;
}

static void set_text(HWND h, const char *utf8)
{
    wchar_t w[1200], old[1200];
    utf8_to_w(utf8, w, 1200);
    GetWindowTextW(h, old, 1200);
    if (wcscmp(old, w)) /* avoid flicker from the 20 Hz timer */
        SetWindowTextW(h, w);
}

static void show_message(const char *s)
{
    snprintf(G.message, sizeof(G.message), "%s", s);
    G.message_until = GetTickCount() + 6000;
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '\\' || *p == '/') b = p + 1;
    return b;
}

static int sel(HWND combo)
{
    return (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
}
static int checked(HWND b)
{
    return SendMessageW(b, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void update_folder_button(void)
{
    char label[300];
    snprintf(label, sizeof(label), "\xf0\x9f\x93\x81 %s", base_name(G.folder)[0] ? base_name(G.folder) : G.folder);
    set_text(G.folder_btn, label);
}

/* ---- preview ---- */

static RECT picture_rect(RECT c)
{
    int cw = c.right - c.left, ch = c.bottom - c.top;
    double ar = G.app ? app_aspect(G.app) : 16.0 / 9;
    int w = cw, h = (int)(cw / ar);
    if (h > ch) {
        h = ch;
        w = (int)(ch * ar);
    }
    RECT r = {c.left + (cw - w) / 2, c.top + (ch - h) / 2, 0, 0};
    r.right = r.left + w;
    r.bottom = r.top + h;
    return r;
}

static LRESULT CALLBACK preview_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDBLCLK:
        SendMessageW(G.wnd, WM_COMMAND, IDM_FULLSCREEN, 0);
        return 0;
    case WM_RBUTTONUP:
        if (G.rclick_snap) SendMessageW(G.wnd, WM_COMMAND, IDM_SNAPSHOT, 0);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT c, r;
        GetClientRect(h, &c);
        r = picture_rect(c);
        HBRUSH black = GetStockObject(BLACK_BRUSH);
        RECT bars[4] = {{c.left, c.top, c.right, r.top},
                        {c.left, r.bottom, c.right, c.bottom},
                        {c.left, r.top, r.left, r.bottom},
                        {r.right, r.top, c.right, r.bottom}};
        for (int i = 0; i < 4; i++)
            FillRect(dc, &bars[i], black);
        if (G.frame && (!G.app || app_preview(G.app))) {
            BITMAPINFO bi = {0};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = G.w;
            bi.bmiHeader.biHeight = -G.h; /* top-down */
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, NULL);
            StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, 0, 0, G.w, G.h, G.frame, &bi,
                          DIB_RGB_COLORS, SRCCOPY);
        }
        SetBkMode(dc, TRANSPARENT);
        if (G.app && (app_state(G.app) != APP_STREAMING || !app_preview(G.app))) {
            char s[600];
            wchar_t w[600];
            if (app_state(G.app) == APP_STREAMING)
                snprintf(s, sizeof(s), "Preview off");
            else
                app_status(G.app, s, sizeof(s));
            utf8_to_w(s, w, 600);
            HFONT old = SelectObject(dc, G.msg_font);
            SetTextColor(dc, RGB(190, 190, 190));
            DrawTextW(dc, w, -1, &c, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, old);
        }
        if (G.app && app_is_recording(G.app)) {
            wchar_t badge[64];
            int s = (int)app_record_seconds(G.app);
            swprintf(badge, 64, L" \x25CF REC %02d:%02d:%02d ", s / 3600, s / 60 % 60, s % 60);
            HFONT old = SelectObject(dc, G.badge_font);
            RECT tr = {0, 0, 0, 0};
            DrawTextW(dc, badge, -1, &tr, DT_CALCRECT | DT_SINGLELINE);
            RECT br = {r.left + S(10), r.top + S(10), r.left + S(10) + tr.right + S(8), r.top + S(10) + S(22)};
            HBRUSH red = CreateSolidBrush(RGB(204, 13, 13));
            FillRect(dc, &br, red);
            DeleteObject(red);
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextW(dc, badge, -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(dc, old);
        }
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---- meters (owner drawn statics) ---- */

static void draw_meter(DRAWITEMSTRUCT *d)
{
    int c = d->CtlID == ID_METER_R;
    RECT r = d->rcItem;
    HBRUSH bg = CreateSolidBrush(RGB(60, 60, 60));
    FillRect(d->hDC, &r, bg);
    DeleteObject(bg);
    double v = G.level[c] / 60.0; /* dBFS + 60 */
    int w = (int)((r.right - r.left) * v);
    COLORREF col = G.level[c] > 57 ? RGB(230, 50, 40) : G.level[c] > 48 ? RGB(240, 200, 40) : RGB(60, 200, 80);
    RECT f = {r.left, r.top, r.left + w, r.bottom};
    HBRUSH b = CreateSolidBrush(col);
    FillRect(d->hDC, &f, b);
    DeleteObject(b);
}

/* ---- layout ---- */

#define BAR_H 84

static const char *const tv_source_names[3] = {"Tuner", "S-Video", "Composite"};
static const char *const tv_source_ids[3] = {"tuner", "svideo", "composite"};

static void layout(void)
{
    RECT c;
    GetClientRect(G.wnd, &c);
    if (G.fullscreen) {
        MoveWindow(G.preview, 0, 0, c.right, c.bottom, TRUE);
        return;
    }
    int bar = S(BAR_H), y1 = c.bottom - bar + S(10), y2 = c.bottom - bar + S(46);
    MoveWindow(G.preview, 0, 0, c.right, c.bottom - bar, TRUE);
    int x = S(12), lh = S(20);
    struct {
        HWND h;
        int w, dy, hh, gap;
    } hd_row[] =
        {
            {G.device, 96, 0, 200, 10},     {G.labels[0], 36, 3, 20, 4},   {G.input, 90, 0, 200, 4},
            {G.pal, 44, 2, 20, 10},         {G.labels[1], 38, 3, 20, 4},   {G.audio, 78, 0, 200, 4},
            {G.wide, 90, 2, 20, 4},         {G.previewchk, 70, 2, 20, 10}, {G.x264chk, 84, 2, 20, 10},
            {G.labels[2], 46, 3, 20, 4},    {G.quality, 136, 0, 200, 10},  {G.labels[3], 50, 3, 20, 4},
            {G.folder_btn, 180, -1, 26, 6},
        },
      tv_row[] = {
          {G.device, 110, 0, 200, 12},    {G.tvsrc, 84, 0, 200, 8},      {G.labels[7], 52, 3, 20, 4},
          {G.channel, 40, 0, 22, 8},      {G.cable, 54, 2, 20, 8},       {G.pal, 40, 2, 20, 4},
          {G.wide, 90, 2, 20, 4},         {G.previewchk, 66, 2, 20, 12}, {G.labels[2], 46, 3, 20, 4},
          {G.quality, 124, 0, 200, 10},   {G.labels[8], 50, 3, 20, 4},   {G.bitrate, 40, 0, 22, 12},
          {G.folder_btn, 150, -1, 26, 6},
      };
    {
        size_t n = G.tv ? sizeof(tv_row) / sizeof(tv_row[0]) : sizeof(hd_row) / sizeof(hd_row[0]);
        __typeof__(hd_row[0]) *row = G.tv ? tv_row : hd_row;
        for (size_t i = 0; i < n; i++) {
            if (row[i].h == G.device && !app_tv_available()) continue; /* HD PVR only: nothing to choose */
            int w = S(row[i].w);
            if (row[i].h == G.folder_btn) /* the last box takes what is left */
                w = c.right - x - S(12) > S(90) ? c.right - x - S(12) : S(90);
            MoveWindow(row[i].h, x, y1 + S(row[i].dy), w, S(row[i].hh), TRUE);
            x += w + S(row[i].gap);
        }
    }
    x = S(12);
    MoveWindow(G.record, x, y2, S(110), S(28), TRUE);
    x += S(110 + 16);
    MoveWindow(G.time, x, y2 + S(3), S(84), lh + S(2), TRUE);
    x += S(84 + 12);
    MoveWindow(G.labels[4], x, y2, S(12), S(14), TRUE);
    MoveWindow(G.meter[0], x + S(14), y2 + S(4), S(100), S(8), TRUE);
    MoveWindow(G.labels[5], x, y2 + S(14), S(12), S(14), TRUE);
    MoveWindow(G.meter[1], x + S(14), y2 + S(18), S(100), S(8), TRUE);
    x += S(14 + 100 + 16);
    MoveWindow(G.monitor, x, y2 + S(4), S(100), lh, TRUE);
    x += S(100 + 4);
    MoveWindow(G.volume, x, y2 + S(2), S(90), S(24), TRUE);
    x += S(90 + 12);
    MoveWindow(G.labels[6], x, y2 + S(6), S(62), lh, TRUE);
    x += S(62 + 4);
    MoveWindow(G.stopafter, x, y2 + S(2), S(116), S(200), TRUE);
    x += S(116 + 12);
    MoveWindow(G.status, x, y2 + S(6), c.right - x - S(12), lh, TRUE);
}

static HWND make(const wchar_t *cls, const wchar_t *text, DWORD style, int id)
{
    HWND h = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, G.wnd, (HMENU)(INT_PTR)id,
                             G.inst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)G.font, TRUE);
    return h;
}

static HWND make_combo(int id, const char *const *names, int n)
{
    HWND h = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, id);
    for (int i = 0; i < n; i++) {
        wchar_t w[100];
        utf8_to_w(names[i], w, 100);
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)w);
    }
    return h;
}

static void build_controls(void)
{
    G.preview =
        CreateWindowExW(0, L"HDPVRPreview", L"", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, G.wnd, NULL, G.inst, NULL);
    {
        static const char *const devs[2] = {"HD PVR", "WinTV tuner"};
        G.device = make_combo(ID_DEVICE, devs, 2);
        G.tvsrc = make_combo(ID_TVSRC, tv_source_names, 3);
        G.labels[7] = make(L"STATIC", L"Channel", 0, ID_LBL_CHAN);
        G.channel = make(L"EDIT", L"", WS_BORDER | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL | WS_TABSTOP, ID_CHANNEL);
        SendMessageW(G.channel, EM_SETLIMITTEXT, 3, 0);
        G.cable = make(L"BUTTON", L"Cable", BS_AUTOCHECKBOX | WS_TABSTOP, ID_CABLE);
        G.labels[8] = make(L"STATIC", L"Mbit/s", 0, ID_LBL_MBPS);
        G.bitrate = make(L"EDIT", L"", WS_BORDER | ES_CENTER | ES_AUTOHSCROLL | WS_TABSTOP, ID_BITRATE);
        SendMessageW(G.bitrate, EM_SETLIMITTEXT, 5, 0);
    }
    G.labels[0] = make(L"STATIC", L"Input", 0, ID_LBL_INPUT);
    G.input = make_combo(ID_INPUT, app_video_names, 3);
    G.pal = make(L"BUTTON", L"PAL", BS_AUTOCHECKBOX | WS_TABSTOP, ID_PAL);
    G.labels[1] = make(L"STATIC", L"Audio", 0, ID_LBL_AUDIO);
    G.audio = make_combo(ID_AUDIO, app_audio_names, 3);
    G.wide = make(L"BUTTON", L"Widescreen", BS_AUTOCHECKBOX | WS_TABSTOP, ID_WIDE);
    G.previewchk = make(L"BUTTON", L"Preview", BS_AUTOCHECKBOX | WS_TABSTOP, ID_PREVIEW);
    G.x264chk = make(L"BUTTON", L"x264 copy", BS_AUTOCHECKBOX | WS_TABSTOP, ID_X264); /* HD PVR only */
    G.labels[2] = make(L"STATIC", L"Quality", 0, ID_LBL_QUALITY);
    G.quality = make_combo(ID_QUALITY, app_quality_names, APP_QUALITIES);
    G.labels[3] = make(L"STATIC", L"Save to", 0, ID_LBL_SAVE);
    G.folder_btn = make(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_FOLDER);

    G.record = make(L"BUTTON", L"\x25CF  Record", BS_PUSHBUTTON | WS_TABSTOP, ID_RECORD);
    G.time = make(L"STATIC", L"00:00:00", 0, ID_TIME);
    SendMessageW(G.time, WM_SETFONT, (WPARAM)G.time_font, TRUE);
    G.labels[4] = make(L"STATIC", L"L", 0, ID_LBL_L);
    G.meter[0] = make(L"STATIC", L"", SS_OWNERDRAW, ID_METER_L);
    G.labels[5] = make(L"STATIC", L"R", 0, ID_LBL_R);
    G.labels[6] = make(L"STATIC", L"Stop after", 0, ID_LBL_STOP);
    G.stopafter = make(L"COMBOBOX", L"", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP, ID_STOPAFTER);
    for (int i = 0; i < APP_STOP_AFTERS; i++) {
        wchar_t wn[32];
        MultiByteToWideChar(CP_UTF8, 0, app_stop_after_names[i], -1, wn, 32);
        SendMessageW(G.stopafter, CB_ADDSTRING, 0, (LPARAM)wn);
    }
    G.meter[1] = make(L"STATIC", L"", SS_OWNERDRAW, ID_METER_R);
    G.monitor = make(L"BUTTON", L"Play audio", BS_AUTOCHECKBOX | WS_TABSTOP, ID_MONITOR);
    G.volume = make(TRACKBAR_CLASSW, L"", TBS_NOTICKS | WS_TABSTOP, ID_VOLUME);
    SendMessageW(G.volume, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(G.volume, TBM_SETPAGESIZE, 0, 10);
    G.status = make(L"STATIC", L"", SS_ENDELLIPSIS | SS_NOPREFIX, ID_STATUS);
}

/* ---- picture adjustments: a small window of sliders (a Windows menu cannot hold them) ---- */

static HWND pic_wnd, pic_track[5];
static const wchar_t *const pic_names[5] = {L"Brightness", L"Contrast", L"Hue", L"Saturation", L"Sharpness"};

static void pic_sync(void)
{
    for (int i = 0; i < 5; i++)
        SendMessageW(pic_track[i], TBM_SETPOS, TRUE, app_get_picture(G.app, i));
}

static LRESULT CALLBACK pic_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_HSCROLL:
        for (int i = 0; i < 5; i++)
            if ((HWND)lp == pic_track[i]) app_set_picture(G.app, i, (int)SendMessageW(pic_track[i], TBM_GETPOS, 0, 0));
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            for (int i = 0; i < 5; i++)
                app_set_picture(G.app, i, -1);
            pic_sync();
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        pic_wnd = NULL;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static void show_picture(void)
{
    if (pic_wnd) {
        SetForegroundWindow(pic_wnd);
        return;
    }
    HINSTANCE inst = GetModuleHandleW(NULL);
    RECT r = {0, 0, S(360), S(5 * 34 + 50)};
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    pic_wnd =
        CreateWindowExW(WS_EX_TOOLWINDOW, L"HDPVRPicture", L"Picture Adjustments", WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                        CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, G.wnd, NULL, inst, NULL);
    for (int i = 0; i < 5; i++) {
        HWND l = CreateWindowExW(0, L"STATIC", pic_names[i], WS_CHILD | WS_VISIBLE, S(10), S(12 + 34 * i), S(80), S(20),
                                 pic_wnd, NULL, inst, NULL);
        pic_track[i] = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_NOTICKS, S(95),
                                       S(8 + 34 * i), S(255), S(28), pic_wnd, NULL, inst, NULL);
        SendMessageW(pic_track[i], TBM_SETRANGE, TRUE, MAKELPARAM(0, 255));
        SendMessageW(pic_track[i], TBM_SETPAGESIZE, 0, 16);
        SendMessageW(l, WM_SETFONT, (WPARAM)G.font, TRUE);
    }
    HWND b = CreateWindowExW(0, L"BUTTON", L"Reset", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(270),
                             S(5 * 34 + 12), S(80), S(26), pic_wnd, (HMENU)IDOK, inst, NULL);
    SendMessageW(b, WM_SETFONT, (WPARAM)G.font, TRUE);
    pic_sync();
}

static void sync_upscale_menu(void)
{
    char spec[32];
    wchar_t wt[64] = L"Custom size...";
    app_setting_str("upscale", spec, sizeof(spec), "");
    int choice = upscale_choice(spec);
    if (choice == UPSCALE_CUSTOM) swprintf(wt, 64, L"Custom (%hs)...", spec);
    ModifyMenuW(G.upscale_menu, IDM_UPSCALE + UPSCALE_CUSTOM, MF_BYCOMMAND | MF_STRING, IDM_UPSCALE + UPSCALE_CUSTOM,
                wt);
    CheckMenuRadioItem(G.upscale_menu, IDM_UPSCALE, IDM_UPSCALE + UPSCALE_CUSTOM, IDM_UPSCALE + choice, MF_BYCOMMAND);
}

static void build_menu(void)
{
    HMENU file = CreatePopupMenu(), view = CreatePopupMenu(), adv = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, IDM_RECORD, L"&Start Recording\tCtrl+R");
    AppendMenuW(file, MF_STRING, IDM_SNAPSHOT, L"Save &Snapshot\tCtrl+S");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_CHOOSE_FOLDER, L"Choose Recording &Folder\x2026");
    AppendMenuW(file, MF_STRING, IDM_OPEN_FOLDER, L"&Open Recordings Folder");
    G.upscale_menu = CreatePopupMenu();
    for (int i = 0; i < UPSCALE_CHOICES; i++) {
        wchar_t wn[64];
        MultiByteToWideChar(CP_UTF8, 0, upscale_choice_names[i], -1, wn, 64);
        AppendMenuW(G.upscale_menu, MF_STRING, IDM_UPSCALE + i, wn);
    }
    AppendMenuW(file, MF_POPUP, (UINT_PTR)G.upscale_menu, L"&Upscale H.264 Recordings");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, IDM_EXIT, L"E&xit");
    AppendMenuW(view, MF_STRING, IDM_FULLSCREEN, L"&Full Screen\tF11");
    AppendMenuW(view, MF_STRING | MF_CHECKED, IDM_RCLICK_SNAP, L"&Right-Click Saves Snapshot");
    AppendMenuW(adv, MF_STRING, IDM_PICTURE, L"&Picture Adjustments\x2026");
    G.rclick_snap = 1;
    G.menu = CreateMenu();
    AppendMenuW(G.menu, MF_POPUP, (UINT_PTR)file, L"&File");
    AppendMenuW(G.menu, MF_POPUP, (UINT_PTR)view, L"&View");
    AppendMenuW(G.menu, MF_POPUP, (UINT_PTR)adv, L"&Advanced");
    SetMenu(G.wnd, G.menu);
    sync_upscale_menu();
}

/* ---- actions ---- */

static void choose_folder(void)
{
    static const GUID clsid = {0xdc1c5a9c, 0xe88a, 0x4dde, {0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7}};
    static const GUID iid = {0xd57c7288, 0xd4ad, 0x4768, {0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60}};
    static const GUID iid_item = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
    IFileOpenDialog *dlg = NULL;
    if (FAILED(CoCreateInstance(&clsid, NULL, CLSCTX_INPROC_SERVER, &iid, (void **)&dlg))) return;
    DWORD opts = 0;
    IFileOpenDialog_GetOptions(dlg, &opts);
    IFileOpenDialog_SetOptions(dlg, opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    IFileOpenDialog_SetTitle(dlg, L"Choose the recording folder");
    wchar_t wf[1024];
    IShellItem *start = NULL;
    utf8_to_w(G.folder, wf, 1024);
    if (SUCCEEDED(SHCreateItemFromParsingName(wf, NULL, &iid_item, (void **)&start))) {
        IFileOpenDialog_SetFolder(dlg, start);
        IShellItem_Release(start);
    }
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, G.wnd))) {
        IShellItem *item = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &item))) {
            PWSTR p = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &p))) {
                w_to_utf8(p, G.folder, sizeof(G.folder));
                CoTaskMemFree(p);
                app_set_setting_str("folder", G.folder);
                update_folder_button();
            }
            IShellItem_Release(item);
        }
    }
    IFileOpenDialog_Release(dlg);
}

static void open_folder(void)
{
    wchar_t w[1024];
    utf8_to_w(G.folder, w, 1024);
    CreateDirectoryW(w, NULL);
    ShellExecuteW(G.wnd, L"open", w, NULL, NULL, SW_SHOWNORMAL);
}

static void reveal_file(const char *path)
{
    wchar_t w[1024];
    utf8_to_w(path, w, 1024);
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(w);
    if (pidl) {
        SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
        ILFree(pidl);
    }
}

static void update_enabled(void)
{
    int recording = app_is_recording(G.app) || G.finishing;
    EnableWindow(G.device, !recording);
    int tuner = !G.tv || sel(G.tvsrc) <= 0;
    EnableWindow(G.tvsrc, !recording);
    EnableWindow(G.channel, !recording && tuner);
    EnableWindow(G.cable, !recording && tuner);
    EnableWindow(G.bitrate, !recording);
    EnableWindow(G.input, !recording);
    EnableWindow(G.pal, !recording && (G.tv || sel(G.input) != APP_VIDEO_COMPONENT));
    EnableWindow(G.audio, !recording);
    EnableWindow(G.quality, !recording);
    EnableWindow(G.folder_btn, !recording);
}

static void set_recording_ui(int recording)
{
    SetWindowTextW(G.record, recording ? L"\x25A0  Stop" : L"\x25CF  Record");
    ModifyMenuW(G.menu, IDM_RECORD, MF_BYCOMMAND | MF_STRING, IDM_RECORD,
                recording ? L"&Stop Recording\tCtrl+R" : L"&Start Recording\tCtrl+R");
    update_enabled();
    for (int i = 0; i < UPSCALE_CHOICES; i++)
        EnableMenuItem(G.upscale_menu, IDM_UPSCALE + i, MF_BYCOMMAND | (recording ? MF_GRAYED : MF_ENABLED));
}

static void rec_done(void *user, int ok, const char *path)
{
    (void)user;
    if (!path) path = "";
    size_t n = strlen(path) + 1;
    char *copy = malloc(n);
    if (copy) memcpy(copy, path, n);
    PostMessageW(G.wnd, WM_APP_RECDONE, (WPARAM)ok, (LPARAM)copy);
}

static void toggle_record(void)
{
    if (G.finishing) return;
    if (app_is_recording(G.app)) {
        G.finishing = 1;
        EnableWindow(G.record, FALSE);
        SetWindowTextW(G.record, L"Finishing\x2026");
        app_record_stop(G.app, rec_done, NULL);
        return;
    }
    char path[1100], err[300];
    if (app_record_start(G.app, G.folder, path, sizeof(path), err, sizeof(err))) {
        wchar_t w[300];
        utf8_to_w(err, w, 300);
        MessageBoxW(G.wnd, w, L"Cannot start recording", MB_ICONWARNING);
        return;
    }
    set_recording_ui(1);
}

static void snapshot(void)
{
    char path[1100], err[300], msg[1300];
    if (app_snapshot(G.app, G.folder, path, sizeof(path), err, sizeof(err)))
        show_message(err);
    else {
        snprintf(msg, sizeof(msg), "Saved %s", base_name(path));
        show_message(msg);
    }
}

/* ---- the device: HD PVR or the WinTV tuner ---- */

static const char *const tv_quality_names[4] = {"Low (3 Mbit/s)", "Medium (5 Mbit/s)", "High (7 Mbit/s)",
                                                "Best (9 Mbit/s)"};
static const char *const tv_quality_ids[4] = {"low", "medium", "high", "best"};

/* shows the controls of the current device and fills the quality box */
static void apply_mode_ui(void)
{
    int tv = G.tv, have_dev = app_tv_available();
    HWND hd_only[] = {G.input, G.audio, G.labels[0], G.labels[1], G.x264chk};
    HWND tv_only[] = {G.tvsrc, G.channel, G.cable, G.bitrate, G.labels[7], G.labels[8]};
    for (size_t i = 0; i < sizeof(hd_only) / sizeof(hd_only[0]); i++)
        ShowWindow(hd_only[i], tv ? SW_HIDE : SW_SHOW);
    for (size_t i = 0; i < sizeof(tv_only) / sizeof(tv_only[0]); i++)
        ShowWindow(tv_only[i], tv ? SW_SHOW : SW_HIDE);
    ShowWindow(G.device, have_dev ? SW_SHOW : SW_HIDE);
    SendMessageW(G.device, CB_SETCURSEL, tv, 0);
    SendMessageW(G.quality, CB_RESETCONTENT, 0, 0);
    int n = tv ? 4 : APP_QUALITIES;
    for (int i = 0; i < n; i++) {
        wchar_t w[100];
        utf8_to_w(tv ? tv_quality_names[i] : app_quality_names[i], w, 100);
        SendMessageW(G.quality, CB_ADDSTRING, 0, (LPARAM)w);
    }
    int q = tv ? app_setting_int("tv_quality", 2) : app_setting_int("quality", 0);
    SendMessageW(G.quality, CB_SETCURSEL, q < 0 || q >= n ? 0 : q, 0);
    SendMessageW(G.pal, BM_SETCHECK, app_setting_int(tv ? "tv_pal" : "pal", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(G.wide, BM_SETCHECK,
                 app_setting_int(tv ? "tv_widescreen" : "widescreen", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    if (tv) {
        int src = app_setting_int("tv_source", 0);
        SendMessageW(G.tvsrc, CB_SETCURSEL, src < 0 || src > 2 ? 0 : src, 0);
        char s[16];
        wchar_t w[16];
        snprintf(s, sizeof(s), "%d", app_setting_int("tv_channel", 3));
        utf8_to_w(s, w, 16);
        SetWindowTextW(G.channel, w);
        SendMessageW(G.cable, BM_SETCHECK, app_setting_int("tv_cable", 1) ? BST_CHECKED : BST_UNCHECKED, 0);
        app_setting_str("tv_bitrate", s, sizeof(s), "");
        utf8_to_w(s, w, 16);
        SetWindowTextW(G.bitrate, w);
    }
    layout();
}

static int edit_int(HWND e, int def)
{
    wchar_t w[32];
    char u[64];
    GetWindowTextW(e, w, 32);
    w_to_utf8(w, u, sizeof(u));
    char *end;
    long v = strtol(u, &end, 10);
    return end == u ? def : (int)v;
}

static double edit_double(HWND e)
{
    wchar_t w[32];
    char u[64];
    GetWindowTextW(e, w, 32);
    w_to_utf8(w, u, sizeof(u));
    double v = atof(u);
    return v < 0 ? 0 : v > 15 ? 15 : v;
}

/* sends the whole TV configuration, then starts the tuner */
static void tv_configure(void)
{
    int q = sel(G.quality);
    int src = sel(G.tvsrc);
    app_tv_command(G.app, "source %s", tv_source_ids[src < 0 || src > 2 ? 0 : src]);
    app_tv_command(G.app, "channel %d", edit_int(G.channel, 3));
    app_tv_command(G.app, "cable %d", checked(G.cable));
    app_tv_command(G.app, "pal %d", checked(G.pal));
    app_tv_command(G.app, "wide %d", checked(G.wide));
    app_tv_command(G.app, "quality %s", tv_quality_ids[q < 0 || q > 3 ? 2 : q]);
    app_tv_command(G.app, "bitrate %.2f", edit_double(G.bitrate));
    app_tv_command(G.app, "cc 1");
    app_tv_command(G.app, "start");
}

/* (Re)starts the engine for the chosen device. Not while recording. */
static void start_engine(int tv, int input, int audio, int quality, int pal)
{
    int wide = app_setting_int(tv ? "tv_widescreen" : "widescreen", 0), monitor = app_setting_int("monitor", 1);
    int preview = app_setting_int("preview", 1);
    if (G.app) app_close(G.app);
    G.app = NULL;
    G.tv = 0;
    if (tv) G.app = app_start_tv();
    if (G.app)
        G.tv = 1;
    else
        G.app = app_start(input, audio, quality, pal);
    if (!G.app) {
        MessageBoxW(NULL, L"Out of memory", L"HauppaugeRecorder", MB_ICONERROR);
        exit(1);
    }
    G.w = G.h = 0; /* the frame buffer follows the new engine's picture size */
    apply_mode_ui();
    app_set_widescreen(G.app, wide);
    app_set_preview(G.app, preview);
    app_set_monitor(G.app, monitor);
    SendMessageW(G.volume, TBM_SETPOS, TRUE, app_volume(G.app));
    if (G.tv) tv_configure();
    app_set_stop_after_minutes(G.app, app_setting_int("stop_after_min", 0));
}

static void device_changed(void)
{
    int tv = sel(G.device) == 1;
    if (tv == G.tv || app_is_recording(G.app)) return;
    app_set_setting_int("device", tv);
    start_engine(tv, app_setting_int("input", 0), app_setting_int("audio", 0), app_setting_int("quality", 0),
                 app_setting_int("pal", 0));
    update_enabled();
    InvalidateRect(G.preview, NULL, TRUE);
}

/* channel and bitrate boxes: applied a moment after typing stops */
static void tv_typed(void)
{
    SetTimer(G.wnd, TIMER_TV, 700, NULL);
}

static void tv_apply_typed(void)
{
    KillTimer(G.wnd, TIMER_TV);
    if (!G.tv || app_is_recording(G.app)) return;
    int ch = edit_int(G.channel, 0);
    if (ch >= 2 && ch <= 135) {
        app_set_setting_int("tv_channel", ch);
        app_tv_command(G.app, "channel %d", ch);
    }
    double br = edit_double(G.bitrate);
    {
        char s[32];
        snprintf(s, sizeof(s), br > 0 ? "%.2f" : "", br);
        app_set_setting_str("tv_bitrate", s);
    }
    app_tv_command(G.app, "bitrate %.2f", br);
}

/* ---- a small modal box asking for a number (the custom bitrate) ---- */

static struct {
    HWND wnd, edit;
    int done, ok;
    wchar_t text[32];
} ask;

static LRESULT CALLBACK ask_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
        ask.ok = LOWORD(wp) == IDOK;
        if (ask.ok) GetWindowTextW(ask.edit, ask.text, 32);
        ask.done = 1;
        return 0;
    }
    if (msg == WM_CLOSE) {
        ask.done = 1;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* Asks for a line of text (in `text`, 32 characters, which holds the suggestion); 0 if cancelled. */
static int ask_text(HWND parent, const wchar_t *title, const wchar_t *prompt, wchar_t *text)
{
    static int registered;
    HINSTANCE inst = GetModuleHandleW(NULL);
    if (!registered) {
        WNDCLASSEXW wc = {sizeof(wc)};
        wc.lpfnWndProc = ask_proc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"NumberPrompt";
        RegisterClassExW(&wc);
        registered = 1;
    }
    RECT pr;
    GetWindowRect(parent, &pr);
    int w = S(320), h = S(150);
    ask.wnd = CreateWindowExW(WS_EX_DLGMODALFRAME, L"NumberPrompt", title, WS_POPUP | WS_CAPTION | WS_SYSMENU,
                              pr.left + ((pr.right - pr.left) - w) / 2, pr.top + ((pr.bottom - pr.top) - h) / 2, w, h,
                              parent, NULL, inst, NULL);
    HWND kid[4];
    kid[0] = CreateWindowExW(0, L"STATIC", prompt, WS_CHILD | WS_VISIBLE, S(12), S(10), S(280), S(20), ask.wnd, NULL,
                             inst, NULL);
    ask.edit = kid[1] =
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, S(12),
                        S(34), S(280), S(24), ask.wnd, NULL, inst, NULL);
    kid[2] = CreateWindowExW(0, L"BUTTON", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, S(130), S(70),
                             S(78), S(26), ask.wnd, (HMENU)(INT_PTR)IDOK, inst, NULL);
    kid[3] = CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, S(214), S(70), S(78), S(26),
                             ask.wnd, (HMENU)(INT_PTR)IDCANCEL, inst, NULL);
    for (int i = 0; i < 4; i++)
        SendMessageW(kid[i], WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    ask.done = ask.ok = 0;
    EnableWindow(parent, FALSE);
    ShowWindow(ask.wnd, SW_SHOW);
    SetFocus(ask.edit);
    SendMessageW(ask.edit, EM_SETSEL, 0, -1);
    MSG m;
    while (!ask.done && GetMessageW(&m, NULL, 0, 0) > 0)
        if (!IsDialogMessageW(ask.wnd, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    EnableWindow(parent, TRUE);
    DestroyWindow(ask.wnd);
    SetForegroundWindow(parent);
    if (!ask.ok) return 0;
    wcsncpy(text, ask.text, 31);
    text[31] = 0;
    return 1;
}

/* Asks for a number between lo and hi (in `*v`, which holds the suggestion); 0 if cancelled. */
static int ask_number(HWND parent, const wchar_t *title, const wchar_t *prompt, double *v, double lo, double hi)
{
    wchar_t cur[32];
    swprintf(cur, 32, L"%g", *v);
    if (!ask_text(parent, title, prompt, cur)) return 0;
    double x = wcstod(cur, NULL);
    *v = x < lo ? lo : x > hi ? hi : x;
    return 1;
}

static void choose_upscale(HWND h, int choice)
{
    char spec[32] = "";
    if (choice != UPSCALE_CUSTOM) {
        app_set_setting_str("upscale", upscale_choice_specs[choice]);
    } else {
        upscale_t u;
        wchar_t cur[32];
        app_setting_str("upscale", spec, sizeof(spec), "");
        const char *start = upscale_choice(spec) == UPSCALE_CUSTOM ? spec : "1280x960";
        MultiByteToWideChar(CP_UTF8, 0, start, -1, cur, 32);
        if (!ask_text(h, L"Custom recording size", L"WIDTHxHEIGHT (160x120 to 7680x4320):", cur)) return;
        WideCharToMultiByte(CP_UTF8, 0, cur, -1, spec, sizeof(spec), NULL, NULL);
        if (upscale_parse(spec, 4, 3, &u) != 1) {
            MessageBoxW(h, L"That is not a size. Type it as WIDTHxHEIGHT, for example 1280x960.",
                        L"Custom recording size", MB_ICONWARNING);
            return;
        }
        app_set_setting_str("upscale", spec);
    }
    sync_upscale_menu();
}

static void source_changed(void)
{
    if (G.tv) {
        int q = sel(G.quality);
        int tvsrc = sel(G.tvsrc);
        app_set_setting_int("tv_quality", q);
        app_set_setting_int("tv_source", tvsrc);
        app_tv_command(G.app, "source %s", tv_source_ids[tvsrc < 0 || tvsrc > 2 ? 0 : tvsrc]);
        app_set_setting_int("tv_pal", checked(G.pal));
        app_set_setting_int("tv_cable", checked(G.cable));
        app_tv_command(G.app, "quality %s", tv_quality_ids[q < 0 || q > 3 ? 2 : q]);
        app_tv_command(G.app, "cable %d", checked(G.cable));
        app_tv_command(G.app, "pal %d", checked(G.pal));
        update_enabled();
        return;
    }
    if (sel(G.quality) == 3) { /* custom bitrate */
        double mbps = app_setting_int("custom_kbps", 8000) / 1000.0;
        if (!ask_number(G.wnd, L"Custom video bitrate", L"Average bitrate in Mbit/s (1 to 13.5, the HD PVR's limit):",
                        &mbps, 1, 13.5)) {
            SendMessageW(G.quality, CB_SETCURSEL, app_setting_int("quality", 0), 0); /* the saved choice */
            return;
        }
        app_set_setting_int("custom_kbps", (int)(mbps * 1000 + 0.5));
        wchar_t t[64];
        swprintf(t, 64, L"Custom (%g Mbit/s)...", mbps);
        SendMessageW(G.quality, CB_DELETESTRING, 3, 0);
        SendMessageW(G.quality, CB_INSERTSTRING, 3, (LPARAM)t);
        SendMessageW(G.quality, CB_SETCURSEL, 3, 0);
    }
    app_set_setting_int("input", sel(G.input));
    app_set_setting_int("audio", sel(G.audio));
    app_set_setting_int("quality", sel(G.quality));
    app_set_setting_int("pal", checked(G.pal));
    app_set_source(G.app, sel(G.input), sel(G.audio), sel(G.quality), checked(G.pal));
    update_enabled();
}

/* after full screen: hide again what the current device does not use */
static void apply_mode_ui_visibility(void)
{
    HWND hd_only[] = {G.input, G.audio, G.labels[0], G.labels[1], G.x264chk};
    HWND tv_only[] = {G.tvsrc, G.channel, G.cable, G.bitrate, G.labels[7], G.labels[8]};
    for (size_t i = 0; i < sizeof(hd_only) / sizeof(hd_only[0]); i++)
        ShowWindow(hd_only[i], G.tv ? SW_HIDE : SW_SHOW);
    for (size_t i = 0; i < sizeof(tv_only) / sizeof(tv_only[0]); i++)
        ShowWindow(tv_only[i], G.tv ? SW_SHOW : SW_HIDE);
    ShowWindow(G.device, app_tv_available() ? SW_SHOW : SW_HIDE);
}

static void toggle_fullscreen(void)
{
    DWORD style = (DWORD)GetWindowLongW(G.wnd, GWL_STYLE);
    HWND bar[] = {G.input,     G.pal,        G.audio,     G.wide,      G.previewchk, G.x264chk,
                  G.quality,   G.folder_btn, G.record,    G.monitor,   G.volume,     G.time,
                  G.status,    G.meter[0],   G.meter[1],  G.labels[0], G.labels[1],  G.labels[2],
                  G.labels[3], G.labels[4],  G.labels[5], G.labels[6], G.stopafter,  G.device,
                  G.tvsrc,     G.channel,    G.cable,     G.bitrate,   G.labels[7],  G.labels[8]};
    G.fullscreen = !G.fullscreen;
    for (size_t i = 0; i < sizeof(bar) / sizeof(bar[0]); i++)
        ShowWindow(bar[i], G.fullscreen ? SW_HIDE : SW_SHOW);
    if (!G.fullscreen) apply_mode_ui_visibility();
    if (G.fullscreen) {
        MONITORINFO mi = {sizeof(mi)};
        G.placement.length = sizeof(G.placement);
        GetWindowPlacement(G.wnd, &G.placement);
        GetMonitorInfoW(MonitorFromWindow(G.wnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetMenu(G.wnd, NULL);
        SetWindowLongW(G.wnd, GWL_STYLE, (LONG)(style & ~WS_OVERLAPPEDWINDOW));
        SetWindowPos(G.wnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(G.wnd, GWL_STYLE, (LONG)(style | WS_OVERLAPPEDWINDOW));
        SetMenu(G.wnd, G.menu);
        SetWindowPlacement(G.wnd, &G.placement);
        SetWindowPos(G.wnd, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    layout();
}

/* Runs hdpvr-driver.exe (next to this program) elevated and waits for it. */
static void run_driver_installer(void)
{
    wchar_t exe[MAX_PATH + 32];
    DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (slash) slash[1] = 0;
    wcscat(exe, L"hdpvr-driver.exe");
    SHELLEXECUTEINFOW se = {sizeof(se)};
    se.fMask = SEE_MASK_NOCLOSEPROCESS;
    se.lpVerb = L"runas";
    se.lpFile = exe;
    se.lpParameters = L"install";
    se.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&se) || !se.hProcess) {
        if (GetLastError() != ERROR_CANCELLED)
            MessageBoxW(G.wnd,
                        L"Could not start hdpvr-driver.exe. It should be in the same folder as HauppaugeRecorder.",
                        L"HD PVR driver", MB_ICONERROR);
        return;
    }
    WaitForSingleObject(se.hProcess, INFINITE);
    CloseHandle(se.hProcess);
}

static void tick_ui(void)
{
    double db[2];
    app_peaks(G.app, db);
    for (int c = 0; c < 2; c++) {
        double v = db[c] + 60, decayed = G.level[c] - 1.5;
        G.level[c] = v > decayed ? v : decayed < 0 ? 0 : decayed;
        InvalidateRect(G.meter[c], NULL, FALSE);
    }
    app_state_t st = app_state(G.app);
    int rec = app_is_recording(G.app);
    EnableWindow(G.record, !G.finishing && (rec || st == APP_STREAMING));

    char status[700], t[64];
    app_status(G.app, status, sizeof(status));
    if (rec) {
        int s = (int)app_record_seconds(G.app);
        snprintf(t, sizeof(t), "%02d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
        set_text(G.time, t);
        if (!G.finishing && app_stop_after_due(G.app)) toggle_record(); /* "Stop after" */
        char full[800];
        snprintf(full, sizeof(full), "Recording %.1f MB \xe2\x80\x94 %s", app_record_bytes(G.app) / 1e6, status);
        set_text(G.status, full);
    } else {
        if (!G.finishing) set_text(G.time, "00:00:00");
        set_text(G.status, G.finishing ? "Finishing the file\xe2\x80\xa6"
                           : G.message[0] && (int)(G.message_until - GetTickCount()) > 0 ? G.message
                                                                                         : status);
    }

    int w, h, fps;
    char title[200];
    if (app_signal(G.app, &w, &h, &fps)) {
        if (G.tv) {
            int tvsrc = sel(G.tvsrc);
            if (tvsrc > 0 && tvsrc <= 2)
                snprintf(title, sizeof(title), APP_NAME " \xe2\x80\x94 WinTV %s, %d\xc3\x97%d", tv_source_names[tvsrc],
                         w, h);
            else
                snprintf(title, sizeof(title), APP_NAME " \xe2\x80\x94 WinTV channel %d, %d\xc3\x97%d",
                         edit_int(G.channel, 0), w, h);
        } else {
            int inp = sel(G.input);
            snprintf(title, sizeof(title), APP_NAME " \xe2\x80\x94 %s %d\xc3\x97%d",
                     app_video_names[inp < 0 || inp > 2 ? 0 : inp], w, h);
        }
    } else {
        snprintf(title, sizeof(title), APP_NAME);
    }
    set_text(G.wnd, title);

    static app_state_t last = (app_state_t)-1;
    if (st != APP_STREAMING || st != last)
        InvalidateRect(G.preview, NULL, FALSE); /* the message on the black picture */
    last = st;

    /* the device is there but has no usable driver: offer to install it, once */
    if (st == APP_NO_DRIVER && !G.asked_driver && !G.tv) {
        G.asked_driver = 1;
        if (MessageBoxW(G.wnd,
                        L"An HD PVR is plugged in, but it does not have the driver HauppaugeRecorder uses "
                        L"(WinUSB, or libusbK on Windows 7).\n\nInstall it now? This takes a few seconds and "
                        L"needs administrator rights. It replaces Hauppauge's own driver for the HD PVR; "
                        L"\"hdpvr-driver uninstall\" brings that back.",
                        L"HD PVR driver needed", MB_ICONWARNING | MB_YESNO) == IDYES) {
            run_driver_installer();
            app_retry(G.app);
        }
    }
}

/* ---- main window ---- */

/* "Stop after": a preset or a time typed into the box (45, 2h, 1:30...), in minutes. */
static void stop_after_set(int mins, int show)
{
    app_set_stop_after_minutes(G.app, mins);
    app_set_setting_int("stop_after_min", mins);
    if (show) {
        char lb[48];
        wchar_t wl[48];
        app_stop_after_label(mins, lb, sizeof(lb));
        MultiByteToWideChar(CP_UTF8, 0, lb, -1, wl, 48);
        SetWindowTextW(G.stopafter, wl);
    }
}

static int stop_after_typed(void)
{
    wchar_t w[64];
    char u[128];
    GetWindowTextW(G.stopafter, w, 64);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, u, sizeof(u), NULL, NULL);
    return app_parse_stop_after(u);
}

static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_SIZE:
        layout();
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)(void *)lp;
        mm->ptMinTrackSize.x = S(app_tv_available() ? 980 : 940);
        mm->ptMinTrackSize.y = S(420);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        for (int i = 0; i < NLABELS; i++)
            if ((HWND)lp == G.labels[i]) SetTextColor((HDC)wp, GetSysColor(COLOR_GRAYTEXT));
        if ((HWND)lp == G.status) SetTextColor((HDC)wp, GetSysColor(COLOR_GRAYTEXT));
        SetBkColor((HDC)wp, GetSysColor(COLOR_BTNFACE));
        return (LRESULT)G.bar_brush;
    case WM_DRAWITEM:
        draw_meter((DRAWITEMSTRUCT *)(void *)lp);
        return TRUE;
    case WM_TIMER:
        if (wp == TIMER_FRAME) {
            int w, hh;
            app_frame_size(G.app, &w, &hh);
            if (w != G.w || hh != G.h) {
                free(G.frame);
                G.frame = calloc((size_t)w * hh, 4);
                G.w = w;
                G.h = hh;
                G.seq = 0;
            }
            if (G.frame && app_get_frame(G.app, G.frame, G.w, G.h, &G.seq)) InvalidateRect(G.preview, NULL, FALSE);
        } else if (wp == TIMER_TV) {
            tv_apply_typed();
        } else {
            tick_ui();
        }
        return 0;
    case WM_HSCROLL:
        if ((HWND)lp == G.volume) app_set_volume(G.app, (int)SendMessageW(G.volume, TBM_GETPOS, 0, 0));
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) >= IDM_UPSCALE && LOWORD(wp) <= IDM_UPSCALE_LAST) {
            choose_upscale(h, LOWORD(wp) - IDM_UPSCALE);
            return 0;
        }
        switch (LOWORD(wp)) {
        case ID_INPUT:
        case ID_TVSRC:
        case ID_AUDIO:
        case ID_QUALITY:
            if (HIWORD(wp) == CBN_SELCHANGE) source_changed();
            return 0;
        case ID_PAL:
        case ID_CABLE:
            source_changed();
            return 0;
        case ID_DEVICE:
            if (HIWORD(wp) == CBN_SELCHANGE) device_changed();
            return 0;
        case ID_CHANNEL:
        case ID_BITRATE:
            if (HIWORD(wp) == EN_CHANGE)
                tv_typed();
            else if (HIWORD(wp) == EN_KILLFOCUS)
                tv_apply_typed();
            return 0;
        case ID_STOPAFTER:
            if (HIWORD(wp) == CBN_SELCHANGE) { /* a preset */
                int i = (int)SendMessageW(G.stopafter, CB_GETCURSEL, 0, 0);
                if (i >= 0 && i < APP_STOP_AFTERS) stop_after_set(app_stop_after_minutes[i], 0);
            } else if (HIWORD(wp) == CBN_EDITCHANGE) { /* typing a time: counts as soon as it reads as one */
                int mins = stop_after_typed();
                if (mins >= 0) stop_after_set(mins, 0);
            } else if (HIWORD(wp) == CBN_KILLFOCUS) { /* done typing: tidy the text */
                int mins = stop_after_typed();
                if (mins >= 0)
                    stop_after_set(mins, 1);
                else
                    stop_after_set(app_setting_int("stop_after_min", 0), 1);
            }
            return 0;
        case ID_X264: /* after a recording, also make a smaller x264 .mp4 (HD PVR recordings) */
            app_set_setting_int("x264_copy", checked(G.x264chk));
            return 0;
        case ID_PREVIEW: {
            int on = checked(G.previewchk);
            app_set_preview(G.app, on);
            app_set_setting_int("preview", on);
            InvalidateRect(G.preview, NULL, TRUE);
            return 0;
        }
        case ID_WIDE: {
            int on = checked(G.wide);
            app_set_widescreen(G.app, on);
            app_set_setting_int(G.tv ? "tv_widescreen" : "widescreen", on);
            InvalidateRect(G.preview, NULL, TRUE);
            return 0;
        }
        case ID_MONITOR: {
            int on = checked(G.monitor);
            app_set_monitor(G.app, on);
            app_set_setting_int("monitor", on);
            return 0;
        }
        case ID_FOLDER:
        case IDM_CHOOSE_FOLDER:
            if (!app_is_recording(G.app)) choose_folder();
            return 0;
        case ID_RECORD:
        case IDM_RECORD:
            toggle_record();
            return 0;
        case IDM_SNAPSHOT:
            snapshot();
            return 0;
        case IDM_RCLICK_SNAP:
            G.rclick_snap = !G.rclick_snap;
            CheckMenuItem(G.menu, IDM_RCLICK_SNAP, MF_BYCOMMAND | (G.rclick_snap ? MF_CHECKED : MF_UNCHECKED));
            return 0;
        case IDM_OPEN_FOLDER:
            open_folder();
            return 0;
        case IDM_FULLSCREEN:
            toggle_fullscreen();
            return 0;
        case IDM_ESCAPE:
            if (G.fullscreen) toggle_fullscreen();
            return 0;
        case IDM_PICTURE:
            show_picture();
            break;
        case IDM_EXIT:
            PostMessageW(h, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    case WM_APP_RECDONE: {
        char *path = (char *)lp, msg2[1300];
        G.finishing = 0;
        set_recording_ui(0);
        if (wp && path) {
            snprintf(msg2, sizeof(msg2), "Saved %s", base_name(path));
            show_message(msg2);
            reveal_file(path);
        } else {
            show_message("Recording failed: the file could not be written");
        }
        free(path);
        InvalidateRect(G.preview, NULL, FALSE);
        return 0;
    }
    case WM_CLOSE:
        if (app_is_recording(G.app) && MessageBoxW(h, L"Stop the recording and quit?", L"A recording is in progress",
                                                   MB_ICONQUESTION | MB_OKCANCEL) != IDOK)
            return 0;
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

#include "crashreport.h"

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    crash_report_init();
    (void)prev, (void)cmdline;
    G.inst = inst;
    SetProcessDPIAware();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    HDC sdc = GetDC(NULL);
    G.dpi = GetDeviceCaps(sdc, LOGPIXELSY);
    ReleaseDC(NULL, sdc);

    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; i++) {
        if (!wcscmp(argv[i], L"-v")) hdpvr_set_verbose(1);
        if (!wcscmp(argv[i], L"-vv")) hdpvr_set_verbose(2);
    }
    LocalFree(argv);

    char def[1024];
    app_default_folder(def, sizeof(def));
    app_setting_str("folder", G.folder, sizeof(G.folder), def);

    NONCLIENTMETRICSW ncm = {sizeof(ncm)};
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    G.font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW lf = ncm.lfMessageFont;
    lf.lfHeight = -S(17);
    lf.lfWeight = FW_MEDIUM;
    wcscpy(lf.lfFaceName, L"Consolas");
    G.time_font = CreateFontIndirectW(&lf);
    lf = ncm.lfMessageFont;
    lf.lfHeight = -S(14);
    lf.lfWeight = FW_SEMIBOLD;
    G.badge_font = CreateFontIndirectW(&lf);
    lf = ncm.lfMessageFont;
    lf.lfHeight = -S(16);
    G.msg_font = CreateFontIndirectW(&lf);
    G.bar_brush = GetSysColorBrush(COLOR_BTNFACE);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = preview_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.style = CS_DBLCLKS;
    wc.lpszClassName = L"HDPVRPreview";
    RegisterClassExW(&wc);

    wc.lpfnWndProc = wnd_proc;
    wc.style = 0;
    wc.hbrBackground = G.bar_brush;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.lpszClassName = L"HDPVRCapture";
    RegisterClassExW(&wc);

    wc.lpfnWndProc = pic_proc;
    wc.lpszClassName = L"HDPVRPicture";
    RegisterClassExW(&wc);
    InitCommonControlsEx(&(INITCOMMONCONTROLSEX){sizeof(INITCOMMONCONTROLSEX), ICC_BAR_CLASSES});

    RECT r = {0, 0, S(960), S(540 + BAR_H)};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, TRUE);
    {
        /* short screens: stay inside the work area, clear of the taskbar */
        RECT wa;
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0)) {
            if (r.bottom - r.top > wa.bottom - wa.top) r.bottom = r.top + (wa.bottom - wa.top);
            if (r.right - r.left > wa.right - wa.left) r.right = r.left + (wa.right - wa.left);
        }
    }
    G.wnd = CreateWindowExW(0, L"HDPVRCapture", L"HauppaugeRecorder", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                            CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    build_menu();
    build_controls();

    int input = app_setting_int("input", 0), audio = app_setting_int("audio", 0);
    int quality = app_setting_int("quality", 0), pal = app_setting_int("pal", 0);
    int monitor = app_setting_int("monitor", 1);
    input = input < 0 || input > 2 ? 0 : input;
    audio = audio < 0 || audio > 2 ? 0 : audio;
    quality = quality < 0 || quality >= APP_QUALITIES ? 0 : quality;
    SendMessageW(G.input, CB_SETCURSEL, input, 0);
    SendMessageW(G.audio, CB_SETCURSEL, audio, 0);
    int preview = app_setting_int("preview", 1);
    SendMessageW(G.previewchk, BM_SETCHECK, preview ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(G.x264chk, BM_SETCHECK, app_setting_int("x264_copy", 0) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(G.monitor, BM_SETCHECK, monitor ? BST_CHECKED : BST_UNCHECKED, 0);

    {
        int tv = app_tv_available() && app_setting_int("device", 0) == 1;
        G.tv = tv; /* what the controls show until the engine is up */
        start_engine(tv, input, audio, quality, pal);
        int mins = app_setting_int("stop_after_min", -1);
        if (mins < 0) /* an older version saved the position of a preset */
            mins = app_stop_after_from_index(app_setting_int("stop_after", 0));
        stop_after_set(mins, 1);
    }
    update_folder_button();
    update_enabled();
    layout();

    ACCEL acc[] = {{FCONTROL | FVIRTKEY, 'R', IDM_RECORD},
                   {FCONTROL | FVIRTKEY, 'S', IDM_SNAPSHOT},
                   {FVIRTKEY, VK_F11, IDM_FULLSCREEN},
                   {FVIRTKEY, VK_ESCAPE, IDM_ESCAPE}};
    HACCEL accel = CreateAcceleratorTableW(acc, 4);

    ShowWindow(G.wnd, show);
    upd_win_start(G.wnd, "HauppaugeRecorder");
    SetTimer(G.wnd, TIMER_FRAME, 15, NULL);
    SetTimer(G.wnd, TIMER_UI, 50, NULL);
    tick_ui();

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!TranslateAcceleratorW(G.wnd, accel, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    app_close(G.app); /* finishes a recording still in progress */
    CoUninitialize();
    return 0;
}
