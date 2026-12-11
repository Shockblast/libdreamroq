/*
 * Dreamroq by Mike Melanson
 * Updated by Josh Pearson to add audio support
 *
 * PC (SDL2) backend: the same default callbacks as the Dreamcast
 * player in dreamroq-player.c, driving an SDL window/texture for
 * video and a queued SDL audio device for sound. Link this object
 * instead of dreamroq-player.c for host builds; samples/sdl/main.c
 * shows the minimal player.
 *
 * Conventions mirror the Dreamcast backend:
 *  - audio is 16-bit PCM at a fixed 22050 Hz (the RoQ container has
 *    no sample-rate field; encoders target 22050, see README), and
 *    the audio callback receives a BYTE count;
 *  - video is paced by wall clock in the render callback;
 *  - ESC/Q or closing the window quits (polled in roq_quit_cb);
 *  - roq_free_texture/roq_free_audio/free_variables release
 *    everything and reset state so roq_play can run again. They are
 *    safe no-ops when nothing was ever initialized (roq_play calls
 *    them unconditionally through weak references).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL.h>

#include "dreamroqlib.h"
#include "dreamroq-sdl.h"

#define ROQ_SDL_RATE 22050
#define ROQ_SDL_DEFAULT_FPS 25.0f

/* Video state */
static SDL_Window *s_window = NULL;
static SDL_Renderer *s_renderer = NULL;
static SDL_Texture *s_texture = NULL;
static int s_tex_w = 0, s_tex_h = 0;
static int s_video_inited = 0;
static Uint64 s_start_ms = 0;
static unsigned int s_frame_count = 0;
static float s_fps = ROQ_SDL_DEFAULT_FPS;
static int s_fps_from_env = 0;

/* Audio state */
static SDL_AudioDeviceID s_audio_dev = 0;
static int s_audio_channels = 0;
static int s_audio_inited = 0;

/* Playback state */
static int s_quit = 0;
static int s_vid_width = 320, s_vid_height = 240;

float roq_sdl_set_fps(float fps)
{
    float prev = s_fps;
    if (fps > 0.0f) {
        s_fps = fps;
        s_fps_from_env = 1; /* explicit call wins over the environment */
    }
    return prev;
}

int roq_set_size(int width, int height)
{
    /* Kept for symbol parity with the Dreamcast player; the SDL
     * backend sizes its window from the stream itself. */
    s_vid_width = width;
    s_vid_height = height;
    return ROQ_SUCCESS;
}

static void roq_sdl_pump_events(void)
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT)
            s_quit = 1;
        else if (ev.type == SDL_KEYDOWN &&
                 (ev.key.keysym.sym == SDLK_ESCAPE || ev.key.keysym.sym == SDLK_q))
            s_quit = 1;
    }
}

static int roq_sdl_init_video(int width, int height, int stride, int texture_height)
{
    if (!s_fps_from_env) {
        const char *env = getenv("DREAMROQ_FPS");
        if (env && env[0]) {
            float v = strtof(env, NULL);
            if (v > 0.0f)
                s_fps = v;
        }
        s_fps_from_env = 1;
    }

    if (!s_video_inited) {
        if (SDL_InitSubSystem(SDL_INIT_VIDEO) < 0)
            return ROQ_RENDER_PROBLEM;
        s_video_inited = 1;
    }

    if (!s_window) {
        s_window = SDL_CreateWindow("libdreamroq", SDL_WINDOWPOS_UNDEFINED,
                                    SDL_WINDOWPOS_UNDEFINED, width, height,
                                    SDL_WINDOW_SHOWN);
        if (!s_window)
            return ROQ_RENDER_PROBLEM;
        s_renderer = SDL_CreateRenderer(s_window, -1, SDL_RENDERER_SOFTWARE);
        if (!s_renderer)
            return ROQ_RENDER_PROBLEM;
    }

    if (!s_texture || s_tex_w != stride || s_tex_h != texture_height) {
        if (s_texture)
            SDL_DestroyTexture(s_texture);
        s_texture = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_RGB565,
                                      SDL_TEXTUREACCESS_STREAMING,
                                      stride, texture_height);
        if (!s_texture)
            return ROQ_RENDER_PROBLEM;
        s_tex_w = stride;
        s_tex_h = texture_height;
    }

    if (s_start_ms == 0)
        s_start_ms = SDL_GetTicks64();
    return ROQ_SUCCESS;
}

int roq_render_cb(unsigned short *buf, int width, int height, int stride,
                  int texture_height)
{
    int rc = roq_sdl_init_video(width, height, stride, texture_height);
    if (rc != ROQ_SUCCESS)
        return rc;

    if (SDL_UpdateTexture(s_texture, NULL, buf, stride * 2) < 0)
        return ROQ_RENDER_PROBLEM;

    /* Pace to the nominal frame clock (decode slower than realtime
     * simply runs unpaced, like the Dreamcast frame_delay). */
    s_frame_count++;
    {
        Uint64 target = s_start_ms + (Uint64)(s_frame_count * (1000.0 / s_fps));
        Uint64 now;
        while ((now = SDL_GetTicks64()) < target) {
            roq_sdl_pump_events();
            if (s_quit)
                break;
            SDL_Delay(5);
        }
    }

    SDL_RenderClear(s_renderer);
    {
        /* Crop the power-of-two padding: the texture is stride x
         * texture_height, the picture is width x height. */
        SDL_Rect src = { 0, 0, width, height };
        SDL_RenderCopy(s_renderer, s_texture, &src, NULL);
    }
    SDL_RenderPresent(s_renderer);
    roq_sdl_pump_events();
    return ROQ_SUCCESS;
}

static int roq_sdl_open_audio(int channels)
{
    SDL_AudioSpec want, got;

    if (s_audio_dev && s_audio_channels == channels)
        return ROQ_SUCCESS;
    if (s_audio_dev) {
        SDL_CloseAudioDevice(s_audio_dev);
        s_audio_dev = 0;
        s_audio_channels = 0;
    }

    if (!s_audio_inited) {
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0)
            return ROQ_CLIENT_PROBLEM;
        s_audio_inited = 1;
    }

    memset(&want, 0, sizeof(want));
    want.freq = ROQ_SDL_RATE;
    want.format = AUDIO_S16LSB;
    want.channels = (Uint8)channels;
    want.samples = 1024;
    want.callback = NULL; /* queued playback */

    s_audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &got, 0);
    if (!s_audio_dev)
        return ROQ_CLIENT_PROBLEM;
    s_audio_channels = channels;
    return ROQ_SUCCESS;
}

int roq_audio_cb(unsigned char *buf, int size, int channels)
{
    int rc;
    if (size <= 0)
        return ROQ_SUCCESS;
    rc = roq_sdl_open_audio(channels);
    if (rc != ROQ_SUCCESS)
        return rc;
    /* `size` is a byte count (see dreamroqlib.h). */
    if (SDL_QueueAudio(s_audio_dev, buf, (Uint32)size) < 0)
        return ROQ_CLIENT_PROBLEM;
    SDL_PauseAudioDevice(s_audio_dev, 0);
    return ROQ_SUCCESS;
}

int roq_quit_cb(void)
{
    if (s_video_inited)
        roq_sdl_pump_events();
    return s_quit;
}

int roq_free_texture(void)
{
    if (s_texture) {
        SDL_DestroyTexture(s_texture);
        s_texture = NULL;
    }
    s_tex_w = s_tex_h = 0;
    if (s_renderer) {
        SDL_DestroyRenderer(s_renderer);
        s_renderer = NULL;
    }
    if (s_window) {
        SDL_DestroyWindow(s_window);
        s_window = NULL;
    }
    if (s_video_inited) {
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        s_video_inited = 0;
    }
    return ROQ_SUCCESS;
}

int roq_free_audio(void)
{
    if (s_audio_dev) {
        SDL_CloseAudioDevice(s_audio_dev);
        s_audio_dev = 0;
        s_audio_channels = 0;
    }
    if (s_audio_inited) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        s_audio_inited = 0;
    }
    return ROQ_SUCCESS;
}

int free_variables(void)
{
    s_quit = 0;
    s_frame_count = 0;
    s_start_ms = 0;
    s_vid_width = 320;
    s_vid_height = 240;
    return ROQ_SUCCESS;
}
