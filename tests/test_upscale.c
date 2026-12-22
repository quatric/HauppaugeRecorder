/* Upscaling sizes (upscale.h). */
#include "../src/upscale.h"

#include <assert.h>

static void size_is(const char *spec, int dw, int dh, int w, int h, int iw, int ih)
{
    upscale_t u;
    assert(upscale_parse(spec, dw, dh, &u) == 1);
    assert(u.width == w && u.height == h && u.inner_w == iw && u.inner_h == ih);
}

int main(void)
{
    upscale_t u;
    char f[256];

    assert(upscale_parse(NULL, 4, 3, &u) == 0 && upscale_parse("", 4, 3, &u) == 0);
    assert(upscale_parse("huge", 4, 3, &u) == -1 && upscale_parse("1280", 4, 3, &u) == -1);
    assert(upscale_parse("1280x960x", 4, 3, &u) == -1 && upscale_parse("10x10", 4, 3, &u) == -1);
    assert(upscale_parse("99999x99999", 4, 3, &u) == -1);
    size_is("720p", 4, 3, 960, 720, 960, 720);
    size_is("720p", 16, 9, 1280, 720, 1280, 720);
    size_is("1080p", 4, 3, 1440, 1080, 1440, 1080);
    size_is("4k", 16, 9, 3840, 2160, 3840, 2160);
    size_is("4K", 4, 3, 2880, 2160, 2880, 2160);
    size_is("1920x1080", 4, 3, 1920, 1080, 1440, 1080); /* bars at the sides */
    size_is("1280x1024", 16, 9, 1280, 1024, 1280, 720); /* bars above and below */
    size_is("1001x751", 4, 3, 1002, 752, 1002, 752);    /* even sizes */

    assert(upscale_choice("") == 0 && upscale_choice("1080p") == 2 && upscale_choice("800x600") == UPSCALE_CUSTOM);
    assert(upscale_choice("nonsense") == 0);

    assert(upscale_parse("1920x1080", 4, 3, &u) == 1);
    upscale_filter(&u, f, sizeof(f));
    assert(!strcmp(f, "scale=1440:1080:flags=lanczos:in_color_matrix=bt601:out_color_matrix=bt709,"
                      "pad=1920:1080:240:0,setsar=1"));

    assert(upscale_filter_any("", f, sizeof(f)) == 0 && upscale_filter_any("no", f, sizeof(f)) == -1);
    assert(upscale_filter_any("720p", f, sizeof(f)) == 1 && strstr(f, "h=720:") && strstr(f, "setsar=1"));
    assert(upscale_filter_any("800x600", f, sizeof(f)) == 1 && strstr(f, "pad=800:600:"));
    puts("upscale: ok");
    return 0;
}
