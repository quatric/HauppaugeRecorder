/*
 * An ffmpeg child process that reads the HD PVR's transport stream on stdin
 * and writes decoded data (raw video frames or PCM) to stdout. The app runs
 * one for the preview picture and one for the sound.
 */
#ifndef HDPVR_DECODER_H
#define HDPVR_DECODER_H

#include <stddef.h>
#include <stdint.h>

typedef struct decoder decoder_t;
/* Called on the decoder's reader thread with `chunk` bytes at a time
 * (or whatever arrived, if chunk is 0). */
typedef void (*dec_out_cb)(const uint8_t *data, size_t len, void *user);

/* args: ffmpeg's arguments after the program name, NULL-terminated. */
decoder_t *dec_start(const char *const *args, size_t chunk, dec_out_cb cb, void *user, char *err, int errlen);
/* Never blocks; drops the data if ffmpeg falls behind. */
void dec_feed(decoder_t *d, const uint8_t *data, size_t len);
/* Ends ffmpeg (killing it if it does not exit) and waits for the reader. */
void dec_stop(decoder_t *d);
/* For an ffmpeg that reads and writes files itself: waits until it exits on its own, then frees d. */
void dec_finish(decoder_t *d);
/* Makes a smaller x264 .mp4 next to the .ts recording (same name), waiting until it is done. HDPVR_X264_PRESET
 * overrides the preset. It cannot add detail the box's encoder left out. upscale is a size for upscale.h, or NULL or
 * "" to keep the recording's. Returns 0, or -1 with err filled in. */
int dec_x264_copy(const char *ts, const char *upscale, char *err, int errlen);

/* HDPVR_FFMPEG, then next to this program, then PATH. NULL if none. */
const char *dec_find_ffmpeg(void);

#endif
