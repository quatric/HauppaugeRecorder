/*
 * Knocks the picture a few pixels/lines up, down, left or right, for sources
 * that sit off-centre. What is uncovered turns black. Steps are even: an odd
 * number of lines would swap the two interlaced fields, and YUYV shares its
 * chroma between pairs of pixels.
 */
#ifndef PICSHIFT_H
#define PICSHIFT_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PICSHIFT_STEP 2
#define PICSHIFT_MAX  32

static inline int picshift_clamp(int v)
{
    if (v > PICSHIFT_MAX) v = PICSHIFT_MAX;
    if (v < -PICSHIFT_MAX) v = -PICSHIFT_MAX;
    return v / PICSHIFT_STEP * PICSHIFT_STEP;
}

/* fills n bytes (a multiple of 4) with the 4-byte pattern of black */
static inline void picshift_black(uint8_t *d, size_t n, const uint8_t black[4])
{
    size_t i;
    for (i = 0; i + 4 <= n; i += 4)
        memcpy(d + i, black, 4);
}

/* Shifts img (w x h, bpp bytes a pixel) in place; dx > 0 is right, dy > 0 is down. */
static inline void picshift(void *img, int w, int h, int bpp, int dx, int dy, const uint8_t black[4])
{
    dx = picshift_clamp(dx);
    dy = picshift_clamp(dy);
    if (!dx && !dy) return;
    const size_t stride = (size_t)w * (size_t)bpp;
    const size_t off = (size_t)(dx < 0 ? -dx : dx) * (size_t)bpp;
    int i;
    for (i = 0; i < h; i++) {
        const int y = dy > 0 ? h - 1 - i : i; /* never overwrite a line still to be read */
        uint8_t *d = (uint8_t *)img + (size_t)y * stride;
        const int sy = y - dy;
        if (sy < 0 || sy >= h) {
            picshift_black(d, stride, black);
            continue;
        }
        const uint8_t *s = (const uint8_t *)img + (size_t)sy * stride;
        if (dx >= 0) {
            memmove(d + off, s, stride - off);
            picshift_black(d, off, black);
        } else {
            memmove(d, s + off, stride - off);
            picshift_black(d + stride - off, off, black);
        }
    }
}

static inline void picshift_yuyv(uint8_t *img, int w, int h, int dx, int dy)
{
    static const uint8_t black[4] = {16, 128, 16, 128};
    picshift(img, w, h, 2, dx, dy, black);
}

/* src itself while centred, otherwise a shifted copy kept in *buf (allocated here) */
static inline const uint8_t *picshift_yuyv_copy(uint8_t **buf, const uint8_t *src, int w, int h, int dx, int dy)
{
    if (!picshift_clamp(dx) && !picshift_clamp(dy)) return src;
    if (!*buf && !(*buf = (uint8_t *)malloc(1920u * 1080u * 2u))) return src;
    if (w > 1920 || h > 1080) return src;
    memcpy(*buf, src, (size_t)w * (size_t)h * 2);
    picshift_yuyv(*buf, w, h, dx, dy);
    return *buf;
}

/* What the menu items and arrow keys do. */
enum { PICSHIFT_CENTRE, PICSHIFT_UP, PICSHIFT_DOWN, PICSHIFT_LEFT, PICSHIFT_RIGHT };

static inline void picshift_nudge(int dir, int *x, int *y)
{
    const int nx = dir == PICSHIFT_CENTRE
                       ? 0
                       : *x + (dir == PICSHIFT_RIGHT) * PICSHIFT_STEP - (dir == PICSHIFT_LEFT) * PICSHIFT_STEP;
    const int ny =
        dir == PICSHIFT_CENTRE ? 0 : *y + (dir == PICSHIFT_DOWN) * PICSHIFT_STEP - (dir == PICSHIFT_UP) * PICSHIFT_STEP;
    *x = picshift_clamp(nx);
    *y = picshift_clamp(ny);
}

static inline void picshift_uyvy(uint8_t *img, int w, int h, int dx, int dy)
{
    static const uint8_t black[4] = {128, 16, 128, 16};
    picshift(img, w, h, 2, dx, dy, black);
}

/* any 32-bit RGB layout with black as zero */
static inline void picshift_rgb32(void *img, int w, int h, int dx, int dy)
{
    static const uint8_t black[4] = {0, 0, 0, 0};
    picshift(img, w, h, 4, dx, dy, black);
}

/* The same as an ffmpeg filter chain ending in a comma, or "" when centred. */
static inline void picshift_filter(char *out, size_t len, int dx, int dy)
{
    dx = picshift_clamp(dx);
    dy = picshift_clamp(dy);
    if (!dx && !dy) {
        if (len) out[0] = '\0';
        return;
    }
    const int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    snprintf(out, len, "format=yuv422p,crop=iw-%d:ih-%d:%d:%d,pad=iw+%d:ih+%d:%d:%d:black,", ax, ay, dx < 0 ? ax : 0,
             dy < 0 ? ay : 0, ax, ay, dx > 0 ? ax : 0, dy > 0 ? ay : 0);
}

#endif
