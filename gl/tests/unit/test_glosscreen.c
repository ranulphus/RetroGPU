/* test_glosscreen.c - a full-screen open on a Permedia 2 whose VGA is off under GLOS (W5 step 8; RetroGPU's
 * docs/glwin-w5.md). GLOS draws its desktop in its own modes with the card's VGA off (ChipConfig bit 1), and a program
 * started full screen from it finds it off; the probe refuses (no BIOS call: INT 10h on a VGA-off Permedia 2 hung
 * bench E). DOS-GL's dglEnumModes (src/dgl/device.c) and dglInit's full-screen choice (glos.c's dgl_glos_screen), with
 * RetroGPU's real chooser (hal/src/rg/device.c) and the Permedia 2 device's real probe and rg_pm2_glos_screen
 * (hal/src/rg/3dlabs.c, included: its table renamed, the test's own holding the probe, so only the probe's path needs
 * the layer), on a model of the card's ChipConfig, a fake GLOS (present or not; its INT 10h turning the VGA on, or
 * not) and fake other devices (a window device among them):
 * - plain DOS: the refusal (whole, in rg_error's 160 bytes), no INT 10h, no later device probed (the VBE device's INT
 *   10h would hang);
 * - GLOS, the screen wanted (DGL_FULLSCREEN=1; or no window device; DGL_DEVICE=3dlabs too): one INT 10h 0003h before
 *   the card is probed again, a line saying so, then the card chosen and its modes listed;
 * - GLOS, the VGA on already: no INT 10h;
 * - GLOS, the VGA still off after it: refused with the reason that GLOS didn't switch (whole, in rg_error's 160
 *   bytes), every later choice too, never a second INT 10h, no later device probed;
 * - GLOS, windowed (a window device, DGL_FULLSCREEN unset or 0): the window's sizes, the card never probed, no INT 10h;
 *   dglGetDeviceInfo before dglInit (a windowed program may ask first): the plain choice, refused, no INT 10h. */
#include "unit.h"
#include "../../src/dgl/dgl.h"
#include "mga/sys.h"
#include "3dlabs/pm2.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define rg_pm2_device rg_pm2_device_real
#include "../../../hal/src/rg/3dlabs.c"
#undef rg_pm2_device

/* ---- The event log: the card's map and unmap, GLOS's INT 10h, in order --------------------------------------- */
static char ev[512];
static void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void note(const char *fmt, ...)
{
    char s[64];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    if (strlen(ev) + strlen(s) + 2 < sizeof ev) {
        if (ev[0])
            strcat(ev, " ");
        strcat(ev, s);
    }
}

/* ---- The card (chip.c's calls as the probe makes them): found on PCI, mapped, its ChipConfig ------------------- */
pm2_chip pm2;
int pm2_dead;
static uint32_t r0[16];
static uint32_t chip_config;                    /* bit 1: the VGA on */

int pm2_find(void)
{
    memset(&pm2, 0, sizeof pm2);
    pm2.vendor = PM2_PCI_VENDOR_TI, pm2.device_id = PM2_PCI_TVP4020, pm2.revision = 1;
    pm2.pci_command = 0x0003, pm2.r0_phys = 0xE0000000u, pm2.fb_phys = 0xE1000000u;
    return 0;
}
int pm2_map(void)
{
    note("map");
    pm2.r0 = r0, pm2.vram_bytes = 4u << 20;
    return 0;
}
const char *pm2_map_why(void) { return "mapped"; }
void pm2_unmap(void)
{
    note("unmap");
    pm2.r0 = NULL;
}
uint32_t pm2_chip_config(void) { return pm2.r0 ? chip_config : 0; }
int pm2_vga_on(void) { return (pm2_chip_config() & PM2_CC_VGA_ENABLE) != 0; }
int pm2_ports_real(uint8_t *was, uint8_t *seen)
{
    *was = 0, *seen = 0xA5;                     /* (the system VM's: real ports) */
    return 1;
}

/* ---- GLOS: there or not; its INT 10h handler (display_quiet) turning the VGA on (its text mode) or not ---------- */
static int glos, glos_switches, int10s;

int rg_glos_present(void) { return glos; }

int sys_rm_int(uint8_t intno, sys_rmregs *r)
{
    note("int%02x:%04lx", intno, (unsigned long)(r->eax & 0xFFFFu));
    if (intno == 0x10)
        int10s++;
    if (glos && glos_switches && intno == 0x10 && (r->eax & 0xFFFFu) == 0x0003u)
        chip_config |= PM2_CC_VGA_ENABLE;
    return 0;
}

/* ---- The other devices, in the chooser's list: none found; one offers a GLOS window (the desktop's) ------------- */
static int win_offered, later_probes, pm2_probes;
static int probe_none(void) { return -1; }
static int probe_later(void)                    /* (after the Permedia 2's in the list: never while it stops) */
{
    later_probes++;
    return -1;
}
static int probe_vbe(void)
{
    later_probes++;
    return 0;
}
static int desk_window_ok(void) { return win_offered; }
static int desk_window_modes(rg_mode *out, int max)
{
    int i;
    for (i = 0; i < 2 && i < max; i++) {
        memset(&out[i], 0, sizeof out[i]);
        out[i].width = 320 * (i + 1), out[i].height = 240 * (i + 1), out[i].color_bits = 16;
    }
    return 2;
}
static int pm2_probe(void)                      /* (the device's own probe, counted) */
{
    pm2_probes++;
    return probe();
}
static int pm2_modes(rg_mode *out, int max)
{
    (void)max;
    memset(out, 0, sizeof *out);
    out->width = 640, out->height = 480, out->color_bits = 16;
    return 1;
}
const rg_device rg_mga_device = { .name = "mga", .probe = probe_none, .window_ok = desk_window_ok,
                                  .window_modes = desk_window_modes };
const rg_device rg_virge_device = { .name = "s3", .probe = probe_none };
const rg_device rg_savage_device = { .name = "savage", .probe = probe_none };
const rg_device rg_sis6326_device = { .name = "sis", .probe = probe_none };
const rg_device rg_pm2_device = { .name = "3dlabs", .probe = pm2_probe, .modes = pm2_modes, .info = get_info };
const rg_device rg_tnt2_device = { .name = "nvidia", .probe = probe_later };
const rg_device rg_r128_device = { .name = "rage", .probe = probe_later };
const rg_device rg_radeon_device = { .name = "radeon", .probe = probe_later };
const rg_device rg_vbe_device = { .name = "vbe", .flags = RG_DEV_BY_NAME, .probe = probe_vbe };
const rg_device rg_mem_device = { .name = "mem", .flags = RG_DEV_BY_NAME, .probe = probe_later };
void (*vbe_wait_hook)(void);                    /* (the HAL's vbe.c, not linked: rg_set_wait_hook's) */

/* ---- DOS-GL's side that isn't linked ------------------------------------------------------------------------- */
const rg_device *dgl_dev;                       /* (context.c's) */
dgl_context dgl_ctx;
static char err[256];
void dgl_set_error(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, sizeof err, fmt, ap);
    va_end(ap);
}
void dgl_clock_start(void) { }
/* context.c's, the back end's test aside (the Permedia 2 and the VBE device have one): DGL_DEVICE's, else the first
   card that probes, else the VBE device */
const rg_device *dgl_pick_device(void)
{
    const char *want = getenv("DGL_DEVICE");
    const rg_device *d = rg_choose(want), *v;
    if (want && *want)
        return d;
    if (!d && (v = rg_choose("vbe")) != NULL)
        d = v;
    return d;
}

static char logged[1024];
static void log_line(const char *line)
{
    if (strlen(logged) + strlen(line) + 2 < sizeof logged) {
        strcat(logged, line);
        strcat(logged, "\n");
    }
}

/* A run's start: GLOS or not (its INT 10h switching or not), the VGA on or off, DGL_FULLSCREEN, a window offered */
static void start(int glos_on, int switches, int vga_on, const char *fullscreen, int window)
{
    glos = glos_on, glos_switches = switches, win_offered = window;
    chip_config = 0x00000004u | (vga_on ? PM2_CC_VGA_ENABLE : 0u);    /* (the bench's 00000004 with the VGA off) */
    found = 0, mapped = 0;                      /* (3dlabs.c's: a new program) */
    rg_choose_reset();
    dgl_dev = NULL;
    int10s = later_probes = pm2_probes = 0;
    ev[0] = err[0] = logged[0] = 0;
    if (fullscreen)
        setenv("DGL_FULLSCREEN", fullscreen, 1);
    else
        unsetenv("DGL_FULLSCREEN");
    unsetenv("DGL_DEVICE");
}

/* (both whole in rg_error's 160 bytes, the instruction at their ends: 141 and 142 characters) */
#define OLD_REASON "the Permedia 2's VGA is off (ChipConfig 00000004), as a killed program leaves it: no BIOS call made " \
                   "(it would hang); switch the PC off and on"
#define GLOS_REASON "the Permedia 2's VGA is still off after INT 10h 0003h (ChipConfig 00000004): GLOS didn't switch to " \
                    "full screen (its text mode); nothing opened"
#define ASKED "DGL-PM2 VGA off under GLOS: asked GLOS for full screen (INT 10h 0003h)"

static void test_plain_dos(void)
{
    DGLMode m[8];
    /* no GLOS, so no window device: the screen, as on DOS, with or without DGL_FULLSCREEN */
    start(0, 1, 0, "1", 0);
    CHECK(dglEnumModes(m, 8) == 0);
    CHECK(int10s == 0);
    CHECK(strstr(err, OLD_REASON) != NULL);
    CHECK(strcmp(ev, "map unmap") == 0);        /* (probed once: no INT 10h, no second look) */
    CHECK(later_probes == 0);
    CHECK(dgl_glos_screen() == NULL);           /* dglInit's choice after it: the same */
    CHECK(int10s == 0 && later_probes == 0);
    CHECK(strcmp(rg_error(), OLD_REASON) == 0);
    CHECK(strstr(logged, "INT 10h") == NULL);
    start(0, 1, 0, NULL, 0);
    CHECK(dgl_glos_screen() == NULL);           /* (dglInit first) */
    CHECK(int10s == 0 && later_probes == 0);
    CHECK(strcmp(rg_error(), OLD_REASON) == 0);
}

static void test_glos_switches(void)
{
    DGLMode m[8];
    /* DGL_FULLSCREEN=1 with a window device there too: the program asked for the screen */
    start(1, 1, 0, "1", 1);
    CHECK(dglEnumModes(m, 8) == 1);
    CHECK(m[0].width == 640 && m[0].height == 480);
    CHECK(int10s == 1);
    CHECK(strcmp(ev, "map unmap int10:0003 map unmap map") == 0);  /* (refused, asked, read again, then found) */
    CHECK(dgl_dev == &rg_pm2_device);
    CHECK(found == 1 && mapped == 1);
    CHECK(strstr(logged, ASKED "\n") != NULL);
    CHECK(later_probes == 0);
    CHECK(pm2_probes == 3);                     /* (the choice's twice, then dglEnumModes' own) */
    CHECK(dglGetDeviceInfo() != NULL && dglGetDeviceInfo()->device_id == PM2_PCI_TVP4020);  /* (the card's, after) */
    CHECK(int10s == 1);
    /* dglInit first (no dglEnumModes before it) */
    start(1, 1, 0, "1", 0);
    CHECK(dgl_glos_screen() == &rg_pm2_device);
    CHECK(int10s == 1);
    /* no window device and no DGL_FULLSCREEN: the screen too (dglInit's choice as well) */
    start(1, 1, 0, NULL, 0);
    CHECK(dglEnumModes(m, 8) == 1);
    CHECK(int10s == 1 && dgl_dev == &rg_pm2_device);
    /* DGL_DEVICE naming the card */
    start(1, 1, 0, "1", 0);
    setenv("DGL_DEVICE", "3dlabs", 1);
    CHECK(dglEnumModes(m, 8) == 1);
    CHECK(int10s == 1 && dgl_dev == &rg_pm2_device);
    unsetenv("DGL_DEVICE");
    /* the VGA on already (a take made before): no INT 10h */
    start(1, 1, 1, "1", 0);
    CHECK(dglEnumModes(m, 8) == 1);
    CHECK(int10s == 0 && strcmp(ev, "map") == 0);
    CHECK(strstr(logged, "INT 10h") == NULL);
}

static void test_glos_does_not_switch(void)
{
    DGLMode m[8];
    start(1, 0, 0, "1", 0);
    CHECK(dglEnumModes(m, 8) == 0);
    CHECK(int10s == 1);
    CHECK(strcmp(ev, "map unmap int10:0003 map unmap") == 0);
    CHECK(strcmp(err, GLOS_REASON) == 0);
    CHECK(strstr(logged, ASKED "\n") != NULL);
    CHECK(strstr(logged, "DGL-ERR pm2: " GLOS_REASON "\n") != NULL);
    CHECK(later_probes == 0);
    CHECK(found == RG_PROBE_STOP && mapped == 0);
    /* dglInit's choice afterwards: the same reason, no second INT 10h, no later device */
    CHECK(dgl_glos_screen() == NULL);
    CHECK(int10s == 1);
    CHECK(strcmp(rg_error(), GLOS_REASON) == 0);
    CHECK(rg_choose(NULL) == NULL && rg_choose("vbe") == NULL);
    CHECK(strcmp(rg_error(), GLOS_REASON) == 0);
    CHECK(later_probes == 0);
    CHECK(dglEnumModes(m, 8) == 0 && int10s == 1);
}

static void test_windowed(void)
{
    DGLMode m[8];
    /* GLOS's desktop offers a window and the program doesn't ask for the screen: its sizes, the card untouched */
    start(1, 1, 0, NULL, 1);
    CHECK(dglEnumModes(m, 8) == 2);
    CHECK(m[0].width == 320 && m[1].width == 640);
    CHECK(int10s == 0 && pm2_probes == 0 && ev[0] == 0);
    start(1, 1, 0, "0", 1);                     /* (DGL_FULLSCREEN=0: a window too) */
    CHECK(dglEnumModes(m, 8) == 2);
    CHECK(int10s == 0 && pm2_probes == 0);
    /* dglGetDeviceInfo before dglInit (QDOSDGL's, GLOS Bench's and dgk's ask after it; any program may ask before):
       the plain choice, which refuses, and no INT 10h */
    start(1, 1, 0, NULL, 1);
    CHECK(dglGetDeviceInfo() == NULL);
    CHECK(int10s == 0);
    CHECK(strstr(err, OLD_REASON) != NULL);
    CHECK(strstr(logged, "INT 10h") == NULL);
    CHECK(dglEnumModes(m, 8) == 2 && int10s == 0);   /* (the window's sizes still) */
}

void unit_run(void)
{
    rg_set_log(log_line);
    test_plain_dos();
    test_glos_switches();
    test_glos_does_not_switch();
    test_windowed();
    rg_set_log(NULL);
}
