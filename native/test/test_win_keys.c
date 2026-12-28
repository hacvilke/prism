/* test_win_keys.c - unit tests for the portable Windows key mapping.

   win_key.c has no windows.h in it, so the mapping that decides whether Ctrl-C
   quits, whether AltGr types a character and whether an emoji survives a paste
   can be tested on any host:

       make -C native winkeys          (or: cc test_win_keys.c win_key.c)

   Every case below is a KEY_EVENT_RECORD shape the Win32 console really sends. */

#include "../prism.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

static Key key_of(int vk, int ch, int ctrl, int alt, int shift)
{
    RawKey raw;
    Key k;
    memset(&k, 0, sizeof k);
    raw.vk = vk;
    raw.ch = ch;
    raw.ctrl = ctrl;
    raw.alt = alt;
    raw.shift = shift;
    if (!win_key_from_raw(&raw, &k)) { k.code = KEY_NONE; k.ch = 0; }
    return k;
}

static void expect_key(const char *what, int vk, int ch, int ctrl, int alt, int shift,
                       int want_code)
{
    Key k = key_of(vk, ch, ctrl, alt, shift);
    checks++;
    if (k.code != want_code) {
        printf("  FAIL %-42s got code %d, want %d\n", what, k.code, want_code);
        failures++;
    }
}

static void expect_char(const char *what, int vk, int ch, int ctrl, int alt, int shift,
                        int want_ch)
{
    Key k = key_of(vk, ch, ctrl, alt, shift);
    checks++;
    if (k.code != KEY_CHAR || k.ch != want_ch) {
        printf("  FAIL %-42s got code %d ch %d, want char %d\n", what, k.code, k.ch, want_ch);
        failures++;
    }
}

static void expect_ctrl(const char *what, int vk, int ch, int want_ch)
{
    Key k = key_of(vk, ch, 1, 0, 0);
    checks++;
    if (k.code != KEY_CTRL_C || k.ch != want_ch) {
        printf("  FAIL %-42s got code %d ch %d, want ctrl-%c\n", what, k.code, k.ch, want_ch);
        failures++;
    }
}

int main(void)
{
    int v;

    /* navigation */
    expect_key("up", PRISM_VK_UP, 0, 0, 0, 0, KEY_UP);
    expect_key("down", PRISM_VK_DOWN, 0, 0, 0, 0, KEY_DOWN);
    expect_key("left", PRISM_VK_LEFT, 0, 0, 0, 0, KEY_LEFT);
    expect_key("right", PRISM_VK_RIGHT, 0, 0, 0, 0, KEY_RIGHT);
    expect_key("page up", PRISM_VK_PRIOR, 0, 0, 0, 0, KEY_PGUP);
    expect_key("page down", PRISM_VK_NEXT, 0, 0, 0, 0, KEY_PGDN);
    expect_key("home", PRISM_VK_HOME, 0, 0, 0, 0, KEY_HOME);
    expect_key("end", PRISM_VK_END, 0, 0, 0, 0, KEY_END);
    expect_key("insert", PRISM_VK_INSERT, 0, 0, 0, 0, KEY_INSERT);
    expect_key("delete", PRISM_VK_DELETE, 0, 0, 0, 0, KEY_DELETE);

    /* editing keys */
    expect_key("return", PRISM_VK_RETURN, 13, 0, 0, 0, KEY_ENTER);
    expect_key("backspace", PRISM_VK_BACK, 8, 0, 0, 0, KEY_BACKSPACE);
    expect_key("escape", PRISM_VK_ESCAPE, 27, 0, 0, 0, KEY_ESC);
    expect_key("tab", PRISM_VK_TAB, 9, 0, 0, 0, KEY_TAB);
    expect_key("shift-tab", PRISM_VK_TAB, 9, 0, 0, 1, KEY_BTAB);

    /* F1..F10 are contiguous, and F11/F12 are deliberately unmapped */
    for (v = 0; v < 10; v++)
        expect_key("function key", PRISM_VK_F1 + v, 0, 0, 0, 0, KEY_F1 + v);
    expect_key("F11 is not bound", 0x7A, 0, 0, 0, 0, KEY_NONE);

    /* printable input */
    expect_char("letter a", 'A', 'a', 0, 0, 0, 'a');
    expect_char("shifted letter", 'A', 'A', 0, 0, 1, 'A');
    expect_char("space", ' ', ' ', 0, 0, 0, ' ');
    expect_char("utf-16 box glyph", 0, 0x2588, 0, 0, 0, 0x2588);

    /* control chords: the TUI sees KEY_CTRL_C plus the letter, as on POSIX */
    expect_ctrl("ctrl-c", 'C', 3, 'c');
    expect_ctrl("ctrl-d from the control char", 'D', 4, 'd');
    expect_ctrl("ctrl-z with no control char", 'Z', 0, 'z');
    checks++;
    if (key_of('C', 3, 0, 0, 0).code != KEY_NONE) {   /* plain 'c' is not ctrl-c */
        printf("  FAIL plain c was treated as ctrl-c\n");
        failures++;
    }
    checks++;
    if (key_of('C', 3, 0, 1, 1).code != KEY_NONE) {   /* alt+c alone is not a chord */
        printf("  FAIL alt-c was treated as ctrl-c\n");
        failures++;
    }

    /* AltGr: Windows sends Ctrl+Alt for typing @ on a German layout */
    expect_char("altgr at", 0, '@', 1, 1, 0, '@');
    expect_char("altgr brace", 0, '{', 1, 1, 0, '{');
    checks++;
    if (key_of(0, 0, 1, 1, 0).code != KEY_NONE) {
        printf("  FAIL empty ctrl+alt produced a key\n");
        failures++;
    }

    /* dead keys and modifier-only events carry a zero code unit */
    expect_key("dead key", 0xDE, 0, 0, 0, 0, KEY_NONE);
    expect_key("modifier only", 0x10, 0, 0, 0, 0, KEY_NONE);

    /* surrogate pairs: an emoji pasted into the editor is two events */
    win_key_reset();
    checks++;
    if (key_of(0, 0xD83D, 0, 0, 0).code != KEY_NONE) {
        printf("  FAIL a lone high surrogate produced a key\n");
        failures++;
    }
    expect_char("emoji, low half closes the pair", 0, 0xDE00, 0, 0, 0, 0x1F600);
    win_key_reset();
    checks++;
    if (key_of(0, 0xDC00, 0, 0, 0).code != KEY_NONE) {
        printf("  FAIL a lone low surrogate produced a key\n");
        failures++;
    }
    win_key_reset();
    (void)key_of(0, 0xD83D, 0, 0, 0);           /* high, then unrelated */
    expect_char("an abandoned high surrogate is dropped", 'A', 'a', 0, 0, 0, 'a');

    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
