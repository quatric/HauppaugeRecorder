/*
 * Upscaled H.264 recordings: reads the size setting and builds the ffmpeg filter.
 *
 * The setting is "" (keep the capture size), "720p", "1080p", "4k" or "WIDTHxHEIGHT".
 * A preset takes its width from the picture's shape (960x720 for 4:3, 1280x720 for
 * 16:9). A custom size is used exactly, with black bars where the shape differs.
 * The result always has square pixels, so the source has to be deinterlaced first.
 */
#ifndef UPSCALE_H
#define UPSCALE_H

#include <stdio.h>
#include <string.h>

#define UPSCALE_MIN_W   160
#define UPSCALE_MIN_H   120
#define UPSCALE_MAX_W   7680
#define UPSCALE_MAX_H   4320

/* the choices the windows list; the last one asks for a size */
#define UPSCALE_CHOICES 5
#define UPSCALE_CUSTOM  4
static const char *const upscale_choice_names[UPSCALE_CHOICES] = {"Original size", "720p", "1080p", "4K",
                                                                  "Custom size..."};
static const char *const upscale_choice_specs[UPSCALE_CUSTOM] = {"", "720p", "1080p", "4k"};

typedef struct {
    int width, height;    /* of the file */
    int inner_w, inner_h; /* of the picture inside it */
    int hd_source;        /* the source is BT.709 already (HDV): keep its colour */
} upscale_t;

static inline int upscale_even(int v)
{
    return (v + 1) & ~1;
}

/* dar_w:dar_h is the shape of the picture (4:3 or 16:9).
 * Returns 1 and fills u, 0 for "keep the capture size", -1 if spec is not a size. */
static inline int upscale_parse(const char *spec, int dar_w, int dar_h, upscale_t *u)
{
    int w = 0, h = 0, used = 0;
    u->hd_source = 0;
    if (!spec || !*spec || !strcmp(spec, "off")) return 0;
    if (!strcmp(spec, "720p"))
        h = 720;
    else if (!strcmp(spec, "1080p"))
        h = 1080;
    else if (!strcmp(spec, "4k") || !strcmp(spec, "4K") || !strcmp(spec, "2160p"))
        h = 2160;
    else {
        if (sscanf(spec, "%5d%*1[xX]%5d%n", &w, &h, &used) != 2 || spec[used]) return -1;
        if (w < UPSCALE_MIN_W || w > UPSCALE_MAX_W || h < UPSCALE_MIN_H || h > UPSCALE_MAX_H) return -1;
    }
    if (!w) {
        u->width = u->inner_w = upscale_even((h * dar_w + dar_h / 2) / dar_h);
        u->height = u->inner_h = h;
        return 1;
    }
    u->width = w = upscale_even(w);
    u->height = h = upscale_even(h);
    if ((long)w * dar_h > (long)h * dar_w) { /* wider than the picture: bars left and right */
        u->inner_h = h;
        u->inner_w = upscale_even((h * dar_w + dar_h / 2) / dar_h);
        if (u->inner_w > w) u->inner_w = w;
    } else {
        u->inner_w = w;
        u->inner_h = upscale_even((w * dar_h + dar_w / 2) / dar_w);
        if (u->inner_h > h) u->inner_h = h;
    }
    return 1;
}

/* Which of the choices a setting is. */
static inline int upscale_choice(const char *spec)
{
    upscale_t u;
    for (int i = 1; i < UPSCALE_CUSTOM; i++)
        if (spec && !strcmp(spec, upscale_choice_specs[i])) return i;
    return upscale_parse(spec, 4, 3, &u) == 1 ? UPSCALE_CUSTOM : 0;
}

/* HD players assume BT.709 colour; standard definition is BT.601. */
static inline int upscale_is_hd(const upscale_t *u)
{
    return u->height >= 720;
}

/* The filters that follow the deinterlacer. */
static inline void upscale_filter(const upscale_t *u, char *out, size_t len)
{
    int n = snprintf(out, len, "scale=%d:%d:flags=lanczos%s", u->inner_w, u->inner_h,
                     upscale_is_hd(u) && !u->hd_source ? ":in_color_matrix=bt601:out_color_matrix=bt709" : "");
    if (n < 0 || (size_t)n >= len) return;
    if (u->inner_w != u->width || u->inner_h != u->height)
        n += snprintf(out + n, len - (size_t)n, ",pad=%d:%d:%d:%d", u->width, u->height,
                      (u->width - u->inner_w) / 2 & ~1, (u->height - u->inner_h) / 2 & ~1);
    if ((size_t)n < len) snprintf(out + n, len - (size_t)n, ",setsar=1");
}

/* The whole filter when the source's shape is only known to ffmpeg (a transport stream):
 * same sizes and bars, worked out by ffmpeg from the picture's aspect. Returns as upscale_parse. */
static inline int upscale_filter_any(const char *spec, char *out, size_t len)
{
    upscale_t u;
    int r = upscale_parse(spec, 16, 9, &u);
    if (r != 1) return r;
    const char *colour = upscale_is_hd(&u) ? ":out_color_matrix=bt709" : "";
    if (upscale_choice(spec) != UPSCALE_CUSTOM)
        snprintf(out, len, "scale=w='trunc(%d*dar/2)*2':h=%d:flags=lanczos%s,setsar=1", u.height, u.height, colour);
    else
        snprintf(out, len,
                 "scale=w='trunc(min(%d,%d*dar)/2)*2':h='trunc(min(%d,%d/dar)/2)*2':flags=lanczos%s,"
                 "pad=%d:%d:(ow-iw)/2:(oh-ih)/2,setsar=1",
                 u.width, u.height, u.height, u.width, colour, u.width, u.height);
    return 1;
}

/* x264 has to keep up with the capture: the more pixels, the faster the preset. */
static inline const char *upscale_x264_preset(const upscale_t *u)
{
    long px = (long)u->width * u->height;
    return px > 1920L * 1200 ? "superfast" : px > 720L * 576 * 3 / 2 ? "veryfast" : "medium";
}

#endif
