/* audio.c - see audio.h. Procedural synth voices, 3D mix, reverb, output thread. */
#include "audio.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <pthread.h>
#include <sched.h>
#include <dlfcn.h>
#include <unistd.h>
#include <time.h>

#define NV 96
#define BLK 256
#define QN 256
#define TAU 6.2831853f

static mgs_voice V[NV], DUMMY;
static mgs_audio_cb CB;
static uint32_t RNG = 1;
static volatile float CTL[16];
static volatile float LIS[6] = { 0, 1, 0, 0, 0, 1 };
static mgs_aevent Q[QN];
static unsigned qhead, qtail;                 /* producer: game, consumer: audio */
static int g_on, g_live;
static volatile int g_run, g_mute;
static float g_vol = 1, g_gain = 0, g_lim = 1;
static char g_dev[96] = "none";
static pthread_t g_th;

float mgs_arand(void) { RNG ^= RNG << 13; RNG ^= RNG >> 17; RNG ^= RNG << 5; return (RNG >> 8) * (1.0f / 16777216.0f); }
static inline float vr(mgs_voice *v) { v->rng ^= v->rng << 13; v->rng ^= v->rng >> 17; v->rng ^= v->rng << 5; return (float)(int32_t)v->rng * (1.0f / 2147483648.0f); }

void mgs_audio_set_ctl(int i, float v) { CTL[i & 15] = v; }
float mgs_audio_ctl(int i) { return CTL[i & 15]; }
void mgs_audio_toggle_mute(void) { g_mute = !g_mute; }
const char *mgs_audio_device(void) { return g_dev; }
void mgs_audio_listener(float x, float y, float z, float fx, float fy, float fz) {
    LIS[0] = x; LIS[1] = y; LIS[2] = z; LIS[3] = fx; LIS[4] = fy; LIS[5] = fz;
}
void mgs_audio_listener_pos(float *x, float *y, float *z) { *x = LIS[0]; *y = LIS[1]; *z = LIS[2]; }

void mgs_audio_post(int type, float a, float b, float x, float y, float z) {
    if (!g_on) return;
    unsigned h = qhead, t = __atomic_load_n(&qtail, __ATOMIC_ACQUIRE);
    if (h - t >= QN) return;                  /* full: drop */
    Q[h % QN] = (mgs_aevent){ type, a, b, x, y, z };
    __atomic_store_n(&qhead, h + 1, __ATOMIC_RELEASE);
}

mgs_voice *mgs_voice_new(void) {
    for (int i = 0; i < NV; i++) if (!V[i].on) {
        mgs_voice *v = &V[i];
        memset(v, 0, sizeof *v);
        v->on = 1; v->dur = 0.1f; v->att = 0.003f; v->rel = 0.02f; v->curve = 1;
        v->f0 = v->f1 = 1000; v->q = 1; v->amp = 0.5f; v->fmr = 1;
        v->rng = (uint32_t)(mgs_arand() * 4e9f) | 1; v->gl = -1;
        return v;
    }
    memset(&DUMMY, 0, sizeof DUMMY);
    return &DUMMY;
}

/* ---- reverb: early reflections + 4 damped combs + 2 allpasses per side ---- */
#define ERN 4096
static float ER[ERN]; static int erp;
static const int CL[4] = { 1694, 1759, 1622, 1547 };
static float CB0[1694], CB1[1759], CB2[1622], CB3[1547];
static float *CBUF[4] = { CB0, CB1, CB2, CB3 };
static int cpos[4]; static float cdamp[4];
static float AP[4][640]; static const int APL[4] = { 605, 480, 628, 503 }; static int apos[4];
static inline float allpass(int i, float x) {
    float b = AP[i][apos[i]], y = b - x;
    AP[i][apos[i]] = x + b * 0.5f;
    if (++apos[i] >= APL[i]) apos[i] = 0;
    return y;
}
static void reverb(float in, float *l, float *r) {
    ER[erp] = in;
#define TAP(ms) ER[(erp - (int)((ms) * 48) + ERN) & (ERN - 1)]
    float el = TAP(9) * 0.5f + TAP(23) * 0.34f + TAP(41) * 0.24f;
    float erv = TAP(13) * 0.45f + TAP(31) * 0.3f + TAP(53) * 0.2f;
    float pre = TAP(20);
    erp = (erp + 1) & (ERN - 1);
    float s[4];
    for (int i = 0; i < 4; i++) {
        float o = CBUF[i][cpos[i]];
        cdamp[i] = o * 0.65f + cdamp[i] * 0.35f;
        CBUF[i][cpos[i]] = pre * 0.5f + cdamp[i] * 0.74f;
        if (++cpos[i] >= CL[i]) cpos[i] = 0;
        s[i] = o;
    }
    float a = allpass(1, allpass(0, s[0] + s[1] + s[2] + s[3]));
    float b = allpass(3, allpass(2, s[0] - s[1] + s[2] - s[3]));
    *l += el * 0.5f + a * 0.22f;
    *r += erv * 0.5f + b * 0.22f;
}

/* ---- one voice into the block ---- */
static void voice_block(mgs_voice *v, float *L, float *R, float *RV, int n) {
    int s0 = 0;
    const float dt = 1.0f / MGS_SR;
    if (v->delay > 0) {
        if (v->delay >= n * dt) { v->delay -= n * dt; return; }
        s0 = (int)(v->delay * MGS_SR); v->delay = 0;
    }
    /* placement */
    float tgl, tgr, send = v->rev, air = 1;
    {
        float p = v->pan, g = 1;
        if (v->spatial) {
            float dx = v->x - LIS[0], dy = v->y - LIS[1], dz = v->z - LIS[2];
            float d = sqrtf(dx * dx + dy * dy + dz * dz) + 1e-3f;
            float fx = LIS[3], fz = LIS[5];
            float rl = sqrtf(fx * fx + fz * fz) + 1e-6f;
            p = (dx * -fz + dz * fx) / rl / d;            /* right = cross(fwd, up) */
            float front = (dx * fx + dz * fz) / rl / d;
            g = 1.6f / (d > 1.6f ? d : 1.6f) * (0.82f + 0.18f * (front + 1) * 0.5f);
            send *= 0.3f + 0.7f * fminf(d / 30.0f, 1);
            float fc = 17000.0f / (1 + d / 22.0f) * (front < 0 ? 0.75f : 1);
            air = 1 - expf(-TAU * fc / MGS_SR);
        }
        p = p < -1 ? -1 : p > 1 ? 1 : p;
        float a = (p + 1) * 0.785398f;
        tgl = cosf(a) * g * v->amp; tgr = sinf(a) * g * v->amp;
        send *= g * v->amp;
    }
    if (v->gl < 0) { v->gl = tgl; v->gr = tgr; v->lp = 0; }
    float dgl = (tgl - v->gl) / n, dgr = (tgr - v->gr) / n;
    float env = v->env, denv = 0, f = v->f0, idx = 0;
    for (int i = s0; i < n; i++) {
        if (((i - s0) & 15) == 0) {                     /* control rate: every 16 samples */
            float t1 = v->t + 16 * dt, e1;
            if (t1 >= v->dur) e1 = 0;
            else {
                e1 = t1 < v->att ? 0.5f - 0.5f * cosf(3.14159265f * t1 / v->att) : 1;
                if (v->decay > 0 && t1 > v->att) e1 *= expf(-v->decay * (t1 - v->att));
                float rs = v->dur - v->rel;
                if (t1 > rs) e1 *= 0.5f + 0.5f * cosf(3.14159265f * (t1 - rs) / v->rel);
            }
            denv = (e1 - env) / 16;
            float u = v->t / v->dur; u = u > 1 ? 1 : u;
            float sh = v->curve == 1 ? u : powf(u, v->curve);
            f = v->f0 * powf(v->f1 / v->f0, sh);
            if (v->vibd > 0) f *= 1 + v->vibd * sinf(TAU * v->vibf * v->t);
            idx = v->fmi * (v->fmdecay > 0 ? expf(-v->fmdecay * v->t) : 1);
            if (v->src != MGS_OSC && v->filt) {
                float fc = f < 20 ? 20 : f > 0.45f * MGS_SR ? 0.45f * MGS_SR : f;
                v->g = tanf(3.14159265f * fc / MGS_SR); v->k = 1.0f / (v->q > 0.2f ? v->q : 0.2f);
            }
        }
        float y;
        if (v->src == MGS_OSC) {
            float ph = v->ph;
            if (idx > 0) { ph += idx * sinf(TAU * v->mph) * 0.159155f; v->mph += f * v->fmr * dt; v->mph -= (int)v->mph; }
            y = sinf(TAU * ph);
            if (v->h2 > 0) y = (y + v->h2 * sinf(2 * TAU * ph)) / (1 + v->h2);
            if (v->nz > 0) y *= 1 - v->nz + v->nz * 1.6f * vr(v);
            v->ph += f * dt; v->ph -= (int)v->ph;
        } else {
            float x;
            if (v->src == MGS_NOISE) x = vr(v);
            else {
                float r = vr(v);
                x = (fabsf(r) < v->dens * dt) ? (r > 0 ? 1.0f : -1.0f) * (0.35f + 0.65f * fabsf(vr(v))) * 4 : 0;
            }
            if (v->filt) {
                float a1 = 1 / (1 + v->g * (v->g + v->k)), a2 = v->g * a1;
                float v3 = x - v->s2, v1 = a1 * v->s1 + a2 * v3, v2 = v->s2 + v->g * v1;
                v->s1 = 2 * v1 - v->s1; v->s2 = 2 * v2 - v->s2;
                y = v->filt == MGS_F_BP ? v1 * v->k : v->filt == MGS_F_LP ? v2 : x - v->k * v1 - v2;
            } else y = x;
        }
        y *= env; env += denv;
        if (v->spatial) { v->lp += (y - v->lp) * air; y = v->lp; }
        L[i] += y * v->gl; R[i] += y * v->gr; RV[i] += y * send;
        v->gl += dgl; v->gr += dgr;
        v->t += dt;
        if (v->t >= v->dur) { v->on = 0; return; }
    }
    v->env = env; v->gl = tgl; v->gr = tgr;
}

static float dcx[2], dcy[2];
static void render_block(int16_t *out, int n) {
    float L[BLK], R[BLK], RV[BLK];
    memset(L, 0, sizeof L); memset(R, 0, sizeof R); memset(RV, 0, sizeof RV);
    unsigned h = __atomic_load_n(&qhead, __ATOMIC_ACQUIRE);
    while (qtail != h) { if (CB.event) CB.event(&Q[qtail % QN]); __atomic_store_n(&qtail, qtail + 1, __ATOMIC_RELEASE); }
    if (CB.tick) CB.tick((float)n / MGS_SR);
    if (CB.bed) CB.bed(L, R, n);
    for (int i = 0; i < NV; i++) if (V[i].on) voice_block(&V[i], L, R, RV, n);
    float tv = g_mute ? 0 : g_vol;
    for (int i = 0; i < n; i++) {
        reverb(RV[i], &L[i], &R[i]);
        g_gain += (tv - g_gain) * 0.0006f;
        float x[2] = { L[i] * g_gain * 1.8f, R[i] * g_gain * 1.8f };   /* mix headroom -> program level */
        float pk = fmaxf(fabsf(x[0]), fabsf(x[1]));
        float want = pk > 0.85f ? 0.85f / pk : 1;
        g_lim += (want - g_lim) * (want < g_lim ? 0.3f : 0.00012f);
        for (int c = 0; c < 2; c++) {
            float y = x[c] * g_lim;
            float d = y - dcx[c] + 0.9995f * dcy[c]; dcx[c] = y; dcy[c] = d; y = d;
            float a = fabsf(y);
            if (a > 0.8f) y = (y > 0 ? 1 : -1) * (0.8f + 0.19f * tanhf((a - 0.8f) / 0.19f));
            out[i * 2 + c] = (int16_t)lrintf(y * 32767.0f);
        }
    }
}

void mgs_audio_render(int16_t *out, int frames) {
    while (frames > 0) { int n = frames > BLK ? BLK : frames; render_block(out, n); out += n * 2; frames -= n; }
}

/* ---- output backends, loaded at run time ---- */
typedef struct { int format; uint32_t rate; uint8_t channels; } pa_ss;
typedef struct { uint32_t maxlength, tlength, prebuf, minreq, fragsize; } pa_ba;
static void *(*pa_new)(const char *, const char *, int, const char *, const char *, const pa_ss *, const void *, const pa_ba *, int *);
static int (*pa_write)(void *, const void *, size_t, int *);
static void (*pa_free)(void *);
static int (*al_open)(void **, const char *, int, int);
static int (*al_params)(void *, int, int, unsigned, unsigned, int, unsigned);
static long (*al_writei)(void *, const void *, unsigned long);
static int (*al_recover)(void *, int, int);
static int (*al_close)(void *);
static void *g_pa, *g_al;

static int open_out(void) {
    char rt[64];
    if (!getenv("XDG_RUNTIME_DIR")) { snprintf(rt, sizeof rt, "/run/user/%u", (unsigned)getuid()); setenv("XDG_RUNTIME_DIR", rt, 0); }
    const char *want = getenv("MGS_AUDIO_DEV");
    void *lib = (want && strncmp(want, "pulse", 5)) ? 0 : dlopen("libpulse-simple.so.0", RTLD_NOW | RTLD_LOCAL);
    if (lib) {
        pa_new = dlsym(lib, "pa_simple_new"); pa_write = dlsym(lib, "pa_simple_write"); pa_free = dlsym(lib, "pa_simple_free");
        if (pa_new && pa_write && pa_free) {
            pa_ss ss = { 3 /* S16LE */, MGS_SR, 2 };
            pa_ba ba = { (uint32_t)-1, 1920 * 4, (uint32_t)-1, BLK * 4, (uint32_t)-1 };   /* ~40 ms target */
            int err = 0;
            g_pa = pa_new(0, "Understorey", 1, 0, "game", &ss, 0, &ba, &err);
            if (g_pa) { snprintf(g_dev, sizeof g_dev, "pulse/PipeWire default sink"); return 1; }
        }
    }
    lib = dlopen("libasound.so.2", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return 0;
    al_open = dlsym(lib, "snd_pcm_open"); al_params = dlsym(lib, "snd_pcm_set_params");
    al_writei = dlsym(lib, "snd_pcm_writei"); al_recover = dlsym(lib, "snd_pcm_recover"); al_close = dlsym(lib, "snd_pcm_close");
    if (!al_open || !al_params || !al_writei || !al_recover || !al_close) return 0;
    const char *names[] = { want, "hdmi:CARD=vc4hdmi0,DEV=0", "hdmi:CARD=vc4hdmi1,DEV=0", "default" };
    for (int i = 0; i < 4; i++) {
        if (!names[i] || !strncmp(names[i], "pulse", 5)) continue;
        if (al_open(&g_al, names[i], 0, 0) < 0) { g_al = 0; continue; }
        if (al_params(g_al, 2 /* S16_LE */, 3 /* RW interleaved */, 2, MGS_SR, 1, 30000) < 0) { al_close(g_al); g_al = 0; continue; }
        snprintf(g_dev, sizeof g_dev, "alsa:%s", names[i]);
        return 1;
    }
    return 0;
}

static void *audio_thread(void *arg) {
    (void)arg;
    if (!open_out()) { printf("audio: no output device, running mute\n"); return 0; }
    printf("audio: %s, 48 kHz stereo, %d-frame blocks\n", g_dev, BLK);
    int16_t buf[BLK * 2];
    int fails = 0;
    while (g_run) {
        render_block(buf, BLK);
        int ok;
        if (g_pa) { int e; ok = pa_write(g_pa, buf, sizeof buf, &e) >= 0; }
        else { long r = al_writei(g_al, buf, BLK); if (r < 0) r = al_recover(g_al, (int)r, 1); ok = r >= 0; }
        if (!ok && ++fails > 50) { printf("audio: output failed, running mute\n"); break; }
        if (ok) fails = 0;
    }
    if (g_pa) pa_free(g_pa);
    if (g_al) al_close(g_al);
    g_pa = g_al = 0;
    return 0;
}

int mgs_audio_init(int live, const mgs_audio_cb *cb, uint32_t seed) {
    CB = *cb; RNG = seed ? seed : 1;
    const char *e = getenv("MGS_VOLUME");
    if (!e) e = getenv("UNDERSTOREY_VOLUME");
    if (e) g_vol = (float)atof(e);
    g_vol = g_vol < 0 ? 0 : g_vol > 4 ? 4 : g_vol;
    e = getenv("MGS_MUTE"); if (!e) e = getenv("UNDERSTOREY_MUTE");
    if (e && atoi(e)) g_mute = 1;
    g_on = 1; g_live = live;
    if (!live) { g_gain = g_mute ? 0 : g_vol; return 1; }
    pthread_attr_t at; pthread_attr_init(&at);
    long nc = sysconf(_SC_NPROCESSORS_ONLN);
    if (nc >= 2) { cpu_set_t cs; CPU_ZERO(&cs); CPU_SET((int)nc - 1, &cs); pthread_attr_setaffinity_np(&at, sizeof cs, &cs); }
    g_run = 1;
    if (pthread_create(&g_th, &at, audio_thread, 0)) { g_run = 0; g_on = 0; return 0; }
    struct sched_param sp = { .sched_priority = 10 };
    pthread_setschedparam(g_th, SCHED_FIFO, &sp);      /* best effort */
    return 1;
}

void mgs_audio_close(void) {
    if (g_live && g_run) { g_run = 0; pthread_join(g_th, 0); }
    g_on = 0;
}
