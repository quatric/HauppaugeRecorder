#include "../src/picshift.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    enum { W = 8, H = 6 };
    uint32_t a[H][W];
    static const int moves[][2] = {{0, 0}, {2, 0}, {-2, 0}, {0, 2}, {0, -2}, {4, -2}, {-4, 4}};
    for (size_t m = 0; m < sizeof(moves) / sizeof(moves[0]); m++) {
        const int dx = moves[m][0], dy = moves[m][1];
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                a[y][x] = (uint32_t)(1 + y * W + x);
        picshift_rgb32(a, W, H, dx, dy);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const int sx = x - dx, sy = y - dy;
                const int in = sx >= 0 && sx < W && sy >= 0 && sy < H;
                assert(a[y][x] == (in ? (uint32_t)(1 + sy * W + sx) : 0));
            }
    }
    uint8_t yuyv[2][8] = {{50, 90, 60, 91, 70, 92, 80, 93}, {0}};
    picshift_yuyv(yuyv[0], 4, 1, 2, 0);
    static const uint8_t want[8] = {16, 128, 16, 128, 50, 90, 60, 91};
    assert(!memcmp(yuyv[0], want, 8));

    int x = 0, y = 0;
    for (int i = 0; i < 100; i++)
        picshift_nudge(PICSHIFT_LEFT, &x, &y);
    picshift_nudge(PICSHIFT_DOWN, &x, &y);
    assert(x == -PICSHIFT_MAX && y == PICSHIFT_STEP);
    picshift_nudge(PICSHIFT_CENTRE, &x, &y);
    assert(!x && !y && picshift_clamp(3) == 2 && picshift_clamp(-99) == -PICSHIFT_MAX);

    char f[160];
    picshift_filter(f, sizeof(f), 0, 0);
    assert(!*f);
    picshift_filter(f, sizeof(f), -4, 2);
    assert(!strcmp(f, "format=yuv422p,crop=iw-4:ih-2:4:0,pad=iw+4:ih+2:0:2:black,"));
    puts("picshift: ok");
    return 0;
}
