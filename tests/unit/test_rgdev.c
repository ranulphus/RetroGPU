/* test_rgdev.c - RetroGPU's device choice (hal/src/rg/device.c): DGL_DEVICE
 * by name, or the first device whose probe succeeds; the reasons given. */
#include "unit.h"
#include "rg/device.h"
#include "mga/hal.h"                    /* (vbe_wait_hook) */
#include <string.h>

static int mga_ok, virge_ok, tnt2_ok, r128_ok, radeon_ok, savage_ok, sis_ok, pm2_ok, soft_ok, probes;
static int probe_mga(void) { probes++; if (!mga_ok) rg_set_error("no Matrox card"); return mga_ok ? 0 : -1; }
static int probe_soft(void) { probes++; return soft_ok ? 0 : -1; }
static int probe_virge(void) { probes++; return virge_ok ? 0 : -1; }
static int probe_tnt2(void) { probes++; return tnt2_ok ? 0 : -1; }
static int probe_r128(void) { probes++; return r128_ok ? 0 : -1; }
static int probe_radeon(void) { probes++; return radeon_ok ? 0 : -1; }
static int probe_savage(void) { probes++; return savage_ok ? 0 : -1; }
static int probe_sis(void) { probes++; return sis_ok ? 0 : -1; }
static int pm2_stop;                    /* (the Permedia 2 left with its VGA off: RG_PROBE_STOP) */
static int probe_pm2(void)
{
    probes++;
    if (pm2_stop) {
        rg_set_error("the Permedia 2's VGA is off");
        return RG_PROBE_STOP;
    }
    return pm2_ok ? 0 : -1;
}

const rg_device rg_mga_device = { .name = "mga", .probe = probe_mga };
const rg_device rg_virge_device = { .name = "s3", .probe = probe_virge };
const rg_device rg_tnt2_device = { .name = "nvidia", .probe = probe_tnt2 };
const rg_device rg_r128_device = { .name = "rage", .probe = probe_r128 };
const rg_device rg_radeon_device = { .name = "radeon", .probe = probe_radeon };
const rg_device rg_savage_device = { .name = "savage", .probe = probe_savage };
const rg_device rg_sis6326_device = { .name = "sis", .probe = probe_sis };
const rg_device rg_pm2_device = { .name = "3dlabs", .probe = probe_pm2 };
static int probe_mem(void) { probes++; return 0; }
const rg_device rg_mem_device = { .name = "mem", .flags = RG_DEV_BY_NAME, .probe = probe_mem };
static int probe_vbe(void) { probes++; return 0; }
const rg_device rg_vbe_device = { .name = "vbe", .flags = RG_DEV_BY_NAME, .probe = probe_vbe };
static const rg_device soft = { .name = "soft", .probe = probe_soft };
void (*vbe_wait_hook)(void);           /* (the HAL's, in vbe.c, which this test doesn't link: rg_set_wait_hook sets it) */

static void hook(void) { }
static char logged[256];
static void log_line(const char *line) { strncpy(logged, line, sizeof logged - 1); }

int unit_main(void)
{
    const rg_device *const two[] = { &rg_mga_device, &soft };

    /* The build's own list: the Matrox device, then the ViRGE/DX's, the TNT2's, the Rage 128's, the Radeon's. */
    mga_ok = 1;
    CHECK(rg_choose(NULL) == &rg_mga_device);
    CHECK(rg_choose("") == &rg_mga_device);
    CHECK(rg_choose("mga") == &rg_mga_device);
    mga_ok = 0;
    CHECK(rg_choose(NULL) == NULL);
    CHECK_STR(rg_error(), "no Matrox card");     /* (each probe's reason; the ViRGE's fake gives none) */
    CHECK(rg_choose("soft") == NULL);
    CHECK_STR(rg_error(), "DGL-DEVICE soft: not built");
    virge_ok = 1;
    CHECK(rg_choose(NULL) == &rg_virge_device);  /* (no Matrox card: the next that probes) */
    CHECK(rg_choose("s3") == &rg_virge_device);
    mga_ok = 1;
    CHECK(rg_choose(NULL) == &rg_mga_device);    /* (both: the Matrox one first) */
    CHECK(rg_window_device() == NULL);           /* (no fake has window_ok) */
    mga_ok = 0, virge_ok = 0, tnt2_ok = 1;
    CHECK(rg_choose(NULL) == &rg_tnt2_device);   /* (neither of those: the TNT2's) */
    CHECK(rg_choose("nvidia") == &rg_tnt2_device);
    virge_ok = 1;
    CHECK(rg_choose(NULL) == &rg_virge_device);  /* (the ViRGE/DX's before it) */
    virge_ok = 0, r128_ok = 1;
    CHECK(rg_choose(NULL) == &rg_tnt2_device);   /* (the TNT2's before the Rage 128's) */
    tnt2_ok = 0;
    CHECK(rg_choose(NULL) == &rg_r128_device);   /* (none before it: the Rage 128's) */
    CHECK(rg_choose("rage") == &rg_r128_device);
    radeon_ok = 1;
    CHECK(rg_choose(NULL) == &rg_r128_device);   /* (the Rage 128's before the Radeon's) */
    r128_ok = 0;
    CHECK(rg_choose(NULL) == &rg_radeon_device); /* (none before it: the Radeon's) */
    CHECK(rg_choose("radeon") == &rg_radeon_device);
    radeon_ok = 0;
    /* The SiS 6326's after the Savage4's, before the TNT2's */
    sis_ok = 1;
    CHECK(rg_choose(NULL) == &rg_sis6326_device);
    CHECK(rg_choose("sis") == &rg_sis6326_device);
    savage_ok = 1;
    CHECK(rg_choose(NULL) == &rg_savage_device);
    savage_ok = 0, tnt2_ok = 1;
    CHECK(rg_choose(NULL) == &rg_sis6326_device);
    sis_ok = 0;
    CHECK(rg_choose(NULL) == &rg_tnt2_device);
    tnt2_ok = 0;
    /* the Permedia 2's: after the Savage4's and the SiS 6326's, before the TNT2's */
    pm2_ok = 1, tnt2_ok = 1;
    CHECK(rg_choose(NULL) == &rg_pm2_device);
    CHECK(rg_choose("3dlabs") == &rg_pm2_device);
    sis_ok = 1;
    CHECK(rg_choose(NULL) == &rg_sis6326_device);
    sis_ok = 0, savage_ok = 1;
    CHECK(rg_choose(NULL) == &rg_savage_device);
    savage_ok = 0, pm2_ok = 0, tnt2_ok = 0;
    CHECK(rg_choose("3dlabs") == NULL);             /* (named, but it doesn't probe) */
    CHECK(rg_choose(NULL) == NULL);              /* (the memory device only by name, though it would probe) */
    CHECK(rg_choose("mem") == &rg_mem_device);
    CHECK(rg_choose("vbe") == &rg_vbe_device);   /* (the VBE device too: by name, or DOS-GL's fallback) */
    mga_ok = 1;
    virge_ok = 0;

    /* A probe's stop (the Permedia 2's VGA off): no later device is probed (the VBE device's INT 10h would hang the
       PC), and every later choice fails with its reason, by name too (DOS-GL's fallback to VBE) */
    mga_ok = 0, tnt2_ok = 1, pm2_stop = 1;
    probes = 0;
    CHECK(rg_choose(NULL) == NULL);
    CHECK_STR(rg_error(), "the Permedia 2's VGA is off");
    CHECK_EQ(probes, 5);                        /* (the Matrox, ViRGE, Savage4, SiS 6326 and Permedia 2 devices: not the TNT2) */
    CHECK(rg_choose("vbe") == NULL);
    CHECK(rg_choose("nvidia") == NULL);
    CHECK_STR(rg_error(), "the Permedia 2's VGA is off");
    CHECK_EQ(probes, 5);
    rg_choose_reset();
    pm2_stop = 0, tnt2_ok = 0;
    CHECK(rg_choose("vbe") == &rg_vbe_device);
    mga_ok = 1;

    /* The devices' old names (before the families' rename, docs/families.md): DGL_DEVICE takes them still */
    CHECK_STR(rg_device_alias("virge"), "s3");
    CHECK_STR(rg_device_alias("sis6326"), "sis");
    CHECK_STR(rg_device_alias("pm2"), "3dlabs");
    CHECK_STR(rg_device_alias("tnt2"), "nvidia");
    CHECK_STR(rg_device_alias("r128"), "rage");
    CHECK_STR(rg_device_alias("mga"), "mga");
    CHECK(rg_device_alias(NULL) == NULL);
    virge_ok = 1, sis_ok = 1, pm2_ok = 1, tnt2_ok = 1, r128_ok = 1;
    CHECK(rg_choose("virge") == &rg_virge_device);
    CHECK(rg_choose("sis6326") == &rg_sis6326_device);
    CHECK(rg_choose("pm2") == &rg_pm2_device);
    CHECK(rg_choose("tnt2") == &rg_tnt2_device);
    CHECK(rg_choose("r128") == &rg_r128_device);
    virge_ok = 0, sis_ok = 0, pm2_ok = 0, tnt2_ok = 0, r128_ok = 0;
    CHECK(rg_choose("tnt2") == NULL);            /* (named, but it doesn't probe) */
    CHECK(rg_choose("virge9") == NULL);
    CHECK_STR(rg_error(), "DGL-DEVICE virge9: not built");

    /* A longer list: by name, or the first that probes, in order. */
    mga_ok = 0, soft_ok = 1;
    CHECK(rg_choose_from(two, 2, NULL) == &soft);
    mga_ok = 1;
    probes = 0;
    CHECK(rg_choose_from(two, 2, NULL) == &rg_mga_device);
    CHECK_EQ(probes, 1);                        /* (the first that works: the rest are not probed) */
    CHECK(rg_choose_from(two, 2, "soft") == &soft);
    soft_ok = 0;
    CHECK(rg_choose_from(two, 2, "soft") == NULL);

    /* The log: nothing until a logger is set, then each line whole. */
    rg_logf("DGL-X %d", 1);
    CHECK_STR(logged, "");
    rg_set_log(log_line);
    RG_ERR("DGL-WARP tris=%lu", 42ul);
    CHECK_STR(logged, "DGL-WARP tris=42");
    rg_set_log(NULL);

    /* The wait hook DOS-GL hands the HAL's BIOS calls (dglSetWaitHook), and its removal. */
    rg_set_wait_hook(hook);
    CHECK(vbe_wait_hook == hook);
    rg_set_wait_hook(NULL);
    CHECK(vbe_wait_hook == NULL);
    return 0;
}
