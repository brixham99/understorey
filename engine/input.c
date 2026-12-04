/* input.c - evdev, read straight from /dev/input/event*. */
#include "input.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BIT(a, b) (((a)[(b) / 8] >> ((b) % 8)) & 1)

static const int k_abs[] = { ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_GAS, ABS_BRAKE, ABS_HAT0X, ABS_HAT0Y };

void mgs_input_init(mgs_input *in) {
    memset(in, 0, sizeof *in);
    for (int i = 0; i < MGS_MAX_DEV; i++) in->dev[i].fd = -1;
}

static void drop(mgs_input *in, int i) {
    printf("input: lost %s (%s)\n", in->dev[i].name, in->dev[i].path);
    close(in->dev[i].fd);
    in->dev[i] = in->dev[--in->ndev];
    in->dev[in->ndev].fd = -1;
}

static void scan(mgs_input *in) {
    for (int n = 0; n < 32 && in->ndev < MGS_MAX_DEV; n++) {
        char path[32];
        snprintf(path, sizeof path, "/dev/input/event%d", n);
        int known = 0;
        for (int i = 0; i < in->ndev; i++) if (!strcmp(in->dev[i].path, path)) known = 1;
        if (known) continue;
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        unsigned char ev[EV_CNT / 8 + 1] = {0}, keys[KEY_CNT / 8 + 1] = {0};
        ioctl(fd, EVIOCGBIT(0, sizeof ev), ev);
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
        int kind = 0;
        if (BIT(ev, EV_ABS) && BIT(ev, EV_KEY) && BIT(keys, BTN_SOUTH)) kind = 1;
        else if (BIT(ev, EV_KEY) && BIT(keys, KEY_ESC) && BIT(keys, KEY_W) && BIT(keys, KEY_SPACE)) kind = 2;
        if (!kind) { close(fd); continue; }
        mgs_idev *d = &in->dev[in->ndev++];
        memset(d, 0, sizeof *d);
        d->fd = fd; d->kind = kind;
        snprintf(d->path, sizeof d->path, "%s", path);
        ioctl(fd, EVIOCGNAME(sizeof d->name - 1), d->name);
        if (kind == 1)
            for (unsigned k = 0; k < sizeof k_abs / sizeof *k_abs; k++) {
                struct input_absinfo ai;
                if (ioctl(fd, EVIOCGABS(k_abs[k]), &ai) == 0) {
                    d->amin[k_abs[k]] = ai.minimum; d->amax[k_abs[k]] = ai.maximum; d->aval[k_abs[k]] = ai.value;
                }
            }
        printf("input: %s '%s' on %s\n", kind == 1 ? "gamepad" : "keyboard", d->name, path);
    }
}

static unsigned pad_button(int code) {
    switch (code) {
    case BTN_SOUTH: return MGS_A;
    case BTN_EAST: return MGS_B;
    case BTN_NORTH: return MGS_X;     /* xpadneo/hid report Xbox X as BTN_X (== BTN_NORTH) */
    case BTN_WEST: return MGS_Y;      /* ... and Xbox Y as BTN_Y (== BTN_WEST) */
    case BTN_TL: return MGS_LB;
    case BTN_TR: return MGS_RB;
    case BTN_SELECT: case KEY_BACK: return MGS_BACK;
    case BTN_START: case KEY_MENU: return MGS_START;
    case BTN_MODE: case KEY_HOMEPAGE: return MGS_GUIDE;
    case BTN_THUMBL: return MGS_LS;
    case BTN_THUMBR: return MGS_RS;
    case BTN_DPAD_UP: return MGS_UP;
    case BTN_DPAD_DOWN: return MGS_DOWN;
    case BTN_DPAD_LEFT: return MGS_LEFT;
    case BTN_DPAD_RIGHT: return MGS_RIGHT;
    }
    return 0;
}

static unsigned key_button(int code) {
    switch (code) {
    case KEY_SPACE: return MGS_A;
    case KEY_B: return MGS_B;
    case KEY_X: return MGS_X;
    case KEY_Y: return MGS_Y;
    case KEY_ENTER: return MGS_START;
    }
    return 0;
}

static float axis(const mgs_idev *d, int code, int centred) {
    int lo = d->amin[code], hi = d->amax[code];
    if (hi <= lo) return 0;
    float v = (float)(d->aval[code] - lo) / (float)(hi - lo);
    if (!centred) return v < 0.03f ? 0 : v;
    v = v * 2.0f - 1.0f;
    const float dz = 0.14f;
    if (v > -dz && v < dz) return 0;
    return v > 0 ? (v - dz) / (1 - dz) : (v + dz) / (1 - dz);
}

void mgs_input_poll(mgs_input *in, double now) {
    if (now >= in->next_scan) { scan(in); in->next_scan = now + 2.0; }
    for (int i = 0; i < in->ndev; i++) {
        mgs_idev *d = &in->dev[i];
        struct input_event ev[64];
        for (;;) {
            ssize_t n = read(d->fd, ev, sizeof ev);
            if (n < 0) {
                if (errno != EAGAIN && errno != EINTR) { drop(in, i--); }
                break;
            }
            if (n == 0) break;
            for (int k = 0; k < (int)(n / (ssize_t)sizeof *ev); k++) {
                const struct input_event *e = &ev[k];
                if (e->type == EV_ABS && e->code < MGS_ABS_N) d->aval[e->code] = e->value;
                else if (e->type == EV_KEY && e->value != 2) {
                    if (d->kind == 1) {
                        unsigned b = pad_button(e->code);
                        if (e->value) { in->pad_held |= b; in->pressed |= b; } else in->pad_held &= ~b;
                    } else if (e->code < KEY_CNT) {
                        if (e->value) in->keys[e->code / 8] |= (unsigned char)(1 << (e->code % 8));
                        else in->keys[e->code / 8] &= (unsigned char)~(1 << (e->code % 8));
                        if (e->value) in->pressed |= key_button(e->code);
                        if (e->value && e->code == KEY_ESC) in->quit = 1;
                    }
                }
            }
        }
    }
    /* fold devices into one normalised state */
    in->lx = in->ly = in->rx = in->ry = in->lt = in->rt = 0;
    in->pad_connected = in->kbd_connected = 0;
    unsigned held = 0;
    for (int i = 0; i < in->ndev; i++) {
        const mgs_idev *d = &in->dev[i];
        if (d->kind == 1) {
            in->pad_connected = 1;
            snprintf(in->pad_name, sizeof in->pad_name, "%s", d->name);
            in->lx = axis(d, ABS_X, 1); in->ly = -axis(d, ABS_Y, 1);
            in->rx = axis(d, ABS_RX, 1); in->ry = -axis(d, ABS_RY, 1);
            float lt = axis(d, ABS_Z, 0), rt = axis(d, ABS_RZ, 0);
            if (d->amax[ABS_BRAKE] > 0) lt = lt > 0 ? lt : axis(d, ABS_BRAKE, 0);
            if (d->amax[ABS_GAS] > 0) rt = rt > 0 ? rt : axis(d, ABS_GAS, 0);
            in->lt = lt; in->rt = rt;
            if (d->aval[ABS_HAT0X] < 0) held |= MGS_LEFT;
            if (d->aval[ABS_HAT0X] > 0) held |= MGS_RIGHT;
            if (d->aval[ABS_HAT0Y] < 0) held |= MGS_UP;
            if (d->aval[ABS_HAT0Y] > 0) held |= MGS_DOWN;
        } else in->kbd_connected = 1;
    }
    held |= in->pad_held;
#define K(c) BIT(in->keys, c)
    if (in->kbd_connected) {
        if (K(KEY_A) || K(KEY_LEFT)) in->lx = -1;
        if (K(KEY_D) || K(KEY_RIGHT)) in->lx = 1;
        if (K(KEY_W) || K(KEY_UP)) in->ly = 1;
        if (K(KEY_S) || K(KEY_DOWN)) in->ly = -1;
        if (K(KEY_LEFTSHIFT)) in->rt = 1;
        if (K(KEY_LEFTCTRL)) in->lt = 1;
        if (K(KEY_SPACE)) held |= MGS_A;
        if (K(KEY_Y)) held |= MGS_Y;
    }
#undef K
    in->held = held;
    if ((held & MGS_GUIDE) || ((held & (MGS_BACK | MGS_START)) == (MGS_BACK | MGS_START))) in->quit = 1;
}

void mgs_input_close(mgs_input *in) {
    for (int i = 0; i < in->ndev; i++) close(in->dev[i].fd);
    in->ndev = 0;
}
