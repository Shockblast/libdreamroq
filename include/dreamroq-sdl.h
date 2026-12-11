/*
 * Dreamroq by Mike Melanson
 * Updated by Josh Pearson to add audio support
 *
 * PC/SDL2 backend settings. The playback callbacks themselves
 * (roq_render_cb, roq_audio_cb, roq_quit_cb and the roq_free_* cleanup
 * hooks) mirror the Dreamcast player in dreamroq-player.c and are
 * declared in <dreamroq/dreamroqlib.h>.
 */

#ifndef DREAMROQ_SDL_H
#define DREAMROQ_SDL_H

#ifdef __cplusplus
extern "C" {
#endif

/* Set the video pacing rate for the SDL backend (frames per second).
 * The RoQ container carries no reliable frame-rate field, so the rate
 * is a property of how the file was encoded: 25 fps is the traditional
 * default, makroncast's cooked cinematics use 14. Can also be set with
 * the DREAMROQ_FPS environment variable. Returns the previous rate. */
float roq_sdl_set_fps(float fps);

#ifdef __cplusplus
}
#endif

#endif /* DREAMROQ_SDL_H */
