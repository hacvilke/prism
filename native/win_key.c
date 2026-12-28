/* win_key.c - the Windows key mapping, as ordinary portable C.

   A Win32 console delivers KEY_EVENT_RECORDs: a virtual key code, ONE UTF-16
   code unit and a modifier mask.  Turning that into a Key used to be a static
   function inside term.c's #ifdef _WIN32 half, which meant no machine without a
   Windows SDK could compile it and nothing could test it - a bad place for the
   logic that decides whether Ctrl-C quits, whether AltGr types an @ or fires a
   command, and whether an emoji survives a paste.

   So the mapping lives here instead.  term.c's Windows branch fills a RawKey
   from the console record and calls win_key_from_raw(); native/test/test_win_keys.c
   drives this file directly on any host.  Nothing in this file includes
   windows.h. */

#include "prism.h"

/* A high surrogate whose partner has not arrived yet.  Emoji and anything
   outside the BMP arrive as two consecutive events. */
static int g_high = 0;

void win_key_reset(void) { g_high = 0; }

int win_key_from_raw(const RawKey *raw, Key *out)
{
    int vk, ch, ctrl, alt;

    if (!raw || !out) return 0;
    vk = raw->vk;
    ch = raw->ch & 0xFFFF;
    ctrl = raw->ctrl;
    alt = raw->alt;

    /* --- surrogate pairs, so astral codepoints survive a paste ---------- */
    if (ch >= 0xD800 && ch <= 0xDBFF) {      /* high surrogate: wait for the low */
        g_high = ch;
        return 0;
    }
    if (ch >= 0xDC00 && ch <= 0xDFFF) {      /* low surrogate */
        if (g_high) {
            int cp = 0x10000 + ((g_high - 0xD800) << 10) + (ch - 0xDC00);
            g_high = 0;
            out->code = KEY_CHAR;
            out->ch = cp;
            return 1;
        }
        g_high = 0;
        return 0;                            /* a low surrogate on its own is junk */
    }
    g_high = 0;

    /* --- keys that are keys, whatever their character ------------------- */
    switch (vk) {
    case PRISM_VK_UP:     out->code = KEY_UP; return 1;
    case PRISM_VK_DOWN:   out->code = KEY_DOWN; return 1;
    case PRISM_VK_LEFT:   out->code = KEY_LEFT; return 1;
    case PRISM_VK_RIGHT:  out->code = KEY_RIGHT; return 1;
    case PRISM_VK_PRIOR:  out->code = KEY_PGUP; return 1;
    case PRISM_VK_NEXT:   out->code = KEY_PGDN; return 1;
    case PRISM_VK_HOME:   out->code = KEY_HOME; return 1;
    case PRISM_VK_END:    out->code = KEY_END; return 1;
    case PRISM_VK_INSERT: out->code = KEY_INSERT; return 1;
    case PRISM_VK_DELETE: out->code = KEY_DELETE; return 1;
    case PRISM_VK_RETURN: out->code = KEY_ENTER; return 1;
    case PRISM_VK_BACK:   out->code = KEY_BACKSPACE; return 1;
    case PRISM_VK_ESCAPE: out->code = KEY_ESC; return 1;
    case PRISM_VK_TAB:
        out->code = raw->shift ? KEY_BTAB : KEY_TAB;
        return 1;
    default: break;
    }
    if (vk >= PRISM_VK_F1 && vk <= PRISM_VK_F10) {
        out->code = KEY_F1 + (vk - PRISM_VK_F1);
        return 1;
    }

    /* --- AltGr before Ctrl ---------------------------------------------- */
    /* Windows reports AltGr as Ctrl+Alt.  On a German, Polish or Turkish layout
       that is how you type @ { } [ ] and several letters; treating it as a
       control chord would fire commands while the user is typing a character. */
    if (ctrl && alt && ch >= 32) {
        out->code = KEY_CHAR;
        out->ch = ch;
        return 1;
    }

    /* --- control chords -------------------------------------------------- */
    if (ctrl && !alt) {
        if (ch == 3 || vk == 'C') { out->code = KEY_CTRL_C; out->ch = 'c'; return 1; }
        if (ch >= 1 && ch <= 26) {              /* ^A..^Z as the console reports them */
            out->code = KEY_CTRL_C;
            out->ch = 'a' + ch - 1;
            return 1;
        }
        if (vk >= 'A' && vk <= 'Z') {           /* layouts that send no control char */
            out->code = KEY_CTRL_C;
            out->ch = 'a' + (vk - 'A');
            return 1;
        }
        return 0;
    }

    /* --- anything printable ---------------------------------------------- */
    if (ch >= 32) {
        out->code = KEY_CHAR;
        out->ch = ch;
        return 1;
    }
    return 0;                                   /* dead keys, key-up, modifiers */
}
