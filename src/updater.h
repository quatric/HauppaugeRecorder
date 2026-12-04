/*
 * Self-update from GitHub releases (quatric/<app>), shared by every GUI.
 * upd_check() and upd_install() block on the network: call them from a
 * worker thread. After upd_install() returns 0 the caller must quit; the
 * new copy starts once this process has exited.
 */
#ifndef UPDATER_H
#define UPDATER_H

#include <stddef.h>

typedef struct {
    char app[48];    /* repo and asset prefix, e.g. DazzleRecorder */
    char tag[40];    /* newest release, e.g. v0.12.0 */
    char asset[160]; /* this platform's archive in that release */
} upd_t;

/* The running version ("0.11.4"); "0.0.0-dev" when the build did not set APP_VERSION. */
const char *upd_version(void);
/* 1 and u filled when a newer release exists, else 0 (also offline, dev builds, or <APP>_NO_UPDATE_CHECK set). */
int upd_check(const char *app, upd_t *u);
/* The release page, for "open the download page" fallbacks. */
void upd_page(const upd_t *u, char *out, size_t n);
/* Downloads and unpacks the new version and schedules the swap. 0 on success, else err says why. */
int upd_install(const upd_t *u, char *err, int errlen);

#ifndef _WIN32
/* system() that still reports the exit status when the process ignores SIGCHLD */
int upd_run(const char *cmd);
#endif

#ifdef __APPLE__
/* updater_mac.m: check in the background and offer the update in an alert */
void upd_mac_start(const char *app);
#endif

#ifdef _WIN32
/* updater_win.c: check in the background and offer the update in a message box; wnd is closed to finish */
void upd_win_start(void *wnd, const char *app);
#endif

/* exposed for tests */
int upd_newer(const char *candidate, const char *current);
const char *upd_asset_name(const char *app, char *out, size_t n);
int upd_tag_from_url(const char *url, char *tag, size_t n);

#endif
