/*
 * Dreamroq by Mike Melanson
 * Updated by Josh Pearson to add audio support
 *
 * This is the main playback engine.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dreamroqlib.h"

/* Cleanup hooks owned by the default player (dreamroq-player.c on DC,
 * dreamroq-sdl.c on PC). Weak references so the portable core links and
 * runs without any player at all (host tests, custom callbacks): when no
 * player object is linked the calls below are skipped. Builds that use
 * the default callbacks reference them strongly and keep the old
 * behaviour. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak)) int roq_free_texture(void);
__attribute__((weak)) int roq_free_audio(void);
__attribute__((weak)) int free_variables(void);
#endif

#define RoQ_INFO           0x1001
#define RoQ_QUAD_CODEBOOK  0x1002
#define RoQ_QUAD_VQ        0x1011
#define RoQ_SOUND_MONO     0x1020
#define RoQ_SOUND_STEREO   0x1021
#define RoQ_SIGNATURE      0x1084

#define CHUNK_HEADER_SIZE 8

#define LE_16(buf) ((unsigned int)(*buf) | ((unsigned int)(*(buf+1)) << 8))
#define LE_32(buf) ((unsigned int)(*buf) | ((unsigned int)(*(buf+1)) << 8) | \
    ((unsigned int)(*(buf+2)) << 16) | ((unsigned int)(*(buf+3)) << 24))

#define MAX_BUF_SIZE (64 * 1024)

#define ROQ_CODEBOOK_SIZE 256

typedef struct
{
     int pcm_samples;
     int channels;
     int position;
     short snd_sqr_arr[260];
     unsigned char pcm_sample[MAX_BUF_SIZE];
} roq_audio_t;

typedef struct
{
    int width;
    int height;
    int mb_width;
    int mb_height;
    int mb_count;

    int current_frame;
    unsigned short *frame[2];
    int stride;
    int texture_height;

    unsigned short cb2x2[ROQ_CODEBOOK_SIZE][4];
    unsigned short cb4x4[ROQ_CODEBOOK_SIZE][16];
} roq_state;

struct roq_player
{
    FILE *f;
    int loop;
    int initialized;
    roq_state state;
    roq_audio_t audio;
    unsigned char read_buffer[MAX_BUF_SIZE];
    audio_callback audio_cb;
};

static int roq_unpack_quad_codebook(unsigned char *buf, int size, int arg,
    roq_state *state)
{
    int y[4];
    int yp, u, v;
    int r, g, b;
    int count2x2;
    int count4x4;
    int i, j;
    unsigned short *v2x2;
    unsigned short *v4x4;

    count2x2 = (arg >> 8) & 0xFF;
    count4x4 =  arg       & 0xFF;

    if (!count2x2)
        count2x2 = ROQ_CODEBOOK_SIZE;
    /* 0x00 means 256 4x4 vectors iff there is enough space in the chunk
     * after accounting for the 2x2 vectors */
    if (!count4x4 && count2x2 * 6 < size)
        count4x4 = ROQ_CODEBOOK_SIZE;

    /* size sanity check */
    if ((count2x2 * 6 + count4x4 * 4) != size)
    {
        return ROQ_BAD_CODEBOOK;
    }

    /* unpack the 2x2 vectors */
    for (i = 0; i < count2x2; i++)
    {
        /* unpack the YUV components from the bytestream */
        for (j = 0; j < 4; j++)
            y[j] = *buf++;
        u  = *buf++;
        v  = *buf++;

        /* convert to RGB565 */
        for (j = 0; j < 4; j++)
        {
            yp = (y[j] - 16) * 1.164;
            r = (yp + 1.596 * (v - 128)) / 8;
            g = (yp - 0.813 * (v - 128) - 0.391 * (u - 128)) / 4;
            b = (yp + 2.018 * (u - 128)) / 8;

            if (r < 0) r = 0;
            if (r > 31) r = 31;
            if (g < 0) g = 0;
            if (g > 63) g = 63;
            if (b < 0) b = 0;
            if (b > 31) b = 31;

            state->cb2x2[i][j] = (
                (r << 11) |
                (g <<  5) |
                (b <<  0) );
        }
    }

    /* unpack the 4x4 vectors */
    for (i = 0; i < count4x4; i++)
    {
        for (j = 0; j < 4; j++)
        {
            v2x2 = state->cb2x2[*buf++];
            v4x4 = state->cb4x4[i] + (j / 2) * 8 + (j % 2) * 2;
            v4x4[0] = v2x2[0];
            v4x4[1] = v2x2[1];
            v4x4[4] = v2x2[2];
            v4x4[5] = v2x2[3];
        }
    }

    return ROQ_SUCCESS;
}

#define GET_BYTE(x) \
    if (index >= size) { \
        status = ROQ_BAD_VQ_STREAM; \
        x = 0; \
    } else { \
        x = buf[index++]; \
    }

#define GET_MODE() \
    if (!mode_count) { \
        GET_BYTE(mode_lo); \
        GET_BYTE(mode_hi); \
        mode_set = (mode_hi << 8) | mode_lo; \
        mode_count = 16; \
    } \
    mode_count -= 2; \
    mode = (mode_set >> mode_count) & 0x03;

/* A motion-compensated copy must stay inside the previous frame's
 * allocation. Stream-controlled vectors can otherwise point anywhere
 * (negative offsets, past the end); reject those as a bad VQ stream
 * instead of reading out of bounds. */
static int roq_motion_in_frame(roq_state *state, int offset, int lines, int width)
{
    int total = state->stride * state->texture_height;

    if (offset < 0 || offset > total)
        return 0;
    if (lines > 0 && (offset + (lines - 1) * state->stride + width) > total)
        return 0;
    return 1;
}

static int roq_unpack_vq(unsigned char *buf, int size, unsigned int arg,
    roq_state *state)
{
    int status = ROQ_SUCCESS;
    int mb_x, mb_y;
    int block;     /* 8x8 blocks */
    int subblock;  /* 4x4 blocks */
    int stride = state->stride;
    int i;

    /* frame and pixel management */
    unsigned short *this_frame;
    unsigned short *last_frame;

    int line_offset;
    int mb_offset;
    int block_offset;
    int subblock_offset;

    unsigned short *this_ptr;
    unsigned int *this_ptr32;
    unsigned short *last_ptr;
    /*unsigned int *last_ptr32;*/
    unsigned short *vector16;
    unsigned int *vector32;
    int stride32 = stride / 2;

    /* bytestream management */
    int index = 0;
    int mode_set = 0;
    int mode, mode_lo, mode_hi;
    int mode_count = 0;

    /* vectors */
    int mx, my;
    int motion_x, motion_y;
    unsigned char data_byte;

    mx = (arg >> 8) & 0xFF;
    my =  arg       & 0xFF;

    if (state->current_frame == 1)
    {
        state->current_frame = 0;
        this_frame = state->frame[0];
        last_frame = state->frame[1];
    }
    else
    {
        state->current_frame = 1;
        this_frame = state->frame[1];
        last_frame = state->frame[0];
    }

    for (mb_y = 0; mb_y < state->mb_height && status == ROQ_SUCCESS; mb_y++)
    {
        line_offset = mb_y * 16 * stride;
        for (mb_x = 0; mb_x < state->mb_width && status == ROQ_SUCCESS; mb_x++)
        {
            mb_offset = line_offset + mb_x * 16;
            for (block = 0; block < 4 && status == ROQ_SUCCESS; block++)
            {
                block_offset = mb_offset + (block / 2 * 8 * stride) + (block % 2 * 8);
                /* each 8x8 block gets a mode */
                GET_MODE();
                switch (mode)
                {
                case 0:  /* MOT: skip */
                    break;

                case 1:  /* FCC: motion compensation */
                    /* this needs to be done 16 bits at a time due to
                     * data alignment issues on the SH-4 */
                    GET_BYTE(data_byte);
                    motion_x = 8 - (data_byte >>  4) - mx;
                    motion_y = 8 - (data_byte & 0xF) - my;
                    if (!roq_motion_in_frame(state,
                        block_offset + motion_y * stride + motion_x, 8, 8))
                    {
                        status = ROQ_BAD_VQ_STREAM;
                        break;
                    }
                    last_ptr = last_frame + block_offset +
                        (motion_y * stride) + motion_x;
                    this_ptr = this_frame + block_offset;
                    for (i = 0; i < 8; i++)
                    {
                        *this_ptr++ = *last_ptr++;
                        *this_ptr++ = *last_ptr++;
                        *this_ptr++ = *last_ptr++;
                        *this_ptr++ = *last_ptr++;
                        *this_ptr++ = *last_ptr++;
                        *this_ptr++ = *last_ptr++;
                        *this_ptr++ = *last_ptr++;
                        *this_ptr++ = *last_ptr++;

                        last_ptr += stride - 8;
                        this_ptr += stride - 8;
                    }
                    break;

                case 2:  /* SLD: upsample 4x4 vector */
                    GET_BYTE(data_byte);
                    vector16 = state->cb4x4[data_byte];
                    for (i = 0; i < 4*4; i++)
                    {
                        this_ptr = this_frame + block_offset +
                            (i / 4 * 2 * stride) + (i % 4 * 2);
                        this_ptr[0] = *vector16;
                        this_ptr[1] = *vector16;
                        this_ptr[stride+0] = *vector16;
                        this_ptr[stride+1] = *vector16;
						vector16++;
                    }
                    break;

                case 3:  /* CCC: subdivide into 4 subblocks */
                    for (subblock = 0; subblock < 4; subblock++)
                    {
                        subblock_offset = block_offset + (subblock / 2 * 4 * stride) + (subblock % 2 * 4);

                        GET_MODE();
                        switch (mode)
                        {
                        case 0:  /* MOT: skip */
						break;

                        case 1:  /* FCC: motion compensation */
                            GET_BYTE(data_byte);
                            motion_x = 8 - (data_byte >>  4) - mx;
                            motion_y = 8 - (data_byte & 0xF) - my;
                            if (!roq_motion_in_frame(state,
                                subblock_offset + motion_y * stride + motion_x, 4, 4))
                            {
                                status = ROQ_BAD_VQ_STREAM;
                                break;
                            }
                            last_ptr = last_frame + subblock_offset +
                                (motion_y * stride) + motion_x;
                            this_ptr = this_frame + subblock_offset;
                            for (i = 0; i < 4; i++)
                            {
                                *this_ptr++ = *last_ptr++;
                                *this_ptr++ = *last_ptr++;
                                *this_ptr++ = *last_ptr++;
                                *this_ptr++ = *last_ptr++;

                                last_ptr += stride - 4;
                                this_ptr += stride - 4;
                            }
                            break;

                        case 2:  /* SLD: use 4x4 vector from codebook */
                            GET_BYTE(data_byte);
                            vector32 = (unsigned int*)state->cb4x4[data_byte];

                            this_ptr32 = (unsigned int*)this_frame;
                            this_ptr32 += subblock_offset / 2;
                            for (i = 0; i < 4; i++)
                            {
                                *this_ptr32++ = *vector32++;
                                *this_ptr32++ = *vector32++;


                                this_ptr32 += stride32 - 2;
                            }
                            break;

                        case 3:  /* CCC: subdivide into 4 subblocks */
                            GET_BYTE(data_byte);
                            vector16 = state->cb2x2[data_byte];
                            this_ptr = this_frame + subblock_offset;


                            this_ptr[0] = vector16[0];
                            this_ptr[1] = vector16[1];
                            this_ptr[stride+0] = vector16[2];
                            this_ptr[stride+1] = vector16[3];

                            GET_BYTE(data_byte);
                            vector16 = state->cb2x2[data_byte];


                            this_ptr[2] = vector16[0];
                            this_ptr[3] = vector16[1];
                            this_ptr[stride+2] = vector16[2];
                            this_ptr[stride+3] = vector16[3];

                            this_ptr += stride * 2;

                            GET_BYTE(data_byte);
                            vector16 = state->cb2x2[data_byte];


                            this_ptr[0] = vector16[0];
                            this_ptr[1] = vector16[1];
                            this_ptr[stride+0] = vector16[2];
                            this_ptr[stride+1] = vector16[3];

                            GET_BYTE(data_byte);
                            vector16 = state->cb2x2[data_byte];


                            this_ptr[2] = vector16[0];
                            this_ptr[3] = vector16[1];
                            this_ptr[stride+2] = vector16[2];
                            this_ptr[stride+3] = vector16[3];

                            break;
                        }
                    }
                    break;
                }
            }
        }
    }

    /* sanity check to see if the stream was fully consumed */
    if (status == ROQ_SUCCESS && index < size-2)
    {
        status = ROQ_BAD_VQ_STREAM;
    }

    return status;
}

/* Advance the decoder by one chunk. Sets *frame_ready when a VQ chunk
 * was decoded into the current frame buffer. Sound chunks are delivered
 * through the player's audio callback, in file order, exactly as the
 * old roq_play loop did. Returns ROQ_END_OF_STREAM at end of file
 * (loop=0, after a valid INFO chunk). */
static int roq_player_step(roq_player_t *player, int *frame_ready)
{
    FILE *f = player->f;
    roq_state *state = &player->state;
    roq_audio_t *roq_audio = &player->audio;
    unsigned char *read_buffer = player->read_buffer;
    size_t file_ret;
    int chunk_id;
    unsigned int chunk_size;
    unsigned int chunk_arg;
    int status = ROQ_SUCCESS;
    int i, snd_left, snd_right;

    *frame_ready = 0;

    file_ret = fread(read_buffer, CHUNK_HEADER_SIZE, 1, f);
    if (file_ret != 1)
    {
        /* if the read failed but the file is not EOF, there is a deeper
         * problem; don't entertain the idea of looping */
        if (!feof(f))
            return ROQ_FILE_READ_FAILURE;
        if (player->loop)
        {
            /* it shouldn't be necessary to close and re-open the file
             * here; however, this works around a bug in KOS 1.2.0 in
             * which seeking back doesn't clear the EOF flag */
            if (fseek(f, 8, SEEK_SET) != 0)
                return ROQ_FILE_READ_FAILURE;
            return ROQ_SUCCESS;
        }
        /* EOF before any INFO chunk means the file was empty or
         * truncated right after the signature: not a success. */
        if (!player->initialized)
            return ROQ_FILE_READ_FAILURE;
        return ROQ_END_OF_STREAM;
    }

    chunk_id   = LE_16(&read_buffer[0]);
    chunk_size = LE_32(&read_buffer[2]);
    chunk_arg  = LE_16(&read_buffer[6]);

    if (chunk_size > MAX_BUF_SIZE)
        return ROQ_CHUNK_TOO_LARGE;

    file_ret = (chunk_size > 0) ? fread(read_buffer, chunk_size, 1, f) : 1;
    if (file_ret != 1)
        return ROQ_FILE_READ_FAILURE;

    switch (chunk_id)
    {
    case RoQ_INFO:
        if (player->initialized)
            return ROQ_SUCCESS;

        state->width = LE_16(&read_buffer[0]);
        state->height = LE_16(&read_buffer[2]);
        /* width and height each need to be divisible by 16 */
        if ((state->width & 0xF) || (state->height & 0xF))
            return ROQ_INVALID_PIC_SIZE;

        state->mb_width = state->width / 16;
        state->mb_height = state->height / 16;
        state->mb_count = state->mb_width * state->mb_height;
        if (state->width < 8 || state->width > 1024)
            status = ROQ_INVALID_DIMENSION;
        else
        {
            state->stride = 8;
            while (state->stride < state->width)
                state->stride <<= 1;
        }
        if (state->height < 8 || state->height > 1024)
            status = ROQ_INVALID_DIMENSION;
        else
        {
            state->texture_height = 8;
            while (state->texture_height < state->height)
                state->texture_height <<= 1;
        }

        state->frame[0] = (unsigned short*)malloc(state->texture_height * state->stride * sizeof(unsigned short));
        state->frame[1] = (unsigned short*)malloc(state->texture_height * state->stride * sizeof(unsigned short));
        state->current_frame = 0;
        if (!state->frame[0] || !state->frame[1])
        {
            free (state->frame[0]);
            free (state->frame[1]);
            /* roq_player_close frees both buffers again: clear them
             * here so the NO_MEMORY exit doesn't double-free. */
            state->frame[0] = NULL;
            state->frame[1] = NULL;
            return ROQ_NO_MEMORY;
        }
        memset(state->frame[0], 0, state->texture_height * state->stride * sizeof(unsigned short));
        memset(state->frame[1], 0, state->texture_height * state->stride * sizeof(unsigned short));

        /* set this flag so that this code is not executed again when
         * looping */
        player->initialized = 1;
        return status;

    case RoQ_QUAD_CODEBOOK:
        return roq_unpack_quad_codebook(read_buffer, chunk_size,
            chunk_arg, state);

    case RoQ_QUAD_VQ:
        status = roq_unpack_vq(read_buffer, chunk_size, chunk_arg, state);
        if (status == ROQ_SUCCESS)
            *frame_ready = 1;
        return status;

    case RoQ_SOUND_MONO:
        roq_audio->channels = 1;
        roq_audio->pcm_samples = chunk_size * 2;
        /* Decoded output is 2 bytes per input byte and must fit the
         * fixed PCM buffer; larger sound chunks are malformed here. */
        if (chunk_size > MAX_BUF_SIZE / 2)
            return ROQ_CHUNK_TOO_LARGE;
        snd_left = chunk_arg;
        for (i = 0; i < (int)chunk_size; i++)
        {
            snd_left += roq_audio->snd_sqr_arr[read_buffer[i]];
            roq_audio->pcm_sample[i * 2] = snd_left & 0xff;
            roq_audio->pcm_sample[i * 2 + 1] = (snd_left & 0xff00) >> 8;
        }
        if (player->audio_cb)
            return player->audio_cb(roq_audio->pcm_sample,
                roq_audio->pcm_samples, roq_audio->channels);
        return ROQ_SUCCESS;

    case RoQ_SOUND_STEREO:
        roq_audio->channels = 2;
        /* Only whole L/R pairs are decoded; a trailing odd byte (if
         * any) is ignored instead of reading past the chunk. */
        roq_audio->pcm_samples = (chunk_size & ~1u) * 2;
        if (chunk_size > MAX_BUF_SIZE / 2)
            return ROQ_CHUNK_TOO_LARGE;
        snd_left = (chunk_arg & 0xFF00);
        snd_right = (chunk_arg & 0xFF) << 8;
        for (i = 0; i + 1 < (int)chunk_size; i += 2)
        {
            snd_left  += roq_audio->snd_sqr_arr[read_buffer[i]];
            snd_right += roq_audio->snd_sqr_arr[read_buffer[i + 1]];
            roq_audio->pcm_sample[i * 2] = snd_left & 0xff;
            roq_audio->pcm_sample[i * 2 + 1] = (snd_left & 0xff00) >> 8;
            roq_audio->pcm_sample[i * 2 + 2] =  snd_right & 0xff;
            roq_audio->pcm_sample[i * 2 + 3] = (snd_right & 0xff00) >> 8;
        }
        if (player->audio_cb)
            return player->audio_cb(roq_audio->pcm_sample,
                roq_audio->pcm_samples, roq_audio->channels);
        return ROQ_SUCCESS;

    default:
        return ROQ_SUCCESS;
    }
}

static int roq_player_create(const char *filename, int loop,
    audio_callback audio_cb, roq_player_t **out)
{
    roq_player_t *player;
    size_t file_ret;
    int chunk_id;
    unsigned int chunk_size;
    int status;
    int i;

    *out = NULL;
    player = (roq_player_t *)malloc(sizeof(*player));
    if (!player)
        return ROQ_NO_MEMORY;

    /* Frame buffers must start NULL: playback can end before the INFO
     * chunk (instant quit, empty/truncated file) and close frees them
     * unconditionally. */
    memset(player, 0, sizeof(*player));
    player->loop = loop;
    player->audio_cb = audio_cb;

    player->f = fopen(filename, "rb");
    if (!player->f)
    {
        free(player);
        return ROQ_FILE_OPEN_FAILURE;
    }

    file_ret = fread(player->read_buffer, CHUNK_HEADER_SIZE, 1, player->f);
    if (file_ret != 1)
    {
        fclose(player->f);
        free(player);
        return ROQ_FILE_READ_FAILURE;
    }
    chunk_id   = LE_16(&player->read_buffer[0]);
    chunk_size = LE_32(&player->read_buffer[2]);
    if (chunk_id != RoQ_SIGNATURE || chunk_size != 0xFFFFFFFF)
    {
        fclose(player->f);
        free(player);
        return ROQ_FILE_READ_FAILURE;
    }

    /* Initialize Audio SQRT Look-Up Table */
    for (i = 0; i < 128; i++)
    {
        player->audio.snd_sqr_arr[i] = i * i;
        player->audio.snd_sqr_arr[i + 128] = -(i * i);
    }

    /* Probe until the INFO chunk (bounded, like a header scan) so the
     * dimensions are valid as soon as the player is opened. */
    for (i = 0; i < 4096 && !player->initialized; i++)
    {
        int frame_ready = 0;
        status = roq_player_step(player, &frame_ready);
        if (status != ROQ_SUCCESS)
        {
            roq_player_close(player);
            return (status == ROQ_END_OF_STREAM) ? ROQ_FILE_READ_FAILURE : status;
        }
    }
    if (!player->initialized)
    {
        roq_player_close(player);
        return ROQ_FILE_READ_FAILURE;
    }

    *out = player;
    return ROQ_SUCCESS;
}

roq_player_t *roq_player_open(const char *filename, int loop,
    audio_callback audio_cb)
{
    roq_player_t *player = NULL;
    if (roq_player_create(filename, loop, audio_cb, &player) != ROQ_SUCCESS)
        return NULL;
    return player;
}

int roq_player_read_frame(roq_player_t *player)
{
    int frame_ready = 0;
    int status = ROQ_SUCCESS;

    if (!player)
        return ROQ_CLIENT_PROBLEM;
    while (status == ROQ_SUCCESS && !frame_ready)
        status = roq_player_step(player, &frame_ready);
    return status;
}

const unsigned short *roq_player_frame(const roq_player_t *player)
{
    if (!player)
        return NULL;
    return player->state.frame[player->state.current_frame];
}

int roq_player_width(const roq_player_t *player)
{
    return player ? player->state.width : 0;
}

int roq_player_height(const roq_player_t *player)
{
    return player ? player->state.height : 0;
}

int roq_player_stride(const roq_player_t *player)
{
    return player ? player->state.stride : 0;
}

int roq_player_texture_height(const roq_player_t *player)
{
    return player ? player->state.texture_height : 0;
}

void roq_player_close(roq_player_t *player)
{
    if (!player)
        return;
    free(player->state.frame[0]);
    free(player->state.frame[1]);
    fclose(player->f);
    free(player);
}

int roq_play(char *filename, int loop, render_callback render_cb,
                  audio_callback audio_cb, quit_callback quit_cb)
{
    roq_player_t *player = NULL;
    int status;

    status = roq_player_create(filename, loop, audio_cb, &player);
    if (status != ROQ_SUCCESS)
        return status;

    status = ROQ_SUCCESS;
    while (status == ROQ_SUCCESS)
    {
        int frame_ready = 0;

        /* if client program defined a quit callback, check if it's time
         * to quit (polled per chunk, as before) */
        if (quit_cb && quit_cb())
            break;

        status = roq_player_step(player, &frame_ready);
        if (status == ROQ_END_OF_STREAM)
        {
            status = ROQ_SUCCESS;
            break;
        }
        if (status == ROQ_SUCCESS && frame_ready && render_cb)
        {
            roq_state *state = &player->state;
            status = render_cb(state->frame[state->current_frame],
                state->width, state->height, state->stride,
                state->texture_height);
        }
    }

    roq_player_close(player);
#if defined(__GNUC__) || defined(__clang__)
    /* Weak player hooks: no-ops when no default player is linked. */
    if (roq_free_texture) roq_free_texture();
    if (roq_free_audio) roq_free_audio();
    if (free_variables) free_variables();
#else
    roq_free_texture();
    roq_free_audio();
    free_variables();
#endif

    return status;
}
