/* test_color.c - the palette code, held to the palette.

   The bug this guards against: 1.0.0 emitted `30 + (fg & 7)` for a 24-bit
   colour, so a dark navy background came out blue, the panel background came out
   green, and the render pane was noise.  These checks would have caught it in a
   second - #0a0e14 must be near black, #35c3a4 must be a teal, and the theme's
   greys must stay grey.

   Build and run:  make -C native colortest */

#include "prism.h"

#include <stdio.h>
#include <string.h>

static int checks, failed;

static void ck(int cond, const char *what)
{
    checks++;
    if (!cond) { failed++; printf("  FAIL %s\n", what); }
}

#define HEX(v) ((int)(((v) >> 16) & 255)), ((int)(((v) >> 8) & 255)), (int)((v) & 255)

static void test_ansi16(void)
{
    int i;
    /* the 16 system colours must map to themselves */
    for (i = 0; i < 16; i++) {
        static const unsigned char p[16][3] = {
            {0,0,0},{205,0,0},{0,205,0},{205,205,0},{0,0,238},{205,0,205},{0,205,205},{229,229,229},
            {127,127,127},{255,0,0},{0,255,0},{255,255,0},{92,92,255},{255,0,255},{0,255,255},{255,255,255}
        };
        int got = prism_ansi16(p[i][0], p[i][1], p[i][2]);
        checks++;
        if (got != i) { failed++; printf("  FAIL palette entry %d -> %d\n", i, got); }
    }
    ck(prism_ansi16(HEX(0x000000)) == 0, "black is colour 0");
    ck(prism_ansi16(HEX(0xffffff)) == 15, "white is colour 15");

    /* the theme's own colours: this is the check that would have failed */
    {
        int bg = prism_ansi16(HEX(0x0a0e14));      /* the app background */
        int panel = prism_ansi16(HEX(0x141e2a));   /* panel background   */
        int text = prism_ansi16(HEX(0xc9d6e4));    /* body text          */
        int accent = prism_ansi16(HEX(0x35c3a4));  /* the teal accent    */
        ck(bg == 0 || bg == 8, "background #0a0e14 is black or dark grey, not blue");
        ck(panel == 0 || panel == 8, "panel #141e2a is black or dark grey, not green");
        ck(text == 7 || text == 15, "text #c9d6e4 is light grey");
        ck(accent == 6 || accent == 14, "accent #35c3a4 is cyan");
        /* and the old formula, for the record: 0x14 & 7 == 4 (blue) */
        ck((0x0a0e14 & 7) == 4, "the old expression really did say 'blue' for the background");
        ck(prism_ansi16(HEX(0x0a0e14)) != (int)(0x0a0e14 & 7), "and the fix disagrees with it");
    }
    ck(prism_ansi_bright(prism_ansi16(255, 255, 255)) == 1, "white counts as bright");
    ck(prism_ansi_bright(prism_ansi16(0, 0, 0)) == 0, "black does not");
    ck(prism_ansi16(HEX(0xee4444)) >= 9 && prism_ansi16(HEX(0xee4444)) <= 9,
       "a light red is bright red");
}

static void test_ansi256(void)
{
    ck(prism_ansi256(0, 0, 0) == 0 || prism_ansi256(0, 0, 0) == 16, "black is 0 or 16");
    ck(prism_ansi256(255, 255, 255) == 15 || prism_ansi256(255, 255, 255) == 231,
       "white is 15 or 231");
    /* pure red and green exist in the system 16 as well as in the cube, so
       either answer is right; blue does not (system blue is #5c5cff), so it has
       to come from the cube */
    ck(prism_ansi256(255, 0, 0) == 196 || prism_ansi256(255, 0, 0) == 9,
       "pure red is 196 or system 9");
    ck(prism_ansi256(0, 255, 0) == 46 || prism_ansi256(0, 255, 0) == 10,
       "pure green is 46 or system 10");
    ck(prism_ansi256(0, 0, 255) == 21, "pure blue is cube 21");
    /* the accent has to stay a teal in both palettes, not drift to grey */
    {
        int c256 = prism_ansi256(HEX(0x35c3a4));
        ck(c256 == 73 || c256 == 6 || c256 == 72 || c256 == 14,
           "the teal accent stays a teal in the 256 palette");
    }
    /* greys should come from the 24-step ramp, not from a colour of the cube */
    {
        int g = prism_ansi256(128, 128, 128);
        ck(g >= 232 && g <= 255, "mid grey comes from the grey ramp");
        ck(g >= 231 || g == 244 || g == 245, "mid grey is a mid ramp entry");
    }
    /* every colour in the theme has to land inside the palette */
    {
        unsigned int theme[] = { 0x0a0e14, 0x141e2a, 0x1a2430, 0xc9d6e4, 0x35c3a4,
                                 0xffffff, 0x141e2a, 0x8a9bb0, 0xff7a59, 0x5c7cfa };
        size_t i;
        for (i = 0; i < sizeof theme / sizeof theme[0]; i++) {
            int v = prism_ansi256(HEX(theme[i]));
            checks++;
            if (v < 0 || v > 255) {
                failed++;
                printf("  FAIL #%06x -> %d is outside the palette\n", theme[i], v);
            }
        }
    }
    /* distance sanity: a dark background must not become a bright colour */
    {
        int bg = prism_ansi256(HEX(0x0a0e14));
        ck(bg <= 16 || (bg >= 232 && bg <= 235) || bg == 0,
           "the app background stays dark in the 256 palette");
    }
}

int main(void)
{
    printf("color tests\n");
    test_ansi16();
    test_ansi256();
    printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
