/* gl.h - EGL + OpenGL ES 3.1 straight onto DRM/KMS through GBM (no X, no Wayland).
 * Also a headless mode: a surfaceless context on the render node, so frames can be
 * rendered and captured off-screen while another program owns the display. */
#ifndef MGS_GL_H
#define MGS_GL_H
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <stdint.h>

typedef struct {
    int headless;
    int fd, tty_fd;
    int w, h;                       /* surface size: the display mode, or mode / scale when the plane scaler is used */
    int mw, mh, scale;              /* display mode and integer hardware (HVS plane) upscale, 1 = none */
    uint32_t plane, pid[11], filt_prop, filt_val;   /* atomic plane props: FB_ID CRTC_ID SRC_X/Y/W/H CRTC_X/Y/W/H */
    int vrefresh;
    int dw, dh;                     /* plane destination size when the scale is not an integer (0 = w*scale, h*scale) */
    uint32_t conn, crtc;
    void *mode;                     /* drmModeModeInfo* */
    void *saved;                    /* drmModeCrtc* */
    struct gbm_device *gbm;
    struct gbm_bo *bo[5];           /* our own scanout buffers: drawn through FBOs, shown by atomic flips */
    uint32_t fb[5];
    GLuint rb[5], fbo[5];
    int idx, nready, ready[3];      /* buffer being drawn; finished frames queued for the next flips */
    EGLDisplay dpy;
    EGLContext ctx;
    int flip_pending, first;
    double wait_ms;                 /* accumulated time blocked on vblank */
} mgs_gl;

/* 0 on success. want_h > 0: if the display can scale a plane in hardware, render a surface about want_h
   tall and let the display controller upscale it by an integer factor (nearest neighbour when offered). */
int  mgs_gl_open(mgs_gl *g, int headless, int want_h);
GLuint mgs_gl_target(mgs_gl *g);             /* framebuffer to draw this frame's image into (headless: 0) */
void mgs_gl_swap(mgs_gl *g);                 /* queue it for the next vblank (no driver swap throttle) */
void mgs_gl_close(mgs_gl *g);
void mgs_gl_flipstats(void);
void mgs_gl_emergency(void);
int  mgs_gl_env_res(int *w, int *h);         /* internal render size: MGS_RES=WxH, else the game's built-in default; 0 if neither */
void mgs_gl_set_default_res(int w, int h);   /* a game's built-in render size (0,0 = none, e.g. when --height is given) */
int  mgs_env_int(const char *name, int def);
void mgs_gl_tick(void);                      /* call once per frame: frame-time stats (MGS_FRAMELOG=1|file.csv, MGS_WARMUP=frames) */
void mgs_gl_mark(int id);                    /* MGS_PASSTIME=1: glFinish + time between pass marks 0..5 (shadow,scene,volume,bloom,final) */
void mgs_gl_linewidth(float px);                 /* restore text console from a signal handler */

/* Compile + link from string pieces (NULL-terminated lists). Exits on error. */
GLuint mgs_gl_program(const char *name, const char **vs, const char **fs);

#endif
