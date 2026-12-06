/* audio.h - tiny procedural audio engine: a pool of synth voices (FM oscillator,
 * white noise or sparse "dust" crackle through a state-variable filter, with
 * click-free envelopes and pitch/filter glides), 3D placement (equal-power pan,
 * distance roll-off, air absorption), a light forest reverb with early
 * reflections, and a soft limiter. No sample data anywhere.
 *
 * Live: a dedicated thread (pinned to a spare core) renders 256-frame blocks
 * (48 kHz stereo S16) and writes them to the system's sound server
 * (libpulse-simple, i.e. PipeWire's pulse socket) or ALSA, both dlopen()ed at
 * run time so nothing extra is needed to build. No device -> silently mute.
 * Offline: mgs_audio_render() runs the identical synth synchronously (--wav).
 *
 * Threading: the game thread only calls mgs_audio_post / _listener / _ctl.
 * The tick/event/bed callbacks and mgs_voice_new run on the audio thread. */
#ifndef MGS_AUDIO_H
#define MGS_AUDIO_H
#include <stdint.h>

#define MGS_SR 48000
enum { MGS_OSC = 0, MGS_NOISE = 1, MGS_DUST = 2 };            /* voice source */
enum { MGS_F_NONE = 0, MGS_F_BP = 1, MGS_F_LP = 2, MGS_F_HP = 3 };

typedef struct {
    /* --- parameters (set after mgs_voice_new) --- */
    int src, filt, spatial;
    float delay;                /* seconds before it starts */
    float dur, att, rel;        /* total length; raised-cosine attack and release */
    float decay;                /* exponential decay per second during the body */
    float f0, f1, curve;        /* pitch (osc) or filter centre (noise): f0 -> f1, shape exponent */
    float fmr, fmi, fmdecay;    /* FM ratio, index, index decay per second */
    float vibf, vibd;           /* vibrato Hz, depth (fraction of pitch) */
    float h2, nz;               /* osc: 2nd harmonic mix, hoarseness (noise AM) */
    float q, dens;              /* filter Q; dust impulses per second */
    float amp, pan, rev;        /* gain, pan -1..1 (non-spatial), reverb send */
    float x, y, z;              /* world position (spatial) */
    /* --- state --- */
    int on; float env, t, ph, mph, s1, s2, lp, gl, gr, fc, g, k; uint32_t rng;
} mgs_voice;

typedef struct { int type; float a, b, x, y, z; } mgs_aevent;

typedef struct {
    void (*tick)(float dt);                         /* once per block, before voices */
    void (*event)(const mgs_aevent *e);             /* each posted game event */
    void (*bed)(float *l, float *r, int n);         /* continuous ambience (adds) */
} mgs_audio_cb;

int   mgs_audio_init(int live, const mgs_audio_cb *cb, uint32_t seed); /* live: 1 if a device opened */
void  mgs_audio_close(void);
void  mgs_audio_render(int16_t *out, int frames);  /* offline only */
void  mgs_audio_post(int type, float a, float b, float x, float y, float z);
void  mgs_audio_listener(float x, float y, float z, float fx, float fy, float fz);
void  mgs_audio_set_ctl(int i, float v);           /* 16 shared floats for the callbacks */
float mgs_audio_ctl(int i);
void  mgs_audio_toggle_mute(void);
const char *mgs_audio_device(void);
/* audio thread only */
mgs_voice *mgs_voice_new(void);                    /* never NULL (a dummy if full) */
float mgs_arand(void);                             /* 0..1 */
static inline float mgs_arange(float a, float b) { return a + (b - a) * mgs_arand(); }
void  mgs_audio_listener_pos(float *x, float *y, float *z);
#endif
