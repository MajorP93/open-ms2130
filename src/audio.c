/* SPDX-License-Identifier: MIT */
#include "audio.h"
#include "video.h"
#include "hw.h"
#include "hdmirx.h"
#include "dwc3.h"
#include "usb_hid.h"
#include "ms2130_regs.h"

static __xdata uint8_t  audio_muted;
static __xdata uint8_t  audio_streaming;
static __xdata uint32_t audio_last_rate = 48000uL;
static __xdata uint8_t  audio_vol_db;      /* attenuation in dB, 0..40 */
static __xdata uint8_t  aud_wedge_ticks;
static __xdata uint8_t  aud_recover_holdoff;
static __xdata uint8_t  aud_health;
__xdata uint8_t aud_dbg_recovers;          /* RX audio FIFO wedge recoveries */

/* 0xF0A3 gain for 0..40 dB attenuation: round(256 * 10^(-dB/20)), 0 dB = 0xFF (unity) */
static const __code uint8_t audio_vol_gain[41] = {
    255, 228, 203, 181, 162, 144, 128, 114, 102, 91,
    81, 72, 64, 57, 51, 46, 41, 36, 32, 29,
    26, 23, 20, 18, 16, 14, 13, 11, 10, 9,
    8, 7, 6, 6, 5, 5, 4, 4, 3, 3, 3
};


#define ASRC_OUT_RATE 192000uL

/*
 * Program MS2130 hardware audio resampler (0xF841..0xF847).
 * Writes input rate (e.g. 48,000 Hz = 0x00BB80) to 0xF842..0xF844 and
 * 192,000 (0x02EE00 = 48 kHz * 4 B/frame) to 0xF845..0xF847.
 */
static void audio_asrc_configure(uint32_t in_rate_hz) {
    XREG16(REG_ASRC_IN_RATE)    = (uint16_t)in_rate_hz;
    XREG(REG_ASRC_IN_RATE + 2u) = (uint8_t)(in_rate_hz >> 16);

    XREG16(REG_ASRC_OUT_RATE)    = (uint16_t)ASRC_OUT_RATE;
    XREG(REG_ASRC_OUT_RATE + 2u) = (uint8_t)(ASRC_OUT_RATE >> 16);

    if (in_rate_hz == ASRC_OUT_RATE) {
        XREG(REG_ASRC_CTRL) |= 0x08u; /* bypass */
    } else {
        XREG(REG_ASRC_CTRL) = (XREG(REG_ASRC_CTRL) | 0x01u) & (uint8_t)~0x08u; /* ASRC active */
    }
}

/* Standard rates, each used below its limit (Hz). No smaller units: this runs in the 10 Hz poll, and one
 * more 32-bit division made it long enough for the 2560x1440 genlock to miss output VSYNCs */
static const __code struct { uint32_t below, rate; } audio_rates[] = {
    { 38000uL, 32000uL }, { 46000uL, 44100uL }, { 68000uL, 48000uL }, { 92000uL, 88200uL },
    { 136000uL, 96000uL }, { 184000uL, 176400uL }, { 0uL, 192000uL }
};
#define AUDIO_RATES_LAST (sizeof(audio_rates) / sizeof(audio_rates[0]) - 1u) /* anything above */

static uint32_t audio_detect_hdmi_rate(void) {
    uint32_t cts = dwc_hdmi_read32(HDMI_PDEC_ACR_CTS) & 0x000FFFFFuL;
    uint32_t n   = dwc_hdmi_read32(HDMI_PDEC_ACR_N) & 0x000FFFFFuL;
    uint32_t ckm = dwc_hdmi_read32(HDMI_CKM_RESULT);
    uint32_t clk_rate = ckm & 0xFFFFuL;
    uint32_t tmds_khz;
    uint32_t cts_div16;
    uint32_t fs_hz;
    uint8_t  i = 0u;

    if (cts < 1000uL || n < 100uL || clk_rate < 800uL) {
        return 48000uL;
    }

    /*
     * Overflow-safe 32-bit HDMI ACR formula:
     *   tmds_khz = (clk_rate * 375) >> 6        (<= 300,000)
     *   fs_hz = (tmds_khz * 1000 * N) / (128 * CTS)
     *         = (((tmds_khz * 125) / (CTS >> 4)) * N) >> 8
     */
    tmds_khz  = (clk_rate * 375uL) >> 6;
    cts_div16 = cts >> 4;
    fs_hz     = (tmds_khz * 125uL) / cts_div16;
    video_genlock_poll();                    /* a 32-bit division takes ~0.3 ms */
    fs_hz     = (fs_hz * n) >> 8;

    while (i < AUDIO_RATES_LAST && fs_hz >= audio_rates[i].below) i++;
    return audio_rates[i].rate;
}

/* Follow the source's sample rate */
static uint32_t audio_update_rate(void) {
    uint32_t rate = audio_detect_hdmi_rate();
    if (rate != audio_last_rate) {
        audio_last_rate = rate;
        audio_asrc_configure(rate);
    }
    return rate;
}

/*
 * Audio clock servo. The device's 48 kHz audio clock (0xF084..0xF086 divider, N/M with
 * N = 0xF084, M = 0xF086[1:0]:0xF085, 64/625 nominal) is crystal derived and runs a few
 * ppm off the host's USB frame clock (+36 ppm on the test rig). Nothing in the audio path
 * absorbs that: a FIFO after the ASRC fills from the stream start (~181 samples of slack)
 * and then drops one sample every 1 / (48000 x offset). The servo measures crystal time
 * (the 0xF051 tick) against DSTS.SOFFN, integrates samples produced minus samples consumed
 * since the stream start, and picks the N/M pair nearest to -gain x (low-passed error), so
 * the FIFO settles a few dozen samples from its start level. The SOFFN edge is timestamped,
 * so readings are exact to one tick (~22 samples), which the low-pass averages out; the
 * error itself is a difference of absolute counts and doesn't accumulate readout error.
 */
__xdata uint32_t t0_ticks;  /* Timer0 interrupts; only the ISR writes it */

/* The 0xF051..0xF054 timer raises the Timer0 interrupt; 0xF054 = 0 acknowledges it
 * (without that it re-fires at once). TL0/TH0 don't count on this core. */
void aclk_t0_isr(void) __interrupt(1) __naked {
    __asm
        push    acc
        push    psw
        push    dpl
        push    dph
        mov     dptr,#0xF054
        clr     a
        movx    @dptr,a
        mov     dptr,#_t0_ticks
        movx    a,@dptr
        add     a,#1
        movx    @dptr,a
        inc     dptr
        movx    a,@dptr
        addc    a,#0
        movx    @dptr,a
        inc     dptr
        movx    a,@dptr
        addc    a,#0
        movx    @dptr,a
        inc     dptr
        movx    a,@dptr
        addc    a,#0
        movx    @dptr,a
        pop     dph
        pop     dpl
        pop     psw
        pop     acc
        reti
    __endasm;
}

/* N, M and q = ppm x 2^20 / 10^6 relative to 64/625 (used to choose), ascending */
static const __code uint8_t  aclk_n[] = { 43, 73, 30, 77, 47, 64, 81, 17, 89, 72 };
static const __code uint16_t aclk_m[] = { 420, 713, 293, 752, 459, 625, 791, 166, 869, 703 };
static const __code int16_t  aclk_q[] = { -195, -161, -112, -65, -36, 0, 21, 99, 170, 186 };
/* exact: N/M / (64/625) - 1 = k / (64 M), k = 625 N - 64 M */
static const __code int8_t   aclk_k[] = { -5, -7, -2, -3, -1, 0, 1, 1, 9, 8 };
#define ACLK_NOM 5u
#define ACLK_CNT 10u
/* Timer tick: (reload + 1) x 1024 + 1 crystal (24 MHz) clocks, measured against SOF at
 * reloads 0..23 (the +1 fits to 1.015 clocks). Reload 0 (42.7 us) loses ticks while
 * interrupts are masked (-12 ppm); 10 = 469 us = 11265 clocks. A uframe is 3000 clocks. */
#define ACLK_RELOAD 10u
#define ACLK_PER    ((ACLK_RELOAD + 1u) * 1024u + 1u)

__xdata uint8_t  aclk_dbg_on = 1u;      /* 0 nominal divider, 1 servo, 2 manual (aclk_dbg_idx) */
__xdata uint8_t  aclk_dbg_idx = ACLK_NOM; /* current / manual table index */
__xdata uint16_t aclk_dbg_per = ACLK_PER; /* tick period, crystal clocks (0 = no servo math) */
__xdata uint8_t  aclk_dbg_shift = 12u;  /* gain: target = -(errf >> shift) q (~1.05 ppm); ~2 ppm/sample */
__xdata uint8_t  aclk_dbg_fshift = 4u;  /* error low-pass: 1 / 2^fshift per poll */
__xdata int32_t  aclk_dbg_errf;     /* filtered aclk_dbg_err */
__xdata int32_t  aclk_dbg_err;      /* device - host, crystal clocks x 16 (8000 = 1 sample, + = FIFO filling) */
__xdata int32_t  aclk_dbg_d;        /* last interval: crystal - host time, clocks */
__xdata uint32_t aclk_dbg_uf;     /* sum of measured intervals: uframes (write 0 to reset) */
__xdata uint32_t aclk_dbg_tk;     /*   ... and timer ticks */
__xdata uint8_t  aclk_dbg_skips;   /* intervals rejected (no SOF, wrap) */
__xdata uint8_t  aclk_dbg_edge;    /* polls spent waiting for the SOFFN edge (last) */
static __xdata uint8_t  aclk_valid;
static __xdata uint16_t aclk_uf;
static __xdata uint32_t aclk_t;
static __xdata int32_t  aclk_rem;
static __xdata uint8_t  aclk_cur = ACLK_NOM;

static uint32_t aclk_now(void) {
    uint8_t ea = EA;
    uint32_t t;
    EA = 0;
    t = t0_ticks;
    EA = ea;
    return t;
}

static void aclk_set(uint8_t i) {
    uint16_t m = aclk_m[i];
    if (i == aclk_cur) return;
    aclk_cur = i;
    XREG(0xF085) = (uint8_t)m;
    XREG(0xF086) = (uint8_t)(m >> 8);   /* M bits 9:8; bits 7:2 unused */
    XREG(0xF084) = aclk_n[i];
}

/* Call at stream start: the FIFO after the ASRC starts out centred */
static void aclk_restart(void) {
    aclk_dbg_err = 0;
    aclk_dbg_errf = 0;
    aclk_rem = 0;
}

static __xdata uint16_t aclk_duf;
static __xdata uint32_t aclk_dt;

/* Integrate one interval (aclk_duf uframes, aclk_dt ticks), exactly, in crystal clocks */
static uint8_t aclk_integrate(void) __reentrant {
    uint32_t c, h;
    if (aclk_dbg_per) {
        c = aclk_dt * aclk_dbg_per;                       /* crystal clocks */
        aclk_dbg_d = (int32_t)(c - (uint32_t)aclk_duf * 3000u);
        /* > 2 ticks (readout) + 0.4 % off: SOFFN wrapped (> 2 s gap) or stopped (U1/U2) */
        h = 2uL * aclk_dbg_per + (c >> 8);
        if (aclk_dbg_d > (int32_t)h || aclk_dbg_d < -(int32_t)h) return 0u;
        /* the device clock runs k / (64 M) faster than the crystal: x 16 = c k / (4 M),
         * remainder carried so the sum stays exact */
        {
            int32_t num = (int32_t)c * aclk_k[aclk_cur] + aclk_rem;
            int32_t den = (int32_t)aclk_m[aclk_cur] << 2;
            int32_t q = num / den;
            aclk_rem = num - q * den;
            aclk_dbg_err += (aclk_dbg_d << 4) + q;
        }
        aclk_dbg_errf += (aclk_dbg_err - aclk_dbg_errf) >> aclk_dbg_fshift;
    }
    if (aclk_duf <= 4000u) {             /* calibration sums (no wrap check without per) */
        aclk_dbg_uf += aclk_duf;
        aclk_dbg_tk += aclk_dt;
    }
    return 1u;
}

/* Table index nearest to target ppm = -(err >> shift). Leaf. */
static uint8_t aclk_choose(void) {
    int32_t target = -(aclk_dbg_errf >> aclk_dbg_shift);  /* q units */
    int16_t best = 0x7FFF, dd;
    uint8_t k, i = ACLK_NOM;
    if (target > 4000) target = 4000;
    else if (target < -4000) target = -4000;
    for (k = 0u; k < ACLK_CNT; k++) {
        dd = (int16_t)target - aclk_q[k];
        if (dd < 0) dd = -dd;
        if (dd < best) { best = dd; i = k; }
    }
    return i;
}

static void aclk_poll(void) {
    uint16_t uf;
    uint8_t  i;

    /* Timestamp the next SOFFN change (<= 125 us) */
    uf = dwc3_uframe();
    for (i = 0u; i < 200u; i++) {
        if (dwc3_uframe() != uf) break;
    }
    aclk_dt = aclk_now();
    aclk_dbg_edge = i;
    if (i == 200u) { aclk_valid = 0u; aclk_dbg_skips++; return; }   /* no SOFs (suspend) */
    uf = (uf + 1u) & 0x3FFFu;
    aclk_duf = (uf - aclk_uf) & 0x3FFFu;
    aclk_uf = uf;
    {   /* aclk_dt: now -> interval */
        uint32_t t = aclk_dt;
        aclk_dt -= aclk_t;
        aclk_t = t;
    }
    if (!aclk_valid) { aclk_valid = 1u; return; }
    /* The interval is measured, only math is left (~0.5 ms): don't keep the genlock waiting */
    video_genlock_poll();
    if (aclk_duf == 0u || !aclk_integrate()) { aclk_dbg_skips++; return; }
    video_genlock_poll();

    i = ACLK_NOM;
    if (aclk_dbg_on == 2u) {
        i = (aclk_dbg_idx < ACLK_CNT) ? aclk_dbg_idx : ACLK_NOM;
    } else if (aclk_dbg_on == 1u && aclk_dbg_per) {
        i = aclk_choose();
    }
    if (aclk_dbg_on != 2u) aclk_dbg_idx = i;
    aclk_set(i);
}


static const __code regop_t audio_init_table[] = {
    /* 1. Initialize MS2130 audio I2S/FIFO bridge (0xF0A0..0xF0B6) */
    REG_SET(0xF0B1, 0xF3),
    REG_WR (0xF0B2, 0x0F),
    REG_WR (0xF0B3, 0x00),
    REG_WR (0xF0B4, 0xFF),
    REG_WR (0xF0B5, 0x1F),
    REG_WR (0xF0B6, 0xDF),
    REG_CLR(0xF0B1, 0x02),
    REG_SET(0xF0B0, 0x01),

    REG_WR (0xF0A0, 0x09),
    REG_WR (0xF0A1, 0x80),
    REG_WR (0xF0A2, 0x08),         /* bit 3 must stay set (0 = silent) */
    REG_WR (REG_AUD_GAIN, 0xFF),   /* 0 dB */
    REG_WR (0xF0A4, 0x08),
    REG_WR (0xF0A5, 0x00),

    /* 2. Enable audio clocks & HDMI->USB audio routing */
    REG_SET(0xF00D, 0x04),
    REG_SET(0xF061, 0x40),
    REG_SET(0xF098, 0x11),
    REG_WR (0xF084, 0x40),
    REG_WR (0xF085, 0x71),
    REG_WR (0xF086, 0x02),
    REG_END
};

void audio_init(void) {
    audio_muted = 0u;
    audio_streaming = 0u;
    run_table(audio_init_table);

    /* 3. Stop hardware audio packetizer and zero ping-pong SRAM 0xF000..0xF3FF */
    XREG(REG_AUD_PKT_CTRL) = AUD_PKT_STOP;
    for (uint16_t off = 0; off < 0x0400u; off += 4u) {
        dwc3_mem_write32((uint16_t)(DWC3_DMA_AUDIO_BUF + off), 0uL);
    }

    /* 4. Configure default 48 kHz HDMI audio -> 48 kHz UAC ASRC */
    audio_asrc_configure(48000uL);

    /* 5. Timer tick (0xF051..0xF054, raises the Timer0 interrupt) as the audio clock
     * servo's crystal time base; set up like stock (0xF051 off, reload, ack, on) */
    XREG(0xF051) = 0x00u;
    XREG(0xF052) = (uint8_t)ACLK_RELOAD;
    XREG(0xF053) = (uint8_t)(ACLK_RELOAD >> 8);
    XREG(0xF054) = 0x00u;
    XREG(0xF051) = 0x01u;
    TR0 = 1;
    ET0 = 1;
    EA = 1;
}

void audio_on_hdmi_lock(void) {
    /* Mute HDMI RX audio during FIFO reset pulse to prevent clicks/pops on mode switches.
     * Keep the MS2130 ASRC (0xF841), I2S bridge (0xF0B1), and 0xF100 packetizer running
     * continuously so DWC3 Isoch IN EP 5 never starves or loses TRB ring phase. */
    dwc_hdmi_mod32(HDMI_AUD_MUTE_CTRL, HDMI_AUD_MUTE_MASK, HDMI_AUD_MUTE_MASK);

    /* Pulse HDMI RX audio FIFO reset & enable audio wrapper clock */
    dwc_hdmi_mod32(HDMI_AUD_FIFO_CTRL, 0x00000001uL, 0x00000001uL);
    XREG(0xFC3B) &= (uint8_t)~0x01;
    delay_ms_approx(2u);
    dwc_hdmi_mod32(HDMI_AUD_FIFO_CTRL, 0x00000001uL, 0x00000000uL);
    XREG(0xFC3B) |= 0x01;

    /* Detect HDMI ACR sample rate & update ASRC only if the rate actually changed */
    audio_update_rate();

    /* Cleanly tear down EP 5 + 0xF100 so DWC3 re-arms with a fresh TRB ring & uframe
     * on the next XFERNOTREADY (~1 ms later), preventing silent 0-byte Isoch stalls
     * after cross-band TMDS PHY relocks (e.g. 1080p <-> 480p). */
    if (audio_streaming) {
        audio_stream_stop();
    }

    /* Release the RX mute bits again (UAC mute is the 0xF0A3 gain, see audio_set_mute) */
    dwc_hdmi_mod32(HDMI_AUD_MUTE_CTRL, HDMI_AUD_MUTE_MASK, 0x00000000uL);
}

void audio_on_hdmi_unlock(void) {
    /* Mute HDMI RX audio output while no signal so there is no static/noise */
    dwc_hdmi_mod32(HDMI_AUD_MUTE_CTRL, HDMI_AUD_MUTE_MASK, HDMI_AUD_MUTE_MASK);
}

uint8_t audio_poll_rate(void) {
    uint32_t rate = audio_update_rate();
    uint16_t fill;
    uint8_t  sts;

    video_genlock_poll();                    /* that took ~0.4 ms */
    if (aud_recover_holdoff) aud_recover_holdoff--;
    fill = (uint16_t)(dwc_hdmi_read32(HDMI_AUD_FIFO_FILL) & 0xFFFFuL);
    sts  = XREG(HDMI_AUD_FIFO_STS);
    aud_health = (rate > 48000uL) ? 0x02u : 0u;

    /* If HDMI RX audio FIFO latched full/overflowed (e.g. cold boot into 480p),
     * pulse FIFO reset cleanly so audio recovers automatically within ~100 ms. */
    if (fill >= 0x01F0u) {
        aud_wedge_ticks = 0u;
        audio_on_hdmi_lock();
        return 0u;
    }

    /*
     * Wedged RX audio FIFO: sample packets arrive (PDEC_AUD_STS bit 7) but the FIFO stays
     * empty with its under/overflow flags latched (0xE27C = 0x1D instead of 0x06). An
     * 88.2..192 kHz stream does this (the MS2130 audio path only handles <= 48 kHz; the
     * EDIDs don't offer more) and it stays wedged after the source goes back to 48 kHz.
     * FIFO reset, DMI resets, mute and ASRC toggles don't clear it; re-running the RX PHY
     * CDR init does (it costs a video glitch), so only try at <= 48 kHz, after ~0.5 s,
     * at most every ~3 s.
     */
    if ((XREG(HDMI_PDEC_AUD_STS) & 0x80u) && fill == 0u && (sts & 0x18u)) {
        aud_health |= 0x01u;
        if (rate <= 48000uL && !aud_recover_holdoff && ++aud_wedge_ticks >= 5u) {
            aud_wedge_ticks = 0u;
            aud_recover_holdoff = 30u;
            aud_dbg_recovers++;
            return 1u;
        }
    } else {
        aud_wedge_ticks = 0u;
    }
    return 0u;
}


__xdata uint8_t aud_dbg_end_timeouts; /* EP 5 End Transfers that never completed */
static __xdata uint8_t aud_ending_ticks;

void audio_watchdog_poll(void) {
    aclk_poll();
    /* EP 5 End Transfer is issued async (CmdIOC). If its EPCMDCMPLT never arrives
     * within ~500 ms, drop the pending state so audio can re-arm below. */
    if (dwc3_ep_isoch_in_is_ending()) {
        if (++aud_ending_ticks >= 5u) {
            aud_ending_ticks = 0u;
            aud_dbg_end_timeouts++;
            dwc3_ep_isoch_in_force_end_done();
        } else {
            return;
        }
    } else {
        aud_ending_ticks = 0u;
    }
    /* Self-healing safety net (runs at ~10 Hz regardless of HDMI lock): if host
     * has UAC alt 1 active but Isoch EP 5 is idle (e.g. missed XFERNOTREADY or
     * transient Bus Expiry), reset EP 5 via CLEARSTALL so DWC3 fires a fresh
     * 16-bit uFrame XFERNOTREADY on the next 1 ms poll. */
    if (usb_hid_audio_alt() == 1u && !dwc3_ep_isoch_in_is_active() && !dwc3_ep_isoch_in_is_ending()) {
        dwc3_ep_cmd0(DWC3_EP_ISOCH_IN_PHYS, DWC3_DEPCMD_CLEARSTALL);
    }
}

void audio_stream_start(uint16_t cur_uframe) {
    if (audio_streaming) return;
    if (dwc3_ep_isoch_in_is_ending()) return;

    audio_streaming = 1u;
    aclk_restart();

    /* 1. Reset & configure Hardware Audio Packetizer (0xF100..0xF109) */
    XREG16(REG_PKT_EVT_BASE_L) = DWC3_DMA_EVT_BUF;
    XREG(REG_AUD_PKT_CTRL)     = AUD_PKT_STOP;

    XREG16(REG_AUD_PKT_BASE_L) = DWC3_DMA_AUDIO_BUF;
    XREG16(REG_AUD_PKT_SIZE_L) = 0x0400u; /* Total ping-pong size (1024 B) */
    XREG16(REG_AUD_PKT_LEN_L)  = 0x00C0u; /* Isoch packet size (192 B = 1 ms @ 48 kHz 16b 2ch) */
    XREG16(REG_AUD_PKT_TRB_L)  = DWC3_DMA_AUDIO_TRB;

    /* 2. Pre-populate circular 3-TRB Isochronous ring in DWC3 SRAM while 0xF100=0 */
    dwc3_ep_isoch_in_prepare_hw_ring();

    /* 3. Enable hardware audio packetizer & immediately kick Isoch DEPSTRTXFER */
    XREG(REG_AUD_PKT_CTRL) = AUD_PKT_RUN;
    dwc3_ep_isoch_in_kick_hw_ring(cur_uframe);
    if (!dwc3_ep_isoch_in_is_active()) {
        /* DEPSTRTXFER failed (e.g. Bus Expiry): reset state so next XFERNOTREADY retries */
        audio_streaming = 0u;
        XREG(REG_AUD_PKT_CTRL) = AUD_PKT_STOP;
    }
}

void audio_stream_stop(void) {
    audio_streaming = 0u;
    XREG(REG_AUD_PKT_CTRL) = AUD_PKT_STOP;
    dwc3_ep_isoch_in_stop();
}

void audio_on_xfer_complete(void) {
    /* Isoch IN transfer ended (e.g. missed microframe during TMDS band switch):
     * clear state so the next XFERNOTREADY cleanly re-arms EP 5 + 0xF100. */
    dwc3_ep_isoch_in_on_xfer_complete();
    audio_streaming = 0u;
    XREG(REG_AUD_PKT_CTRL) = AUD_PKT_STOP;
}

void audio_on_xfer_not_ready(uint16_t cur_uframe) {
    if (audio_streaming) {
        /* Active Isoch ring expired/starved (e.g. during 32 ms cross-band TMDS PHY relock):
         * cleanly issue DEPENDXFER so the next XFERNOTREADY (~1 ms later) re-arms EP 5
         * with a fresh TRB ring and current microframe. */
        audio_stream_stop();
    } else {
        audio_stream_start(cur_uframe);
    }
}

static void audio_apply_gain(void) {
    XREG(REG_AUD_GAIN) = audio_muted ? 0u : audio_vol_gain[audio_vol_db];
}

void audio_set_mute(uint8_t muted) {
    /* The 0xE260 bits 10:1 "mute" doesn't silence the UAC path (audio passed unchanged
     * with 0xE260 = 0x7FF), so UAC mute zeroes the 0xF0A3 gain instead. */
    audio_muted = muted ? 1u : 0u;
    audio_apply_gain();
}

uint8_t audio_get_mute(void) {
    return audio_muted;
}

void audio_set_volume(int16_t vol) {
    /* round to whole dB (vol is <= 0 in 1/256 dB) and clamp to 0..40 dB attenuation */
    int16_t db = (vol >= 0) ? 0 : (int16_t)((-(int32_t)vol + 128) >> 8);
    if (db > 40) db = 40;
    audio_vol_db = (uint8_t)db;
    audio_apply_gain();
}

int16_t audio_get_volume(void) {
    return (int16_t)(-(int16_t)audio_vol_db * 256);
}

uint8_t audio_get_gain(void) {
    return XREG(REG_AUD_GAIN);
}

uint8_t audio_get_health(void) {
    return aud_health;
}

uint8_t audio_get_fifo_sts(void) {
    return XREG(HDMI_AUD_FIFO_STS);
}

uint32_t audio_get_rate(void) {
    return audio_last_rate;
}

uint8_t audio_is_streaming(void) {
    return audio_streaming;
}
