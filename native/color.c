/* color.c - turning PRISM's 24-bit theme colours into whatever the terminal can
   actually display.

   This exists because of a bug that shipped in 1.0.0: the 16-colour path did

       "\x1b[%d;%dm", 30 + (fg & 7), 40 + (bg & 7)

   which takes the low three bits of a 24-bit colour and calls the result an
   ANSI index.  #0a0e14 became blue, #1a2430 became green, and every cell of the
   render pane became a random palette colour - a photo of the UI on Windows 10
   was a teal screen with rainbow noise in it.  It lasted because screenshots
   come from the cell dump (which stores RGB) and every terminal in CI reports
   256 colours or truecolor, so the 8/16-colour branch was never taken.

   So: real quantisation, tested.  `xterm256` picks the closest entry of the
   xterm palette (16 system colours, a 6x6x6 cube, a 24-step grey ramp);
   `ansi16` picks the closest of the 16 colours every console has had since
   1981.  Both are plain C with no terminal attached, so native/test/test_color.c
   can hold them to the palette. */

#include "prism.h"

#include <math.h>

/* The xterm defaults for the 16 system colours - the values conhost, Windows
   Terminal, PuTTY, xterm, iTerm and every Linux console theme start from. */
static const unsigned char SYS16[16][3] = {
    {  0,   0,   0}, {205,   0,   0}, {  0, 205,   0}, {205, 205,   0},
    {  0,   0, 238}, {205,   0, 205}, {  0, 205, 205}, {229, 229, 229},
    {127, 127, 127}, {255,   0,   0}, {  0, 255,   0}, {255, 255,   0},
    { 92,  92, 255}, {255,   0, 255}, {  0, 255, 255}, {255, 255, 255}
};

static const unsigned char CUBE[6] = { 0, 95, 135, 175, 215, 255 };

/* Weighted squared distance: the eye is not equally sensitive to the three
   channels, so plain euclidean distance picks visibly wrong colours for greys
   and for the teal accent. */
static long cdist(int r, int g, int b, int r2, int g2, int b2)
{
    long dr = r - r2, dg = g - g2, db = b - b2;
    return 2 * dr * dr + 4 * dg * dg + 3 * db * db;
}

static int cube_index(int c)
{
    int best = 0, i;
    long bd = -1;
    for (i = 0; i < 6; i++) {
        long d = (long)(c - CUBE[i]) * (c - CUBE[i]);
        if (bd < 0 || d < bd) { bd = d; best = i; }
    }
    return best;
}

int prism_ansi16(int r, int g, int b)
{
    int i, best = 0;
    long bd = -1;
    for (i = 0; i < 16; i++) {
        long d = cdist(r, g, b, SYS16[i][0], SYS16[i][1], SYS16[i][2]);
        if (bd < 0 || d < bd) { bd = d; best = i; }
    }
    return best;
}

int prism_ansi256(int r, int g, int b)
{
    int best, i;
    long bd;
    /* system colours first: a theme that asked for #35c3a4 should be allowed to
       land on a system colour if that is genuinely closer than a cube colour */
    best = prism_ansi16(r, g, b);
    bd = cdist(r, g, b, SYS16[best][0], SYS16[best][1], SYS16[best][2]);
    {
        int cr = cube_index(r), cg = cube_index(g), cb = cube_index(b);
        int idx = 16 + 36 * cr + 6 * cg + cb;
        long d = cdist(r, g, b, CUBE[cr], CUBE[cg], CUBE[cb]);
        if (d < bd) { bd = d; best = idx; }
    }
    /* the grey ramp is 24 steps from #080808 upwards; it beats the cube for
       neutral greys, which is most of this UI's chrome */
    for (i = 0; i < 24; i++) {
        int v = 8 + i * 10;
        long d = cdist(r, g, b, v, v, v);
        if (d < bd) { bd = d; best = 232 + i; }
    }
    return best;
}

int prism_ansi_bright(int index)
{
    return index >= 8 && index <= 15;
}
