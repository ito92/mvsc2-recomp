/*
 * mvc2_mugen_audio.c -- the MUGEN characters' sounds (mvc2_mugen.c): their .snd's WAV files, converted once to 48 kHz
 * stereo 16-bit and mixed on an SDL audio device of their own, beside the game's (the toolkit's APU output).
 *
 * MUGEN's channels: a sound on a channel (0 and up) stops the one playing on it for the same character; -1 any free
 * voice. The common sounds (fight.snd: no WAV here) are left out: the game plays its own for the hits it makes.
 * Windows: not built yet (its audio is XAudio2, no SDL), the calls do nothing.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "mugen/mugen.h"

void mvc2_mugen_sound(const void *owner, const MugenSound *s, int channel, int volume);
void mvc2_mugen_sound_stop_all(void);

#ifdef _WIN32
void mvc2_mugen_sound(const void *owner, const MugenSound *s, int channel, int volume) { (void)owner; (void)s; (void)channel; (void)volume; }
void mvc2_mugen_sound_stop_all(void) { }
#else
#include <SDL.h>

#define RATE    48000
#define NVOICE  16
#define NCACHE  512

typedef struct { const MugenSound *src; int16_t *pcm; uint32_t frames; } Conv;   /* pcm: stereo frames */
typedef struct { const Conv *c; uint32_t pos; const void *owner; int channel; int gain; } Voice;   /* gain /256 */

static SDL_AudioDeviceID s_dev;
static int s_failed;
static Conv s_cache[NCACHE];
static int s_ncache;
static Voice s_v[NVOICE];

static void mix_add(int16_t *o, int n)
{
    int i, k;
    for (k = 0; k < NVOICE; k++) {
        Voice *v = &s_v[k];
        if (!v->c) continue;
        for (i = 0; i < n && v->pos < v->c->frames; i++, v->pos++) {
            int l = o[i * 2] + v->c->pcm[v->pos * 2] * v->gain / 256, r = o[i * 2 + 1] + v->c->pcm[v->pos * 2 + 1] * v->gain / 256;
            o[i * 2] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            o[i * 2 + 1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
        if (v->pos >= v->c->frames) v->c = NULL;
    }
}

#ifdef __ANDROID__
/* Android's SDL opens one audio device, the game's (the toolkit's push queue, apu_sdl2.c): the voices are mixed into
 * each period the game queues there (CMakeLists.txt links xa2_submit_samples through this: 48 kHz s16 stereo). */
static SDL_mutex *s_mx;
static int s_mx_ok;
static void lock_voices(void) { if (s_mx) SDL_LockMutex(s_mx); }
static void unlock_voices(void) { if (s_mx) SDL_UnlockMutex(s_mx); }
int __real_xa2_submit_samples(const int16_t *samples, int num_samples);
int __wrap_xa2_submit_samples(const int16_t *samples, int num_samples)
{
    static int16_t buf[4096 * 2];
    int k, any = 0;
    if (!s_mx_ok || num_samples <= 0 || num_samples > 4096) return __real_xa2_submit_samples(samples, num_samples);
    lock_voices();
    for (k = 0; k < NVOICE; k++) if (s_v[k].c) { any = 1; break; }
    if (any) { memcpy(buf, samples, (size_t)num_samples * 4); mix_add(buf, num_samples); }
    unlock_voices();
    return __real_xa2_submit_samples(any ? buf : samples, num_samples);
}
static int open_dev(void)
{
    if (!s_mx_ok) { s_mx = SDL_CreateMutex(); s_mx_ok = s_mx != NULL; }
    return s_mx_ok;
}
#else
static void lock_voices(void) { SDL_LockAudioDevice(s_dev); }
static void unlock_voices(void) { SDL_UnlockAudioDevice(s_dev); }
static void mix(void *u, Uint8 *out, int bytes)
{
    (void)u;
    memset(out, 0, (size_t)bytes);
    mix_add((int16_t *)out, bytes / 4);
}

static int open_dev(void)
{
    SDL_AudioSpec want, have;
    if (s_dev) return 1;
    if (s_failed) return 0;
    if (!SDL_WasInit(SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) { s_failed = 1; return 0; }
    memset(&want, 0, sizeof want);
    want.freq = RATE; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 512; want.callback = mix;
    s_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!s_dev) { fprintf(stderr, "[MUGEN] no sound device: %s\n", SDL_GetError()); s_failed = 1; return 0; }
    SDL_PauseAudioDevice(s_dev, 0);
    return 1;
}
#endif

static const Conv *convert(const MugenSound *s)
{
    int i;
    SDL_AudioSpec spec;
    Uint8 *buf = NULL;
    Uint32 len = 0;
    SDL_AudioCVT cvt;
    Conv *c;
    for (i = 0; i < s_ncache; i++) if (s_cache[i].src == s) return s_cache[i].pcm ? &s_cache[i] : NULL;
    if (s_ncache >= NCACHE) return NULL;
    c = &s_cache[s_ncache++];
    c->src = s; c->pcm = NULL; c->frames = 0;
    if (!SDL_LoadWAV_RW(SDL_RWFromConstMem(s->wav, (int)s->len), 1, &spec, &buf, &len)) {
        fprintf(stderr, "[MUGEN] sound %d,%d: %s\n", s->group, s->sample, SDL_GetError());
        return NULL;
    }
    if (SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 2, RATE) < 0) { SDL_FreeWAV(buf); return NULL; }
    cvt.len = (int)len;
    cvt.buf = (Uint8 *)malloc((size_t)len * (size_t)(cvt.len_mult > 0 ? cvt.len_mult : 1) + 16);
    if (!cvt.buf) { SDL_FreeWAV(buf); return NULL; }
    memcpy(cvt.buf, buf, len);
    SDL_FreeWAV(buf);
    if (cvt.needed && SDL_ConvertAudio(&cvt) < 0) { free(cvt.buf); return NULL; }
    c->pcm = (int16_t *)cvt.buf;
    c->frames = (uint32_t)(cvt.needed ? cvt.len_cvt : cvt.len) / 4u;
    if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] sound %d,%d: %d Hz %d ch -> %u frames\n", s->group, s->sample, spec.freq, spec.channels, c->frames);
    return c;
}

void mvc2_mugen_sound(const void *owner, const MugenSound *s, int channel, int volume)
{
    const Conv *c;
    int k, pick = -1, gain;
    if (!s || !s->wav || s->len < 44 || !open_dev()) return;
    if (!(c = convert(s))) return;
    {   /* well under full, to sit with the game's own sounds (MUGEN characters' are often normalised to full scale);
         * the sound's own percent; MVC2_MUGEN_VOLUME=<percent> scales them all */
        static int user = -1;
        if (user < 0) { const char *e = getenv("MVC2_MUGEN_VOLUME"); user = e && e[0] ? atoi(e) : 100; if (user < 0) user = 0; }
        gain = 28 * volume / 100 * user / 100;
    }
    if (gain < 0) gain = 0;
    if (gain > 400) gain = 400;
    lock_voices();
    if (channel >= 0)
        for (k = 0; k < NVOICE; k++) if (s_v[k].c && s_v[k].owner == owner && s_v[k].channel == channel) { pick = k; break; }
    if (pick < 0) for (k = 0; k < NVOICE; k++) if (!s_v[k].c) { pick = k; break; }
    if (pick < 0) {   /* all busy: the one nearest its end */
        uint32_t best = 0xFFFFFFFFu;
        for (k = 0; k < NVOICE; k++) { uint32_t left = s_v[k].c->frames - s_v[k].pos; if (left < best) { best = left; pick = k; } }
    }
    s_v[pick].c = c; s_v[pick].pos = 0; s_v[pick].owner = owner; s_v[pick].channel = channel; s_v[pick].gain = gain;
    unlock_voices();
}

void mvc2_mugen_sound_stop_all(void)
{
    int k;
#ifdef __ANDROID__
    if (!s_mx_ok) return;
#else
    if (!s_dev) return;
#endif
    lock_voices();
    for (k = 0; k < NVOICE; k++) s_v[k].c = NULL;
    unlock_voices();
}
#endif
