/*
 * Dreamroq by Mike Melanson
 * Updated by Josh Pearson to add audio support
 *
 * Host test tool (no dependencies beyond libc): decodes a .roq file
 * with the portable core and reports statistics, optionally dumping
 * frames as PPM images and the decoded audio as a WAV file. This is
 * the software-testing utility the upstream README always mentioned;
 * it exists so the decoder can be exercised (and sanitizer-tested)
 * on a PC without Dreamcast hardware:
 *
 *   roqtest [--pull] [--max-frames N] [--loop] [--ppm DIR] [--wav FILE] file.roq
 *
 * --pull drives the streaming API (roq_player_*) instead of roq_play;
 * both modes must produce identical frames and audio.
 *
 * Exit status is the roq_play() return code, for use in scripts.
 * Audio is written as 16-bit PCM at 22050 Hz (the rate RoQ files are
 * encoded at; the container carries no rate field). The audio
 * callback's size argument is a byte count.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "dreamroqlib.h"

static int frames = 0;
static int width = 0, height = 0, stride = 0, texture_height = 0;
static long audio_bytes = 0;
static int audio_chunks = 0;
static int max_audio_chunk = 0;
static int audio_channels = 0;

static int max_frames = 0;
static int pull_mode = 0;
static const char *ppm_dir = NULL;
static int ppm_failed = 0;
static const char *wav_path = NULL;
static FILE *wav_file = NULL;
static long wav_data_bytes = 0;
static int wav_channels_mismatch = 0;

static const char *roq_status_name(int rc)
{
    switch (rc) {
    case ROQ_SUCCESS:            return "ROQ_SUCCESS";
    case ROQ_FILE_OPEN_FAILURE:  return "ROQ_FILE_OPEN_FAILURE";
    case ROQ_FILE_READ_FAILURE:  return "ROQ_FILE_READ_FAILURE";
    case ROQ_CHUNK_TOO_LARGE:    return "ROQ_CHUNK_TOO_LARGE";
    case ROQ_BAD_CODEBOOK:       return "ROQ_BAD_CODEBOOK";
    case ROQ_INVALID_PIC_SIZE:   return "ROQ_INVALID_PIC_SIZE";
    case ROQ_NO_MEMORY:          return "ROQ_NO_MEMORY";
    case ROQ_BAD_VQ_STREAM:      return "ROQ_BAD_VQ_STREAM";
    case ROQ_INVALID_DIMENSION:  return "ROQ_INVALID_DIMENSION";
    case ROQ_RENDER_PROBLEM:     return "ROQ_RENDER_PROBLEM";
    case ROQ_CLIENT_PROBLEM:     return "ROQ_CLIENT_PROBLEM";
    default:                     return "ROQ_UNKNOWN";
    }
}

static void wav_put_u16le(FILE *f, unsigned int v)
{
    fputc(v & 0xFF, f);
    fputc((v >> 8) & 0xFF, f);
}

static void wav_put_u32le(FILE *f, unsigned long v)
{
    fputc(v & 0xFF, f);
    fputc((v >> 8) & 0xFF, f);
    fputc((v >> 16) & 0xFF, f);
    fputc((v >> 24) & 0xFF, f);
}

static void wav_write_header(FILE *f, long data_bytes, int channels)
{
    fseek(f, 0, SEEK_SET);
    fputs("RIFF", f);
    wav_put_u32le(f, 36UL + (unsigned long)data_bytes);
    fputs("WAVE", f);
    fputs("fmt ", f);
    wav_put_u32le(f, 16);              /* PCM fmt chunk size */
    wav_put_u16le(f, 1);               /* PCM */
    wav_put_u16le(f, (unsigned int)channels);
    wav_put_u32le(f, 22050);           /* sample rate */
    wav_put_u32le(f, 22050UL * (unsigned long)channels * 2UL);
    wav_put_u16le(f, (unsigned int)(channels * 2));
    wav_put_u16le(f, 16);              /* bits per sample */
    fputs("data", f);
    wav_put_u32le(f, (unsigned long)data_bytes);
    fseek(f, 44, SEEK_SET);
}

static int test_render(unsigned short *buf, int w, int h, int st, int th)
{
    frames++;
    width = w; height = h; stride = st; texture_height = th;

    if (ppm_dir && !ppm_failed) {
        char path[1024];
        FILE *f;
        int x, y;
        snprintf(path, sizeof(path), "%s/frame%06d.ppm", ppm_dir, frames - 1);
        f = fopen(path, "wb");
        if (!f) {
            fprintf(stderr, "roqtest: cannot write %s\n", path);
            ppm_failed = 1;
            return ROQ_SUCCESS;
        }
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                unsigned short px = buf[y * st + x];
                unsigned int r = (px >> 11) & 31, g = (px >> 5) & 63, b = px & 31;
                fputc((int)((r << 3) | (r >> 2)), f);
                fputc((int)((g << 2) | (g >> 4)), f);
                fputc((int)((b << 3) | (b >> 2)), f);
            }
        }
        fclose(f);
    }
    return ROQ_SUCCESS;
}

static int test_audio(unsigned char *buf, int size, int channels)
{
    audio_bytes += size;
    audio_chunks++;
    if (size > max_audio_chunk)
        max_audio_chunk = size;

    if (wav_path && !wav_channels_mismatch) {
        if (!wav_file) {
            wav_file = fopen(wav_path, "wb");
            if (!wav_file) {
                fprintf(stderr, "roqtest: cannot open %s for writing\n", wav_path);
                wav_channels_mismatch = 1; /* stop trying */
                return ROQ_SUCCESS;
            }
            audio_channels = channels;
            wav_write_header(wav_file, 0, channels);
        }
        if (channels != audio_channels) {
            fprintf(stderr, "roqtest: channel count changed (%d -> %d), "
                            "stopping WAV dump\n", audio_channels, channels);
            wav_channels_mismatch = 1;
        } else {
            fwrite(buf, 1, (size_t)size, wav_file);
            wav_data_bytes += size;
        }
    }
    return ROQ_SUCCESS;
}

static int test_quit(void)
{
    return (max_frames > 0 && frames >= max_frames) ? 1 : 0;
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [--pull] [--max-frames N] [--loop] [--ppm DIR] "
                    "[--wav FILE] file.roq\n", argv0);
}

int main(int argc, char **argv)
{
    const char *filename = NULL;
    int loop = 0;
    int i, rc;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--max-frames") && i + 1 < argc) {
            max_frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--loop")) {
            loop = 1;
        } else if (!strcmp(argv[i], "--pull")) {
            pull_mode = 1;
        } else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) {
            ppm_dir = argv[++i];
        } else if (!strcmp(argv[i], "--wav") && i + 1 < argc) {
            wav_path = argv[++i];
        } else if (argv[i][0] != '-') {
            filename = argv[i];
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (!filename) {
        usage(argv[0]);
        return 2;
    }
    if (ppm_dir)
        mkdir(ppm_dir, 0777); /* ok if it already exists */

    if (pull_mode) {
        /* Pull API: same engine, driven frame by frame. Output must
         * match the push (roq_play) mode byte for byte. */
        roq_player_t *player = roq_player_open(filename, loop, test_audio);
        if (!player) {
            rc = ROQ_FILE_OPEN_FAILURE;
        } else {
            rc = ROQ_SUCCESS;
            for (;;) {
                rc = roq_player_read_frame(player);
                if (rc == ROQ_END_OF_STREAM) {
                    rc = ROQ_SUCCESS;
                    break;
                }
                if (rc != ROQ_SUCCESS)
                    break;
                test_render((unsigned short *)roq_player_frame(player),
                            roq_player_width(player),
                            roq_player_height(player),
                            roq_player_stride(player),
                            roq_player_texture_height(player));
                if (max_frames > 0 && frames >= max_frames)
                    break;
            }
            roq_player_close(player);
        }
    } else {
        rc = roq_play((char *)filename, loop, test_render, test_audio, test_quit);
    }

    if (wav_file) {
        /* Patch the header with the data actually written (also on a
         * mid-stream channel change, where dumping stopped early). */
        wav_write_header(wav_file, wav_data_bytes, audio_channels);
        fclose(wav_file);
        wav_file = NULL;
    }

    printf("%s: rc=%s(%d) frames=%d %dx%d stride=%d texture_height=%d "
           "audio_bytes=%ld audio_chunks=%d max_audio_chunk=%d\n",
           filename, roq_status_name(rc), rc, frames, width, height,
           stride, texture_height, audio_bytes, audio_chunks,
           max_audio_chunk);
    return rc;
}
