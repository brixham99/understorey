/* input.h - raw evdev gamepad (Xbox controller via xpadneo / hid) + keyboard fallback.
 * Hot-plug aware: rescans /dev/input every couple of seconds. */
#ifndef MGS_INPUT_H
#define MGS_INPUT_H
#include <linux/input.h>

enum {
    MGS_A = 1 << 0, MGS_B = 1 << 1, MGS_X = 1 << 2, MGS_Y = 1 << 3,
    MGS_LB = 1 << 4, MGS_RB = 1 << 5, MGS_BACK = 1 << 6, MGS_START = 1 << 7,
    MGS_GUIDE = 1 << 8, MGS_LS = 1 << 9, MGS_RS = 1 << 10,
    MGS_UP = 1 << 11, MGS_DOWN = 1 << 12, MGS_LEFT = 1 << 13, MGS_RIGHT = 1 << 14,
};

#define MGS_MAX_DEV 8
#define MGS_ABS_N 0x40

typedef struct {
    int fd, kind;                       /* 1 = gamepad, 2 = keyboard */
    char path[32], name[64];
    int amin[MGS_ABS_N], amax[MGS_ABS_N], aval[MGS_ABS_N];
} mgs_idev;

typedef struct {
    /* normalised state: sticks -1..1 (up and right positive), triggers 0..1 */
    float lx, ly, rx, ry, lt, rt;
    unsigned held, pressed;             /* pressed = went down since last clear */
    int pad_connected, kbd_connected, quit;
    char pad_name[64];
    /* internal */
    mgs_idev dev[MGS_MAX_DEV];
    int ndev;
    double next_scan;
    unsigned char keys[KEY_CNT / 8 + 1];
    unsigned pad_held;
    unsigned quit_block;                /* quit buttons already held at open; ignore until release */
} mgs_input;

void mgs_input_init(mgs_input *in);
void mgs_input_poll(mgs_input *in, double now);
static inline void mgs_input_clear_pressed(mgs_input *in) { in->pressed = 0; }
void mgs_input_close(mgs_input *in);

#endif
