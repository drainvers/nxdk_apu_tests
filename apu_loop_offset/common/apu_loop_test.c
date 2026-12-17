// SPDX-License-Identifier: MIT
//
// APU voice processor test: a looping buffer voice whose loop offset (LBO)
// lies past its end offset (EBO). xemu issue #361 (Deadly Skies hangs).
//
// The variant is chosen at compile time by the including main.c:
//   TEST_NAME  short name shown on screen
//   TEST_LBO   loop offset to program (EBO is always TEST_EBO)
//
// What the test does:
//   1. Finds the MCPX APU through PCI config space (00:05.0, 10DE:01B0)
//      and maps its MMIO BAR.
//   2. Builds a voice array, an input SGE table and one 4 KiB page of
//      16-bit mono PCM in contiguous uncached memory, and points the APU at
//      them.
//   3. Programs one 2D looping buffer voice through the front-end PIO
//      methods (the same methods DirectSound uses) and turns it on.
//   4. For a few seconds, watches the APU sample counter (XGSCNT) and the
//      voice's current offset (CBO), which the voice processor writes back
//      to the voice structure in memory.
//   5. Only if CBO is still climbing past EBO: keeps watching for up to 7
//      minutes to see whether the 24-bit CBO counter wraps at 0xFFFFFF and
//      what the voice does after that (the "long run").
//   6. Sends a VOICE_LOCK method. In xemu builds without the #361 fix this
//      deadlocks the whole emulator when the voice processor is stuck.
//
// Everything shown on screen, plus the full poll-by-poll trace, also goes to
// E:\xemu361\<TEST_NAME>.txt (see report_log.c).
//
// Register offsets, method numbers and field layouts are copied from xemu's
// hw/xbox/mcpx/apu/apu_regs.h. The SECTL XCNTMODE value is NOT known from
// any reference: xemu only checks that it is non-zero. See README.md.

#include "text8x8.c" // textPrint(): 8x8 font, replaces debugPrint()
#include "report_log.c" // report(), logPrint(): screen + E:\xemu361 log
#include <hal/video.h>
#include <hal/xbox.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>

#ifndef TEST_NAME
#error "TEST_NAME must be defined by the variant's main.c"
#endif
#ifndef TEST_LBO
#error "TEST_LBO must be defined by the variant's main.c"
#endif

// ---------------------------------------------------------------------------
// Test parameters

#define NUM_SAMPLES 2048 // one 4 KiB page of 16-bit mono samples
#define TEST_EBO (NUM_SAMPLES - 1)
#define TEST_VOICE 128 // a 2D voice (handles < 64 are 3D/HRTF voices)
#define WATCH_MS 3000
#define POLL_MS 5

// Long run: only when CBO is still climbing past EBO after WATCH_MS, as it
// would if the voice processor's 24-bit CBO counter just counts on. From
// LBO 0x800 it takes about 349 s at 48 kHz to reach 0xFFFFFF and wrap.
#define LONG_MS 420000 // give up after 7 minutes
#define LONG_SCREEN_ROW_MS 30000 // one row on screen every 30 s
#define LONG_LOG_ROW_MS 1000 // one row in the log every second
#define LONG_AFTER_WRAP_MS 5000 // keep watching 5 s after a wrap
#define LONG_STOPPED_MS 2000 // CBO unchanged this long: it stopped

#define TEST_REVISION 2 // bump when the test or its output changes

// One poll of the short run, kept in memory and written to the log after
// the run so that file I/O does not disturb the polling.
typedef struct {
    DWORD t;
    uint32_t xgs;
    uint32_t state;
    uint32_t offset;
} TraceRow;
static TraceRow g_trace[WATCH_MS / POLL_MS + 200];

// ---------------------------------------------------------------------------
// MCPX APU, from xemu hw/xbox/mcpx/apu/apu_regs.h

#define APU_PCI_BUS 0
#define APU_PCI_SLOT 5 // device 5, function 0
#define APU_PCI_ID 0x01B010DEu // device 0x01B0, vendor 0x10DE
#define APU_MMIO_SIZE 0x80000

#define NV_PAPU_IEN 0x00001004
#define NV_PAPU_FECTL 0x00001100
#define NV_PAPU_FECTL_FEMETHMODE_FREE_RUNNING 0x00000000
#define NV_PAPU_FETFORCE1 0x00001504
#define NV_PAPU_SECTL 0x00002000
#define NV_PAPU_SECTL_XCNTMODE 0x00000018
#define NV_PAPU_XGSCNT 0x0000200C
#define NV_PAPU_VPVADDR 0x0000202C
#define NV_PAPU_VPSGEADDR 0x00002030
#define NV_PAPU_VPSSLADDR 0x00002034
#define NV_PAPU_TVL2D 0x00002054
#define NV_PAPU_CVL2D 0x00002058
#define NV_PAPU_NVL2D 0x0000205C
#define NV_PAPU_TVL3D 0x00002060
#define NV_PAPU_CVL3D 0x00002064
#define NV_PAPU_NVL3D 0x00002068
#define NV_PAPU_TVLMP 0x0000206C
#define NV_PAPU_CVLMP 0x00002070
#define NV_PAPU_NVLMP 0x00002074

#define APU_VP_BASE 0x20000 // front-end PIO methods
#define APU_GP_BASE 0x30000
#define APU_EP_BASE 0x50000
#define NV_PAPU_GPRST 0x0000FFFC // relative to the GP block
#define NV_PAPU_EPRST 0x0000FFFC // relative to the EP block

#define NV1BA0_PIO_FREE 0x00000010
#define NV1BA0_PIO_SET_ANTECEDENT_VOICE 0x00000120
#define NV1BA0_PIO_SET_ANTECEDENT_VOICE_LIST_2D_TOP 1
#define NV1BA0_PIO_VOICE_ON 0x00000124
#define NV1BA0_PIO_SET_CURRENT_VOICE 0x000002F8
#define NV1BA0_PIO_VOICE_LOCK 0x000002FC
#define NV1BA0_PIO_SET_VOICE_CFG_VBIN 0x00000300
#define NV1BA0_PIO_SET_VOICE_CFG_FMT 0x00000304
#define NV1BA0_PIO_SET_VOICE_CFG_ENV0 0x00000308
#define NV1BA0_PIO_SET_VOICE_CFG_ENVA 0x0000030C
#define NV1BA0_PIO_SET_VOICE_CFG_ENV1 0x00000310
#define NV1BA0_PIO_SET_VOICE_CFG_ENVF 0x00000314
#define NV1BA0_PIO_SET_VOICE_CFG_MISC 0x00000318
#define NV1BA0_PIO_SET_VOICE_TAR_VOLA 0x00000360
#define NV1BA0_PIO_SET_VOICE_TAR_VOLB 0x00000364
#define NV1BA0_PIO_SET_VOICE_TAR_VOLC 0x00000368
#define NV1BA0_PIO_SET_VOICE_LFO_ENV 0x0000036C
#define NV1BA0_PIO_SET_VOICE_TAR_FCA 0x00000374
#define NV1BA0_PIO_SET_VOICE_TAR_FCB 0x00000378
#define NV1BA0_PIO_SET_VOICE_TAR_PITCH 0x0000037C
#define NV1BA0_PIO_SET_VOICE_CFG_BUF_BASE 0x000003A0
#define NV1BA0_PIO_SET_VOICE_CFG_BUF_LBO 0x000003A4
#define NV1BA0_PIO_SET_VOICE_BUF_CBO 0x000003D8
#define NV1BA0_PIO_SET_VOICE_CFG_BUF_EBO 0x000003DC
#define NV1BA0_PIO_SET_CURRENT_INBUF_SGE 0x00000804
#define NV1BA0_PIO_SET_CURRENT_INBUF_SGE_OFFSET 0x00000808

// Voice structure (NV_PAVS_*), 0x80 bytes per voice
#define NV_PAVS_SIZE 0x00000080
#define NV_PAVS_VOICE_PAR_STATE 0x00000054
#define NV_PAVS_VOICE_PAR_STATE_ACTIVE_VOICE (1u << 21)
#define NV_PAVS_VOICE_PAR_STATE_EFCUR_SUSTAIN 5
#define NV_PAVS_VOICE_PAR_OFFSET 0x00000058
#define NV_PAVS_VOICE_PAR_OFFSET_CBO 0x00FFFFFF
#define MCPX_HW_MAX_VOICES 256

#define FMT_LOOP (1u << 25)
#define FMT_SAMPLE_SIZE_S16 (1u << 28)
#define FMT_CONTAINER_SIZE_B16 (1u << 30)

#define VOICE_ON_ENVA_SHIFT 28
#define ENVA_SUSTAINLEVEL_SHIFT 24

// Volumes are attenuation in 1/64 dB; 0xFFF mutes.
#define VOL_12DB 0x300
#define VOL_MUTE 0xFFF

// ---------------------------------------------------------------------------

static volatile uint32_t *g_apu;

static uint32_t apu_rd(uint32_t off) { return g_apu[off / 4]; }
static void apu_wr(uint32_t off, uint32_t v) { g_apu[off / 4] = v; }

static int g_pio_waits_timed_out;

// Write a front-end method. Wait for FIFO space first; xemu always reports
// space, real hardware may not.
static void pio(uint32_t method, uint32_t value)
{
    for (int i = 0; i < 100000; i++) {
        if (apu_rd(APU_VP_BASE + NV1BA0_PIO_FREE) != 0) {
            apu_wr(APU_VP_BASE + method, value);
            return;
        }
    }
    g_pio_waits_timed_out++;
    apu_wr(APU_VP_BASE + method, value);
}

static void *alloc_dma(SIZE_T size)
{
    void *p = MmAllocateContiguousMemoryEx(size, 0, 0x03FFFFFF, 4096,
                                           PAGE_READWRITE | PAGE_NOCACHE);
    if (p) {
        memset(p, 0, size);
    }
    return p;
}

static void halt(void)
{
    log_close();
    while (true) {
        Sleep(1000);
    }
}

// Write the short run's trace to the log in one go: one row per poll.
static void log_trace(int trace_len)
{
    static char text[sizeof(g_trace) / sizeof(g_trace[0]) * 48 + 512];
    size_t used = snprintf(text, sizeof(text),
                           "trace (every %d ms): t_ms xgscnt cbo active "
                           "par_state par_offset\n",
                           POLL_MS);
    for (int i = 0; i < trace_len && used < sizeof(text); i++) {
        const TraceRow *r = &g_trace[i];
        used += snprintf(text + used, sizeof(text) - used,
                         "%5lu %08lX %06lX %d %08lX %08lX\n", r->t,
                         (unsigned long)r->xgs,
                         (unsigned long)(r->offset &
                                         NV_PAVS_VOICE_PAR_OFFSET_CBO),
                         (r->state & NV_PAVS_VOICE_PAR_STATE_ACTIVE_VOICE) != 0,
                         (unsigned long)r->state, (unsigned long)r->offset);
    }
    log_write(text);
    log_flush();
}

// Keep watching a voice whose CBO is climbing past EBO, to see whether the
// 24-bit counter wraps at 0xFFFFFF and what the voice does after that.
// Returns the last CBO seen.
static uint32_t long_run(volatile uint32_t *voffset,
                         volatile uint32_t *vstate, uint32_t cbo_prev)
{
    report("long run: CBO is still climbing past EBO.\n");
    report("watching up to %d s for a wrap (about 6 min)...\n",
           LONG_MS / 1000);
    logPrint("long run (one row per second): t_s xgscnt cbo active\n");
    logPrint("CBO jumps backwards are logged as events. CBO is polled "
             "every %d ms\n(about %d samples), so the value before a "
             "jump is only close to where it\nreally turned.\n",
             POLL_MS, POLL_MS * 48);
    log_flush();

    DWORD start = GetTickCount();
    DWORD elapsed = 0, next_log = 0, next_screen = LONG_SCREEN_ROW_MS;
    DWORD last_move = 0, wrap_t = 0;
    uint32_t wrap_from = 0, wrap_to = 0, max_after_wrap = 0;
    int wraps_after = 0;
    bool wrapped = false, active = true, stopped = false;

    while (elapsed < LONG_MS) {
        Sleep(POLL_MS);
        elapsed = GetTickCount() - start;
        uint32_t xgs = apu_rd(NV_PAPU_XGSCNT);
        uint32_t cbo = *voffset & NV_PAVS_VOICE_PAR_OFFSET_CBO;
        active = (*vstate & NV_PAVS_VOICE_PAR_STATE_ACTIVE_VOICE) != 0;

        if (cbo != cbo_prev) {
            last_move = elapsed;
        }
        if (cbo < cbo_prev) {
            logPrint("event t=%lu ms: CBO %06lX -> %06lX\n", elapsed,
                     (unsigned long)cbo_prev, (unsigned long)cbo);
            if (!wrapped) {
                wrapped = true;
                wrap_t = elapsed;
                wrap_from = cbo_prev;
                wrap_to = cbo;
            } else {
                wraps_after++;
            }
        }
        if (wrapped && cbo > max_after_wrap) {
            max_after_wrap = cbo;
        }
        if (elapsed >= next_log) {
            logPrint("%4lu %08lX %06lX %d\n", elapsed / 1000,
                     (unsigned long)xgs, (unsigned long)cbo, active);
            next_log += LONG_LOG_ROW_MS;
        }
        if (elapsed >= next_screen) {
            textPrint(" t=%3lus CBO=%06X act=%d\n", elapsed / 1000,
                      (unsigned)cbo, active);
            log_flush();
            next_screen += LONG_SCREEN_ROW_MS;
        }
        cbo_prev = cbo;

        if (!active) {
            break;
        }
        if (elapsed - last_move >= LONG_STOPPED_MS) {
            stopped = true;
            break;
        }
        if (wrapped && elapsed - wrap_t >= LONG_AFTER_WRAP_MS) {
            break;
        }
    }

    if (wrapped) {
        report("CBO wrapped at t=%lus: %06X -> %06X\n", wrap_t / 1000,
               (unsigned)wrap_from, (unsigned)wrap_to);
        if (max_after_wrap <= TEST_EBO && wraps_after > 0) {
            report("long run verdict: wrapped, then looped in the buffer\n");
        } else if (max_after_wrap > TEST_EBO) {
            report("long run verdict: wrapped, played the buffer,\n"
                   "then went past EBO again (CBO %06X)\n",
                   (unsigned)max_after_wrap);
        } else {
            report("long run verdict: wrapped; see the log\n");
        }
    } else if (!active) {
        report("long run verdict: voice stopped at t=%lus, CBO=%06X\n",
               elapsed / 1000, (unsigned)cbo_prev);
    } else if (stopped) {
        report("long run verdict: CBO stopped at %06X (t=%lus)\n",
               (unsigned)cbo_prev, elapsed / 1000);
    } else {
        report("long run verdict: no wrap in %d s, CBO=%06X\n",
               LONG_MS / 1000, (unsigned)cbo_prev);
    }
    log_flush();
    return cbo_prev;
}

int main(void)
{
    XVideoSetMode(640, 480, 32, REFRESH_DEFAULT);

    // textPrint() fits 43 lines of 73 characters and clears the screen when
    // it is full, so keep the whole report within one screen, including the
    // long run. The log gets the same lines plus the full trace.
    const char *log_error = log_open(TEST_NAME);

    report("xemu #361 APU loop test: %s (rev %d)\n", TEST_NAME,
           TEST_REVISION);
    report("voice %d S16 loop, EBO=%06X LBO=%06X\n", TEST_VOICE,
           (unsigned)TEST_EBO, (unsigned)TEST_LBO);
    report("kernel %u.%u.%u.%u, MCP rev %02X, GPU rev %02X\n",
           XboxKrnlVersion.Major, XboxKrnlVersion.Minor, XboxKrnlVersion.Build,
           XboxKrnlVersion.Qfe, XboxHardwareInfo.McpRevision,
           XboxHardwareInfo.GpuRevision);
    if (log_error) {
        textPrint("log: not written (%s)\n", log_error);
    } else {
        textPrint("log: %s\n", g_log_path);
    }
    logPrint("hardware info flags %08lX\n", XboxHardwareInfo.Flags);
    log_flush();

    // 1. Find and map the APU
    ULONG id = 0, bar0 = 0;
    HalReadWritePCISpace(APU_PCI_BUS, APU_PCI_SLOT, 0x00, &id, 4, FALSE);
    HalReadWritePCISpace(APU_PCI_BUS, APU_PCI_SLOT, 0x10, &bar0, 4, FALSE);
    if (id != APU_PCI_ID) {
        report("RESULT: ERROR - no MCPX APU at 00:05.0 (id %08lX)\n", id);
        halt();
    }
    bar0 &= ~0xFu;
    ULONG pci_class_rev = 0;
    HalReadWritePCISpace(APU_PCI_BUS, APU_PCI_SLOT, 0x08, &pci_class_rev, 4,
                         FALSE);
    logPrint("APU PCI id %08lX, class/revision %08lX, BAR0 %08lX\n", id,
             pci_class_rev, bar0);
    g_apu = MmMapIoSpace(bar0, APU_MMIO_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
    if (!g_apu) {
        report("RESULT: ERROR - MmMapIoSpace(0x%08lX) failed\n", bar0);
        halt();
    }

    // 2. Memory for the voice processor
    uint8_t *voices = alloc_dma(MCPX_HW_MAX_VOICES * NV_PAVS_SIZE);
    uint32_t *sge = alloc_dma(4096);
    uint32_t *ssl = alloc_dma(4096);
    int16_t *pcm = alloc_dma(4096);
    if (!voices || !sge || !ssl || !pcm) {
        report("RESULT: ERROR - out of contiguous memory\n");
        halt();
    }
    for (int i = 0; i < NUM_SAMPLES; i++) { // quiet triangle wave
        int t = i % 64;
        pcm[i] = (int16_t)((t < 32 ? t : 64 - t) * 256 - 4096);
    }
    volatile uint32_t *vstate =
        (volatile uint32_t *)(voices + TEST_VOICE * NV_PAVS_SIZE +
                              NV_PAVS_VOICE_PAR_STATE);
    volatile uint32_t *voffset =
        (volatile uint32_t *)(voices + TEST_VOICE * NV_PAVS_SIZE +
                              NV_PAVS_VOICE_PAR_OFFSET);

    report("APU %08lX voices %08lX PCM %08lX\n", bar0,
               MmGetPhysicalAddress(voices), MmGetPhysicalAddress(pcm));

    // Stop the synthesis engine and DSPs while setting up
    apu_wr(NV_PAPU_SECTL, 0);
    apu_wr(NV_PAPU_IEN, 0);
    apu_wr(APU_GP_BASE + NV_PAPU_GPRST, 0);
    apu_wr(APU_EP_BASE + NV_PAPU_EPRST, 0);
    apu_wr(NV_PAPU_FECTL, NV_PAPU_FECTL_FEMETHMODE_FREE_RUNNING);
    apu_wr(NV_PAPU_FETFORCE1, 0);
    apu_wr(NV_PAPU_VPVADDR, MmGetPhysicalAddress(voices));
    apu_wr(NV_PAPU_VPSGEADDR, MmGetPhysicalAddress(sge));
    apu_wr(NV_PAPU_VPSSLADDR, MmGetPhysicalAddress(ssl));
    apu_wr(NV_PAPU_TVL2D, 0xFFFF);
    apu_wr(NV_PAPU_CVL2D, 0xFFFF);
    apu_wr(NV_PAPU_NVL2D, 0xFFFF);
    apu_wr(NV_PAPU_TVL3D, 0xFFFF);
    apu_wr(NV_PAPU_CVL3D, 0xFFFF);
    apu_wr(NV_PAPU_NVL3D, 0xFFFF);
    apu_wr(NV_PAPU_TVLMP, 0xFFFF);
    apu_wr(NV_PAPU_CVLMP, 0xFFFF);
    apu_wr(NV_PAPU_NVLMP, 0xFFFF);

    // 3. Program the voice
    pio(NV1BA0_PIO_SET_CURRENT_INBUF_SGE, 0);
    pio(NV1BA0_PIO_SET_CURRENT_INBUF_SGE_OFFSET,
        MmGetPhysicalAddress(pcm) & 0xFFFFF000);

    pio(NV1BA0_PIO_SET_CURRENT_VOICE, TEST_VOICE);
    pio(NV1BA0_PIO_VOICE_LOCK, 1);
    pio(NV1BA0_PIO_SET_VOICE_CFG_VBIN, 0);
    pio(NV1BA0_PIO_SET_VOICE_CFG_FMT,
        FMT_CONTAINER_SIZE_B16 | FMT_SAMPLE_SIZE_S16 | FMT_LOOP);
    pio(NV1BA0_PIO_SET_VOICE_CFG_ENV0, 0);
    pio(NV1BA0_PIO_SET_VOICE_CFG_ENVA, 0xFFu << ENVA_SUSTAINLEVEL_SHIFT);
    pio(NV1BA0_PIO_SET_VOICE_CFG_ENV1, 0);
    pio(NV1BA0_PIO_SET_VOICE_CFG_ENVF, 0);
    pio(NV1BA0_PIO_SET_VOICE_CFG_MISC, 0);
    pio(NV1BA0_PIO_SET_VOICE_TAR_VOLA, (VOL_12DB << 4) | (VOL_12DB << 20) |
                                           0x000F000F); // vol 6/7 bits 3:0
    pio(NV1BA0_PIO_SET_VOICE_TAR_VOLB, (VOL_MUTE << 4) | (VOL_MUTE << 20) |
                                           0x000F000F); // vol 6/7 bits 7:4
    pio(NV1BA0_PIO_SET_VOICE_TAR_VOLC, (VOL_MUTE << 4) | (VOL_MUTE << 20) |
                                           0x000F000F); // vol 6/7 bits 11:8
    pio(NV1BA0_PIO_SET_VOICE_LFO_ENV, 0);
    pio(NV1BA0_PIO_SET_VOICE_TAR_FCA, 0);
    pio(NV1BA0_PIO_SET_VOICE_TAR_FCB, 0);
    pio(NV1BA0_PIO_SET_VOICE_TAR_PITCH, 0); // 48 kHz
    pio(NV1BA0_PIO_SET_VOICE_CFG_BUF_BASE, 0);
    pio(NV1BA0_PIO_SET_VOICE_CFG_BUF_LBO, TEST_LBO);
    pio(NV1BA0_PIO_SET_VOICE_CFG_BUF_EBO, TEST_EBO);
    pio(NV1BA0_PIO_SET_VOICE_BUF_CBO, 0);
    pio(NV1BA0_PIO_VOICE_LOCK, 0);

    pio(NV1BA0_PIO_SET_ANTECEDENT_VOICE,
        (NV1BA0_PIO_SET_ANTECEDENT_VOICE_LIST_2D_TOP << 16) | 0xFFFF);
    pio(NV1BA0_PIO_VOICE_ON,
        TEST_VOICE |
            (NV_PAVS_VOICE_PAR_STATE_EFCUR_SUSTAIN << VOICE_ON_ENVA_SHIFT));

    // Start the synthesis engine. XCNTMODE value: see README.md.
    apu_wr(NV_PAPU_SECTL, NV_PAPU_SECTL_XCNTMODE);

    // 4. Watch the voice
    report("watching %d ms:\n", WATCH_MS);
    uint32_t xgs_first = apu_rd(NV_PAPU_XGSCNT);
    uint32_t xgs_prev = xgs_first;
    uint32_t cbo_prev = *voffset & NV_PAVS_VOICE_PAR_OFFSET_CBO;
    uint32_t cbo_min = cbo_prev, cbo_max = cbo_prev;
    uint32_t cbo_first_past_ebo = 0;
    int wraps = 0, out_of_range = 0, polls = 0, xgs_stalled_polls = 0;
    int stall_run = 0, longest_stall_run = 0, trace_len = 0;
    bool went_inactive = false, active = true;
    DWORD start = GetTickCount(), next_row = start;

    while (GetTickCount() - start < WATCH_MS) {
        Sleep(POLL_MS);
        polls++;
        uint32_t xgs = apu_rd(NV_PAPU_XGSCNT);
        uint32_t state = *vstate;
        uint32_t offset = *voffset;
        uint32_t cbo = offset & NV_PAVS_VOICE_PAR_OFFSET_CBO;
        active = (state & NV_PAVS_VOICE_PAR_STATE_ACTIVE_VOICE) != 0;

        if (trace_len < (int)(sizeof(g_trace) / sizeof(g_trace[0]))) {
            g_trace[trace_len++] =
                (TraceRow){ GetTickCount() - start, xgs, state, offset };
        }
        if (xgs == xgs_prev) {
            xgs_stalled_polls++;
            stall_run++;
            longest_stall_run = stall_run > longest_stall_run
                                    ? stall_run
                                    : longest_stall_run;
        } else {
            stall_run = 0;
        }
        if (cbo < cbo_prev) {
            wraps++;
        }
        if (cbo > TEST_EBO) {
            if (out_of_range == 0) {
                cbo_first_past_ebo = cbo;
            }
            out_of_range++;
        }
        cbo_min = cbo < cbo_min ? cbo : cbo_min;
        cbo_max = cbo > cbo_max ? cbo : cbo_max;
        went_inactive |= !active;

        if (GetTickCount() >= next_row) {
            textPrint(" t=%4lu XGS=%08X CBO=%06X act=%d\n",
                      GetTickCount() - start, (unsigned)xgs, (unsigned)cbo,
                      active);
            next_row += 1000;
        }
        xgs_prev = xgs;
        cbo_prev = cbo;
    }
    log_trace(trace_len);

    bool apu_ran = xgs_prev != xgs_first;
    bool apu_stalled = apu_ran && longest_stall_run * POLL_MS >= 1000;
    bool looped_in_range = wraps > 0 && cbo_max <= TEST_EBO;
    bool stuck_out_of_range = (cbo_prev > TEST_EBO) && !went_inactive;
    // Still moving past EBO: the 24-bit CBO counter may just be counting on
    bool climbing = apu_ran && !apu_stalled && active &&
                    cbo_prev > TEST_EBO && cbo_prev != cbo_first_past_ebo;

    report("XGSCNT +%u, longest stall %d ms\n",
           (unsigned)(xgs_prev - xgs_first), longest_stall_run * POLL_MS);
    report("CBO %06X..%06X wraps %d past-EBO %d/%d\n", (unsigned)cbo_min,
           (unsigned)cbo_max, wraps, out_of_range, polls);
    if (g_pio_waits_timed_out) {
        report("warning: %d PIO writes saw no FIFO space\n",
               g_pio_waits_timed_out);
    }

    const char *behaviour;
    if (!apu_ran) {
        behaviour = "APU never advanced (setup rejected?)";
    } else if (apu_stalled) {
        behaviour = "APU STALLED: sample counter stopped";
    } else if (looped_in_range) {
        behaviour = "voice looped inside the buffer";
    } else if (climbing) {
        behaviour = "CBO counting up past EBO";
    } else if (stuck_out_of_range) {
        behaviour = "voice stuck with CBO past EBO";
    } else if (went_inactive) {
        behaviour = "voice stopped (inactive)";
    } else {
        behaviour = "other: see the CBO trace";
    }
    report("observed: %s\n", behaviour);

    // If CBO is still moving past EBO, the counter may wrap at 0xFFFFFF
    // minutes later. Watch for that (only in that case).
    if (climbing) {
        cbo_prev = long_run(voffset, vstate, cbo_prev);
    }

    // 6. Deadlock probe. On xemu without the #361 fix, a stuck voice keeps
    // the APU lock held, and this VOICE_LOCK then blocks the emulated CPU
    // while it holds QEMU's global lock: the whole emulator freezes.
    report("probing VOICE_LOCK; if nothing follows,\n");
    report("the emulator deadlocked (xemu #361).\n");
    log_flush();
    Sleep(1000); // let the text reach the screen first
    pio(NV1BA0_PIO_SET_CURRENT_VOICE, TEST_VOICE);
    pio(NV1BA0_PIO_VOICE_LOCK, 1);
    pio(NV1BA0_PIO_VOICE_LOCK, 0);
    report("VOICE_LOCK returned: no deadlock\n");

    // Stop the APU and empty the voice list so nothing keeps running
    apu_wr(NV_PAPU_SECTL, 0);
    apu_wr(NV_PAPU_TVL2D, 0xFFFF);

    bool pass;
    if (TEST_LBO <= TEST_EBO) {
        // Control: a valid loop must play and wrap inside the buffer
        pass = apu_ran && !apu_stalled && looped_in_range;
    } else {
        // LBO past EBO: on an emulator, passing means "did not hang". The
        // observed behaviour is informational; compare it with hardware.
        pass = apu_ran && !apu_stalled;
    }
    report("RESULT: %s [%s]\n", pass ? "PASS" : "FAIL", TEST_NAME);
    report("ran=%d stalled=%d wraps=%d cbo_end=%06X\n", apu_ran, apu_stalled,
           wraps, (unsigned)cbo_prev);
    if (g_log_write_failed) {
        textPrint("log: a write failed, the log is incomplete\n");
    } else if (!log_error) {
        textPrint("log complete: %s\n", g_log_path);
    }

    halt();
    return 0;
}
