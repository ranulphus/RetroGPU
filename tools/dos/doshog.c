/* DOSHOG - run a program with little conventional memory left, as a game that needs most of it leaves (Car & Driver:
 * 551 of 563 KB), or with a hole of free XMS memory its DPMI host leaves alone: the tests of the WARP rings in an XMS
 * block (docs/g400-warp.md, "The rings in extended memory").
 *     DOSHOG KB [X=HOLE] [PROGRAM [ARGS...]]
 * Holds all of the largest free block of conventional memory but KB kilobytes (640: none held), runs PROGRAM (its full
 * path) with ARGS, and returns its exit code. X=HOLE: a free XMS block of HOLE KB below a small one held during the
 * run, so that a DPMI host that takes the largest free block at its start (CWSDPMI, DOS/4GW on plain DOS) leaves it to
 * the program; without a PROGRAM the small block stays held for the programs after (until the PC starts again: a test
 * PC's). On COM1 for the harness, before the run:
 *     HX-DOSHOG largest=<KB> held=<KB> left=<KB> hole=<KB>
 * (or HX-DOSHOG fail ...). */
#include <conio.h>
#include <dos.h>
#include <process.h>
#include <stdlib.h>
#include <string.h>

static void put(char c)
{
    long spin = 0;
    while (!(inp(0x3FD) & 0x20) && ++spin < 100000L) ;
    outp(0x3F8, c);
}

static void puts_(const char *s) { while (*s) put(*s++); }

static void dec(unsigned v)
{
    char b[8];
    int i = 0;
    do b[i++] = (char)('0' + v % 10); while (v /= 10);
    while (i) put(b[--i]);
}

static void (far *xms)(void);

/* The XMS driver's function fn with DX: AX (1 done), DX out */
static unsigned xms_call(unsigned char fn, unsigned *dx)
{
    unsigned a, d = *dx;
    _asm {
        mov ah, fn
        mov dx, d
        call dword ptr xms
        mov a, ax
        mov d, dx
    }
    *dx = d;
    return a;
}

/* A free XMS block of kb KB below a held one of 4 KB (its handle, 0: none) */
static unsigned xms_hole(unsigned kb)
{
    union REGS r;
    struct SREGS s;
    unsigned low, sep;
    r.x.ax = 0x4300;
    int86(0x2F, &r, &r);
    if (r.h.al != 0x80)
        return 0;
    segread(&s);
    r.x.ax = 0x4310;
    int86x(0x2F, &r, &r, &s);
    xms = (void (far *)(void))MK_FP(s.es, r.x.bx);
    low = kb;
    if (xms_call(0x09, &low) != 1)
        return 0;
    sep = 4;
    if (xms_call(0x09, &sep) != 1)
        sep = 0;
    xms_call(0x0A, &low);
    return sep;
}

int main(int argc, char **argv)
{
    unsigned largest = 0, keep, seg, held = 0, left = 0, hole = 0, sep = 0;
    int rc, at = 2;
    outp(0x3FB, 0x80); outp(0x3F8, 1); outp(0x3F9, 0); outp(0x3FB, 0x03);
    outp(0x3FA, 0xC7); outp(0x3FC, 0x03);
    if (argc > 2 && !strncmp(argv[2], "X=", 2))
        hole = (unsigned)atoi(argv[2] + 2), at = 3;
    if (argc < 2 || (argc <= at && !hole)) {
        puts_("HX-DOSHOG fail usage: DOSHOG KB [X=HOLE] [PROGRAM [ARGS...]]\r\n");
        return 2;
    }
    keep = (unsigned)atoi(argv[1]) * 64u;       /* (paragraphs) */
    (void)_dos_setblock(0x1000u, _psp, &seg);   /* (this .COM's own 64 KB alone: all the rest free) */
    if (_dos_allocmem(0xFFFFu, &largest) == 0) {
        puts_("HX-DOSHOG fail 1 MB free?\r\n");
        return 2;
    }
    if (largest > keep && _dos_allocmem(largest - keep, &seg) == 0)
        held = largest - keep;
    if (_dos_allocmem(0xFFFFu, &left) == 0)
        left = 0xFFFFu;
    if (hole && (sep = xms_hole(hole)) == 0)
        hole = 0;
    puts_("HX-DOSHOG largest=");
    dec(largest / 64u);
    puts_(" held=");
    dec(held / 64u);
    puts_(" left=");
    dec(left / 64u);
    puts_(" hole=");
    dec(hole);
    puts_("\r\n");
    if (argc <= at)
        return hole ? 0 : 2;                    /* (the hole's small block left held) */
    rc = spawnv(P_WAIT, argv[at], (const char * const *)(argv + at));
    if (sep)
        xms_call(0x0A, &sep);
    if (rc < 0) {
        puts_("HX-DOSHOG fail spawn\r\n");
        return 2;
    }
    return rc;
}
