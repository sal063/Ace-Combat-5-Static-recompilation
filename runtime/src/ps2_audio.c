#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ps2_runtime.h"
#include "ps2_settings.h"
#include "ps2_upmix.h"

void ps2_spu2_mix(s16 *out, u32 n);
void ps2_spu2_init(void);

#define AUDIO_RATE      48000
#define AUDIO_CHANNELS  2
#define AUDIO_CHUNK     512

static SDL_AudioStream *audio_stream;
/* 5.1 output ([audio] output = 1): the stereo mix goes through ps2_upmix and
 * the stream takes six float channels.  Only when the device itself has six or
 * more channels; it is looked at again every couple of seconds, as the default
 * device can change.  All of this is touched only on the audio thread, after
 * ps2_audio_start. */
static ps2_upmix *upmix;
static int out_channels = AUDIO_CHANNELS;  /* what the stream is given now */
static int dev_channels;                   /* the device's, when last looked at */
static u32 dev_check_in;                   /* frames until the next look */
static int surround_failed;                /* SDL refused the 5.1 format */
static u64 audio_bytes;
static int audio_started;
static FILE *wav_fp;
static u32 wav_bytes;

static void wav_open(void) {
    const char *path = getenv("PS2_AUDIO_WAV");
    u8 hdr[44];
    if (!path) return;
    wav_fp = fopen(path, "wb");
    if (!wav_fp) { ps2_log("audio: cannot open %s", path); return; }
    memset(hdr, 0, sizeof hdr);
    fwrite(hdr, 1, sizeof hdr, wav_fp);
    ps2_log("audio: tapping the mix to %s", path);
}

static void wav_put(const void *buf, int len) {
    if (!wav_fp) return;
    fwrite(buf, 1, (size_t)len, wav_fp);
    wav_bytes += (u32)len;
}

static void wav_close(void) {
    u8 h[44];
    u32 v;
    if (!wav_fp) return;
    memcpy(h, "RIFF", 4);   v = 36u + wav_bytes;      memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16;                 memcpy(h + 16, &v, 4);
    { u16 t = 1;            memcpy(h + 20, &t, 2);
      t = AUDIO_CHANNELS;   memcpy(h + 22, &t, 2); }
    v = AUDIO_RATE;         memcpy(h + 24, &v, 4);
    v = AUDIO_RATE * AUDIO_CHANNELS * 2u; memcpy(h + 28, &v, 4);
    { u16 t = AUDIO_CHANNELS * 2u; memcpy(h + 32, &t, 2);
      t = 16;               memcpy(h + 34, &t, 2); }
    memcpy(h + 36, "data", 4);            memcpy(h + 40, &wav_bytes, 4);
    fseek(wav_fp, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, wav_fp);
    fclose(wav_fp);
    wav_fp = NULL;
}

static int frame_bytes(int channels) {
    return channels == PS2_UPMIX_CHANNELS ? PS2_UPMIX_CHANNELS * (int)sizeof(float)
                                          : AUDIO_CHANNELS * (int)sizeof(s16);
}

static int want_surround(SDL_AudioStream *stream) {
    if (ps2_cfg.audio_output != 1 || !upmix) {
        surround_failed = 0;    /* turning the option off and on tries again */
        dev_check_in = 0;
        return 0;
    }
    if (surround_failed) return 0;
    if (dev_check_in == 0) {
        SDL_AudioSpec dev;
        int was = dev_channels;
        if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(stream), &dev, NULL))
            dev_channels = dev.channels;
        if (dev_channels != was)
            ps2_log("audio: the sound device has %d channels", dev_channels);
        dev_check_in = AUDIO_RATE * 2u;
    }
    return dev_channels >= PS2_UPMIX_CHANNELS;
}

/* Data already in the stream keeps its own format; SDL converts each part. */
static void set_out_channels(SDL_AudioStream *stream, int channels) {
    SDL_AudioSpec spec;
    spec.format = channels == PS2_UPMIX_CHANNELS ? SDL_AUDIO_F32 : SDL_AUDIO_S16LE;
    spec.channels = channels;
    spec.freq = AUDIO_RATE;
    if (!SDL_SetAudioStreamFormat(stream, &spec, NULL)) {
        ps2_log("audio: SDL_SetAudioStreamFormat(%d channels): %s", channels,
                SDL_GetError());
        if (channels == PS2_UPMIX_CHANNELS) surround_failed = 1;
        return;
    }
    if (channels == PS2_UPMIX_CHANNELS) ps2_upmix_reset(upmix);
    out_channels = channels;
    ps2_log("audio: %s", channels == PS2_UPMIX_CHANNELS
                         ? "5.1 output, upmixed from the stereo mix"
                         : "stereo output");
}

static void SDLCALL audio_cb(void *userdata, SDL_AudioStream *stream,
                             int additional_amount, int total_amount) {
    s16 buf[AUDIO_CHUNK * AUDIO_CHANNELS];
    static float wide[AUDIO_CHUNK * PS2_UPMIX_CHANNELS];   /* audio thread only */
    u32 need, done = 0;
    int ch;
    (void)userdata;
    (void)total_amount;
    if (additional_amount <= 0) return;
    /* the request is in bytes of the format the stream had until now */
    need = (u32)(additional_amount / frame_bytes(out_channels));
    ch = want_surround(stream) ? PS2_UPMIX_CHANNELS : AUDIO_CHANNELS;
    if (ch != out_channels) set_out_channels(stream, ch);
    while (done < need) {
        u32 frames = need - done;
        int bytes = 0;
        if (frames > AUDIO_CHUNK) frames = AUDIO_CHUNK;
        ps2_spu2_mix(buf, frames);
        bytes = (int)frames * (int)(AUDIO_CHANNELS * sizeof(s16));
        if (out_channels == PS2_UPMIX_CHANNELS) {
            ps2_upmix_run(upmix, buf, wide, frames);
            SDL_PutAudioStreamData(stream, wide, (int)frames * frame_bytes(out_channels));
        } else {
            SDL_PutAudioStreamData(stream, buf, bytes);
        }
        wav_put(buf, bytes);    /* the tap keeps the stereo mix */
        audio_bytes += (u64)bytes;
        done += frames;
    }
    dev_check_in = dev_check_in > need ? dev_check_in - need : 0;
}

void ps2_audio_start(void) {
    SDL_AudioSpec spec;
    if (audio_started) return;
    if (getenv("PS2_NO_AUDIO")) {
        ps2_log("audio: disabled by PS2_NO_AUDIO");
        return;
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        ps2_log("audio: SDL_InitSubSystem(AUDIO): %s", SDL_GetError());
        return;
    }
    ps2_spu2_init();
    upmix = ps2_upmix_create();
    out_channels = AUDIO_CHANNELS;
    dev_channels = 0;
    dev_check_in = 0;
    surround_failed = 0;
    spec.format = SDL_AUDIO_S16LE;
    spec.channels = AUDIO_CHANNELS;
    spec.freq = AUDIO_RATE;
    audio_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                             &spec, audio_cb, NULL);
    if (!audio_stream) {
        ps2_log("audio: SDL_OpenAudioDeviceStream: %s", SDL_GetError());
        ps2_upmix_destroy(upmix);
        upmix = NULL;
        return;
    }
    SDL_ResumeAudioStreamDevice(audio_stream);
    wav_open();
    audio_started = 1;
    ps2_log("audio: %u Hz %u-channel s16 device open, SPU2 mixer attached",
            AUDIO_RATE, AUDIO_CHANNELS);
}

int ps2_audio_running(void) { return audio_started; }
void ps2_audio_stop(void) {
    if (!audio_started) return;
    SDL_DestroyAudioStream(audio_stream);
    audio_stream = NULL;
    audio_started = 0;
    ps2_upmix_destroy(upmix);
    upmix = NULL;
    wav_close();
}

void ps2_audio_report(void) {
    if (!audio_started && !audio_bytes) return;
    ps2_log("audio: %llu bytes drained by the device (%.1f s at %u Hz)",
            (unsigned long long)audio_bytes,
            (double)audio_bytes / (double)(AUDIO_RATE * AUDIO_CHANNELS
                                           * (int)sizeof(s16)),
            AUDIO_RATE);
}

/* For the settings menu; read on another thread, so only a rough picture. */
const char *ps2_audio_output_status(void) {
    static char text[96];
    if (!audio_started) return "sound is off";
    if (out_channels == PS2_UPMIX_CHANNELS)
        return "5.1: upmixing the stereo mix";
    if (ps2_cfg.audio_output != 1) return "stereo";
    if (surround_failed) return "stereo: the sound device refused 5.1";
    if (!upmix) return "stereo: not enough memory for the upmix";
    if (dev_channels > 0 && dev_channels < PS2_UPMIX_CHANNELS) {
        SDL_snprintf(text, sizeof text,
                     "stereo: the sound device has %d channels, 5.1 needs 6", dev_channels);
        return text;
    }
    return "stereo: switching to 5.1";
}
