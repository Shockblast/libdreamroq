/*
 * Dreamroq by Mike Melanson
 * Updated by Josh Pearson to add audio support
 *
 * Minimal PC player: the SDL2 counterpart of samples/basic. It uses
 * the default callbacks from dreamroq-sdl.c, which mirror the
 * Dreamcast player in dreamroq-player.c:
 *
 *   sdlplayer [--loop] [--fps RATE] [--max-frames N] file.roq
 *
 * ESC/Q or closing the window quits. The frame rate defaults to
 * 25 fps (or $DREAMROQ_FPS); pass --fps 14 for cinematics encoded
 * at 14 fps, for example.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dreamroqlib.h"
#include "dreamroq-sdl.h"

static int played_frames = 0;
static int max_frames = 0;

static int counting_render(unsigned short *buf, int width, int height,
                           int stride, int texture_height)
{
    played_frames++;
    return roq_render_cb(buf, width, height, stride, texture_height);
}

static int counting_quit(void)
{
    if (max_frames > 0 && played_frames >= max_frames)
        return 1;
    return roq_quit_cb();
}

int main(int argc, char **argv)
{
    const char *filename = NULL;
    int loop = 0;
    int i, rc;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--loop"))
            loop = 1;
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc)
            roq_sdl_set_fps((float)atof(argv[++i]));
        else if (!strcmp(argv[i], "--max-frames") && i + 1 < argc)
            max_frames = atoi(argv[++i]);
        else if (argv[i][0] != '-')
            filename = argv[i];
        else {
            fprintf(stderr, "usage: %s [--loop] [--fps RATE] "
                            "[--max-frames N] file.roq\n", argv[0]);
            return 2;
        }
    }
    if (!filename) {
        fprintf(stderr, "usage: %s [--loop] [--fps RATE] "
                        "[--max-frames N] file.roq\n", argv[0]);
        return 2;
    }

    rc = roq_play((char *)filename, loop, counting_render, roq_audio_cb,
                  counting_quit);
    printf("sdlplayer: rc=%d frames=%d\n", rc, played_frames);
    return rc;
}
