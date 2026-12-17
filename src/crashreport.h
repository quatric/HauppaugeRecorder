/* crashreport.h - optional crash reporting to Sentry. Header only: include it from a program's main file and call
 * crash_report_init() first thing; no library, no link flag and no change to any build recipe is needed.
 *
 * What it does
 *   Crash:  a signal handler (POSIX) or unhandled-exception filter (Windows) writes a few lines to a file in the
 *           temporary folder (what crashed, where, the call stack's addresses) and lets the crash go on as usual.
 *   Next start: if such a file is waiting, it is turned into a Sentry event and sent in the background, then deleted
 *           (at most once: a failed send is not retried).
 *
 * Why it is built this way
 *   This program also runs on very old systems (Windows XP, Mac OS X on PowerPC), where a library such as sentry-native
 *   does not link or load. So there is no library: the sending is done by the system's own curl, nothing in the
 *   crashing process can hang (no network, no allocation in the handler), the Windows code only uses what XP has (and
 *   looks up anything newer at run time), and on a computer with no curl, or a TLS too old for Sentry, it quietly
 *   does nothing. It never changes how the program behaves.
 *
 * What is sent: the program name and version, the operating system name and version, the CPU type, the signal or
 * exception code, the fault address and call-stack addresses. No file names, no user names, no video or audio.
 * Turn it off with the environment variable DO_NOT_TRACK=1 (or NO_CRASH_REPORT=1).
 */
#ifndef CRASHREPORT_H
#define CRASHREPORT_H

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef CRASHREPORT_APP
#define CRASHREPORT_APP "HauppaugeRecorder"
#endif
#ifndef CRASHREPORT_DSN
#define CRASHREPORT_DSN "https://2ebffddaf7c142b6ebeb78ce553c6c8a@o107347.ingest.us.sentry.io/4512606801887232"
#endif
#ifndef APP_VERSION
#define APP_VERSION "dev"
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <AvailabilityMacros.h>
#include <mach-o/dyld.h>
#if defined(MAC_OS_X_VERSION_MIN_REQUIRED) && MAC_OS_X_VERSION_MIN_REQUIRED >= 1050
#include <execinfo.h>
#define CR_BACKTRACE 1
#endif
#elif defined(__linux__)
#if defined(__GLIBC__)
#include <execinfo.h>
#define CR_BACKTRACE 1
#endif
#endif
#endif

#if defined(__GNUC__)
#define CR_FN static __attribute__((unused))
#else
#define CR_FN static
#endif

#define CR_MAX_FRAMES 32

static struct {
    int enabled;
    char head[512];    /* app=..\nversion=..\nos=..\nosver=..\narch=..\n, built at start */
    char note[160];    /* optional free text from crash_report_set_note() */
    char path[600];    /* the crash record */
    char envpath[600]; /* the event being sent */
    char url[300];     /* https://host/api/<project>/envelope/ */
    char key[80];      /* the DSN's public key */
    char dsn[300];
    size_t base; /* load address of the program, to make the call stack's addresses relative */
#ifdef _WIN32
    USHORT(WINAPI *capture)(ULONG, ULONG, PVOID *, PULONG);
#endif
} cr_st;

/* ---- tiny string helpers: no printf family (not safe in a signal handler, and msvcrt's differs) ---- */

CR_FN size_t cr_put(char *b, size_t n, size_t cap, const char *s)
{
    while (s && *s && n + 1 < cap)
        b[n++] = *s++;
    b[n] = 0;
    return n;
}

CR_FN size_t cr_put_u(char *b, size_t n, size_t cap, unsigned long long v, unsigned base)
{
    char t[24];
    int i = 0;
    do {
        t[i++] = "0123456789abcdef"[v % base];
        v /= base;
    } while (v && i < 20);
    while (i && n + 1 < cap)
        b[n++] = t[--i];
    b[n] = 0;
    return n;
}

CR_FN size_t cr_put_hex(char *b, size_t n, size_t cap, size_t v)
{
    n = cr_put(b, n, cap, "0x");
    return cr_put_u(b, n, cap, (unsigned long long)v, 16);
}

/* Copies s, dropping anything that could break a "key=value" line or a JSON string. */
CR_FN size_t cr_put_clean(char *b, size_t n, size_t cap, const char *s)
{
    for (; s && *s && n + 1 < cap; s++)
        b[n++] = ((unsigned char)*s < 32 || *s == '"' || *s == '\\' || (unsigned char)*s > 126) ? ' ' : *s;
    b[n] = 0;
    return n;
}

CR_FN int cr_env_on(const char *name)
{
    const char *v = getenv(name);
    return v && *v && strcmp(v, "0") != 0;
}

/* ---- the record the crash handler writes ---- */

CR_FN size_t cr_record(char *b, size_t cap, const char *kind, unsigned long long code, size_t fault, const size_t *fr,
                       int nfr)
{
    size_t n = 0;
    int i;
    n = cr_put(b, n, cap, cr_st.head);
    n = cr_put(b, n, cap, "kind=");
    n = cr_put(b, n, cap, kind);
    n = cr_put(b, n, cap, "\ncode=");
    n = cr_put_u(b, n, cap, code, 10);
    n = cr_put(b, n, cap, "\nfault=");
    n = cr_put_hex(b, n, cap, fault);
    n = cr_put(b, n, cap, "\nbase=");
    n = cr_put_hex(b, n, cap, cr_st.base);
    n = cr_put(b, n, cap, "\ntime=");
    n = cr_put_u(b, n, cap, (unsigned long long)time(NULL), 10);
    n = cr_put(b, n, cap, "\nnote=");
    n = cr_put(b, n, cap, cr_st.note);
    n = cr_put(b, n, cap, "\nframes=");
    for (i = 0; i < nfr; i++) {
        if (i) n = cr_put(b, n, cap, ",");
        n = cr_put_hex(b, n, cap, fr[i]);
    }
    return cr_put(b, n, cap, "\n");
}

#ifdef _WIN32

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

CR_FN LONG WINAPI cr_on_exception(EXCEPTION_POINTERS *ep)
{
    char b[2048];
    size_t fr[CR_MAX_FRAMES];
    int nfr = 0, i;
    size_t n;
    HANDLE h;
    DWORD wrote;
    if (cr_st.capture) {
        PVOID tmp[CR_MAX_FRAMES];
        nfr = (int)cr_st.capture(0, CR_MAX_FRAMES, tmp, NULL);
        for (i = 0; i < nfr; i++)
            fr[i] = (size_t)tmp[i];
    }
    n = cr_record(b, sizeof b, "exception",
                  ep && ep->ExceptionRecord ? (unsigned long long)ep->ExceptionRecord->ExceptionCode : 0,
                  ep && ep->ExceptionRecord ? (size_t)ep->ExceptionRecord->ExceptionAddress : 0, fr, nfr);
    h = CreateFileA(cr_st.path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        WriteFile(h, b, (DWORD)n, &wrote, NULL);
        CloseHandle(h);
    }
    return EXCEPTION_CONTINUE_SEARCH; /* Windows goes on as it would have */
}

CR_FN void cr_os(char *os, size_t oc, char *ver, size_t vc, char *arch, size_t ac)
{
    OSVERSIONINFOA v;
    SYSTEM_INFO si;
    size_t n;
    memset(&v, 0, sizeof v);
    v.dwOSVersionInfoSize = sizeof v;
    cr_put(os, 0, oc, "Windows");
    if (GetVersionExA(&v)) {
        n = cr_put_u(ver, 0, vc, v.dwMajorVersion, 10);
        n = cr_put(ver, n, vc, ".");
        n = cr_put_u(ver, n, vc, v.dwMinorVersion, 10);
        n = cr_put(ver, n, vc, ".");
        cr_put_u(ver, n, vc, v.dwBuildNumber, 10);
    } else {
        cr_put(ver, 0, vc, "unknown");
    }
    memset(&si, 0, sizeof si);
    GetSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
    case 0:
        cr_put(arch, 0, ac, "x86");
        break;
    case 9:
        cr_put(arch, 0, ac, "x86_64");
        break;
    case 12:
        cr_put(arch, 0, ac, "arm64");
        break;
    default:
        cr_put(arch, 0, ac, "unknown");
    }
}

CR_FN void cr_install(void)
{
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    FARPROC f = nt ? GetProcAddress(nt, "RtlCaptureStackBackTrace") : NULL;
    char tmp[300];
    DWORD len;
    size_t n;
    memcpy(&cr_st.capture, &f, sizeof f < sizeof cr_st.capture ? sizeof f : sizeof cr_st.capture);
    cr_st.base = (size_t)GetModuleHandleA(NULL);
    len = GetTempPathA(sizeof tmp - 40, tmp);
    if (len == 0 || len > sizeof tmp - 40) return;
    n = cr_put(cr_st.path, 0, sizeof cr_st.path, tmp);
    n = cr_put_clean(cr_st.path, n, sizeof cr_st.path, CRASHREPORT_APP);
    cr_put(cr_st.path, n, sizeof cr_st.path, "-crash.txt");
    n = cr_put(cr_st.envpath, 0, sizeof cr_st.envpath, tmp);
    n = cr_put_clean(cr_st.envpath, n, sizeof cr_st.envpath, CRASHREPORT_APP);
    cr_put(cr_st.envpath, n, sizeof cr_st.envpath, "-crash-event.json");
    cr_st.enabled = 1;
    /* Another handler installed first (a debugger helper, a runtime) is kept: ours only runs if nobody else did. */
    SetUnhandledExceptionFilter(cr_on_exception);
}

/* Sends the staged event with curl.exe, which Windows 10 (1803) and later ship in System32; nothing happens
 * on a Windows without it. The window is hidden and nothing is waited for. */
CR_FN void cr_send(void)
{
    char exe[300], cmd[1400];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    size_t n;
    UINT l = GetSystemDirectoryA(exe, sizeof exe - 20);
    if (l == 0 || l > sizeof exe - 20) return;
    cr_put(exe, l, sizeof exe, "\\curl.exe");
    if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) return;
    n = cr_put(cmd, 0, sizeof cmd, "\"");
    n = cr_put(cmd, n, sizeof cmd, exe);
    n = cr_put(
        cmd, n, sizeof cmd,
        "\" -sS -m 20 -X POST -H \"Content-Type: application/x-sentry-envelope\" -H \"X-Sentry-Auth: Sentry sentry_version=7, sentry_client=crashreport/1, sentry_key=");
    n = cr_put(cmd, n, sizeof cmd, cr_st.key);
    n = cr_put(cmd, n, sizeof cmd, "\" --data-binary \"@");
    n = cr_put(cmd, n, sizeof cmd, cr_st.envpath);
    n = cr_put(cmd, n, sizeof cmd, "\" \"");
    n = cr_put(cmd, n, sizeof cmd, cr_st.url);
    cr_put(cmd, n, sizeof cmd, "\"");
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    memset(&pi, 0, sizeof pi);
    if (CreateProcessA(exe, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

CR_FN void cr_unlink(const char *p)
{
    DeleteFileA(p);
}

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#else /* POSIX */

static char cr_altstack[65536];

CR_FN void cr_on_signal(int sig, siginfo_t *si, void *ctx)
{
    char b[2048];
    size_t fr[CR_MAX_FRAMES];
    int nfr = 0, fd;
    size_t n;
    const char *kind = sig == SIGSEGV   ? "SIGSEGV"
                       : sig == SIGBUS  ? "SIGBUS"
                       : sig == SIGILL  ? "SIGILL"
                       : sig == SIGFPE  ? "SIGFPE"
                       : sig == SIGABRT ? "SIGABRT"
                                        : "signal";
    (void)ctx;
#ifdef CR_BACKTRACE
    {
        void *tmp[CR_MAX_FRAMES];
        int i;
        nfr = backtrace(tmp, CR_MAX_FRAMES);
        for (i = 0; i < nfr; i++)
            fr[i] = (size_t)tmp[i];
    }
#endif
    n = cr_record(b, sizeof b, kind, (unsigned long long)sig, si ? (size_t)si->si_addr : 0, fr, nfr);
    fd = open(cr_st.path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        if (write(fd, b, n) < 0) {
            /* nothing to do: the crash goes on either way */
        }
        close(fd);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

#if defined(__linux__) && defined(__GNUC__)
/* The linker defines this at the ELF header of the program (like the Mach-O header on macOS);
   weak, so a linker that does not provide it just leaves the base at 0. No <link.h> needed,
   which keeps strict -std= builds and musl happy. */
extern const char __ehdr_start __attribute__((weak, visibility("hidden")));
#endif

CR_FN void cr_os(char *os, size_t oc, char *ver, size_t vc, char *arch, size_t ac)
{
    struct utsname u;
    if (uname(&u) == 0) {
        cr_put_clean(os, 0, oc, u.sysname);
        cr_put_clean(ver, 0, vc, u.release);
        cr_put_clean(arch, 0, ac, u.machine);
    } else {
        cr_put(os, 0, oc, "unknown");
        cr_put(ver, 0, vc, "unknown");
        cr_put(arch, 0, ac, "unknown");
    }
}

CR_FN void cr_install(void)
{
    static const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
    struct sigaction sa, old;
    stack_t ss;
    const char *tmp = getenv("TMPDIR");
    size_t n, i;
    if (!tmp || !*tmp) tmp = "/tmp";
    n = cr_put(cr_st.path, 0, sizeof cr_st.path, tmp);
    n = cr_put(cr_st.path, n, sizeof cr_st.path, "/.");
    n = cr_put_clean(cr_st.path, n, sizeof cr_st.path, CRASHREPORT_APP);
    n = cr_put(cr_st.path, n, sizeof cr_st.path, "-crash-");
    n = cr_put_u(cr_st.path, n, sizeof cr_st.path, (unsigned long long)getuid(), 10);
    cr_put(cr_st.path, n, sizeof cr_st.path, ".txt");
    n = cr_put(cr_st.envpath, 0, sizeof cr_st.envpath, tmp);
    n = cr_put(cr_st.envpath, n, sizeof cr_st.envpath, "/.");
    n = cr_put_clean(cr_st.envpath, n, sizeof cr_st.envpath, CRASHREPORT_APP);
    n = cr_put(cr_st.envpath, n, sizeof cr_st.envpath, "-crash-event-");
    n = cr_put_u(cr_st.envpath, n, sizeof cr_st.envpath, (unsigned long long)getuid(), 10);
    cr_put(cr_st.envpath, n, sizeof cr_st.envpath, ".json");
#if defined(__APPLE__)
    cr_st.base = (size_t)_dyld_get_image_header(0);
#elif defined(__linux__)
#if defined(__GNUC__)
    cr_st.base = (size_t)&__ehdr_start;
#endif
#endif
#ifdef CR_BACKTRACE
    {
        void *warm[2]; /* the first call loads the unwinder; do that now, not inside a crash */
        (void)backtrace(warm, 2);
    }
#endif
    ss.ss_sp = cr_altstack;
    ss.ss_size = sizeof cr_altstack;
    ss.ss_flags = 0;
    if (sigaltstack(&ss, NULL) != 0) ss.ss_size = 0;
    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_sigaction = cr_on_signal;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND | (ss.ss_size ? SA_ONSTACK : 0);
    for (i = 0; i < sizeof sigs / sizeof sigs[0]; i++) {
        /* A handler the program (or a library) already installed is left alone. */
        if (sigaction(sigs[i], NULL, &old) == 0 && old.sa_handler == SIG_DFL) sigaction(sigs[i], &sa, NULL);
    }
    cr_st.enabled = 1;
}

/* Sends the staged event with the system's curl from a grandchild process, so nothing is left to wait for and no
 * zombie is left for the program's own wait calls to trip over. The event file is removed when curl is done. */
CR_FN void cr_send(void)
{
    pid_t p = fork();
    if (p == 0) {
        pid_t q = fork();
        if (q == 0) {
            int nul;
            char auth[160];
            size_t n =
                cr_put(auth, 0, sizeof auth, "Sentry sentry_version=7, sentry_client=crashreport/1, sentry_key=");
            cr_put(auth, n, sizeof auth, cr_st.key);
            setsid();
            nul = open("/dev/null", O_RDWR);
            if (nul >= 0) {
                dup2(nul, 0);
                dup2(nul, 1);
                dup2(nul, 2);
            }
            execl("/bin/sh", "sh", "-c",
                  "c=/usr/bin/curl; [ -x \"$c\" ] || c=curl; "
                  "\"$c\" -sS -m 20 -X POST -H 'Content-Type: application/x-sentry-envelope' "
                  "-H \"X-Sentry-Auth: $2\" --data-binary @\"$1\" \"$3\" >/dev/null 2>&1; rm -f \"$1\"",
                  "sh", cr_st.envpath, auth, cr_st.url, (char *)0);
            _exit(127);
        }
        _exit(0);
    }
    if (p > 0) {
        int st;
        waitpid(p, &st, 0);
    }
}

CR_FN void cr_unlink(const char *p)
{
    unlink(p);
}

#endif /* _WIN32 */

/* ---- turning a record into a Sentry event (normal context: it may allocate) ---- */

CR_FN int cr_value(const char *rec, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key), n = 0;
    const char *p = rec;
    while (*p) {
        const char *e = strchr(p, '\n');
        if (!e) e = p + strlen(p);
        if ((size_t)(e - p) > kl && strncmp(p, key, kl) == 0 && p[kl] == '=') {
            p += kl + 1;
            while (p < e && n + 1 < cap)
                out[n++] = *p++;
            out[n] = 0;
            return 1;
        }
        p = *e ? e + 1 : e;
    }
    out[0] = 0;
    return 0;
}

/* Builds the two-line-plus-event envelope for a record into out; returns its length (0 if the record is unusable). */
CR_FN size_t cr_envelope(const char *rec, char *out, size_t cap)
{
    char app[64], ver[64], os[64], osver[64], arch[32], kind[32], code[24], fault[32], base[32], when[24], note[200],
        frames[1100];
    char id[33], iso[24];
    unsigned long long t, mix;
    size_t n = 0, i;
    struct tm *tm;
    time_t tt;
    if (!cr_value(rec, "kind", kind, sizeof kind) || !cr_value(rec, "app", app, sizeof app)) return 0;
    cr_value(rec, "version", ver, sizeof ver);
    cr_value(rec, "os", os, sizeof os);
    cr_value(rec, "osver", osver, sizeof osver);
    cr_value(rec, "arch", arch, sizeof arch);
    cr_value(rec, "code", code, sizeof code);
    cr_value(rec, "fault", fault, sizeof fault);
    cr_value(rec, "base", base, sizeof base);
    cr_value(rec, "time", when, sizeof when);
    cr_value(rec, "note", note, sizeof note);
    cr_value(rec, "frames", frames, sizeof frames);
    t = strtoull(when, NULL, 10);
    if (t == 0) t = (unsigned long long)time(NULL);
    tt = (time_t)t;
    tm = gmtime(&tt);
    iso[0] = 0;
    if (tm) {
        size_t k = 0;
        k = cr_put_u(iso, k, sizeof iso, (unsigned long long)tm->tm_year + 1900, 10);
        k = cr_put(iso, k, sizeof iso, tm->tm_mon + 1 < 10 ? "-0" : "-");
        k = cr_put_u(iso, k, sizeof iso, (unsigned long long)tm->tm_mon + 1, 10);
        k = cr_put(iso, k, sizeof iso, tm->tm_mday < 10 ? "-0" : "-");
        k = cr_put_u(iso, k, sizeof iso, (unsigned long long)tm->tm_mday, 10);
        k = cr_put(iso, k, sizeof iso, tm->tm_hour < 10 ? "T0" : "T");
        k = cr_put_u(iso, k, sizeof iso, (unsigned long long)tm->tm_hour, 10);
        k = cr_put(iso, k, sizeof iso, tm->tm_min < 10 ? ":0" : ":");
        k = cr_put_u(iso, k, sizeof iso, (unsigned long long)tm->tm_min, 10);
        k = cr_put(iso, k, sizeof iso, tm->tm_sec < 10 ? ":0" : ":");
        k = cr_put_u(iso, k, sizeof iso, (unsigned long long)tm->tm_sec, 10);
        cr_put(iso, k, sizeof iso, "Z");
    }
    /* An event id is just 32 hex digits that should not repeat: mixed from the time and addresses. */
    mix = t * 6364136223846793005ULL + (unsigned long long)(size_t)rec + (unsigned long long)clock();
    for (i = 0; i < 32; i++) {
        mix = mix * 6364136223846793005ULL + 1442695040888963407ULL;
        id[i] = "0123456789abcdef"[(mix >> 33) & 15];
    }
    id[32] = 0;
#define P(s) (n = cr_put(out, n, cap, (s)))
#define C(s) (n = cr_put_clean(out, n, cap, (s)))
    P("{\"event_id\":\"");
    P(id);
    P("\",\"sent_at\":\"");
    P(iso);
    P("\",\"dsn\":\"");
    P(cr_st.dsn);
    P("\"}\n");
    P("{\"type\":\"event\"}\n");
    P("{\"event_id\":\"");
    P(id);
    P("\",\"timestamp\":");
    n = cr_put_u(out, n, cap, t, 10);
    P(",\"platform\":\"native\",\"level\":\"fatal\",\"logger\":\"crashreport\",\"release\":\"");
    C(app);
    P("@");
    C(ver);
    P("\",\"environment\":\"production\",\"tags\":{\"os\":\"");
    C(os);
    P("\",\"arch\":\"");
    C(arch);
    P("\"},\"contexts\":{\"os\":{\"name\":\"");
    C(os);
    P("\",\"version\":\"");
    C(osver);
    P("\"}},");
    P("\"sdk\":{\"name\":\"crashreport\",\"version\":\"1\",\"settings\":{\"infer_ip\":\"never\"}},");
    P("\"extra\":{\"image_base\":\"");
    C(base);
    P("\",\"note\":\"");
    C(note);
    P("\"},");
    P("\"exception\":{\"values\":[{\"type\":\"");
    C(kind);
    P("\",\"value\":\"");
    C(kind);
    P(" (code ");
    C(code);
    P(") at ");
    C(fault);
    P("\",\"mechanism\":{\"type\":\"generic\",\"handled\":false},\"stacktrace\":{\"frames\":[");
    /* Sentry wants the oldest call first; the record lists the newest first. */
    {
        char *list[CR_MAX_FRAMES + 1];
        int cnt = 0, j;
        char *dup = (char *)malloc(strlen(frames) + 1);
        if (dup) {
            char *tok;
            strcpy(dup, frames);
            for (tok = dup; *tok && cnt < CR_MAX_FRAMES;) {
                list[cnt++] = tok;
                tok = strchr(tok, ',');
                if (!tok) break;
                *tok++ = 0;
            }
            for (j = cnt - 1; j >= 0; j--) {
                P("{\"instruction_addr\":\"");
                C(list[j]);
                P("\"}");
                if (j) P(",");
            }
            free(dup);
        }
    }
    P("]}}]}}\n");
#undef P
#undef C
    return n + 1 < cap ? n : 0;
}

/* Parses "https://KEY@HOST/PROJECT" into the key and the envelope URL. */
CR_FN int cr_parse_dsn(const char *dsn)
{
    const char *s = strstr(dsn, "://"), *at, *slash;
    size_t n;
    if (!s) return 0;
    s += 3;
    at = strchr(s, '@');
    slash = at ? strchr(at, '/') : NULL;
    if (!at || !slash || at - s <= 0 || (size_t)(at - s) >= sizeof cr_st.key || strlen(dsn) >= sizeof cr_st.dsn)
        return 0;
    memcpy(cr_st.key, s, (size_t)(at - s));
    cr_st.key[at - s] = 0;
    strcpy(cr_st.dsn, dsn);
    n = cr_put(cr_st.url, 0, sizeof cr_st.url, "https://");
    {
        char host[160];
        size_t hl = (size_t)(slash - (at + 1));
        if (hl == 0 || hl >= sizeof host) return 0;
        memcpy(host, at + 1, hl);
        host[hl] = 0;
        n = cr_put_clean(cr_st.url, n, sizeof cr_st.url, host);
    }
    n = cr_put(cr_st.url, n, sizeof cr_st.url, "/api/");
    n = cr_put_clean(cr_st.url, n, sizeof cr_st.url, slash + 1);
    cr_put(cr_st.url, n, sizeof cr_st.url, "/envelope/");
    return 1;
}

/* Sends the crash recorded by the previous run, if there is one. Always returns quickly. */
CR_FN void crash_report_send_pending(void)
{
    char rec[3072];
    static char env[8192];
    size_t got, len;
    FILE *f;
    FILE *o;
    if (!cr_st.enabled) return;
    f = fopen(cr_st.path, "rb");
    if (!f) return;
    got = fread(rec, 1, sizeof rec - 1, f);
    fclose(f);
    rec[got] = 0;
    cr_unlink(cr_st.path); /* at most once: a failed send is not tried again */
    len = cr_envelope(rec, env, sizeof env);
    if (len == 0) return;
    o = fopen(cr_st.envpath, "wb");
    if (!o) return;
    fwrite(env, 1, len, o);
    fclose(o);
    cr_send();
}

/* A short note (the device found, the mode in use) that is stored with a crash. Newlines are dropped. */
CR_FN void crash_report_set_note(const char *text)
{
    cr_put_clean(cr_st.note, 0, sizeof cr_st.note, text ? text : "");
}

/* Call first in main()/WinMain(). Never fails and never throws; without a DSN, or with DO_NOT_TRACK set, it does
 * nothing. */
CR_FN void crash_report_init(void)
{
    const char *dsn = getenv("SENTRY_DSN");
    char os[64], osver[64], arch[32];
    size_t n;
    if (cr_env_on("DO_NOT_TRACK") || cr_env_on("NO_CRASH_REPORT")) return;
    if (!dsn || !*dsn) dsn = CRASHREPORT_DSN;
    if (!cr_parse_dsn(dsn)) return;
    cr_os(os, sizeof os, osver, sizeof osver, arch, sizeof arch);
    n = cr_put(cr_st.head, 0, sizeof cr_st.head, "app=");
    n = cr_put_clean(cr_st.head, n, sizeof cr_st.head, CRASHREPORT_APP);
    n = cr_put(cr_st.head, n, sizeof cr_st.head, "\nversion=");
    n = cr_put_clean(cr_st.head, n, sizeof cr_st.head, APP_VERSION);
    n = cr_put(cr_st.head, n, sizeof cr_st.head, "\nos=");
    n = cr_put_clean(cr_st.head, n, sizeof cr_st.head, os);
    n = cr_put(cr_st.head, n, sizeof cr_st.head, "\nosver=");
    n = cr_put_clean(cr_st.head, n, sizeof cr_st.head, osver);
    n = cr_put(cr_st.head, n, sizeof cr_st.head, "\narch=");
    n = cr_put_clean(cr_st.head, n, sizeof cr_st.head, arch);
    cr_put(cr_st.head, n, sizeof cr_st.head, "\n");
    cr_install();
    crash_report_send_pending();
}

#endif /* CRASHREPORT_H */
