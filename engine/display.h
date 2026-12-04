/* display.h - straight-to-the-metal DRM/KMS output (raw kernel ioctls, no libdrm).
 * Two dumb buffers, vsynced page flips, integer upscale of a small render target. */
#ifndef MGS_DISPLAY_H
#define MGS_DISPLAY_H
#include <stdint.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>

typedef struct {
    uint32_t handle, pitch, fb;
    uint64_t size;
    uint8_t *map;
} mgs_dumb;

typedef struct {
    int fd;
    int w, h;                 /* display mode */
    int scale, iw, ih;        /* integer upscale and internal render size */
    uint32_t conn, crtc;
    struct drm_mode_modeinfo mode;
    struct drm_mode_crtc saved;
    int have_saved;
    mgs_dumb buf[2];
    int back, flip_pending, use_flip;
    uint32_t *row;
    int tty_fd;
    char card[32];
} mgs_display;

/* Opens the first DRM card with a connected output. target_h picks the internal
 * render height (scale = mode_h / target_h). Returns 0 on success. */
int  mgs_display_open(mgs_display *d, int target_h);
/* Upscale src (iw x ih) into the back buffer and flip on the next vblank. */
void mgs_display_present(mgs_display *d, const uint32_t *src);
void mgs_display_close(mgs_display *d);
void mgs_display_emergency(void);   /* async-signal-safe-ish VT restore */

#endif
