/*
 * Dreamroq by Mike Melanson
 *
 * This is the header file to be included in the programs wishing to
 * use the Dreamroq playback engine.
 */

#ifndef NEWROQ_H
#define NEWROQ_H

#define ROQ_SUCCESS           0
#define ROQ_FILE_OPEN_FAILURE 1
#define ROQ_FILE_READ_FAILURE 2
#define ROQ_CHUNK_TOO_LARGE   3
#define ROQ_BAD_CODEBOOK      4
#define ROQ_INVALID_PIC_SIZE  5
#define ROQ_NO_MEMORY         6
#define ROQ_BAD_VQ_STREAM     7
#define ROQ_INVALID_DIMENSION 8
#define ROQ_RENDER_PROBLEM    9
#define ROQ_CLIENT_PROBLEM    10
#define ROQ_END_OF_STREAM     11

/* The library calls this function when it has a frame ready for display. */
typedef int (*render_callback)(unsigned short *buf, int width, int height,
    int stride, int texture_height);

/* The library calls this function when it has pcm samples ready for output.
 * `size` is the buffer length in BYTES (samples * channels * 2 for the
 * 16-bit samples the decoder produces), not a sample count. */
typedef int (*audio_callback)(unsigned char *buf, int size, int channels);

/* The library calls this function to ask whether it should quit playback.
 * Return non-zero if it's time to quit. */
typedef int (*quit_callback)(void);

#ifdef __cplusplus
extern "C" {
#endif

int roq_play(char *filename, int loop, render_callback render_cb,
                  audio_callback audio_cb, quit_callback quit_cb);

/* Streaming (pull) API: the same decoder engine as roq_play, driven
 * frame by frame by the caller instead of by callbacks. Intended for
 * engines with their own main loop/rendering (e.g. makroncast's PC
 * cinematic player). roq_player_open() takes ownership of decoding
 * the stream up to the INFO chunk, so width/height/stride/
 * texture_height are valid immediately after a successful open.
 * roq_player_read_frame() advances until the next frame is decoded,
 * firing audio_cb (if non-NULL) for sound chunks in file order along
 * the way; it returns ROQ_SUCCESS with a frame ready,
 * ROQ_END_OF_STREAM when the file is finished (loop=0), or another
 * ROQ_* code on error. roq_player_close() frees the decoder buffers
 * and the file handle; it does not run any default-player cleanup. */
typedef struct roq_player roq_player_t;

roq_player_t *roq_player_open(const char *filename, int loop,
                              audio_callback audio_cb);
int roq_player_read_frame(roq_player_t *player);
const unsigned short *roq_player_frame(const roq_player_t *player);
int roq_player_width(const roq_player_t *player);
int roq_player_height(const roq_player_t *player);
int roq_player_stride(const roq_player_t *player);
int roq_player_texture_height(const roq_player_t *player);
void roq_player_close(roq_player_t *player);

int roq_set_size(int width, int height);

int roq_render_cb(unsigned short *buf, int width, int height, int stride, int texture_height);
int roq_audio_cb(unsigned char *buf, int size, int channels);
int roq_quit_cb(void);
int roq_free_texture(void);
int roq_free_audio(void);
int free_variables(void);

#ifdef __cplusplus
}
#endif

#endif  /* NEWROQ_H */
