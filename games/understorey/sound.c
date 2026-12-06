/* sound.c - Understorey's procedural soundscape (compiled in with -DUNDERSTOREY_SOUND).
 * No samples: every sound below is built from engine/audio.c voices at run time.
 *   close & intimate : kiwi footfalls (low thump + leaf-litter crunch, the odd twig),
 *                      fern rustle when brushing through, beak pecks, sniffing
 *                      snuffles, a crunch + gulp when kai is found, kiwi calls
 *   backdrop         : canopy wind & leaf hiss following gusts and the dusk,
 *                      tui, korimako (bellbird), piwakawaka (fantail) by day,
 *                      ruru (morepork) as it gets dark - placed in 3D, re-perching,
 *                      every phrase freshly improvised so nothing loops.
 * snd_frame() runs on the game thread (cheap: detects events, posts them);
 * everything else runs on the audio thread. */
#include "audio.h"

enum { E_FOOT = 1, E_PECK, E_FOUND, E_CALL, E_DONE };
enum { C_SPEED, C_FERN, C_SNIFF, C_DUSK, C_KX, C_KY, C_KZ, C_STATE };

/* ---------------- audio thread ---------------- */
static float S_k[3];                                   /* kiwi position */
static mgs_voice *nv(float x, float y, float z) { mgs_voice *v = mgs_voice_new(); v->spatial = 1; v->x = x; v->y = y; v->z = z; return v; }

static void s_thump(float amp, float f, float d) {
    mgs_voice *v = nv(S_k[0], S_k[1], S_k[2]);
    v->src = MGS_OSC; v->f0 = f; v->f1 = f * 0.55f; v->dur = 0.11f; v->att = 0.004f; v->rel = 0.06f;
    v->decay = 18; v->h2 = 0.3f; v->amp = amp; v->delay = d; v->rev = 0.05f;
}
static void s_crunch(float amp, float dur, float dens, float lo, float hi, float d) {
    mgs_voice *v = nv(S_k[0] + mgs_arange(-.2f, .2f), S_k[1], S_k[2] + mgs_arange(-.2f, .2f));
    v->src = MGS_DUST; v->filt = MGS_F_BP; v->f0 = mgs_arange(lo, hi); v->f1 = v->f0 * mgs_arange(0.7f, 1.3f);
    v->q = mgs_arange(1.2f, 3); v->dens = dens; v->dur = dur; v->att = 0.004f; v->rel = dur * 0.5f;
    v->amp = amp; v->delay = d; v->rev = 0.08f;
}
static void s_breath(float amp, float f, float dur, float d) {
    mgs_voice *v = nv(S_k[0], S_k[1] + 0.3f, S_k[2]);
    v->src = MGS_NOISE; v->filt = MGS_F_BP; v->f0 = f; v->f1 = f * mgs_arange(0.8f, 1.15f); v->q = 1.6f;
    v->dur = dur; v->att = dur * 0.3f; v->rel = dur * 0.6f; v->amp = amp; v->delay = d; v->rev = 0.05f;
}
static void s_snuffle(float amp) {
    int n = 1 + (int)(mgs_arand() * 3); float d = 0;
    for (int i = 0; i < n; i++) {
        s_breath(amp * mgs_arange(0.6f, 1), mgs_arange(1300, 2600), mgs_arange(0.05f, 0.11f), d);
        d += mgs_arange(0.08f, 0.15f);
    }
}
static void s_whistle(float x, float y, float z, float f0, float f1, float dur, float amp, float nz, float h2, float d) {
    mgs_voice *v = nv(x, y, z);
    v->src = MGS_OSC; v->f0 = f0; v->f1 = f1; v->dur = dur; v->att = fminf(0.04f, dur * 0.3f); v->rel = fminf(0.08f, dur * 0.45f);
    v->nz = nz; v->h2 = h2; v->amp = amp; v->delay = d; v->rev = 0.35f;
    v->vibf = mgs_arange(5, 9); v->vibd = 0.006f;
}
static void s_kiwi_call(int male, float x, float y, float z, float amp) {
    int n = male ? 8 + (int)(mgs_arand() * 8) : 6 + (int)(mgs_arand() * 7);
    float d = 0, f = male ? mgs_arange(1700, 2000) : mgs_arange(800, 950);
    for (int i = 0; i < n; i++) {
        float a = amp * (i < 2 ? 0.6f + 0.2f * i : 1) * mgs_arange(0.85f, 1);
        if (male) {
            s_whistle(x, y, z, f, f * mgs_arange(1.55f, 1.7f), 0.42f, a, 0.06f, 0.15f, d);
            d += mgs_arange(0.55f, 0.65f);
        } else {
            mgs_voice *v = nv(x, y, z);
            v->src = MGS_OSC; v->f0 = f; v->f1 = f * 1.25f; v->dur = 0.38f; v->att = 0.03f; v->rel = 0.1f;
            v->nz = 0.65f; v->h2 = 0.5f; v->fmr = 1.5f; v->fmi = 1.2f; v->amp = a * 0.9f; v->delay = d; v->rev = 0.35f;
            d += mgs_arange(0.6f, 0.72f);
        }
        f *= mgs_arange(0.995f, 1.01f);
    }
}

/* birds */
enum { TUI, KORIMAKO, PIWA, RURU };
typedef struct { int sp; float x, y, z, next, perch; float motif[6]; int nm; } bird;
#define NB 7
static bird B[NB];
static float S_dusk, S_t, S_callt = 18, S_snift, S_rust, S_gust = 0.4f, S_gustw = 0.4f, S_gustt;

static void perch(bird *b) {
    float lx, ly, lz; mgs_audio_listener_pos(&lx, &ly, &lz);
    float a = mgs_arand() * 6.2832f, r = b->sp == RURU ? mgs_arange(22, 45) : mgs_arange(9, 38);
    b->x = lx + cosf(a) * r; b->z = lz + sinf(a) * r; b->y = ly + mgs_arange(5, 16);
    b->perch = mgs_arange(25, 70);
}
static void new_motif(bird *b) {
    b->nm = 3 + (int)(mgs_arand() * 4);
    float base = b->sp == KORIMAKO ? mgs_arange(1300, 2100) : mgs_arange(1000, 2600);
    static const float steps[] = { 1, 1.122f, 1.26f, 1.335f, 1.498f, 1.682f, 2 };
    for (int i = 0; i < b->nm; i++) b->motif[i] = base * steps[(int)(mgs_arand() * 7)];
}
static void bell(bird *b, float f, float dur, float amp, float d, float fmr) {
    mgs_voice *v = nv(b->x, b->y, b->z);
    v->src = MGS_OSC; v->f0 = f * 1.04f; v->f1 = f; v->curve = 0.25f; v->dur = dur; v->att = 0.006f; v->rel = dur * 0.5f;
    v->decay = 5; v->fmr = fmr; v->fmi = 1.6f; v->fmdecay = 14; v->h2 = 0.12f; v->amp = amp; v->delay = d; v->rev = 0.45f;
}
static void sing(bird *b) {
    float d = 0;
    switch (b->sp) {
    case TUI: {             /* bell notes, clicks, wheezes, gurgles - two voice boxes */
        int n = 3 + (int)(mgs_arand() * 7);
        for (int i = 0; i < n; i++) {
            float r = mgs_arand();
            if (r < 0.4f) {
                float f = mgs_arange(900, 3300);
                bell(b, f, mgs_arange(0.12f, 0.32f), 0.9f, d, mgs_arange(2.4f, 3.6f));
                if (mgs_arand() < 0.35f) bell(b, f * mgs_arange(1.2f, 1.6f), 0.15f, 0.5f, d + 0.02f, 2.76f);
                d += mgs_arange(0.12f, 0.3f);
            } else if (r < 0.6f) {   /* clicks */
                int k = 1 + (int)(mgs_arand() * 3);
                for (int j = 0; j < k; j++) {
                    mgs_voice *v = nv(b->x, b->y, b->z);
                    v->src = MGS_NOISE; v->filt = MGS_F_BP; v->f0 = v->f1 = mgs_arange(2500, 5000); v->q = 3;
                    v->dur = 0.012f; v->att = 0.002f; v->rel = 0.008f; v->amp = 1.4f; v->delay = d; v->rev = 0.4f;
                    d += mgs_arange(0.04f, 0.08f);
                }
            } else if (r < 0.78f) {  /* wheeze */
                mgs_voice *v = nv(b->x, b->y, b->z);
                v->src = MGS_NOISE; v->filt = MGS_F_BP; v->f0 = mgs_arange(4500, 6000); v->f1 = mgs_arange(6500, 8500); v->q = 5;
                v->dur = mgs_arange(0.18f, 0.4f); v->att = 0.04f; v->rel = 0.1f; v->amp = 0.9f; v->delay = d; v->rev = 0.4f;
                d += v->dur + 0.05f;
            } else {                 /* gurgle */
                mgs_voice *v = nv(b->x, b->y, b->z);
                v->src = MGS_OSC; v->f0 = mgs_arange(700, 1100); v->f1 = mgs_arange(1500, 2400); v->dur = mgs_arange(0.2f, 0.4f);
                v->att = 0.02f; v->rel = 0.08f; v->vibf = mgs_arange(22, 38); v->vibd = mgs_arange(0.1f, 0.2f);
                v->h2 = 0.3f; v->amp = 0.7f; v->delay = d; v->rev = 0.4f;
                d += v->dur + 0.04f;
            }
        }
        b->next = d + mgs_arange(3, 11);
        break;
    }
    case KORIMAKO: {        /* liquid chimes: the bird's own motif, freely varied */
        if (mgs_arand() < 0.15f) new_motif(b);
        for (int i = 0; i < b->nm; i++) {
            if (mgs_arand() < 0.12f) continue;
            float f = b->motif[i] * mgs_arange(0.985f, 1.015f);
            bell(b, f, mgs_arange(0.16f, 0.34f), 0.8f, d, 1.0f);
            d += mgs_arange(0.13f, 0.24f);
        }
        b->next = d + mgs_arange(4, 12);
        break;
    }
    case PIWA: {            /* rapid squeaky chirps, high and cheeky */
        int n = 4 + (int)(mgs_arand() * 9);
        for (int i = 0; i < n; i++) {
            float f = mgs_arange(5200, 7600);
            s_whistle(b->x, b->y, b->z, f, f * mgs_arange(0.6f, 0.8f), mgs_arange(0.03f, 0.06f), 0.55f, 0.1f, 0, d);
            d += mgs_arange(0.06f, 0.12f);
        }
        b->next = d + mgs_arange(2, 8);
        if (mgs_arand() < 0.3f) b->perch = 0;            /* fantails flit about */
        break;
    }
    case RURU: {            /* "more-pork", soft hoots */
        int n = 2 + (int)(mgs_arand() * 4);
        float f = mgs_arange(520, 600);
        for (int i = 0; i < n; i++) {
            s_whistle(b->x, b->y, b->z, f * 1.06f, f, 0.32f, 1.6f, 0.04f, 0.25f, d);
            s_whistle(b->x, b->y, b->z, f * 0.92f, f * 0.82f, 0.42f, 1.5f, 0.04f, 0.25f, d + 0.42f);
            d += mgs_arange(1.4f, 1.9f);
        }
        b->next = d + mgs_arange(6, 16);
        break;
    }
    }
}

static void snd_event(const mgs_aevent *e) {
    S_k[0] = e->x; S_k[1] = e->y; S_k[2] = e->z;
    float s = e->a;
    switch (e->type) {
    case E_FOOT: {
        float g = fminf(1, 0.35f + s / 3.0f);
        s_thump(0.55f * g * mgs_arange(0.75f, 1), mgs_arange(62, 85), 0);
        s_crunch(0.28f * g, mgs_arange(0.06f, 0.14f), mgs_arange(250, 700) * g, 1800, 4800, mgs_arange(0, 0.012f));
        if (mgs_arand() < 0.05f) {   /* a twig snaps */
            s_crunch(0.5f, 0.02f, 3000, 2500, 4000, 0.01f);
            s_crunch(0.35f, 0.03f, 2000, 1500, 3000, 0.03f);
        }
        break;
    }
    case E_PECK:
        s_thump(0.35f, mgs_arange(130, 160), 0);
        s_crunch(0.32f, 0.05f, 900, 2000, 3500, 0.003f);
        { mgs_voice *v = nv(S_k[0], S_k[1], S_k[2]);
          v->src = MGS_NOISE; v->filt = MGS_F_BP; v->f0 = v->f1 = 2200; v->q = 2.5f; v->dur = 0.014f; v->att = 0.002f; v->rel = 0.01f; v->amp = 0.4f; }
        break;
    case E_FOUND:
        s_crunch(0.4f, 0.22f, 1500, 2200, 3800, 0.02f);
        s_crunch(0.3f, 0.18f, 1100, 1200, 2200, 0.08f);
        { mgs_voice *v = nv(S_k[0], S_k[1] + 0.3f, S_k[2]);
          v->src = MGS_OSC; v->f0 = 320; v->f1 = 170; v->dur = 0.09f; v->att = 0.01f; v->rel = 0.05f; v->h2 = 0.4f; v->amp = 0.3f; v->delay = 0.3f; }
        s_breath(0.25f, 1800, 0.08f, 0.45f); s_breath(0.2f, 2100, 0.07f, 0.58f);
        break;
    case E_CALL: case E_DONE:
        s_kiwi_call(1, S_k[0], S_k[1] + 0.4f, S_k[2], e->type == E_DONE ? 0.5f : 0.4f);
        break;
    }
}

static void snd_tick(float dt) {
    S_t += dt;
    S_k[0] = mgs_audio_ctl(C_KX); S_k[1] = mgs_audio_ctl(C_KY); S_k[2] = mgs_audio_ctl(C_KZ);
    S_dusk = mgs_audio_ctl(C_DUSK);
    float speed = mgs_audio_ctl(C_SPEED), fern = mgs_audio_ctl(C_FERN), sniff = mgs_audio_ctl(C_SNIFF);
    /* fern rustle: a stream of filtered-noise grains, rate and level by speed x contact */
    float rl = fern * fminf(1, speed / 2.2f);
    S_rust -= dt * (rl * 28);
    if (rl > 0.03f && S_rust <= 0) {
        S_rust += 1;
        mgs_voice *v = nv(S_k[0] + mgs_arange(-.5f, .5f), S_k[1] + mgs_arange(.1f, .5f), S_k[2] + mgs_arange(-.5f, .5f));
        int crisp = mgs_arand() < 0.5f;
        v->src = crisp ? MGS_DUST : MGS_NOISE; v->dens = 2500; v->filt = MGS_F_BP;
        v->f0 = mgs_arange(2500, 5500); v->f1 = v->f0 * mgs_arange(0.75f, 1.25f); v->q = mgs_arange(0.8f, 2);
        v->dur = mgs_arange(0.05f, 0.16f); v->att = v->dur * 0.35f; v->rel = v->dur * 0.55f;
        v->amp = (crisp ? 0.16f : 0.11f) * (0.4f + 0.6f * rl) * mgs_arange(0.6f, 1); v->rev = 0.06f;
    }
    /* sniffing: kiwi forage by smell, faster near kai */
    S_snift -= dt;
    if (S_snift <= 0) {
        float rate = 0.12f + (speed < 1.2f ? 0.25f : 0.05f) + sniff * 1.6f;
        if (mgs_audio_ctl(C_STATE) < 0.5f) s_snuffle(0.22f + 0.2f * sniff);
        S_snift = mgs_arange(0.6f, 1.4f) / rate;
    }
    /* our kiwi calls now and then, and another answers from far off */
    S_callt -= dt;
    if (S_callt <= 0) {
        s_kiwi_call(1, S_k[0], S_k[1] + 0.4f, S_k[2], 0.38f);
        float a = mgs_arand() * 6.2832f;
        if (mgs_arand() < 0.75f) {
            float x = S_k[0] + cosf(a) * 45, z = S_k[2] + sinf(a) * 45;
            /* delayed reply: schedule by building it with a delay offset */
            int n = 6 + (int)(mgs_arand() * 6); float d = mgs_arange(7, 10), f = mgs_arange(800, 950);
            for (int i = 0; i < n; i++) {
                mgs_voice *v = nv(x, S_k[1] + 1, z);
                v->src = MGS_OSC; v->f0 = f; v->f1 = f * 1.25f; v->dur = 0.38f; v->att = 0.03f; v->rel = 0.1f;
                v->nz = 0.65f; v->h2 = 0.5f; v->fmr = 1.5f; v->fmi = 1.2f; v->amp = 1.6f; v->delay = d; v->rev = 0.5f;
                d += mgs_arange(0.6f, 0.72f);
            }
        }
        S_callt = mgs_arange(35, 70) * (1.2f - 0.5f * S_dusk);
    }
    /* birds: day chorus fades with the dusk, ruru take over */
    float day = fminf(1, fmaxf(0, (0.85f - S_dusk) / 0.5f)), night = fminf(1, fmaxf(0, (S_dusk - 0.4f) / 0.35f));
    float lx, ly, lz; mgs_audio_listener_pos(&lx, &ly, &lz);
    for (int i = 0; i < NB; i++) {
        bird *b = &B[i];
        if (!b->next && !b->perch) {               /* first time */
            b->sp = i < 2 ? TUI : i < 4 ? KORIMAKO : i < 6 ? PIWA : RURU;
            perch(b); new_motif(b); b->next = mgs_arange(0.5f, 8);
        }
        b->perch -= dt; b->next -= dt;
        float dx = b->x - lx, dz = b->z - lz;
        if (b->perch <= 0 || dx * dx + dz * dz > 60 * 60) perch(b);
        if (b->next <= 0) {
            float act = b->sp == RURU ? night : day;
            if (mgs_arand() < act * (b->sp == RURU ? 1 : 0.9f)) sing(b);
            else b->next = mgs_arange(2, 6);
        }
    }
    /* gusts for the wind bed */
    S_gustt -= dt;
    if (S_gustt <= 0) { S_gustw = mgs_arange(0.15f, 1); S_gustt = mgs_arange(2, 7); }
    S_gust += (S_gustw - S_gust) * fminf(1, dt * 0.35f);
}

/* canopy wind: low roar + leaf hiss, decorrelated L/R, louder in gusts, calmer at dusk */
static float W[2][6]; static uint32_t WR = 0x9E3779B9u;
static void snd_bed(float *l, float *r, int n) {
    float calm = 1 - 0.45f * S_dusk;
    float roar = 0.028f * (0.4f + 0.6f * S_gust) * calm, hiss = 0.022f * S_gust * S_gust * calm;
    float hc = 1 - expf(-6.2832f * (3500 - 900 * S_dusk) / MGS_SR), lc = 1 - expf(-6.2832f * 260 / MGS_SR);
    for (int i = 0; i < n; i++) {
        for (int c = 0; c < 2; c++) {
            WR ^= WR << 13; WR ^= WR >> 17; WR ^= WR << 5;
            float x = (float)(int32_t)WR * (1.0f / 2147483648.0f);
            float *w = W[c];
            w[0] += (x - w[0]) * lc; w[1] += (w[0] - w[1]) * lc;            /* roar: 2-pole LP */
            w[2] += (x - w[2]) * hc; w[3] += (w[2] - w[3]) * hc;            /* hiss: band, HP of the LP */
            w[4] = w[2] - w[3];
            /* slow per-channel flutter of the leaves */
            w[5] += ((x > 0.995f ? 1.0f : 0) - w[5]) * 0.0004f;
            float y = w[1] * 4 * roar + w[4] * hiss * (6 + 40 * w[5]);
            if (c) r[i] += y; else l[i] += y;
        }
    }
}

static const mgs_audio_cb SND_CB = { snd_tick, snd_event, snd_bed };

/* ---------------- game thread ---------------- */
static struct { int on, steps, nfound, probe_was, state_was; float rustle; } SG;
static void snd_start(int live) {
    SG.on = mgs_audio_init(live, &SND_CB, 0xA0D10u ^ G.seed);
    SG.steps = (int)floorf((G.step - 1.5707963f) / 3.1415927f);
}
static float fern_contact(void) {
    if (G.speed < 0.15f) return 0;
    float c = 0;
    for (int pass = 0; pass < 2; pass++) {
        const fern *a = pass ? XF : FERNS; int n = pass ? nxf : nfern;
        for (int i = 0; i < n; i++) {
            float dx = a[i].x - G.pos.x, dz = a[i].z - G.pos.z;
            if (fabsf(dx) > 2.5f || fabsf(dz) > 2.5f) continue;
            float r = a[i].kind == FN_TREE ? 1.1f : a[i].size * 0.75f + 0.25f, d2 = dx * dx + dz * dz;
            if (d2 < r * r) c += 1 - sqrtf(d2) / r;
        }
    }
    return c > 1 ? 1 : c;
}
static void snd_frame(void) {
    if (!SG.on) return;
    float kx = G.pos.x, ky = G.pos.y, kz = G.pos.z;
    mgs_audio_set_ctl(C_KX, kx); mgs_audio_set_ctl(C_KY, ky); mgs_audio_set_ctl(C_KZ, kz);
    mgs_audio_set_ctl(C_SPEED, G.speed); mgs_audio_set_ctl(C_SNIFF, G.sniff);
    mgs_audio_set_ctl(C_DUSK, G.dusk); mgs_audio_set_ctl(C_STATE, (float)G.state);
    SG.rustle += (fern_contact() - SG.rustle) * 0.25f;
    mgs_audio_set_ctl(C_FERN, SG.rustle);
    vec3 f = v3_norm(v3(G.look.x - G.cam.x, G.look.y - G.cam.y, G.look.z - G.cam.z));
    mgs_audio_listener(G.cam.x, G.cam.y, G.cam.z, f.x, f.y, f.z);
    /* footfalls: a foot plants when cos(step phase) turns negative, at step = pi/2 + k*pi */
    int st = (int)floorf((G.step - 1.5707963f) / 3.1415927f);
    if (st != SG.steps) { if (G.speed > 0.25f) mgs_audio_post(E_FOOT, G.speed, (float)(st & 1), kx, ky, kz); SG.steps = st; }
    int pw = G.probe < 0;
    if (pw && !SG.probe_was) {
        vec3 tip = v3(kx + sinf(G.yaw) * 0.9f, ky, kz + cosf(G.yaw) * 0.9f);
        mgs_audio_post(E_PECK, 1, 0, tip.x, tip.y, tip.z);
    }
    SG.probe_was = pw;
    if (G.nfound > SG.nfound) mgs_audio_post(E_FOUND, (float)G.nfound, 0, kx, ky, kz);
    SG.nfound = G.nfound;
    if (G.state == 1 && SG.state_was != 1) mgs_audio_post(E_DONE, 0, 0, kx, ky, kz);
    SG.state_was = G.state;
}
