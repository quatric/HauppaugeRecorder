/* Tests src/crashreport.h: a child process crashes for real, and the record it leaves is turned into a Sentry
 * event. Nothing is sent: SENTRY_DSN points at a name that does not exist and no curl is run.
 *   make test-crashreport
 * (POSIX only: on Windows it builds to nothing.)
 */
#ifdef _WIN32
int main(void)
{
    return 0;
}
#else
#define CRASHREPORT_APP "TestApp"
#define CRASHREPORT_DSN "https://0123456789abcdef@example.invalid/42"
#undef APP_VERSION
#define APP_VERSION "9.9.9"
#include "crashreport.h"
#include <assert.h>

static int fails;
#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c);                                                       \
            fails++;                                                                                                   \
        }                                                                                                              \
    } while (0)

static char *slurp(const char *path)
{
    static char buf[16384];
    FILE *f = fopen(path, "rb");
    size_t n;
    if (!f) return NULL;
    n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    return buf;
}

int main(int argc, char **argv)
{
    char rec[4096], env[8192];
    const char *dir;
    char path[600];
    size_t n;
    char *r;
    pid_t p;
    int st;
    (void)argc;
    (void)argv;
    if (!getenv("TMPDIR") || !*getenv("TMPDIR")) setenv("TMPDIR", "/tmp", 1);
    dir = getenv("TMPDIR");
    CHECK(dir && *dir);
    /* The DSN is parsed into the key and the envelope address. */
    CHECK(cr_parse_dsn("https://0123456789abcdef@example.invalid/42"));
    CHECK(strcmp(cr_st.key, "0123456789abcdef") == 0);
    CHECK(strcmp(cr_st.url, "https://example.invalid/api/42/envelope/") == 0);
    CHECK(!cr_parse_dsn("not a dsn"));
    CHECK(!cr_parse_dsn("https://nokey.example/1"));

    /* Opt-out: nothing is installed and no record can appear. */
    setenv("DO_NOT_TRACK", "1", 1);
    p = fork();
    if (p == 0) {
        crash_report_init();
        *(volatile int *)0 = 1;
        _exit(0);
    }
    waitpid(p, &st, 0);
    CHECK(WIFSIGNALED(st));
    n = cr_put(path, 0, sizeof path, dir);
    unsetenv("DO_NOT_TRACK");

    /* A real crash leaves a record, and the process still dies of the signal. */
    p = fork();
    if (p == 0) {
        setenv("SENTRY_DSN", "https://0123456789abcdef@example.invalid/42", 1);
        crash_report_init();
        crash_report_set_note("device=\"X\"\nline2");
        *(volatile int *)0 = 1;
        _exit(0);
    }
    waitpid(p, &st, 0);
    CHECK(WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV);
    n = cr_put(path, 0, sizeof path, dir);
    n = cr_put(path, n, sizeof path, "/.TestApp-crash-");
    n = cr_put_u(path, n, sizeof path, (unsigned long long)getuid(), 10);
    cr_put(path, n, sizeof path, ".txt");
    r = slurp(path);
    CHECK(r != NULL);
    if (r) {
        strcpy(rec, r);
        CHECK(strstr(rec, "app=TestApp\n") != NULL);
        CHECK(strstr(rec, "version=9.9.9\n") != NULL);
        CHECK(strstr(rec, "kind=SIGSEGV\n") != NULL);
        CHECK(strstr(rec, "fault=0x0\n") != NULL);
        CHECK(strstr(rec, "note=device= X  line2\n") != NULL); /* quotes and newline made harmless */
        CHECK(strstr(rec, "frames=") != NULL);
        /* The event: three lines of JSON, the exception, the release, the frames oldest first. */
        cr_st.enabled = 1;
        n = cr_envelope(rec, env, sizeof env);
        CHECK(n > 0);
        CHECK(strstr(env, "\"release\":\"TestApp@9.9.9\"") != NULL);
        CHECK(strstr(env, "\"type\":\"SIGSEGV\"") != NULL);
        CHECK(strstr(env, "\"handled\":false") != NULL);
        CHECK(strstr(env, "\"level\":\"fatal\"") != NULL);
        {
            int lines = 0;
            const char *q;
            for (q = env; *q; q++)
                lines += *q == '\n';
            CHECK(lines == 3);
        }
    }
    unlink(path);
    /* A record that is not ours produces nothing. */
    CHECK(cr_envelope("garbage\n", env, sizeof env) == 0);
    if (fails) return 1;
    puts("crashreport: all checks passed");
    return 0;
}
#endif
