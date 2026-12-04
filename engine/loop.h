/* loop.h - fixed-step game loop (60 Hz logic) with decoupled, vsynced rendering. */
#ifndef MGS_LOOP_H
#define MGS_LOOP_H
#include "input.h"
#include "raster.h"

typedef struct mgs_app {
    const char *name;
    int  (*init)(struct mgs_app *app, int w, int h);
    void (*update)(struct mgs_app *app, const mgs_input *in, float dt);
    void (*render)(struct mgs_app *app, mgs_rt *rt);
    void (*shutdown)(struct mgs_app *app);
} mgs_app;

typedef struct {
    int headless;          /* render off-screen only (no DRM) */
    int w, h;              /* headless render size */
    int target_h;          /* DRM: internal render height (default 270 -> 4x on 1080p) */
    double seconds;        /* quit after this long (0 = run until quit) */
    const char *shot;      /* PPM path to dump the render target to */
    int shot_frame;
    int burst;        /* ...on this frame */
} mgs_opts;

double mgs_now(void);
int mgs_parse_args(int argc, char **argv, mgs_opts *o);
int mgs_run(mgs_app *app, const mgs_opts *o);

#endif
