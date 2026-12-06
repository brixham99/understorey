/* scanout.c - dump what the display controller is really scanning out (not a GL readback).
 * Finds the plane showing on the first active CRTC, maps its framebuffer through a PRIME fd and
 * writes a PPM (as scanned: row 0 = top of the screen). Also prints plane/CRTC/connector properties
 * that can change colours (format, modifier, colour range, gamma/CTM LUTs).
 * Needs root (GetFB2 handles). build: gcc -O2 -I/usr/include/libdrm tools/scanout.c -o /tmp/scanout -ldrm
 * usage: sudo /tmp/scanout out.ppm [card]  */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static void props(int fd, uint32_t id, uint32_t type, const char *what) {
    drmModeObjectProperties *p = drmModeObjectGetProperties(fd, id, type);
    if (!p) return;
    for (uint32_t i = 0; i < p->count_props; i++) {
        drmModePropertyRes *pr = drmModeGetProperty(fd, p->props[i]);
        if (!pr) continue;
        const char *n = pr->name;
        if (strstr(n, "GAMMA") || strstr(n, "CTM") || strstr(n, "Broadcast") || strstr(n, "Colorspace") || strstr(n, "max bpc") || strstr(n, "COLOR") || strstr(n, "pixel blend") || strstr(n, "SCALING") || strstr(n, "rotation") || strstr(n, "alpha") || strstr(n, "Output format") || strstr(n, "output format")) {
            const char *en = "";
            for (int e = 0; e < pr->count_enums; e++) if (pr->enums[e].value == p->prop_values[i]) en = pr->enums[e].name;
            printf("  %s %u %s = %llu %s\n", what, id, n, (unsigned long long)p->prop_values[i], en);
        }
        drmModeFreeProperty(pr);
    }
    drmModeFreeObjectProperties(p);
}

int main(int argc, char **argv) {
    const char *out = argc > 1 ? argv[1] : "scanout.ppm";
    char dev[32]; snprintf(dev, sizeof dev, "/dev/dri/card%s", argc > 2 ? argv[2] : "1");
    int fd = open(dev, O_RDWR | O_CLOEXEC);
    if (fd < 0) { perror(dev); return 1; }
    drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1);
    drmModeRes *r = drmModeGetResources(fd);
    drmModePlaneRes *pr = drmModeGetPlaneResources(fd);
    uint32_t best = 0, bestw = 0, crtc = 0;
    for (int c = 0; c < r->count_crtcs; c++) {
        drmModeCrtc *cr = drmModeGetCrtc(fd, r->crtcs[c]);
        if (!cr || !cr->mode_valid) { if (cr) drmModeFreeCrtc(cr); continue; }
        crtc = cr->crtc_id;
        printf("crtc %u: %dx%d@%d\n", crtc, cr->mode.hdisplay, cr->mode.vdisplay, cr->mode.vrefresh);
        props(fd, crtc, DRM_MODE_OBJECT_CRTC, "crtc");
        drmModeFreeCrtc(cr);
        for (uint32_t i = 0; i < pr->count_planes; i++) {
            drmModePlane *pl = drmModeGetPlane(fd, pr->planes[i]);
            if (pl && pl->crtc_id == crtc && pl->fb_id) {
                drmModeFB2 *f = drmModeGetFB2(fd, pl->fb_id);
                printf("plane %u fb %u %ux%u\n", pl->plane_id, pl->fb_id, f ? f->width : 0, f ? f->height : 0);
                if (f && f->width > bestw) { bestw = f->width; best = pl->plane_id; }
                if (f) drmModeFreeFB2(f);
                props(fd, pl->plane_id, DRM_MODE_OBJECT_PLANE, "plane");
            }
            if (pl) drmModeFreePlane(pl);
        }
        break;
    }
    for (int c = 0; c < r->count_connectors; c++) {
        drmModeConnector *cn = drmModeGetConnector(fd, r->connectors[c]);
        if (cn && cn->connection == DRM_MODE_CONNECTED) props(fd, cn->connector_id, DRM_MODE_OBJECT_CONNECTOR, "conn");
        if (cn) drmModeFreeConnector(cn);
    }
    if (!best) { fprintf(stderr, "no active plane\n"); return 2; }
    drmModePlane *pl = drmModeGetPlane(fd, best);
    drmModeFB2 *f = drmModeGetFB2(fd, pl->fb_id);
    printf("fb %ux%u format %.4s modifier 0x%llx pitch %u\n", f->width, f->height, (char *)&f->pixel_format, (unsigned long long)f->modifier, f->pitches[0]);
    int pfd;
    if (drmPrimeHandleToFD(fd, f->handles[0], DRM_CLOEXEC | O_RDWR, &pfd)) { perror("prime"); return 3; }
    size_t len = (size_t)f->pitches[0] * f->height;
    uint8_t *m = mmap(0, len, PROT_READ, MAP_SHARED, pfd, 0);
    if (m == MAP_FAILED) { perror("mmap"); return 4; }
    FILE *o = fopen(out, "wb");
    fprintf(o, "P6\n%u %u\n255\n", f->width, f->height);
    double s[3] = { 0, 0, 0 };
    for (uint32_t y = 0; y < f->height; y++)
        for (uint32_t x = 0; x < f->width; x++) {
            const uint8_t *p = m + (size_t)y * f->pitches[0] + x * 4;      /* XRGB8888 little endian: B G R X */
            uint8_t px[3] = { p[2], p[1], p[0] };
            fwrite(px, 1, 3, o);
            for (int k = 0; k < 3; k++) s[k] += px[k];
        }
    fclose(o);
    double n = (double)f->width * f->height;
    printf("mean RGB %.1f %.1f %.1f -> %s\n", s[0] / n, s[1] / n, s[2] / n, out);
    return 0;
}
