/* SPDX-License-Identifier: MIT */
/* Host test for video_compute_matched_timing() in src/video_timing.c: the output rate for an input and a request, how
 * it is locked to the input, and totals that the timing generator and the genlock can take.
 * Only what it reaches has a stand-in (LINK_REACHED in the Makefile). */
#include "test_common.h"

#include "../src/ms2130_regs.h"
#include "../src/video.h"
#include "../src/video_int.h"

uint8_t cur_is_mjpeg, frc_low_latency, sd_level, usb_level, big_slow, gl_dbg_state;
uint16_t rd_htot = 3350, rd_dbg_htot = 3350;
uint8_t wd_frame_ticks;
static uint32_t in_ticks;                       /* input period, 24 MHz ticks */
static uint8_t superspeed = 1;
uint32_t hdmirx_get_frame_ticks(void) { return in_ticks; }
uint8_t usb_hid_is_superspeed(void) { return superspeed; }
uint16_t hdmirx_get_pixclk_raw(void) { return 0; }  /* unknown: no fast read over 1080p */
void usb_hid_drain(void) {}
uint8_t video_is_60(void) { return 0; }
static uint16_t size_w, size_h;                 /* input */
static uint8_t interlaced;
uint8_t hdmirx_get_input_size(uint16_t *w, uint16_t *h) { *w = size_w; *h = size_h; return 1; }
uint8_t hdmirx_is_interlaced(void) { return interlaced; }
uint16_t hdmirx_get_input_htot(void) { return (uint16_t)(size_w + 280u); }
uint32_t u32_abs_diff(uint32_t a, uint32_t b) { return a > b ? a - b : b - a; }
#include "../src/video_timing.c"

static double fps(double in_hz, unsigned w, unsigned h, double want, uint8_t mjpeg, uint8_t low) {
    double out;
    in_ticks = in_hz ? (uint32_t)(24e6 / in_hz) : 0;
    cur_is_mjpeg = mjpeg; frc_low_latency = low;
    video_set_mode((uint16_t)w, (uint16_t)h, (uint32_t)(1e7 / want), mjpeg);
    video_timing_forget();
    video_compute_matched_timing();
    CHECK(match_f006 >= 2 && match_htot >= w && !(match_htot & 1) && match_htot <= HTOT_MAX);
    CHECK(match_vtot >= h + 24 && match_vtot <= VTOT_MAX);
    out = 480e6 / (match_f006 + 1) / match_htot / match_vtot;
    /* Locked: the output has to run at the rate that the genlock takes for granted */
    if (match_n) {
        double t = in_hz / match_n;
        if (match_cad) t = in_hz * match_cad / (match_cad + 1.0);
        if (out < t * 0.999 || out > t * 1.001) printf("%g Hz, %ux%u at %g, latency %u: %g instead of %g fps\n", in_hz, w, h, want, low, out, t);
        CHECK(out > t * 0.999 && out < t * 1.001);
    }
    return out;
}
#define NEAR(a, b) ((a) > (b) * 0.999 && (a) < (b) * 1.001)

/* 720p YUY2 at 120 fps: an input up to about 69 Hz is shown twice */
static void test_120hz(void) {
    for (uint8_t low = 0; low <= 1; low++) {
        CHECK(NEAR(fps(60, 1280, 720, 120, 0, low), 120) && !match_n && !match_frc_drop);
        CHECK(NEAR(fps(59.94, 1280, 720, 120, 0, low), 119.88));
        CHECK(NEAR(fps(100, 1280, 720, 120, 0, low), 100) && match_n == 1);
        CHECK(NEAR(fps(120, 1280, 720, 120, 0, low), 120) && match_n == 1 && !match_frc_drop);
        /* Up to 10 % faster than the request is still 1:1, so the output is faster than the request too */
        CHECK(NEAR(fps(130, 1280, 720, 120, 0, low), 130) && match_n == 1 && !match_cad && !match_frc_drop);
        /* Faster than that: the FRC drops the frames that are too many. With low latency the genlock does, below 1.5
         * times the request: m of m + 1 frames, with the m that comes closest (165 Hz: 3 of 4, a bit over 120 fps) */
        CHECK(NEAR(fps(133, 1280, 720, 120, 0, low), low ? 133 * 9 / 10.0 : 120) && match_cad == (low ? 9 : 0) && match_frc_drop == !low);
        CHECK(NEAR(fps(144, 1280, 720, 120, 0, low), 120) && match_cad == (low ? 5 : 0) && match_frc_drop == !low);
        CHECK(NEAR(fps(165, 1280, 720, 120, 0, low), low ? 123.75 : 120) && match_cad == (low ? 3 : 0) && match_frc_drop == !low);
        CHECK(NEAR(fps(200, 1280, 720, 120, 0, low), 120) && match_frc_drop);
        CHECK(NEAR(fps(240, 1280, 720, 120, 0, low), 120) && match_n == 2 && match_frc_drop);
        CHECK(NEAR(fps(0, 1280, 720, 120, 0, low), 120) && !match_n);
    }
}

/* The size of the picture in the output frame */
static int shown(unsigned w, unsigned h, uint8_t ilace, unsigned out_w, unsigned out_h, unsigned disp_w, unsigned disp_h) {
    size_w = (uint16_t)w; size_h = (uint16_t)h; interlaced = ilace;
    video_calc_geometry((uint16_t)out_w, (uint16_t)out_h);
    if (g_disp_w == disp_w && g_disp_h == disp_h && g_mem_h <= size_h) return 1;
    printf("%ux%u%c in %ux%u: %ux%u, stored %u lines\n", w, h, ilace ? 'i' : 'p', out_w, out_h, g_disp_w, g_disp_h, g_mem_h);
    return 0;
}

/* A field has half of the picture's lines, but its shape: 1080i fills a 1080p frame, 480i and 576i are 3:2 and 5:4 like
 * 480p and 576p. HDMI sends those two with every pixel twice, or four times */
static void test_shape(void) {
    in_ticks = 400000;
    aspect_pillarbox = 1; aspect_native = 0;
    CHECK(shown(1920, 1080, 0, 1920, 1080, 1920, 1080));
    CHECK(shown(1920, 540, 0, 1920, 1080, 1920, 540));          /* really that flat */
    CHECK(shown(1920, 540, 1, 1920, 1080, 1920, 1080));
    CHECK(shown(1920, 540, 1, 1280, 720, 1280, 720));
    CHECK(shown(1920, 540, 1, 640, 480, 640, 360));
    CHECK(shown(720, 480, 0, 1920, 1080, 1620, 1080) && shown(1440, 240, 1, 1920, 1080, 1620, 1080));
    CHECK(shown(720, 576, 0, 1920, 1080, 1350, 1080) && shown(1440, 288, 1, 1920, 1080, 1350, 1080));
    CHECK(shown(720, 240, 1, 1920, 1080, 1620, 1080) && shown(2880, 288, 1, 1920, 1080, 1350, 1080));
    CHECK(shown(1440, 240, 0, 1920, 1080, 1920, 320));          /* not interlaced: as it is */
    CHECK(shown(1440, 240, 1, 640, 480, 640, 426));
    aspect_native = 1;
    CHECK(shown(1280, 720, 0, 1920, 1080, 1280, 720));
    CHECK(shown(1920, 540, 1, 1920, 1080, 1920, 1080));
    CHECK(shown(1920, 540, 1, 1280, 720, 1280, 720));
    CHECK(shown(1440, 240, 1, 1920, 1080, 720, 480));
    aspect_pillarbox = 0; aspect_native = 0;
    CHECK(shown(1920, 540, 1, 640, 480, 640, 480));
}

static void test_others(void) {
    for (uint8_t low = 0; low <= 1; low++) {
        CHECK(NEAR(fps(60, 1920, 1080, 60, 0, low), 60) && match_n == 1);
        CHECK(NEAR(fps(59.94, 1920, 1080, 60, 1, low), 59.94) && match_n == 1);
        CHECK(NEAR(fps(60, 1920, 1080, 30, 0, low), 30) && match_n == 2 && match_frc_drop);
        CHECK(NEAR(fps(120, 1920, 1080, 60, 1, low), 60) && match_n == 2);
        CHECK(NEAR(fps(60, 1920, 1080, 50, 0, low), 50) && (low ? match_cad == 5 : !match_n));
        CHECK(NEAR(fps(30, 1920, 1080, 60, 0, low), 30) && match_n == 1);
        CHECK(NEAR(fps(60, 2560, 1440, 30, 0, low), 30) && match_n == 2);
        CHECK(NEAR(fps(60, 640, 480, 10, 1, low), 10) && match_n == 6);
    }
}

/* Up to 1080p: one buffer or two, the FRC's drop bit, and how often the read fits into the output period */
static unsigned frc_applied;
void video_frc_apply_buffers(void) { frc_applied++; }
static void check_frc(double in_hz, unsigned w, unsigned h, double want, uint8_t low, uint8_t one, uint8_t drop, uint8_t k) {
    (void)fps(in_hz, w, h, want, 0, low);
    REG_FRC_SYNC = 0x20;
    frc_applied = 0;
    video_apply_frc_drop();
    CHECK(video_one_buffer() == one && REG_FRC_SYNC == (drop ? 0x22 : 0x20) && match_k == k && frc_applied == 1u);
}
static void test_frc(void) {
    /* locked 1:1: two buffers with both settings. With low latency the bit makes the output read the frame that is being
     * written, and tearfree reads the one before it, which is whole in any phase */
    check_frc(60, 1920, 1080, 60, 0, 0, 0, 1);     check_frc(60, 1920, 1080, 60, 1, 0, 1, 1);
    check_frc(50, 1280, 720, 60, 0, 0, 0, 1);      check_frc(30, 1920, 1080, 60, 1, 0, 1, 1);
    /* the same on USB 2.0 where the output is locked (most modes at the input's rate), else low latency has one buffer */
    superspeed = 0;
    check_frc(60, 1280, 720, 60, 0, 0, 0, 1);      CHECK(match_gl);
    check_frc(60, 1280, 720, 60, 1, 0, 1, 1);      CHECK(match_gl);
    check_frc(60, 720, 480, 60, 0, 0, 0, 1);       CHECK(!match_gl);
    check_frc(60, 720, 480, 60, 1, 1, 0, 1);       CHECK(!match_gl);
    check_frc(60, 1920, 1080, 30, 0, 0, 1, 1);     check_frc(60, 1920, 1080, 30, 1, 1, 0, 1);  /* no fast read */
    superspeed = 1;
    /* a fraction of the input's rate: a fast read with both, one buffer with low latency */
    check_frc(60, 1920, 1080, 30, 0, 0, 1, 2);     check_frc(60, 1920, 1080, 30, 1, 1, 0, 2);
    check_frc(60, 1920, 1080, 20, 0, 0, 1, 3);     check_frc(60, 1920, 1080, 20, 1, 1, 0, 3);
    /* tearfree only if the read takes one input period: not 1080p60 of 120 Hz with 30 fps */
    check_frc(120, 1920, 1080, 30, 0, 0, 1, 1);    check_frc(120, 1920, 1080, 30, 1, 1, 0, 2);
    /* 5 of 6 frames: the genlock picks them with low latency, in one buffer. Without it the output runs freely */
    check_frc(60, 1920, 1080, 50, 1, 1, 0, 1);     check_frc(60, 1920, 1080, 50, 0, 0, 1, 1);
    /* free-running and slower than the input: two buffers with both */
    check_frc(50, 1920, 1080, 30, 0, 0, 1, 1);     check_frc(50, 1920, 1080, 30, 1, 0, 1, 1);
    /* faster than the input, which is shown twice: with the bit the output stopped */
    check_frc(60, 1280, 720, 120, 0, 0, 0, 1);     check_frc(60, 1280, 720, 120, 1, 1, 0, 1);
    /* over 1080p there is one buffer anyway, and never the bit */
    vid_dbg_frc_big = 1;
    REG_FRC_SYNC = 0x22; (void)fps(60, 2560, 1440, 30, 0, 0); video_apply_frc_drop(); CHECK(REG_FRC_SYNC == 0x20);
    vid_dbg_frc_big = 0;
}

int main(void) {
    test_others();
    test_shape();
    test_120hz();
    test_frc();
    printf("video_timing: ok\n");
    return 0;
}
