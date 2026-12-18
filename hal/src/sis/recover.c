/* recover.c - the SiS 6326's 2D engine found stuck, and the steps that may bring it back (docs/sis.md, "The
 * stuck engine").
 *
 * The P3, 2026-12-11 (df75fa1): every program found the engine busy straight after its mode set, before any command
 * of its own: 82AA = 8030 (command 1: the hardware queue empty, the engine idle, the last command a plain blit) but
 * 8284 D31 set ("Enhanced Color Expansion Busy", the data sheet's; read only) and 8280 D31 too (reserved), their
 * address bits a depth buffer's fill at 12C000. It lasted across programs, the BIOS's mode sets and GLOS's
 * sessions. 380ea39's GLBENCH showed what it was: 3D drawing sets 8284 D31 with no 2D command at all, and only an
 * expansion clears it; queue.c now counts it only while an expansion of ours is out, so that alone is no longer
 * "stuck". These steps stay for an engine whose 82AB D6 says busy. Neither the data sheet nor X.Org's or Utah-GLX's
 * drivers have an engine reset, and the layer never uses CPU-driven source data (SR0B D0 stays clear), so no
 * command can be waiting for dwords. These steps are tried in order, safest first, each until the engine reads
 * idle:
 *   1 a wait of a few hundred milliseconds more;
 *   2 8284 written back with its own address (a register write, no command);
 *   3 a one-row fill of 8 bytes in the staging area (off screen): an ordinary command through the engine;
 *   4 an 8-pixel enhanced colour expansion there, from 8 zero bytes in the staging area: one more of the kind
 *     the busy bit names, run to its end;
 *   5 the 3D engine on and off again (SR39 D2), as found after;
 *   6 the engine's registers off and on (SR27 D6);
 *   7 the Turbo Queue on and off (SR2C, SR27 D7), as found after;
 *   8 the sequencer's synchronous reset (SR00 D1 low a moment), as found after.
 * The layer's own registers are left as each step found them; sis_unmap puts back the rest as the program found
 * it. */
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"

int sis_auto_recover = 1;
int sis_found_stuck;
const char *sis_recovered_by;
const char *const sis_recover_steps[SIS_RECOVER_STEPS + 1] = {
    "idle already", "a wait of 0.3 s", "8284 written back", "a fill in the staging area",
    "an enhanced colour expansion in the staging area", "the 3D engine on and off (SR39 D2)",
    "the engine's registers off and on (SR27 D6)", "the Turbo Queue on and off (SR27 D7)",
    "the sequencer's synchronous reset (SR00)" };

/* (idle by queue.c's rule: 8284 D31 only while an expansion of ours is out) */
void sis_engine_read(sis_engine_state *s)
{
    s->cmd = sis_rd16(SIS_2D_CMD);
    s->src = sis_rd32(SIS_2D_SRC);
    s->dst = sis_rd32(SIS_2D_DST);
    s->tstatus = sis_rd32(SIS_3D_STATUS);
    s->idle = !sis_busy_now();
}

/* Idle twice in a row within polls polls (no clock: a stuck engine is what this looks for) */
int sis_engine_settled(uint32_t polls)
{
    sis_engine_state s;
    uint32_t i;
    int run = 0;
    for (i = 0; i < polls; i++) {
        sis_engine_read(&s);
        if (s.idle && ++run >= 2)
            return 1;
        if (!s.idle)
            run = 0;
    }
    return 0;
}

/* One 2D command's registers written as sis_2d_issue writes them, without its idle wait (the engine reads busy:
 * that's why we are here); widths and heights as counts */
static void raw_command(uint32_t src, uint32_t dst, uint16_t spitch, uint16_t dpitch, uint16_t wbytes, uint16_t h,
                        uint16_t cmd)
{
    sis_wr32(SIS_2D_SRC, src);
    sis_wr32(SIS_2D_DST, dst);
    sis_wr32(SIS_2D_PITCH, (uint32_t)dpitch << 16 | spitch);
    sis_wr32(SIS_2D_WH, (uint32_t)(h - 1u) << 16 | (uint32_t)(wbytes - 1u));
    sis_wr32(SIS_2D_FG, SIS_ROP_S << 24);
    sis_wr32(SIS_2D_BG, SIS_ROP_S << 24);
    sis_wr16(SIS_2D_CMD, cmd);
    (void)sis_rd32(SIS_2D_QSTATUS);
}

static void step(int n)
{
    const int bytes = sis.mode_bpp == 8 ? 1 : sis.mode_bpp == 24 ? 3 : 2;
    switch (n) {
    case 1:
        break;                              /* (the settle after it is the wait: a longer one) */
    case 2: {
        const uint32_t dst = sis_rd32(SIS_2D_DST) & 0x003FFFFFu;
        sis_wr32(SIS_2D_DST, dst);
        break;
    }
    case 3:
        raw_command(0, SIS_STAGING_OFF + 0xFF00u, 8, 8, 8, 1,
                    SIS_CMD_BLT | SIS_CMD_SRC_BG | SIS_CMD_XINC | SIS_CMD_YINC);
        break;
    case 4: {
        volatile uint32_t *z = (volatile uint32_t *)sis_card(SIS_STAGING_OFF + 0xFE00u);
        if (z)
            z[0] = 0, z[1] = 0;
        raw_command(SIS_STAGING_OFF + 0xFE00u, SIS_STAGING_OFF + 0xFF00u, 8, (uint16_t)(8 * bytes),
                    (uint16_t)(8 * bytes), 1,
                    SIS_CMD_COLEXP | SIS_CMD_ECE | SIS_CMD_SRC_FG | SIS_CMD_PAT_BG | SIS_CMD_XINC | SIS_CMD_YINC);
        sis_ece_pending = 1;
        break;
    }
    case 5: {
        const uint8_t v = sis_sr_read(SIS_SR_3D);
        sis_sr_write(SIS_SR_3D, (uint8_t)(v | 0x04));
        sys_delay_us(2000);
        sis_sr_write(SIS_SR_3D, v);
        break;
    }
    case 6: {
        const uint8_t v = sis_sr_read(SIS_SR_ENGINE);
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)(v & ~0x40));
        sys_delay_us(2000);
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)(v | 0x40));
        break;
    }
    case 7: {
        const uint8_t v = sis_sr_read(SIS_SR_ENGINE), base = sis_sr_read(SIS_SR_TQ_BASE);
        sis_sr_write(SIS_SR_TQ_BASE, (uint8_t)(SIS_TQ_OFF >> 15));
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)(v | 0x80));
        sys_delay_us(2000);
        sis_sr_write(SIS_SR_ENGINE, v);
        sis_sr_write(SIS_SR_TQ_BASE, base);
        break;
    }
    default: {                              /* 8: the sequencer (SR00 D1 low: a synchronous reset) */
        const uint8_t v = sis_sr_read(0x00);
        sis_sr_write(0x00, (uint8_t)(v & ~0x02));
        sys_delay_us(1000);
        sis_sr_write(0x00, v | 0x03);
        break;
    }
    }
}

/* 8284 D31 left set by 3D drawing, cleared before 2D work by step 4's expansion in the staging area (the one thing
 * the P3 has seen clear it), then waited for: 1 done, 0 nothing to do, -1 the engine stopped */
uint32_t sis_ece_flushes;

int sis_ece_flush(void)
{
    if (!sis.mmio || !sis.mode_bpp || sis_dead || !(sis_rd32(SIS_2D_DST) & SIS_2D_ECE_BUSY))
        return 0;
    if (sis_sync(SIS_WAIT_US) < 0)
        return -1;
    step(4);
    sis_ece_flushes++;
    return sis_sync(SIS_WAIT_US) < 0 ? -1 : 1;
}

int sis_recover(void (*log)(int n, const sis_engine_state *before, const sis_engine_state *after, int idle))
{
    sis_engine_state before, after;
    int n;
    if (!sis.mmio || !sis.mode_bpp)
        return -1;
    if (sis_engine_settled(20000))
        return 0;
    for (n = 1; n <= SIS_RECOVER_STEPS; n++) {
        int ok;
        sis_engine_read(&before);
        step(n);
        ok = sis_engine_settled(n == 1 ? 300000u : 50000u);
        sis_engine_read(&after);
        if (log)
            log(n, &before, &after, ok);
        if (ok) {
            sis_dead = 0;
            sis_recovered_by = sis_recover_steps[n];
            return n;
        }
    }
    return -1;
}
