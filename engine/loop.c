/* loop.c - owns the frame: input -> fixed-step updates -> render -> flip. */
#include "loop.h"
#include "display.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DT (1.0 / 60.0)
extern double mgs_disp_wait_ms, mgs_disp_blit_ms;

static volatile sig_atomic_t g_quit;
static void on_quit(int s) { (void)s; g_quit = 1; }
static void on_crash(int s) { mgs_display_emergency(); signal(s, SIG_DFL); raise(s); }

double mgs_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec * 1e-9;
}

int mgs_parse_args(int argc, char **argv, mgs_opts *o) {
    memset(o, 0, sizeof *o);
    o->w = 480; o->h = 270; o->target_h = 270; o->shot_frame = 120; o->burst = 1;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : 0;
        if (!strcmp(a, "--headless")) o->headless = 1;
        else if (!strcmp(a, "--size") && v) { sscanf(v, "%dx%d", &o->w, &o->h); i++; }
        else if (!strcmp(a, "--height") && v) { o->target_h = atoi(v); i++; }
        else if (!strcmp(a, "--seconds") && v) { o->seconds = atof(v); i++; }
        else if (!strcmp(a, "--shot") && v) { o->shot = v; i++; }
        else if (!strcmp(a, "--shot-frame") && v) { o->shot_frame = atoi(v); i++; }
        else if (!strcmp(a, "--burst") && v) { o->burst = atoi(v); i++; }
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) {
            printf("usage: %s [--headless] [--size WxH] [--height H] [--seconds S] [--shot out.ppm] [--shot-frame N]\n       %s --headless [--shot DIR --shot-frame N --burst K]   (DIR gets frame_NNNNN.ppm)\n", argv[0], argv[0]);
            return 1;
        }
    }
    return 0;
}

int mgs_run(mgs_app *app, const mgs_opts *o) {
    signal(SIGINT, on_quit); signal(SIGTERM, on_quit); signal(SIGHUP, on_quit);
    signal(SIGSEGV, on_crash); signal(SIGABRT, on_crash); signal(SIGFPE, on_crash);

    mgs_display disp; int w = o->w, h = o->h;
    if (!o->headless) {
        if (mgs_display_open(&disp, o->target_h)) return 1;
        w = disp.iw; h = disp.ih;
    }
    mgs_rt rt;
    if (mgs_rt_init(&rt, w, h)) { fprintf(stderr, "out of memory\n"); return 1; }
    mgs_input in; mgs_input_init(&in);
    if (app->init(app, w, h)) { fprintf(stderr, "%s: init failed\n", app->name); return 1; }

    double start = mgs_now(), prev = start, acc = 0, stat_t = start, render_ms = 0, max_ms = 0, present_ms = 0;
    long frame = 0, stat_frames = 0, steps = 0;
    while (!g_quit && !in.quit) {
        double now = mgs_now();
        if (o->headless) acc += DT;               /* deterministic: one step per frame */
        else { double d = now - prev; acc += d > 0.25 ? 0.25 : d; }
        prev = now;
        mgs_input_poll(&in, now);
        int stepped = 0;
        while (acc >= DT) { app->update(app, &in, (float)DT); acc -= DT; steps++; stepped = 1; }
        if (stepped) mgs_input_clear_pressed(&in);

        double r0 = mgs_now();
        app->render(app, &rt);
        double rms = (mgs_now() - r0) * 1000.0;
        render_ms += rms; if (rms > max_ms) max_ms = rms;
        if (o->shot) {
            size_t len = strlen(o->shot);
            int ppm = len > 4 && !strcmp(o->shot + len - 4, ".ppm");
            if (ppm ? frame == o->shot_frame : (frame >= o->shot_frame && frame < o->shot_frame + o->burst)) {
                char path[512];
                if (ppm) snprintf(path, sizeof path, "%s", o->shot);
                else snprintf(path, sizeof path, "%s/frame_%05ld.ppm", o->shot, frame);
                if (mgs_rt_save_ppm(&rt, path) == 0 && (ppm || frame == o->shot_frame))
                    printf("screenshot: %s (frame %ld, %dx%d)\n", path, frame, w, h);
            }
        }
        if (!o->headless) { double p0 = mgs_now(); mgs_display_present(&disp, rt.color); present_ms += (mgs_now() - p0) * 1000.0; }
        frame++; stat_frames++;

        double t = mgs_now();
        if (t - stat_t >= 2.0) {
            printf("%s: %.1f fps, render %.2f ms avg / %.2f max, present %.2f ms, %d tris, pad %s\n", app->name,
                   stat_frames / (t - stat_t), render_ms / stat_frames, max_ms, present_ms / stat_frames, rt.stat_tris,
                   in.pad_connected ? in.pad_name : "none (demo autopilot)");
            if (!o->headless) { printf("  (vsync wait %.2f ms, blit %.2f ms)\n", mgs_disp_wait_ms / stat_frames, mgs_disp_blit_ms / stat_frames); mgs_disp_wait_ms = mgs_disp_blit_ms = 0; }
            fflush(stdout);
            stat_t = t; stat_frames = 0; render_ms = 0; max_ms = 0; present_ms = 0;
        }
        double elapsed = o->headless ? frame * DT : t - start;
        if (o->seconds > 0 && elapsed >= o->seconds) break;
    }
    double wall = mgs_now() - start;
    printf("%s: %ld frames, %ld logic steps in %.1f s (%.1f fps)\n", app->name, frame, steps, wall, frame / wall);
    if (app->shutdown) app->shutdown(app);
    mgs_input_close(&in);
    if (!o->headless) mgs_display_close(&disp);
    mgs_rt_free(&rt);
    return 0;
}
