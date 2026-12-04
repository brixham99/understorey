/* display.c - DRM/KMS modesetting with nothing but <drm/drm.h> ioctls. */
#include "display.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <time.h>

double mgs_disp_wait_ms, mgs_disp_blit_ms;
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec * 1e-6; }

static int g_tty_fd = -1;

static int xioctl(int fd, unsigned long req, void *arg) {
    int r;
    do r = ioctl(fd, req, arg); while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

#define PTR(p) ((uint64_t)(uintptr_t)(p))

static int pick_output(mgs_display *d) {
    struct drm_mode_card_res res; memset(&res, 0, sizeof res);
    if (xioctl(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) return -1;
    uint32_t *fbs = calloc(res.count_fbs + 1, 4), *crtcs = calloc(res.count_crtcs + 1, 4);
    uint32_t *conns = calloc(res.count_connectors + 1, 4), *encs = calloc(res.count_encoders + 1, 4);
    res.fb_id_ptr = PTR(fbs); res.crtc_id_ptr = PTR(crtcs);
    res.connector_id_ptr = PTR(conns); res.encoder_id_ptr = PTR(encs);
    int ok = -1;
    if (xioctl(d->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) goto out;

    for (uint32_t i = 0; i < res.count_connectors && ok; i++) {
        struct drm_mode_get_connector c; memset(&c, 0, sizeof c);
        c.connector_id = conns[i];
        if (xioctl(d->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
        if (c.connection != 1 || c.count_modes == 0) continue;
        uint32_t nm = c.count_modes, ne = c.count_encoders;
        struct drm_mode_modeinfo *modes = calloc(nm, sizeof *modes);
        uint32_t *cencs = calloc(ne + 1, 4);
        c.modes_ptr = PTR(modes); c.encoders_ptr = PTR(cencs); c.count_props = 0;
        if (xioctl(d->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) == 0 && c.count_modes) {
            int m = 0;
            for (uint32_t k = 0; k < c.count_modes && k < nm; k++)
                if (modes[k].type & DRM_MODE_TYPE_PREFERRED) { m = (int)k; break; }
            uint32_t crtc = 0;
            if (c.encoder_id) {
                struct drm_mode_get_encoder e; memset(&e, 0, sizeof e); e.encoder_id = c.encoder_id;
                if (!xioctl(d->fd, DRM_IOCTL_MODE_GETENCODER, &e)) crtc = e.crtc_id;
            }
            for (uint32_t k = 0; !crtc && k < c.count_encoders && k < ne; k++) {
                struct drm_mode_get_encoder e; memset(&e, 0, sizeof e); e.encoder_id = cencs[k];
                if (xioctl(d->fd, DRM_IOCTL_MODE_GETENCODER, &e)) continue;
                for (uint32_t j = 0; j < res.count_crtcs; j++)
                    if (e.possible_crtcs & (1u << j)) { crtc = crtcs[j]; break; }
            }
            if (crtc) {
                d->conn = c.connector_id; d->crtc = crtc; d->mode = modes[m];
                d->w = modes[m].hdisplay; d->h = modes[m].vdisplay;
                ok = 0;
            }
        }
        free(modes); free(cencs);
    }
out:
    free(fbs); free(crtcs); free(conns); free(encs);
    return ok;
}

static int make_dumb(mgs_display *d, mgs_dumb *b) {
    struct drm_mode_create_dumb cr; memset(&cr, 0, sizeof cr);
    cr.width = (uint32_t)d->w; cr.height = (uint32_t)d->h; cr.bpp = 32;
    if (xioctl(d->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cr)) { perror("CREATE_DUMB"); return -1; }
    b->handle = cr.handle; b->pitch = cr.pitch; b->size = cr.size;
    struct drm_mode_fb_cmd fb; memset(&fb, 0, sizeof fb);
    fb.width = (uint32_t)d->w; fb.height = (uint32_t)d->h; fb.pitch = cr.pitch; fb.bpp = 32; fb.depth = 24; fb.handle = cr.handle;
    if (xioctl(d->fd, DRM_IOCTL_MODE_ADDFB, &fb)) { perror("ADDFB"); return -1; }
    b->fb = fb.fb_id;
    struct drm_mode_map_dumb mp; memset(&mp, 0, sizeof mp); mp.handle = cr.handle;
    if (xioctl(d->fd, DRM_IOCTL_MODE_MAP_DUMB, &mp)) { perror("MAP_DUMB"); return -1; }
    b->map = mmap(0, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, d->fd, (off_t)mp.offset);
    if (b->map == MAP_FAILED) { b->map = 0; perror("mmap dumb"); return -1; }
    memset(b->map, 0, b->size);
    return 0;
}

static int set_crtc(mgs_display *d, uint32_t fb) {
    struct drm_mode_crtc c; memset(&c, 0, sizeof c);
    c.crtc_id = d->crtc; c.fb_id = fb; c.set_connectors_ptr = PTR(&d->conn); c.count_connectors = 1;
    c.mode = d->mode; c.mode_valid = 1;
    return xioctl(d->fd, DRM_IOCTL_MODE_SETCRTC, &c);
}

int mgs_display_open(mgs_display *d, int target_h) {
    memset(d, 0, sizeof *d);
    d->fd = -1; d->tty_fd = -1;
    for (int i = 0; i < 4 && d->fd < 0; i++) {
        snprintf(d->card, sizeof d->card, "/dev/dri/card%d", i);
        int fd = open(d->card, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        struct drm_get_cap cap = { DRM_CAP_DUMB_BUFFER, 0 };
        d->fd = fd;
        if (xioctl(fd, DRM_IOCTL_GET_CAP, &cap) || !cap.value || pick_output(d)) { close(fd); d->fd = -1; }
    }
    if (d->fd < 0) { fprintf(stderr, "display: no DRM card with a connected output\n"); return -1; }
    if (ioctl(d->fd, DRM_IOCTL_SET_MASTER, 0))
        fprintf(stderr, "display: SET_MASTER failed (%s) - run from a free VT (tools/play.sh)\n", strerror(errno));

    d->scale = target_h > 0 ? d->h / target_h : 1;
    if (d->scale < 1) d->scale = 1;
    d->iw = d->w / d->scale; d->ih = d->h / d->scale;
    d->row = calloc((size_t)d->w, 4);

    d->saved.crtc_id = d->crtc;
    d->have_saved = xioctl(d->fd, DRM_IOCTL_MODE_GETCRTC, &d->saved) == 0;

    if (make_dumb(d, &d->buf[0]) || make_dumb(d, &d->buf[1])) { mgs_display_close(d); return -1; }
    if (set_crtc(d, d->buf[0].fb)) {
        fprintf(stderr, "display: SETCRTC failed (%s). Another program owns the screen; "
                        "launch from a free VT with tools/play.sh\n", strerror(errno));
        mgs_display_close(d); return -1;
    }
    d->back = 1; d->use_flip = 1;

    /* put the VT into graphics mode so the text console stays out of the way */
    int t = open("/dev/tty", O_RDWR | O_CLOEXEC);
    long mode;
    if (t >= 0 && ioctl(t, KDGETMODE, &mode) == 0) { ioctl(t, KDSETMODE, KD_GRAPHICS); d->tty_fd = g_tty_fd = t; }
    else if (t >= 0) close(t);

    printf("display: %s %dx%d@%dHz, render %dx%d (x%d), conn %u crtc %u%s\n", d->card, d->w, d->h,
           d->mode.vrefresh, d->iw, d->ih, d->scale, d->conn, d->crtc, d->tty_fd >= 0 ? ", VT graphics" : "");
    return 0;
}

static void wait_flip(mgs_display *d) {
    int tries = 0;
    while (d->flip_pending && tries < 10) {
        struct pollfd p = { d->fd, POLLIN, 0 };
        int r = poll(&p, 1, 50);
        if (r <= 0) { tries++; continue; }
        char buf[1024];
        ssize_t n = read(d->fd, buf, sizeof buf);
        for (ssize_t i = 0; i + (ssize_t)sizeof(struct drm_event) <= n;) {
            struct drm_event *e = (struct drm_event *)(buf + i);
            if (e->type == DRM_EVENT_FLIP_COMPLETE) d->flip_pending = 0;
            if (!e->length) break;
            i += e->length;
        }
    }
    d->flip_pending = 0;
}

void mgs_display_present(mgs_display *d, const uint32_t *src) {
    mgs_dumb *b = &d->buf[d->back];
    int s = d->scale, ox = (d->w - d->iw * s) / 2, oy = (d->h - d->ih * s) / 2;
    double t0 = now_ms();
    wait_flip(d);   /* the back buffer may still be on screen until the last flip lands */
    double t1 = now_ms();
    for (int y = 0; y < d->ih; y++) {
        const uint32_t *in = src + (size_t)y * d->iw;
        uint32_t *o = d->row + ox;
        if (s == 4) for (int x = 0; x < d->iw; x++) { uint32_t v = in[x]; o[0] = v; o[1] = v; o[2] = v; o[3] = v; o += 4; }
        else for (int x = 0; x < d->iw; x++) for (int k = 0; k < s; k++) *o++ = in[x];
        for (int k = 0; k < s; k++)   /* write-combined memory: copy whole cached rows */
            memcpy(b->map + (size_t)(oy + y * s + k) * b->pitch, d->row, (size_t)d->w * 4);
    }
    mgs_disp_blit_ms += now_ms() - t1; mgs_disp_wait_ms += t1 - t0;
    if (d->use_flip) {
        struct drm_mode_crtc_page_flip f; memset(&f, 0, sizeof f);
        f.crtc_id = d->crtc; f.fb_id = b->fb; f.flags = DRM_MODE_PAGE_FLIP_EVENT;
        if (xioctl(d->fd, DRM_IOCTL_MODE_PAGE_FLIP, &f) == 0) d->flip_pending = 1;
        else { fprintf(stderr, "display: page flip failed (%s), falling back to SETCRTC\n", strerror(errno)); d->use_flip = 0; }
    }
    if (!d->use_flip) set_crtc(d, b->fb);
    d->back ^= 1;
}

void mgs_display_close(mgs_display *d) {
    if (d->fd < 0) return;
    wait_flip(d);
    if (d->have_saved && d->saved.mode_valid) {
        d->saved.set_connectors_ptr = PTR(&d->conn); d->saved.count_connectors = 1;
        xioctl(d->fd, DRM_IOCTL_MODE_SETCRTC, &d->saved);
    }
    for (int i = 0; i < 2; i++) {
        mgs_dumb *b = &d->buf[i];
        if (b->map) munmap(b->map, b->size);
        if (b->fb) xioctl(d->fd, DRM_IOCTL_MODE_RMFB, &b->fb);
        if (b->handle) { struct drm_mode_destroy_dumb dd = { b->handle }; xioctl(d->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd); }
    }
    ioctl(d->fd, DRM_IOCTL_DROP_MASTER, 0);
    close(d->fd); d->fd = -1;
    if (d->tty_fd >= 0) { ioctl(d->tty_fd, KDSETMODE, KD_TEXT); close(d->tty_fd); d->tty_fd = g_tty_fd = -1; }
    free(d->row); d->row = 0;
}

void mgs_display_emergency(void) {
    if (g_tty_fd >= 0) ioctl(g_tty_fd, KDSETMODE, KD_TEXT);
}
