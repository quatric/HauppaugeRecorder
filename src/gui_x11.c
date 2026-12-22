/*
 * HauppaugeRecorder for Linux: a plain Xlib window with the live preview, level
 * meters and the same controls as the Windows and macOS apps (HD PVR only; the
 * WinTV tuner helper is used from the command line). libX11 is loaded at run
 * time, so it builds without any X headers or libraries and runs on X11 and
 * under Wayland through XWayland. The Xlib types used here are declared by
 * hand; they follow the Xlib ABI (long-sized fields).
 */
#define _GNU_SOURCE
#include "app_core.h"
#include "upscale.h"
#include "updater.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define APP_FIELDS int input, audio, quality, pal, wide;

/* ---- minimal Xlib ---- */

typedef struct _XDisplay Display;
typedef unsigned long XID, Window, Atom, Pixmap, Font;
typedef struct _XGC *GC;

typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
} XAnyEvent;
typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window, root, subwindow;
    unsigned long time;
    int x, y, x_root, y_root;
    unsigned int state, keycode;
    int same_screen;
} XKeyEvent;
typedef XKeyEvent XButtonEvent; /* keycode is the button number there */
typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window event, window;
    int x, y, width, height, border_width;
    Window above;
    int override_redirect;
} XConfigureEvent;
typedef struct {
    int type;
    unsigned long serial;
    int send_event;
    Display *display;
    Window window;
    Atom message_type;
    int format;
    union
    {
        char b[20];
        short s[10];
        long l[5];
    } data;
} XClientMessageEvent;
typedef union
{
    int type;
    XAnyEvent xany;
    XKeyEvent xkey;
    XButtonEvent xbutton;
    XConfigureEvent xconfigure;
    XClientMessageEvent xclient;
    long pad[24];
} XEvent;
typedef struct {
    int width, height, xoffset, format;
    char *data;
} XImageHead;

enum { KeyPress = 2, ButtonPress = 4, Expose = 12, ConfigureNotify = 22, ClientMessage = 33, MapNotify = 19 };
enum { KeyPressMask = 1, ButtonPressMask = 4, ExposureMask = 1 << 15, StructureNotifyMask = 1 << 17 };
enum { SubstructureNotifyMask = 1 << 19, SubstructureRedirectMask = 1 << 20 };

#define X_FUNCS(X)                                                                                                     \
    X(Display *, XOpenDisplay, (const char *))                                                                         \
    X(int, XCloseDisplay, (Display *))                                                                                 \
    X(int, XDefaultScreen, (Display *))                                                                                \
    X(Window, XRootWindow, (Display *, int))                                                                           \
    X(int, XDefaultDepth, (Display *, int))                                                                            \
    X(void *, XDefaultVisual, (Display *, int))                                                                        \
    X(Window, XCreateSimpleWindow,                                                                                     \
      (Display *, Window, int, int, unsigned, unsigned, unsigned, unsigned long, unsigned long))                       \
    X(int, XMapWindow, (Display *, Window))                                                                            \
    X(int, XSelectInput, (Display *, Window, long))                                                                    \
    X(int, XStoreName, (Display *, Window, const char *))                                                              \
    X(Atom, XInternAtom, (Display *, const char *, int))                                                               \
    X(int, XSetWMProtocols, (Display *, Window, Atom *, int))                                                          \
    X(int, XPending, (Display *))                                                                                      \
    X(int, XNextEvent, (Display *, XEvent *))                                                                          \
    X(GC, XCreateGC, (Display *, XID, unsigned long, void *))                                                          \
    X(int, XSetForeground, (Display *, GC, unsigned long))                                                             \
    X(int, XSetFont, (Display *, GC, Font))                                                                            \
    X(Font, XLoadFont, (Display *, const char *))                                                                      \
    X(int, XFillRectangle, (Display *, XID, GC, int, int, unsigned, unsigned))                                         \
    X(int, XDrawRectangle, (Display *, XID, GC, int, int, unsigned, unsigned))                                         \
    X(int, XDrawString, (Display *, XID, GC, int, int, const char *, int))                                             \
    X(Pixmap, XCreatePixmap, (Display *, XID, unsigned, unsigned, unsigned))                                           \
    X(int, XFreePixmap, (Display *, Pixmap))                                                                           \
    X(int, XCopyArea, (Display *, XID, XID, GC, int, int, unsigned, unsigned, int, int))                               \
    X(void *, XCreateImage, (Display *, void *, unsigned, int, int, char *, unsigned, unsigned, int, int))             \
    X(int, XPutImage, (Display *, XID, GC, void *, int, int, int, int, unsigned, unsigned))                            \
    X(int, XFree, (void *))                                                                                            \
    X(int, XFlush, (Display *))                                                                                        \
    X(int, XConnectionNumber, (Display *))                                                                             \
    X(unsigned long, XLookupKeysym, (XKeyEvent *, int))                                                                \
    X(int, XSendEvent, (Display *, Window, int, long, XEvent *))                                                       \
    X(int, XChangeProperty, (Display *, Window, Atom, Atom, int, int, const unsigned char *, int))                     \
    X(int, XResizeWindow, (Display *, Window, unsigned, unsigned))                                                     \
    X(int, XUnmapWindow, (Display *, Window))                                                                          \
    X(int, XSync, (Display *, int))

#define DECL(ret, name, args) static ret(*p_##name) args;
X_FUNCS(DECL)
#undef DECL

static int load_x11(void)
{
    void *h = dlopen("libX11.so.6", RTLD_NOW);
    if (!h) h = dlopen("libX11.so", RTLD_NOW);
    if (!h) return -1;
#define LOADF(ret, name, args)                                                                                         \
    if (!(*(void **)&p_##name = dlsym(h, #name))) return -1;
    X_FUNCS(LOADF)
#undef LOADF
    return 0;
}

/* ---- state ---- */

#define BAR_H   64
#define MAX_BTN 24
enum { XK_Escape = 0xff1b, XK_F11 = 0xffc8, XK_Return = 0xff0d };

static struct {
    app_t *app;
    Display *dpy;
    int scr;
    Window wnd, root;
    GC gc;
    Pixmap bar;
    int bar_w;
    int w, h, fullscreen, depth;
    void *visual;
    uint32_t *frame; /* latest picture, fw x fh */
    int fw, fh;
    uint64_t seq;
    uint32_t *scaled; /* window sized backing for the preview */
    int sw, sh;
    void *img;
    int dirty_picture, dirty_bar;
    int preview, stop_min, monitor;
    char folder[1024];
    char status[600];
    unsigned long status_until; /* a message from an action stays until then; after it the engine's own status shows */
    double level[2];
    struct {
        int x, y, w, h;
    } btn[MAX_BTN];
    int nbtn;
    Atom wm_delete, wm_state, wm_fullscreen;
    pthread_mutex_t mu;
    int finishing;
    int done_flag, done_ok;
    char done_path[1100];
    unsigned long last_click;
    APP_FIELDS
} G = {.preview = 1, .monitor = 1, .mu = PTHREAD_MUTEX_INITIALIZER};

static unsigned long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long)(t.tv_sec * 1000UL + t.tv_nsec / 1000000UL);
}

static void set_status(const char *s)
{
    snprintf(G.status, sizeof(G.status), "%s", s ? s : "");
    G.status_until = now_ms() + 6000;
    G.dirty_bar = 1;
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* ---- helper programs ---- */

static void spawn(const char *a, const char *b, const char *c)
{
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int nul = open("/dev/null", 2);
        if (nul >= 0) {
            dup2(nul, 1);
            dup2(nul, 2);
            if (nul > 2) close(nul);
        }
        execlp(a, a, b, c, (char *)NULL);
        _exit(127);
    }
}

static void open_folder(void)
{
    mkdir(G.folder, 0755);
    spawn("xdg-open", G.folder, NULL);
}

/* Runs a dialog tool and reads its one line of output. 1 = got a line, 0 = cancelled, -1 = no such tool. */
static int dialog_line(const char *cmd, char *out, size_t len)
{
    FILE *p = popen(cmd, "r");
    if (!p) return -1;
    int got = fgets(out, (int)len, p) != NULL;
    if (got) out[strcspn(out, "\r\n")] = 0;
    int st = pclose(p);
    if (WIFEXITED(st) && WEXITSTATUS(st) == 127) return -1;
    return got && out[0] ? 1 : 0;
}

static void choose_folder(void)
{
    char cmd[1400], out[1100] = "";
    snprintf(cmd, sizeof(cmd), "zenity --file-selection --directory --title='Recordings folder' 2>/dev/null");
    int r = dialog_line(cmd, out, sizeof(out));
    if (r < 0) {
        snprintf(cmd, sizeof(cmd), "kdialog --getexistingdirectory '%s' 2>/dev/null", G.folder);
        r = dialog_line(cmd, out, sizeof(out));
    }
    if (r > 0) {
        snprintf(G.folder, sizeof(G.folder), "%s", out);
        app_set_setting_str("folder", G.folder);
        G.dirty_bar = 1;
    } else if (r < 0)
        set_status("Install zenity or kdialog to pick a folder, or edit the folder in the config file");
}

/* A number between lo and hi (suggesting *v) from zenity or kdialog; 1 = got one, 0 = cancelled or no tool. */
static int ask_number(const char *title, const char *prompt, double *v, double lo, double hi)
{
    char cmd[700], out[100] = "";
    snprintf(cmd, sizeof(cmd), "zenity --entry --title='%s' --text='%s' --entry-text='%g' 2>/dev/null", title, prompt,
             *v);
    int r = dialog_line(cmd, out, sizeof(out));
    if (r < 0) {
        snprintf(cmd, sizeof(cmd), "kdialog --title '%s' --inputbox '%s' '%g' 2>/dev/null", title, prompt, *v);
        r = dialog_line(cmd, out, sizeof(out));
    }
    if (r < 0) set_status("Install zenity or kdialog to type a bitrate");
    if (r <= 0) return 0;
    double x = strtod(out, NULL);
    *v = x < lo ? lo : x > hi ? hi : x;
    return 1;
}

/* ---- actions ---- */

static void rec_done(void *user, int ok, const char *path)
{
    (void)user;
    pthread_mutex_lock(&G.mu);
    snprintf(G.done_path, sizeof(G.done_path), "%s", path ? path : "");
    G.done_ok = ok;
    G.done_flag = 1;
    pthread_mutex_unlock(&G.mu);
}

static void toggle_fullscreen(void)
{
    XEvent e;
    memset(&e, 0, sizeof(e));
    e.xclient.type = ClientMessage;
    e.xclient.window = G.wnd;
    e.xclient.message_type = G.wm_state;
    e.xclient.format = 32;
    e.xclient.data.l[0] = G.fullscreen ? 0 : 1;
    e.xclient.data.l[1] = (long)G.wm_fullscreen;
    p_XSendEvent(G.dpy, G.root, 0, SubstructureNotifyMask | SubstructureRedirectMask, &e);
    p_XFlush(G.dpy);
    G.fullscreen = !G.fullscreen;
    G.dirty_picture = G.dirty_bar = 1;
}

static void set_stop_min(int m)
{
    G.stop_min = m < 0 ? 0 : m > APP_STOP_AFTER_MAX ? APP_STOP_AFTER_MAX : m;
    app_set_stop_after_minutes(G.app, G.stop_min);
    app_set_setting_int("stop_after_min", G.stop_min);
    G.dirty_bar = 1;
}

/* the next preset time longer than the current one, then no limit */
static void next_stop_preset(void)
{
    int i;
    for (i = 0; i < APP_STOP_AFTERS; i++)
        if (app_stop_after_minutes[i] > G.stop_min) break;
    set_stop_min(i < APP_STOP_AFTERS ? app_stop_after_minutes[i] : 0);
}

/* ---- drawing ---- */

static unsigned long rgb(int r, int g, int b)
{
    return ((unsigned long)r << 16) | (g << 8) | b;
}

static void text(XID d, int x, int y, const char *s, unsigned long col)
{
    p_XSetForeground(G.dpy, G.gc, col);
    p_XDrawString(G.dpy, d, G.gc, x, y, s, (int)strlen(s));
}

static int area_h(void)
{
    return G.fullscreen ? G.h : G.h - BAR_H;
}

static double picture_aspect(void); /* the app's: 4:3, 16:9 */

static void picture_rect(int *x, int *y, int *w, int *h)
{
    int aw = G.w, ah = area_h();
    double asp = picture_aspect();
    *w = aw;
    *h = (int)(aw / asp);
    if (*h > ah) {
        *h = ah;
        *w = (int)(ah * asp);
    }
    *x = (aw - *w) / 2;
    *y = (ah - *h) / 2;
}

static void draw_picture(void)
{
    if (G.w < 2 || area_h() < 2) return;
    if (!G.scaled || G.sw != G.w || G.sh != area_h()) {
        if (G.img) {
            ((XImageHead *)G.img)->data = NULL;
            p_XFree(G.img);
            G.img = NULL;
        }
        free(G.scaled);
        G.sw = G.w;
        G.sh = area_h();
        G.scaled = calloc((size_t)G.sw * G.sh, 4);
        if (!G.scaled) return;
        G.img = p_XCreateImage(G.dpy, G.visual, (unsigned)G.depth, 2, 0, (char *)G.scaled, (unsigned)G.sw,
                               (unsigned)G.sh, 32, 0);
    }
    if (!G.img) return;
    memset(G.scaled, 0, (size_t)G.sw * G.sh * 4);
    int px, py, pw, ph;
    picture_rect(&px, &py, &pw, &ph);
    if (G.preview && G.frame && G.fw > 0 && G.fh > 0 && pw > 0 && ph > 0) {
        int *xm = malloc(sizeof(int) * (size_t)pw);
        if (xm) {
            for (int x = 0; x < pw; x++)
                xm[x] = x * G.fw / pw;
            for (int y = 0; y < ph; y++) {
                const uint32_t *src = G.frame + (size_t)(y * G.fh / ph) * G.fw;
                uint32_t *dst = G.scaled + (size_t)(py + y) * G.sw + px;
                for (int x = 0; x < pw; x++)
                    dst[x] = src[xm[x]];
            }
            free(xm);
        }
    }
    p_XPutImage(G.dpy, G.wnd, G.gc, G.img, 0, 0, 0, 0, (unsigned)G.sw, (unsigned)G.sh);
    G.dirty_picture = 0;
}

/* Buttons are numbered in the order they are drawn: id i is the i'th button() call of draw_bar. */
static void button(Pixmap d, int i, int x, int y, int w, const char *label, int on, int enabled)
{
    if (i >= MAX_BTN) return;
    G.btn[i].x = x, G.btn[i].y = y, G.btn[i].w = enabled ? w : 0, G.btn[i].h = 24; /* a disabled one takes no clicks */
    if (i >= G.nbtn) G.nbtn = i + 1;
    p_XSetForeground(G.dpy, G.gc, on ? rgb(70, 110, 170) : rgb(70, 70, 76));
    p_XFillRectangle(G.dpy, d, G.gc, x, y, (unsigned)w, 24);
    p_XSetForeground(G.dpy, G.gc, rgb(110, 110, 118));
    p_XDrawRectangle(G.dpy, d, G.gc, x, y, (unsigned)w - 1, 23);
    int tw = (int)strlen(label) * 6;
    text(d, x + (w - tw) / 2, y + 16, label, enabled ? rgb(235, 235, 235) : rgb(130, 130, 130));
}

static void meter(Pixmap d, int x, int y, int w, double lv)
{
    p_XSetForeground(G.dpy, G.gc, rgb(20, 20, 22));
    p_XFillRectangle(G.dpy, d, G.gc, x, y, (unsigned)w, 8);
    int fill = (int)(lv / 60.0 * w);
    if (fill > w) fill = w;
    for (int i = 0; i < fill; i += 3) {
        double f = (double)i / w;
        p_XSetForeground(G.dpy, G.gc, f > 0.92 ? rgb(220, 60, 50) : f > 0.75 ? rgb(230, 190, 60) : rgb(70, 200, 90));
        p_XFillRectangle(G.dpy, d, G.gc, x + i, y, 2, 8);
    }
}

/* the bar's background and the clock; the app draws its buttons on it, then bar_end() puts it on the window */
static Pixmap bar_begin(void)
{
    if (!G.bar || G.bar_w != G.w) {
        if (G.bar) p_XFreePixmap(G.dpy, G.bar);
        G.bar = p_XCreatePixmap(G.dpy, G.wnd, (unsigned)G.w, BAR_H, (unsigned)G.depth);
        G.bar_w = G.w;
    }
    p_XSetForeground(G.dpy, G.gc, rgb(40, 40, 44));
    p_XFillRectangle(G.dpy, G.bar, G.gc, 0, 0, (unsigned)G.w, BAR_H);
    return G.bar;
}

static void bar_end(Pixmap d, int rec, int sx)
{
    char buf[1200];
    int s = rec ? (int)app_record_seconds(G.app) : 0;
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    text(d, G.w - 62, 22, buf, rec ? rgb(240, 90, 80) : rgb(200, 200, 200));
    snprintf(buf, sizeof(buf), "%s", G.status);
    int maxc = (G.w - sx - 6) / 6;
    if (maxc > 0 && (int)strlen(buf) > maxc) buf[maxc] = 0;
    text(d, sx, 50, buf, rgb(200, 200, 200));
    p_XCopyArea(G.dpy, d, G.wnd, G.gc, 0, 0, (unsigned)G.w, BAR_H, 0, G.h - BAR_H);
    G.dirty_bar = 0;
}

static void tick_levels(void)
{
    double db[2];
    app_peaks(G.app, db);
    for (int c = 0; c < 2; c++) {
        double v = db[c] + 60, decayed = G.level[c] - 1.5;
        G.level[c] = v > decayed ? v : decayed < 0 ? 0 : decayed;
    }
    if (!G.fullscreen) G.dirty_bar = 1;
}

static void press(int b);         /* the app's */
static void key(unsigned long k); /* the app's keys, besides the common ones below */

static void handle(XEvent *e)
{
    switch (e->type) {
    case Expose:
        G.dirty_picture = G.dirty_bar = 1;
        break;
    case ConfigureNotify:
        G.w = e->xconfigure.width;
        G.h = e->xconfigure.height;
        G.dirty_picture = G.dirty_bar = 1;
        break;
    case ClientMessage:
        if ((Atom)e->xclient.data.l[0] == G.wm_delete) G.finishing = -1; /* quit */
        break;
    case KeyPress: {
        unsigned long k = p_XLookupKeysym(&e->xkey, 0);
        if (k == 'f' || k == 'F' || k == XK_F11 || (k == XK_Escape && G.fullscreen))
            toggle_fullscreen();
        else if (k == '+' || k == '=' || k == 0xffab) /* a custom "Stop after": +/- change it by a minute */
            set_stop_min(G.stop_min + 1);
        else if (k == '-' || k == '_' || k == 0xffad)
            set_stop_min(G.stop_min - 1);
        else if (k == 'q' || k == 'Q')
            G.finishing = -1;
        else
            key(k);
        break;
    }
    case ButtonPress: {
        int x = e->xbutton.x, y = e->xbutton.y - (G.h - BAR_H);
        if (e->xbutton.keycode != 1) break;
        if (!G.fullscreen && y >= 0) {
            for (int i = 0; i < G.nbtn; i++)
                if (G.btn[i].w && x >= G.btn[i].x && x < G.btn[i].x + G.btn[i].w && y >= G.btn[i].y &&
                    y < G.btn[i].y + G.btn[i].h)
                    press(i);
        } else {
            unsigned long t = now_ms();
            if (t - G.last_click < 400) toggle_fullscreen();
            G.last_click = t;
        }
        break;
    }
    }
}

/* the window, the atoms; the app has already set G.w/G.h */
static int open_window(void)
{
    if (load_x11() || !(G.dpy = p_XOpenDisplay(NULL))) {
        fprintf(stderr, "%s: cannot open an X display (libX11 and a running X11 or XWayland session are needed)\n",
                APP_NAME);
        return -1;
    }
    G.scr = p_XDefaultScreen(G.dpy);
    G.root = p_XRootWindow(G.dpy, G.scr);
    G.depth = p_XDefaultDepth(G.dpy, G.scr);
    G.visual = p_XDefaultVisual(G.dpy, G.scr);
    G.wnd = p_XCreateSimpleWindow(G.dpy, G.root, 0, 0, (unsigned)G.w, (unsigned)G.h, 0, 0, 0);
    G.gc = p_XCreateGC(G.dpy, G.wnd, 0, NULL);
    p_XSetFont(G.dpy, G.gc, p_XLoadFont(G.dpy, "fixed"));
    G.wm_delete = p_XInternAtom(G.dpy, "WM_DELETE_WINDOW", 0);
    G.wm_state = p_XInternAtom(G.dpy, "_NET_WM_STATE", 0);
    G.wm_fullscreen = p_XInternAtom(G.dpy, "_NET_WM_STATE_FULLSCREEN", 0);
    p_XSetWMProtocols(G.dpy, G.wnd, &G.wm_delete, 1);
    p_XSelectInput(G.dpy, G.wnd, KeyPressMask | ButtonPressMask | ExposureMask | StructureNotifyMask);
    return 0;
}
/* ---- self-update (updater.c): asks with zenity or kdialog, else just says so in the status bar ---- */

/* 1 = yes, 0 = no, -1 = no dialog tool */
static int ask_update(const char *text)
{
    char cmd[600];
    snprintf(
        cmd, sizeof(cmd),
        "zenity --question --title='Update available' --text='%s' --ok-label='Update Now' --cancel-label='Not Now' 2>/dev/null",
        text);
    int r = upd_run(cmd);
    if (r != -1 && WIFEXITED(r) && WEXITSTATUS(r) != 127) return WEXITSTATUS(r) == 0;
    snprintf(cmd, sizeof(cmd), "kdialog --title 'Update available' --yesno '%s' 2>/dev/null", text);
    r = upd_run(cmd);
    if (r != -1 && WIFEXITED(r) && WEXITSTATUS(r) != 127) return WEXITSTATUS(r) == 0;
    return -1;
}

static void *update_thread(void *unused)
{
    (void)unused;
    upd_t u;
    char text[300], err[300], page[200];
    if (!upd_check(APP_NAME, &u)) return NULL;
    upd_page(&u, page, sizeof(page));
    snprintf(text, sizeof(text),
             "%s %s is out (you have v%s). Update now? It downloads in the background and %s restarts when it is done.",
             u.app, u.tag, upd_version(), u.app);
    int yes = ask_update(text);
    if (yes < 0) {
        snprintf(text, sizeof(text), "%s %s is out: %s", u.app, u.tag, page);
        set_status(text);
    } else if (yes) {
        set_status("Downloading the update...");
        if (upd_install(&u, err, sizeof(err)) == 0)
            __atomic_store_n(&G.finishing, -1, __ATOMIC_SEQ_CST); /* quit; the swap waits for the exit */
        else
            set_status(err);
    }
    return NULL;
}

/* ---- the HD PVR's controls ---- */

enum {
    B_RECORD,
    B_UPSCALE,
    B_SNAP,
    B_INPUT,
    B_AUDIO,
    B_QUALITY,
    B_PAL,
    B_WIDE,
    B_PREVIEW,
    B_MONITOR,
    B_VOLUME,
    B_X264,
    B_STOPAFTER,
    B_FOLDER,
    B_OPEN
};

static double picture_aspect(void)
{
    return app_aspect(G.app);
}

static int custom_kbps(void)
{
    int k = app_setting_int("custom_kbps", 8000);
    return k < 1000 ? 1000 : k > 13500 ? 13500 : k;
}

static void quality_label(int q, char *out, int len)
{
    if (q == APP_QUALITIES - 1)
        snprintf(out, (size_t)len, "Custom (%g Mbit/s)", custom_kbps() / 1000.0);
    else
        snprintf(out, (size_t)len, "%s", app_quality_names[q]);
}

/* restarts the encoder (a few seconds); the engine ignores it while recording */
static void source_changed(void)
{
    app_set_setting_int("input", G.input);
    app_set_setting_int("audio", G.audio);
    app_set_setting_int("quality", G.quality);
    app_set_setting_int("pal", G.pal);
    app_set_source(G.app, G.input, G.audio, G.quality, G.pal);
    G.dirty_bar = 1;
}

static void toggle_record(void)
{
    if (G.finishing) return;
    if (app_is_recording(G.app)) {
        G.finishing = 1;
        set_status("Finishing the file...");
        app_record_stop(G.app, rec_done, NULL);
        return;
    }
    char path[1100], err[300], msg[1300];
    if (app_record_start(G.app, G.folder, path, sizeof(path), err, sizeof(err))) {
        set_status(err);
        return;
    }
    snprintf(msg, sizeof(msg), "Recording to %s", base_name(path));
    set_status(msg);
    G.status_until = ~0UL; /* stays until the recording ends */
}

static void snapshot(void)
{
    char path[1100], err[300], msg[1300];
    if (app_snapshot(G.app, G.folder, path, sizeof(path), err, sizeof(err)))
        set_status(err);
    else {
        snprintf(msg, sizeof(msg), "Saved %s", base_name(path));
        set_status(msg);
    }
}

static void press(int b)
{
    int rec = app_is_recording(G.app) || G.finishing;
    switch (b) {
    case B_RECORD:
        toggle_record();
        break;
    case B_SNAP:
        snapshot();
        break;
    case B_INPUT:
        if (!rec) {
            G.input = (G.input + 1) % 3;
            source_changed();
        }
        break;
    case B_AUDIO:
        if (!rec) {
            G.audio = (G.audio + 1) % 3;
            source_changed();
        }
        break;
    case B_QUALITY:
        if (rec) break;
        G.quality = (G.quality + 1) % APP_QUALITIES;
        if (G.quality == APP_QUALITIES - 1) { /* custom: ask for the bitrate */
            double mbps = custom_kbps() / 1000.0;
            if (ask_number("Custom video bitrate", "Average bitrate in Mbit/s (1 to 13.5, the HD PVR limit):", &mbps, 1,
                           13.5))
                app_set_setting_int("custom_kbps", (int)(mbps * 1000 + 0.5));
            else
                G.quality = 0; /* cancelled or no dialog tool */
        }
        source_changed();
        break;
    case B_PAL:
        if (!rec) {
            G.pal = !G.pal;
            source_changed();
        }
        break;
    case B_WIDE:
        if (!rec) {
            G.wide = !G.wide;
            app_set_widescreen(G.app, G.wide);
            app_set_setting_int("widescreen", G.wide);
            G.dirty_picture = G.dirty_bar = 1;
        }
        break;
    case B_PREVIEW:
        G.preview = !G.preview;
        app_set_preview(G.app, G.preview);
        app_set_setting_int("preview", G.preview);
        G.dirty_picture = G.dirty_bar = 1;
        break;
    case B_MONITOR:
        G.monitor = !G.monitor;
        app_set_monitor(G.app, G.monitor);
        app_set_setting_int("monitor", G.monitor);
        G.dirty_bar = 1;
        break;
    case B_VOLUME: /* 100 -> 75 -> 50 -> 25 -> 0 -> 100 */
        app_set_volume(G.app, app_volume(G.app) > 0 ? (app_volume(G.app) - 1) / 25 * 25 : 100);
        G.dirty_bar = 1;
        break;
    case B_X264: /* after a recording, also make a smaller x264 .mp4 */
        app_set_setting_int("x264_copy", !app_setting_int("x264_copy", 0));
        G.dirty_bar = 1;
        break;
    case B_STOPAFTER:
        next_stop_preset();
        break;
    case B_UPSCALE: { /* original, 720p, 1080p, 4K; a custom size is set in settings.ini */
        char spec[32];
        if (app_is_recording(G.app)) break;
        app_setting_str("upscale", spec, sizeof(spec), "");
        app_set_setting_str("upscale", upscale_choice_specs[(upscale_choice(spec) + 1) % UPSCALE_CUSTOM]);
    } break;
    case B_FOLDER:
        if (!rec) choose_folder();
        break;
    case B_OPEN:
        open_folder();
        break;
    }
    G.dirty_bar = 1;
}

static void key(unsigned long k)
{
    if (k == 'r' || k == 'R')
        press(B_RECORD);
    else if (k == 's' || k == 'S')
        press(B_SNAP);
    else if (k == 'm' || k == 'M')
        press(B_MONITOR);
    else if (k == 'e' || k == 'E')
        press(B_PREVIEW);
}

static void draw_bar(void)
{
    if (G.fullscreen || G.w < 2) return;
    Pixmap d = bar_begin();
    int rec = app_is_recording(G.app) || G.finishing, x = 8;
    char buf[200], ql[80];
    button(d, B_RECORD, x, 6, 96, G.finishing ? "Finishing..." : rec ? "Stop (R)" : "Record (R)", rec, !G.finishing);
    x += 102;
    button(d, B_SNAP, x, 6, 96, "Snapshot (S)", 0, 1);
    x += 102;
    snprintf(buf, sizeof(buf), "Input: %s", app_video_names[G.input]);
    button(d, B_INPUT, x, 6, 150, buf, 0, !rec);
    x += 156;
    snprintf(buf, sizeof(buf), "Audio: %s", app_audio_names[G.audio]);
    button(d, B_AUDIO, x, 6, 150, buf, 0, !rec);
    x += 156;
    quality_label(G.quality, ql, sizeof(ql));
    button(d, B_QUALITY, x, 6, 168, ql, 0, !rec);
    x += 174;
    button(d, B_PAL, x, 6, 50, "PAL", G.pal, !rec);
    x += 56;
    button(d, B_WIDE, x, 6, 84, G.wide ? "Widescreen" : "4:3", G.wide, !rec);
    x += 90;
    button(d, B_PREVIEW, x, 6, 84, G.preview ? "Preview" : "No preview", G.preview, 1);

    text(d, 8, 50, "L", rgb(170, 170, 170));
    meter(d, 20, 42, 100, G.level[0]);
    text(d, 130, 50, "R", rgb(170, 170, 170));
    meter(d, 142, 42, 100, G.level[1]);
    x = 256;
    button(d, B_MONITOR, x, 36, 76, G.monitor ? "Monitor" : "Muted", G.monitor, 1);
    x += 82;
    snprintf(buf, sizeof(buf), "Vol %d%%", app_volume(G.app));
    button(d, B_VOLUME, x, 36, 68, buf, 0, 1);
    x += 74;
    char sl[48];
    app_stop_after_label(G.stop_min, sl, sizeof(sl));
    snprintf(buf, sizeof(buf), "Stop: %s", sl);
    button(d, B_STOPAFTER, x, 36, 124, buf, G.stop_min > 0, 1);
    x += 130;
    button(d, B_X264, x, 36, 100, app_setting_int("x264_copy", 0) ? "x264 copy: on" : "x264 copy",
           app_setting_int("x264_copy", 0), 1);
    x += 106;
    button(d, B_FOLDER, x, 36, 70, "Folder...", 0, !rec);
    x += 76;
    button(d, B_OPEN, x, 36, 56, "Open", 0, 1);
    x += 64;
    {
        char spec[32], label[48];
        app_setting_str("upscale", spec, sizeof(spec), "");
        snprintf(label, sizeof(label), "Size: %s", upscale_choice(spec) ? spec : "original");
        button(d, B_UPSCALE, x, 36, 104, label, upscale_choice(spec) != 0, !rec);
        x += 110;
    }
    bar_end(d, rec, x);
}

static void update_title(void)
{
    char t[200];
    int w, h, fps;
    if (app_signal(G.app, &w, &h, &fps))
        snprintf(t, sizeof(t), "%s - %dx%d at %d", APP_NAME, w, h, fps);
    else
        snprintf(t, sizeof(t), "%s", APP_NAME);
    p_XStoreName(G.dpy, G.wnd, t);
}


#include "crashreport.h"

int main(void)
{
    crash_report_init();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);
    G.w = 1100;
    G.h = 620 + BAR_H;
    if (open_window()) return 1;
    G.input = app_setting_int("input", 0) % 3;
    G.audio = app_setting_int("audio", 0) % 3;
    G.quality = app_setting_int("quality", 0);
    if (G.quality < 0 || G.quality >= APP_QUALITIES) G.quality = 0;
    G.pal = app_setting_int("pal", 0);
    G.wide = app_setting_int("widescreen", 0);
    G.preview = app_setting_int("preview", 1);
    G.monitor = app_setting_int("monitor", 1);
    G.app = app_start(G.input, G.audio, G.quality, G.pal);
    if (!G.app) {
        fprintf(stderr, "%s: cannot start (out of memory or threads)\n", APP_NAME);
        return 1;
    }
    G.stop_min = app_setting_int("stop_after_min", -1);
    if (G.stop_min < 0) /* an older version saved the position of a preset */
        G.stop_min = app_stop_after_from_index(app_setting_int("stop_after", 0));
    if (G.stop_min > APP_STOP_AFTER_MAX) G.stop_min = 0;
    app_set_stop_after_minutes(G.app, G.stop_min);
    app_set_widescreen(G.app, G.wide);
    app_set_preview(G.app, G.preview);
    app_set_monitor(G.app, G.monitor);
    for (int i = 0; i < 5; i++) {
        char k[16];
        snprintf(k, sizeof(k), "picture%d", i);
        int v = app_setting_int(k, -1);
        if (v >= 0) app_set_picture(G.app, i, v);
    }
    app_setting_str("folder", G.folder, sizeof(G.folder), "");
    if (!G.folder[0]) app_default_folder(G.folder, sizeof(G.folder));
    update_title();
    p_XMapWindow(G.dpy, G.wnd);
    p_XFlush(G.dpy);
    pthread_t upd;
    if (pthread_create(&upd, NULL, update_thread, NULL) == 0) pthread_detach(upd);

    int fd = p_XConnectionNumber(G.dpy);
    unsigned long last_ui = 0;
    for (;;) {
        struct pollfd pf = {fd, POLLIN, 0};
        poll(&pf, 1, 15);
        while (p_XPending(G.dpy)) {
            XEvent e;
            p_XNextEvent(G.dpy, &e);
            handle(&e);
        }
        if (G.finishing == -1) {
            if (app_is_recording(G.app)) set_status("Finishing the recording before quitting...");
            break;
        }
        int w, h;
        app_frame_size(G.app, &w, &h);
        if (w > 0 && h > 0 && (w != G.fw || h != G.fh)) {
            free(G.frame);
            G.frame = calloc((size_t)w * h, 4);
            G.fw = w;
            G.fh = h;
            update_title();
        }
        if (G.frame && app_get_frame(G.app, G.frame, G.fw, G.fh, &G.seq)) G.dirty_picture = 1;
        pthread_mutex_lock(&G.mu);
        if (G.done_flag) {
            G.done_flag = 0;
            G.finishing = 0;
            char msg[1300];
            if (G.done_ok) {
                snprintf(msg, sizeof(msg), "Saved %s%s", base_name(G.done_path),
                         app_setting_int("x264_copy", 0) ? " (the x264 copy is being made)" : "");
                set_status(msg);
            } else
                set_status("The recording failed (disk full or write error)");
        }
        pthread_mutex_unlock(&G.mu);
        unsigned long t = now_ms();
        if (t - last_ui >= 50) {
            last_ui = t;
            tick_levels();
            if (t > G.status_until && !G.finishing) { /* nothing of ours to say: the engine's own status */
                char st[300];
                app_status(G.app, st, sizeof(st));
                if (strcmp(st, G.status)) {
                    snprintf(G.status, sizeof(G.status), "%s", st);
                    G.dirty_bar = 1;
                }
            }
            if (!G.finishing && app_stop_after_due(G.app)) toggle_record(); /* "Stop after" */
        }
        if (G.dirty_picture) draw_picture();
        if (G.dirty_bar) draw_bar();
        p_XFlush(G.dpy);
    }
    app_close(G.app); /* finishes a recording still in progress */
    p_XCloseDisplay(G.dpy);
    return 0;
}
