/* sdlpal8 - SDLPAL8: what an 8-bit SDL window costs a present on DOS, and what a palette set adds (DOS Ports' Duke3D
 * classic renderer: 26-28 fps at 640x480x8 on p4cuda's 7600 GT, 2026-12-07). The window full screen in an INDEX8 mode,
 * vsync off (SDL_SetWindowSurfaceVSync 0), as Duke3D's sdlayer3.c opens it; then FRAMES presents three ways:
 *   still: the palette set once; same: the same 256 colours set again before each present (SDL_SetPaletteColors
 *   counts a change whatever the colours); fade: different colours each present (a game's flash or fade).
 * Each says its presents a second (SDLPAL8 lines, HX-STAT). SDL's DOS driver programs the VGA DAC after a palette
 * change only at a vertical blank, so a 60 Hz screen holds those two to 60, 30 or 20 presents a second.
 *
 *   SDLPAL8 [w=640] [h=480] [frames=180] */
#include "hx.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdlib.h>
#include <string.h>

static SDL_Window *win;
static SDL_Surface *surf;
static SDL_Color pal[256];

static double run(const char *how, int frames, int mode)
{
    SDL_Palette *p = SDL_GetSurfacePalette(surf);
    Uint64 t0, t1;
    int f, y;
    if (!p)
        p = SDL_CreateSurfacePalette(surf);
    SDL_SetPaletteColors(p, pal, 0, 256);
    SDL_UpdateWindowSurface(win);
    t0 = SDL_GetTicksNS();
    for (f = 0; f < frames; f++) {
        Uint8 *px = (Uint8 *)surf->pixels;
        for (y = 0; y < surf->h; y++)
            memset(px + (size_t)y * (size_t)surf->pitch, (y + f) & 255, (size_t)surf->w);
        if (mode == 1)
            SDL_SetPaletteColors(p, pal, 0, 256);
        else if (mode == 2) {
            SDL_Color c[256];
            int i;
            for (i = 0; i < 256; i++)
                c[i].r = (Uint8)(pal[i].r ^ (f & 15)), c[i].g = pal[i].g, c[i].b = pal[i].b, c[i].a = 255;
            SDL_SetPaletteColors(p, c, 0, 256);
        }
        SDL_UpdateWindowSurface(win);
        SDL_PumpEvents();
    }
    t1 = SDL_GetTicksNS();
    {
        const double fps = frames * 1e9 / (double)(t1 - t0);
        hx_log("SDLPAL8 %s: %d presents in %.1f ms: %.1f a second", how, frames, (double)(t1 - t0) / 1e6, fps);
        hx_stat("%s_fps=%.1f", how, fps);
        return fps;
    }
}

int main(int argc, char **argv)
{
    int w = 640, h = 480, frames = 180, i, n = 0;
    SDL_DisplayMode **modes;
    const SDL_DisplayMode *pick = NULL;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "w=", 2)) w = atoi(argv[i] + 2);
        else if (!strncmp(argv[i], "h=", 2)) h = atoi(argv[i] + 2);
        else if (!strncmp(argv[i], "frames=", 7)) frames = atoi(argv[i] + 7);
    hx_init(1, argv, "sdlpal8");          /* (its own arguments read above) */
    hx_test("init", SDL_Init(SDL_INIT_VIDEO), "%s", SDL_GetError());
    if (hx_failures())
        hx_done(1);
    modes = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &n);
    for (i = 0; modes && i < n; i++)
        if (modes[i]->w == w && modes[i]->h == h && modes[i]->format == SDL_PIXELFORMAT_INDEX8) {
            pick = modes[i];
            break;
        }
    hx_test("mode", pick != NULL, "%dx%d INDEX8 among %d modes", w, h, n);
    if (!pick)
        hx_done(1);
    win = SDL_CreateWindow("sdlpal8", w, h, SDL_WINDOW_FULLSCREEN);
    hx_test("window", win != NULL, "%s", SDL_GetError());
    if (!win)
        hx_done(1);
    SDL_SetWindowFullscreenMode(win, pick);
    SDL_SetWindowFullscreen(win, true);
    SDL_SyncWindow(win);
    SDL_SetWindowSurfaceVSync(win, 0);
    surf = SDL_GetWindowSurface(win);
    hx_test("surface", surf && surf->format == SDL_PIXELFORMAT_INDEX8, "%s %dx%d pitch %d",
            surf ? SDL_GetPixelFormatName(surf->format) : "none", surf ? surf->w : 0, surf ? surf->h : 0,
            surf ? surf->pitch : 0);
    if (!surf || surf->format != SDL_PIXELFORMAT_INDEX8)
        hx_done(1);
    for (i = 0; i < 256; i++)
        pal[i].r = (Uint8)i, pal[i].g = (Uint8)(255 - i), pal[i].b = (Uint8)((i * 7) & 255), pal[i].a = 255;
    run("still", frames, 0);
    run("same", frames, 1);
    run("fade", frames, 2);
    SDL_free(modes);
    SDL_DestroyWindow(win);
    SDL_Quit();
    hx_done(0);
    return 0;
}
