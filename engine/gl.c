/* gl.c - GBM/EGL/DRM setup and page flipping for GPU-rendered Modern Game Studio games. */
#include "gl.h"
#include <GLES2/gl2ext.h>
#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <linux/kd.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static int g_tty = -1;
static double ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec * 1e-6; }


int mgs_env_int(const char *name, int def) { const char *e = getenv(name); return e && *e ? atoi(e) : def; }
static int g_defw, g_defh;
void mgs_gl_set_default_res(int w, int h) { g_defw = w; g_defh = h; }
int mgs_gl_env_res(int *w, int *h) {
    const char *e = getenv("MGS_RES"); int a = 0, b = 0;
    if (e && sscanf(e, "%dx%d", &a, &b) == 2 && a >= 160 && b >= 90 && a <= 4096 && b <= 4096) { *w = a & ~1; *h = b; return 1; }
    if (g_defw <= 0 || g_defh <= 0) return 0;
    a = g_defw; b = g_defh;
    *w = a & ~1; *h = b;
    return 1;
}

static int pick_output(mgs_gl *g) {
    drmModeRes *res = drmModeGetResources(g->fd);
    if (!res) return -1;
    drmModeConnector *c = 0;
    for (int i = 0; i < res->count_connectors && !c; i++) {
        drmModeConnector *k = drmModeGetConnector(g->fd, res->connectors[i]);
        if (k && k->connection == DRM_MODE_CONNECTED && k->count_modes > 0) c = k;
        else if (k) drmModeFreeConnector(k);
    }
    if (!c) { drmModeFreeResources(res); return -1; }
    /* keep the current mode if the console already has one, else the preferred mode */
    drmModeModeInfo *m = 0;
    drmModeEncoder *e = c->encoder_id ? drmModeGetEncoder(g->fd, c->encoder_id) : 0;
    uint32_t crtc = 0;
    if (e && e->crtc_id) {
        crtc = e->crtc_id;
        drmModeCrtc *cr = drmModeGetCrtc(g->fd, crtc);
        if (cr && cr->mode_valid)
            for (int i = 0; i < c->count_modes; i++)
                if (!memcmp(&c->modes[i], &cr->mode, sizeof cr->mode)) { m = &c->modes[i]; break; }
        if (cr) drmModeFreeCrtc(cr);
    }
    if (!m) for (int i = 0; i < c->count_modes; i++) if (c->modes[i].type & DRM_MODE_TYPE_PREFERRED) { m = &c->modes[i]; break; }
    if (!m) m = &c->modes[0];
    if (!crtc) {
        for (int k = 0; k < c->count_encoders && !crtc; k++) {
            drmModeEncoder *en = drmModeGetEncoder(g->fd, c->encoders[k]);
            if (!en) continue;
            for (int j = 0; j < res->count_crtcs; j++) if (en->possible_crtcs & (1u << j)) { crtc = res->crtcs[j]; break; }
            drmModeFreeEncoder(en);
        }
    }
    if (e) drmModeFreeEncoder(e);
    g->mode = malloc(sizeof *m); memcpy(g->mode, m, sizeof *m);
    g->conn = c->connector_id; g->crtc = crtc;
    g->w = m->hdisplay; g->h = m->vdisplay; g->vrefresh = m->vrefresh;
    drmModeFreeConnector(c); drmModeFreeResources(res);
    return crtc ? 0 : -1;
}

static uint32_t prop_id(int fd, uint32_t obj, uint32_t type, const char *name, uint32_t *enum_val, const char *enum_name) {
    drmModeObjectProperties *ps = drmModeObjectGetProperties(fd, obj, type);
    uint32_t id = 0;
    for (uint32_t i = 0; ps && i < ps->count_props && !id; i++) {
        drmModePropertyRes *p = drmModeGetProperty(fd, ps->props[i]);
        if (p && !strcmp(p->name, name)) {
            id = p->prop_id;
            if (enum_val) for (int k = 0; k < p->count_enums; k++) if (!strcmp(p->enums[k].name, enum_name)) *enum_val = (uint32_t)p->enums[k].value + 1;
            if (!strcmp(name, "type")) id = (uint32_t)ps->prop_values[i] + 1;     /* caller wants the value */
        }
        if (p) drmModeFreeProperty(p);
    }
    if (ps) drmModeFreeObjectProperties(ps);
    return id;
}

/* find the CRTC's primary plane and its properties so frames can be shown scaled up by the display hardware */
static void setup_plane(mgs_gl *g, int want_h) {
    int rw = 0, rh = 0, env = mgs_gl_env_res(&rw, &rh);
    g->scale = 1; g->mw = g->w; g->mh = g->h;
    if (env && rw >= g->mw && rh >= g->mh) return;                /* MGS_RES at (or above) the display mode: native, no scaling */
    if (!env && (want_h <= 0 || g->h / want_h < 2)) return;
    if (drmSetClientCap(g->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) || drmSetClientCap(g->fd, DRM_CLIENT_CAP_ATOMIC, 1)) return;
    drmModeRes *res = drmModeGetResources(g->fd);
    int ci = -1;
    for (int i = 0; res && i < res->count_crtcs; i++) if (res->crtcs[i] == g->crtc) ci = i;
    if (res) drmModeFreeResources(res);
    drmModePlaneRes *pr = drmModeGetPlaneResources(g->fd);
    for (uint32_t i = 0; pr && i < pr->count_planes && !g->plane && ci >= 0; i++) {
        drmModePlane *pl = drmModeGetPlane(g->fd, pr->planes[i]);
        if (pl && (pl->possible_crtcs & (1u << ci)) && prop_id(g->fd, pl->plane_id, DRM_MODE_OBJECT_PLANE, "type", 0, 0) == DRM_PLANE_TYPE_PRIMARY + 1)
            g->plane = pl->plane_id;
        if (pl) drmModeFreePlane(pl);
    }
    if (pr) drmModeFreePlaneResources(pr);
    if (!g->plane) return;
    static const char *nm[11] = { "FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H" };
    for (int i = 0; i < 10; i++) if (!(g->pid[i] = prop_id(g->fd, g->plane, DRM_MODE_OBJECT_PLANE, nm[i], 0, 0))) { g->plane = 0; return; }
    if (env) {          /* any size: surface WxH, fitted into the mode by the plane scaler (nearest when the ratio is whole, else the default filter) */
        double f = (double)g->mw / rw, fy = (double)g->mh / rh; if (fy < f) f = fy;
        int whole = f == (int)f && rw * (int)f <= g->mw && rh * (int)f <= g->mh;
        const char *flt = getenv("MGS_FILTER");
        int nearest = flt ? !strcmp(flt, "nearest") : whole;
        g->filt_prop = prop_id(g->fd, g->plane, DRM_MODE_OBJECT_PLANE, "SCALING_FILTER", &g->filt_val, nearest ? "Nearest Neighbor" : "Default");
        g->w = rw; g->h = rh; g->scale = (int)f ? (int)f : 1;
        g->dw = (int)(rw * f + 0.5) & ~1; g->dh = (int)(rh * f + 0.5);
        if (g->dw > g->mw) g->dw = g->mw;
        if (g->dh > g->mh) g->dh = g->mh;
        return;
    }
    g->filt_prop = prop_id(g->fd, g->plane, DRM_MODE_OBJECT_PLANE, "SCALING_FILTER", &g->filt_val, "Nearest Neighbor");
    g->scale = g->h / want_h;
    g->w = (g->mw / g->scale) & ~1; g->h = g->mh / g->scale;
}

static int plane_commit(mgs_gl *g, uint32_t fb) {
    drmModeAtomicReq *q = drmModeAtomicAlloc();
    int dw = g->dw ? g->dw : g->w * g->scale, dh = g->dh ? g->dh : g->h * g->scale;
    uint64_t v[10] = { fb, g->crtc, 0, 0, (uint64_t)g->w << 16, (uint64_t)g->h << 16, (uint64_t)((g->mw - dw) / 2), (uint64_t)((g->mh - dh) / 2), (uint64_t)dw, (uint64_t)dh };
    for (int i = 0; i < 10; i++) drmModeAtomicAddProperty(q, g->plane, g->pid[i], v[i]);
    if (g->first && g->filt_prop && g->filt_val) drmModeAtomicAddProperty(q, g->plane, g->filt_prop, g->filt_val - 1);
    int r = drmModeAtomicCommit(g->fd, q, DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_ATOMIC_NONBLOCK, &g->flip_pending);
    drmModeAtomicFree(q);
    return r;
}

static int egl_init(mgs_gl *g) {
    PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    g->dpy = gpd ? gpd(EGL_PLATFORM_GBM_KHR, g->gbm, 0) : eglGetDisplay((EGLNativeDisplayType)g->gbm);
    EGLint ma, mi;
    if (!g->dpy || !eglInitialize(g->dpy, &ma, &mi)) { fprintf(stderr, "gl: eglInitialize failed\n"); return -1; }
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLint ca[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 1, EGL_NONE };
    g->ctx = eglCreateContext(g->dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
    if (!g->ctx || !eglMakeCurrent(g->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, g->ctx)) { fprintf(stderr, "gl: no GLES 3.1 context\n"); return -1; }
    if (!g->headless) {     /* five scanout buffers wrapped as GL renderbuffers */
        PFNEGLCREATEIMAGEKHRPROC mk = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
        PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC rs = (PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC)eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
        if (!mk || !rs) { fprintf(stderr, "gl: no EGLImage support\n"); return -1; }
        glGenRenderbuffers(5, g->rb); glGenFramebuffers(5, g->fbo);
        for (int i = 0; i < 5; i++) {
            g->bo[i] = gbm_bo_create(g->gbm, g->w, g->h, GBM_FORMAT_XRGB8888, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
            EGLImageKHR im = g->bo[i] ? mk(g->dpy, EGL_NO_CONTEXT, EGL_NATIVE_PIXMAP_KHR, (EGLClientBuffer)g->bo[i], 0) : EGL_NO_IMAGE_KHR;
            if (im == EGL_NO_IMAGE_KHR) { fprintf(stderr, "gl: scanout buffer %d failed\n", i); return -1; }
            glBindRenderbuffer(GL_RENDERBUFFER, g->rb[i]); rs(GL_RENDERBUFFER, im);
            glBindFramebuffer(GL_FRAMEBUFFER, g->fbo[i]);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g->rb[i]);
            uint32_t h[4] = { gbm_bo_get_handle(g->bo[i]).u32 }, p[4] = { gbm_bo_get_stride(g->bo[i]) }, o[4] = { 0 };
            if (drmModeAddFB2(g->fd, g->w, g->h, GBM_FORMAT_XRGB8888, h, p, o, &g->fb[i], 0)) { fprintf(stderr, "gl: AddFB2: %s\n", strerror(errno)); return -1; }
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    printf("gl: %s, %s%s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION), g->headless ? " (headless)" : "");
    return 0;
}

int mgs_gl_open(mgs_gl *g, int headless, int want_h) {
    memset(g, 0, sizeof *g);
    g->headless = headless; g->fd = g->tty_fd = -1; g->first = 1;
    if (headless) {
        g->fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
        if (g->fd < 0) { perror("gl: renderD128"); return -1; }
    } else {
        for (int i = 0; i < 4 && g->fd < 0; i++) {
            char p[32]; snprintf(p, sizeof p, "/dev/dri/card%d", i);
            int fd = open(p, O_RDWR | O_CLOEXEC);
            if (fd < 0) continue;
            g->fd = fd;
            if (pick_output(g)) { close(fd); g->fd = -1; free(g->mode); g->mode = 0; }
            else printf("gl: %s %dx%d@%dHz\n", p, g->w, g->h, g->vrefresh);
        }
        if (g->fd < 0) { fprintf(stderr, "gl: no DRM card with a connected output\n"); return -1; }
        g->saved = drmModeGetCrtc(g->fd, g->crtc);
        setup_plane(g, want_h);
        if (g->dw) printf("gl: %dx%d surface, scaled to %dx%d by the display's plane scaler (%s filter)\n", g->w, g->h, g->dw, g->dh, g->filt_val ? "chosen" : "default");
        else if (g->scale > 1) printf("gl: %dx%d surface, x%d by the display's plane scaler%s\n", g->w, g->h, g->scale, g->filt_val ? " (nearest)" : "");
    }
    g->gbm = gbm_create_device(g->fd);
    if (!g->gbm) { fprintf(stderr, "gl: gbm_create_device failed\n"); return -1; }
    if (egl_init(g)) return -1;
    if (!headless) {
        int t = open("/dev/tty", O_RDWR | O_CLOEXEC);
        long mode;
        if (t >= 0 && ioctl(t, KDGETMODE, &mode) == 0) { ioctl(t, KDSETMODE, KD_GRAPHICS); g->tty_fd = g_tty = t; }
        else if (t >= 0) close(t);
    }
    return 0;
}

static unsigned g_seq0, g_seq1, g_nflip, g_busy, g_fail;
static void on_flip(int fd, unsigned seq, unsigned s, unsigned us, void *data) { (void)fd; (void)s; (void)us; if (!g_nflip++) g_seq0 = seq; g_seq1 = seq; *(int *)data = 0; }
static void frame_report(void);
void mgs_gl_flipstats(void) {
    frame_report(); if (g_nflip > 1) printf("gl: %u flips over %u vblanks (%u busy retries, %u dropped)\n", g_nflip - 1, g_seq1 - g_seq0, g_busy, g_fail); }

static void wait_flip(mgs_gl *g) {
    drmEventContext ev; memset(&ev, 0, sizeof ev);
    ev.version = 2; ev.page_flip_handler = on_flip;
    double t0 = ms_now();
    while (g->flip_pending) {
        struct pollfd p = { g->fd, POLLIN, 0 };
        if (poll(&p, 1, 100) <= 0) { if (errno == EINTR) continue; g->flip_pending = 0; break; }
        drmHandleEvent(g->fd, &ev);
    }
    g->wait_ms += ms_now() - t0;
}

GLuint mgs_gl_target(mgs_gl *g) { return g->headless ? 0 : g->fbo[g->idx]; }

static int present_fb(mgs_gl *g, int i) {
    uint32_t fb = g->fb[i];
    int r;
    if (g->plane) {     /* the previous commit can still be retiring just after its flip event: retry briefly */
        for (int k = 0; (r = plane_commit(g, fb)) && errno == EBUSY && k < 40; k++) { g_busy++; usleep(250); }
    }
    else if (g->first) r = drmModeSetCrtc(g->fd, g->crtc, fb, 0, 0, &g->conn, 1, (drmModeModeInfo *)g->mode);
    else r = drmModePageFlip(g->fd, g->crtc, fb, DRM_MODE_PAGE_FLIP_EVENT, &g->flip_pending);
    if (r) { g_fail++; if (g->first) fprintf(stderr, "gl: present failed: %s\n", strerror(errno)); }
    else if (g->plane || !g->first) g->flip_pending = 1;
    g->first = 0;
    return r;
}

/* Frames queue up to four deep (on screen, flipping, two submitted) so the GPU always has the next frame
   queued and never idles waiting for vblank; the CPU only blocks when two frames are already waiting. */
void mgs_gl_swap(mgs_gl *g) {
    glFlush();
    if (g->headless) return;
    if (g->flip_pending) {              /* reap a completed flip without blocking */
        drmEventContext ev; memset(&ev, 0, sizeof ev);
        ev.version = 2; ev.page_flip_handler = on_flip;
        struct pollfd p = { g->fd, POLLIN, 0 };
        if (poll(&p, 1, 0) > 0) drmHandleEvent(g->fd, &ev);
    }
    g->ready[g->nready++] = g->idx;
    if (g->nready == 3 || !g->flip_pending) {   /* queue full (block for the flip) or the display is free */
        wait_flip(g);
        present_fb(g, g->ready[0]);
        g->ready[0] = g->ready[1]; g->ready[1] = g->ready[2]; g->nready--;
    }
    g->idx = (g->idx + 1) % 5;
}

void mgs_gl_close(mgs_gl *g) {
    if (!g->headless && g->fd >= 0) {
        wait_flip(g);
        drmModeCrtc *s = g->saved;
        if (g->filt_prop) drmModeObjectSetProperty(g->fd, g->plane, DRM_MODE_OBJECT_PLANE, g->filt_prop, 0);   /* filter back to default */
        if (s && s->mode_valid) drmModeSetCrtc(g->fd, s->crtc_id, s->buffer_id, s->x, s->y, &g->conn, 1, &s->mode);
        if (s) drmModeFreeCrtc(s);
    }
    if (g->dpy) {
        eglMakeCurrent(g->dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (g->ctx) eglDestroyContext(g->dpy, g->ctx);
        eglTerminate(g->dpy);
    }
    for (int i = 0; i < 5; i++) { if (g->fb[i]) drmModeRmFB(g->fd, g->fb[i]); if (g->bo[i]) gbm_bo_destroy(g->bo[i]); }
    if (g->gbm) gbm_device_destroy(g->gbm);
    if (g->fd >= 0) { if (!g->headless) drmDropMaster(g->fd); close(g->fd); }
    if (g->tty_fd >= 0) { ioctl(g->tty_fd, KDSETMODE, KD_TEXT); close(g->tty_fd); g_tty = -1; }
    free(g->mode);
    g->fd = -1;
}

void mgs_gl_emergency(void) { if (g_tty >= 0) ioctl(g_tty, KDSETMODE, KD_TEXT); }

static GLuint shader(GLenum type, const char *name, const char **src) {
    int n = 0; while (src[n]) n++;
    GLuint s = glCreateShader(type);
    glShaderSource(s, n, src, 0);
    glCompileShader(s);
    GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096]; glGetShaderInfoLog(s, sizeof log, 0, log);
        fprintf(stderr, "gl: %s %s shader:\n%s\n", name, type == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        exit(1);
    }
    return s;
}

GLuint mgs_gl_program(const char *name, const char **vs, const char **fs) {
    GLuint p = glCreateProgram();
    GLuint a = shader(GL_VERTEX_SHADER, name, vs), b = shader(GL_FRAGMENT_SHADER, name, fs);
    glAttachShader(p, a); glAttachShader(p, b);
    glLinkProgram(p);
    GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[4096]; glGetProgramInfoLog(p, sizeof log, 0, log); fprintf(stderr, "gl: %s link:\n%s\n", name, log); exit(1); }
    glDeleteShader(a); glDeleteShader(b);
    return p;
}

/* ---- measurement helpers (all off unless their env var is set) ---- */
#define MAXF (1 << 17)
static float g_ft[MAXF]; static int g_nft; static double g_last;
void mgs_gl_tick(void) {
    static int on = -1;
    if (on < 0) on = getenv("MGS_FRAMELOG") != 0;
    if (!on) return;
    double t = ms_now();
    if (g_last > 0 && g_nft < MAXF) g_ft[g_nft++] = (float)(t - g_last);
    g_last = t;
}
static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return (x > y) - (x < y); }
static double g_pt[8]; static long g_pn; static double g_pl;
static void frame_report(void) {
    const char *lg = getenv("MGS_FRAMELOG");
    if (!lg || g_nft < 10) return;
    if (*lg && strcmp(lg, "1")) { FILE *f = fopen(lg, "w"); if (f) { for (int i = 0; i < g_nft; i++) fprintf(f, "%.3f\n", g_ft[i]); fclose(f); } }
    int w = mgs_env_int("MGS_WARMUP", 120); if (w > g_nft / 2) w = g_nft / 2;
    int n = g_nft - w; float *a = malloc(sizeof(float) * n); double sum = 0; int late = 0, miss = 0;
    for (int i = 0; i < n; i++) { a[i] = g_ft[w + i]; sum += a[i]; if (a[i] > 16.667f * 1.25f) late++; if (a[i] > 16.667f * 1.5f) miss++; }
    qsort(a, n, sizeof(float), cmpf);
    printf("framestats: %d frames  avg %.2f ms (%.1f fps)  p50 %.2f  p95 %.2f  p99 %.2f  p99.9 %.2f  max %.2f  >20.8ms %d  >25ms (missed vblank) %d\n",
           n, sum / n, 1000.0 * n / sum, a[n / 2], a[(int)(n * 0.95)], a[(int)(n * 0.99)], a[(int)(n * 0.999)], a[n - 1], late, miss);
    free(a);
    if (g_pn) {
        static const char *nm[6] = { "shadow", "scene", "volume", "bloom", "final+hud", "(tail)" };
        printf("passtime ms (glFinish between passes, so slower than a pipelined frame):");
        double tot = 0; for (int i = 1; i <= 5; i++) { printf("  %s %.2f", nm[i - 1], g_pt[i] / g_pn); tot += g_pt[i] / g_pn; }
        printf("  | total %.2f\n", tot);
    }
}
void mgs_gl_mark(int id) {
    static int on = -1;
    if (on < 0) on = getenv("MGS_PASSTIME") != 0;
    if (!on) return;
    glFinish();
    double t = ms_now();
    if (id == 0) g_pn++; else if (id < 8) g_pt[id] += t - g_pl;
    g_pl = t;
}
void mgs_gl_linewidth(float px) {
    float r[2] = { 1, 1 }; glGetFloatv(GL_ALIASED_LINE_WIDTH_RANGE, r);
    if (px < 1) px = 1;
    if (px > r[1]) px = r[1];
    glLineWidth(px);
}
