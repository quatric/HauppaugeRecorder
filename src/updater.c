#include "updater.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <wininet.h>
#else
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif

const char *upd_version(void) { return APP_VERSION; }

/* "v1.2.3" or "1.2.3" into up to four numbers; 0 for anything else (so "0.0.0-dev" never updates). */
static int parse_ver(const char *s, long v[4])
{
    int n = 0;
    memset(v, 0, 4 * sizeof *v);
    if (*s == 'v')
        s++;
    for (;;) {
        char *e;
        if (!isdigit((unsigned char)*s))
            return 0;
        v[n++] = strtol(s, &e, 10);
        if (*e == 0)
            return 1;
        if (*e != '.' || n == 4)
            return 0;
        s = e + 1;
    }
}

int upd_newer(const char *candidate, const char *current)
{
    long a[4], b[4];
    if (!parse_ver(candidate, a) || !parse_ver(current, b))
        return 0;
    for (int i = 0; i < 4; i++)
        if (a[i] != b[i])
            return a[i] > b[i];
    return 0;
}

/* The tag out of https://github.com/<owner>/<repo>/releases/tag/<tag> (what /releases/latest redirects to).
 * Only plain version tags pass, so the tag is safe to put in a URL or a shell command. */
int upd_tag_from_url(const char *url, char *tag, size_t n)
{
    static const char key[] = "/releases/tag/";
    long v[4];
    const char *p = strstr(url, key);
    size_t len = 0;
    if (!p)
        return 0;
    p += sizeof key - 1;
    while (p[len] && !isspace((unsigned char)p[len]) && p[len] != '?' && p[len] != '#')
        len++;
    if (len == 0 || len >= n)
        return 0;
    memcpy(tag, p, len);
    tag[len] = 0;
    return parse_ver(tag, v);
}

static int safe_name(const char *s)
{
    if (!*s)
        return 0;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s))
            return 0;
    return 1;
}

const char *upd_asset_name(const char *app, char *out, size_t n)
{
#if defined(__APPLE__)
#ifdef LEGACY_MAC
    snprintf(out, n, "%s-macos-legacy-ppc-i386-app.zip", app);
#else
    snprintf(out, n, "%s-macos-universal-app.zip", app);
#endif
#elif defined(_WIN32)
#if defined(__aarch64__) || defined(_M_ARM64)
    snprintf(out, n, "%s-aarch64-windows-setup.exe", app);
#elif defined(__x86_64__) || defined(_M_X64)
    snprintf(out, n, "%s-x86_64-windows-setup.exe", app);
#else
    snprintf(out, n, "%s-x86-windows-setup.exe", app);
#endif
#elif defined(__linux__)
#if defined(__x86_64__)
#define UPD_ARCH "x86_64"
#elif defined(__aarch64__)
#define UPD_ARCH "aarch64"
#elif defined(__arm__)
#define UPD_ARCH "arm"
#else
#define UPD_ARCH "x86"
#endif
#ifdef __arm__
    snprintf(out, n, "%s-arm-linux-gnueabihf.tar.gz", app);
#elif defined(__GLIBC__)
    snprintf(out, n, "%s-" UPD_ARCH "-linux-gnu.tar.gz", app);
#else
    snprintf(out, n, "%s-" UPD_ARCH "-linux-musl.tar.gz", app);
#endif
#else
    return NULL;
#endif
    return out;
}

void upd_page(const upd_t *u, char *out, size_t n)
{
    snprintf(out, n, "https://github.com/quatric/%s/releases/tag/%s", u->app, u->tag);
}

static void asset_url(const upd_t *u, char *out, size_t n)
{
    snprintf(out, n, "https://github.com/quatric/%s/releases/download/%s/%s", u->app, u->tag, u->asset);
}

static void say(char *err, int errlen, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, (size_t)errlen, fmt, ap);
    va_end(ap);
}

#ifdef _WIN32

static HINTERNET win_open(HINTERNET *session, const char *url)
{
    *session = InternetOpenA("quatric-updater", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
    if (!*session)
        return NULL;
    return InternetOpenUrlA(*session, url, NULL, 0,
                            INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_COOKIES |
                                INTERNET_FLAG_NO_UI,
                            0);
}

static int latest_tag(const char *app, char *tag, size_t n)
{
    char url[160], fin[512];
    DWORD len = sizeof fin;
    HINTERNET s, h;
    int ok = 0;
    snprintf(url, sizeof url, "https://github.com/quatric/%s/releases/latest", app);
    h = win_open(&s, url);
    if (h) {
        /* InternetOpenUrl follows the redirect to .../releases/tag/<tag>; this is where it ended up */
        if (InternetQueryOptionA(h, INTERNET_OPTION_URL, fin, &len))
            ok = upd_tag_from_url(fin, tag, n);
        InternetCloseHandle(h);
    }
    if (s)
        InternetCloseHandle(s);
    return ok;
}

int upd_install(const upd_t *u, char *err, int errlen)
{
    char url[400], path[MAX_PATH + 64], buf[1 << 15];
    DWORD code = 0, len = sizeof code, got, total = 0, want = 0;
    HINTERNET s, h;
    FILE *f;
    int ok = 0;
    asset_url(u, url, sizeof url);
    path[0] = 0;
    if (!GetTempPathA(MAX_PATH, path)) {
        say(err, errlen, "Cannot find the temp folder.");
        return 1;
    }
    snprintf(path + strlen(path), 64, "%s-update.exe", u->app);
    h = win_open(&s, url);
    if (!h) {
        say(err, errlen, "Could not reach GitHub.");
        if (s)
            InternetCloseHandle(s);
        return 1;
    }
    HttpQueryInfoA(h, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &code, &len, NULL);
    len = sizeof want;
    if (!HttpQueryInfoA(h, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &want, &len, NULL))
        want = 0;
    f = code == 200 ? fopen(path, "wb") : NULL;
    if (f) {
        while (InternetReadFile(h, buf, sizeof buf, &got) && got) {
            if (fwrite(buf, 1, got, f) != got)
                break;
            total += got;
        }
        ok = fclose(f) == 0 && total > 0 && (!want || total == want);
    }
    InternetCloseHandle(h);
    InternetCloseHandle(s);
    if (!ok) {
        remove(path);
        say(err, errlen, code == 200 ? "The download was interrupted." : "%s is not available (HTTP %lu).", u->asset,
            (unsigned long)code);
        return 1;
    }
    /* The installer replaces files this process has locked, so a script starts it once we have exited. It asks
     * for admin rights itself. (Without tasklist, as on XP Home, it starts at once.) */
    {
        char tmp[MAX_PATH + 1], bat[2 * MAX_PATH + 64], cmd[3 * MAX_PATH + 64];
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        DWORD pid = GetCurrentProcessId();
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        tmp[0] = 0;
        GetTempPathA(MAX_PATH, tmp);
        snprintf(bat, sizeof bat, "%s%s-update.bat", tmp, u->app);
        f = tmp[0] ? fopen(bat, "w") : NULL;
        if (f) {
            fprintf(f, "@echo off\r\n:wait\r\ntasklist /FI \"PID eq %lu\" 2>nul | find \" %lu \" >nul && (ping -n 2 127.0.0.1 >nul & goto wait)\r\n"
                       "start \"\" \"%s\"\r\n(goto) 2>nul & del \"%%~f0\"\r\n",
                    (unsigned long)pid, (unsigned long)pid, path);
            ok = fclose(f) == 0;
        } else
            ok = 0;
        snprintf(cmd, sizeof cmd, "cmd /c \"%s\"", bat);
        if (!ok || !CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            remove(path);
            if (tmp[0])
                remove(bat);
            say(err, errlen, "Could not start the downloaded installer.");
            return 1;
        }
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    return 0;
}

#else /* POSIX: curl does the networking (it ships with macOS and nearly every Linux), sh does the swap */

static int latest_tag(const char *app, char *tag, size_t n)
{
    char cmd[256], url[512];
    FILE *p;
    size_t k;
    snprintf(cmd, sizeof cmd,
             "curl -fsIL -m 15 -o /dev/null -w '%%{url_effective}' https://github.com/quatric/%s/releases/latest 2>/dev/null",
             app);
    p = popen(cmd, "r");
    if (!p)
        return 0;
    k = fread(url, 1, sizeof url - 1, p);
    url[k] = 0;
    pclose(p);
    return upd_tag_from_url(url, tag, n);
}

#include <signal.h>

/* system(), but the exit status survives a process that ignores SIGCHLD (the Linux GUIs do, to avoid zombies) */
int upd_run(const char *cmd)
{
    struct sigaction dfl, old;
    int r;
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(SIGCHLD, &dfl, &old);
    r = system(cmd);
    sigaction(SIGCHLD, &old, NULL);
    return r;
}

/* s single-quoted for sh */
static char *shq(char *dst, size_t n, const char *s)
{
    size_t o = 0;
    if (n < 3) {
        if (n)
            dst[0] = 0;
        return dst;
    }
    dst[o++] = '\'';
    for (; *s && o + 5 < n; s++) {
        if (*s == '\'') {
            memcpy(dst + o, "'\\''", 4);
            o += 4;
        } else
            dst[o++] = *s;
    }
    dst[o++] = '\'';
    dst[o] = 0;
    return dst;
}

static int self_path(char *out, size_t n)
{
    char raw[PATH_MAX];
#ifdef __APPLE__
    uint32_t sz = sizeof raw;
    if (_NSGetExecutablePath(raw, &sz) != 0)
        return 0;
#else
    ssize_t k = readlink("/proc/self/exe", raw, sizeof raw - 1);
    if (k <= 0)
        return 0;
    raw[k] = 0;
#endif
    return realpath(raw, out) != NULL && strlen(out) < n;
}

int upd_install(const upd_t *u, char *err, int errlen)
{
    char exe[PATH_MAX], root[PATH_MAX], parent[PATH_MAX], tmp[PATH_MAX + 64], url[400], file[PATH_MAX + 200];
    char q1[4 * PATH_MAX], q2[4 * PATH_MAX], q3[4 * PATH_MAX], cmd[12 * PATH_MAX], *slash;
    FILE *f;

    if (!self_path(exe, sizeof exe)) {
        say(err, errlen, "Cannot tell where %s is installed.", u->app);
        return 1;
    }
    snprintf(root, sizeof root, "%s", exe);
#ifdef __APPLE__
    /* the whole .app is replaced */
    slash = strstr(root, ".app/Contents/MacOS/");
    if (!slash) {
        say(err, errlen, "%s is not running from an app bundle.", u->app);
        return 1;
    }
    slash[4] = 0;
    snprintf(parent, sizeof parent, "%s", root);
    slash = strrchr(parent, '/');
#else
    /* every file next to the executable is replaced */
    snprintf(parent, sizeof parent, "%s", exe);
    slash = strrchr(parent, '/');
#endif
    if (!slash) {
        say(err, errlen, "Cannot tell where %s is installed.", u->app);
        return 1;
    }
    *slash = 0;
    if (access(parent[0] ? parent : "/", W_OK) != 0) {
        say(err, errlen, "%s has no write access to %s.", u->app, parent);
        return 1;
    }
    /* staged beside the install so the final move stays on one filesystem */
    snprintf(tmp, sizeof tmp, "%s/.%s-update.XXXXXX", parent, u->app);
    if (!mkdtemp(tmp)) {
        say(err, errlen, "Cannot create a staging folder in %s.", parent);
        return 1;
    }
    asset_url(u, url, sizeof url);
    snprintf(file, sizeof file, "%s/%s", tmp, u->asset);
    shq(q1, sizeof q1, file);
    shq(q2, sizeof q2, url);
    shq(q3, sizeof q3, tmp);
    snprintf(cmd, sizeof cmd, "curl -fsSL -m 1800 -o %s %s 2>/dev/null", q1, q2);
    if (upd_run(cmd) != 0) {
        say(err, errlen, "Could not download %s.", u->asset);
        goto fail;
    }
#ifdef __APPLE__
    snprintf(cmd, sizeof cmd, "ditto -x -k %s %s/new && set -- %s/new/*.app && test -d \"$1\"", q1, q3, q3);
#else
    const char *base = strrchr(exe, '/');
    base = base ? base + 1 : exe;
    snprintf(cmd, sizeof cmd, "mkdir %s/new && tar -xzf %s -C %s/new && set -- %s/new/*/ && test -f \"$1\"%s",
             q3, q1, q3, q3, shq(q2, sizeof q2, base));
#endif
    if (upd_run(cmd) != 0) {
        say(err, errlen, "%s did not unpack to what was expected.", u->asset);
        goto fail;
    }

    snprintf(file, sizeof file, "%s/swap.sh", tmp);
    f = fopen(file, "w");
    if (!f) {
        say(err, errlen, "Cannot write to %s.", tmp);
        goto fail;
    }
    shq(q1, sizeof q1, root);
    shq(q2, sizeof q2, exe);
    /* wait for this process to exit, swap, start the new copy, clean up */
    fprintf(f, "while kill -0 %ld 2>/dev/null; do sleep 1; done\n", (long)getpid());
#ifdef __APPLE__
    fprintf(f, "set -- %s/new/*.app\n", q3);
    fprintf(f, "if mv %s %s.old; then if mv \"$1\" %s; then rm -rf %s.old; else mv %s.old %s; fi; fi\n", q1, q1, q1,
            q1, q1, q1);
    fprintf(f, "open %s\n", q1);
#else
    fprintf(f, "set -- %s/new/*/\n", q3);
    shq(q1, sizeof q1, parent);
    fprintf(f, "cp -Rf \"$1\". %s/\n", q1);
    fprintf(f, "%s >/dev/null 2>&1 &\n", q2);
#endif
    fprintf(f, "rm -rf %s\n", q3);
    if (fclose(f) != 0) {
        say(err, errlen, "Cannot write to %s.", tmp);
        goto fail;
    }
    shq(q1, sizeof q1, file);
    snprintf(cmd, sizeof cmd, "nohup /bin/sh %s >/dev/null 2>&1 &", q1);
    if (upd_run(cmd) != 0) {
        say(err, errlen, "Could not start the updater.");
        goto fail;
    }
    return 0;
fail:
    snprintf(cmd, sizeof cmd, "rm -rf %s", shq(q3, sizeof q3, tmp));
    if (upd_run(cmd)) {
    }
    return 1;
}

#endif

int upd_check(const char *app, upd_t *u)
{
    char env[80], tag[sizeof u->tag];
    size_t i;
    if (!u || !safe_name(app) || strlen(app) >= sizeof u->app)
        return 0;
    snprintf(env, sizeof env, "%s_NO_UPDATE_CHECK", app);
    for (i = 0; env[i]; i++)
        env[i] = (char)toupper((unsigned char)env[i]);
    if (getenv(env) || !parse_ver(APP_VERSION, (long[4]){ 0 }))
        return 0;
    memset(u, 0, sizeof *u);
    snprintf(u->app, sizeof u->app, "%s", app);
    if (!upd_asset_name(app, u->asset, sizeof u->asset) || !latest_tag(app, tag, sizeof tag) ||
        !upd_newer(tag, APP_VERSION))
        return 0;
    snprintf(u->tag, sizeof u->tag, "%s", tag);
    return 1;
}
