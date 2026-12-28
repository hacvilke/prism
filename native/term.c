/* term.c - PRISM's own console layer. No ncurses, no PDCurses, no termcap.

   Two backends behind one small interface:
     * Win32   - console mode flags, VT output, ReadConsoleInputW key events.
                 Ctrl-C is delivered as a key event, so the TUI never dies.
     * POSIX   - termios raw mode, poll()ed byte stream, ANSI parsing,
                 alternate screen, resize via SIGWINCH-free polling of winsize.

   The TUI talks only to term_write()/term_poll_key(); everything about how a
   terminal actually works lives here. */
#include "prism.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#    define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#  endif
#  ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#    define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#  endif
#  include <io.h>
#else
#  include <errno.h>
#  include <poll.h>
#  include <sys/ioctl.h>
#  include <termios.h>
#  include <unistd.h>
#endif

static int  g_ready = 0;
static int  g_colors = 3;
static int  g_ascii = 0;
static int  g_tty = 0;
static int  g_vt = 1;      /* a POSIX terminal is assumed VT; Win32 sets this */

int term_is_tty(void) { return g_tty; }
int term_vt(void) { return g_vt; }
int term_colors(void) { return g_colors; }
int term_ascii(void) { return g_ascii; }

/* ------------------------------------------------------------------ POSIX */
#if !defined(_WIN32)

static struct termios g_orig;
static int  g_raw = 0;
static unsigned char g_buf[512];
static int  g_blen = 0, g_bpos = 0;

static void set_size_from_env(void);

static int byte_avail(int timeout_ms)
{
    if (g_bpos < g_blen) return 1;
    struct pollfd p;
    p.fd = 0;
    p.events = POLLIN;
    p.revents = 0;
    int r = poll(&p, 1, timeout_ms);
    if (r <= 0) return 0;
    ssize_t n = read(0, g_buf, sizeof g_buf);
    if (n <= 0) return 0;
    g_blen = (int)n;
    g_bpos = 0;
    return 1;
}

static int next_byte(int timeout_ms)
{
    if (!byte_avail(timeout_ms)) return -1;
    return g_buf[g_bpos++];
}

#endif /* !_WIN32 */

/* --------------------------------------------------------------- helpers */
void term_set_title(const char *title)
{
    char buf[256];
    int n = snprintf(buf, sizeof buf, "\x1b]0;%s\x07", title);
    term_write(buf, (size_t)n);
}

#if !defined(_WIN32)

int term_width(void)
{
    struct winsize ws;
    if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0) return ws.ws_col;
    set_size_from_env();
    return 80;
}

int term_height(void)
{
    struct winsize ws;
    if (ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0) return ws.ws_row;
    set_size_from_env();
    return 24;
}

static void set_size_from_env(void) { /* winsize is the source of truth */ }

static void detect_colors(void)
{
    const char *ct = getenv("COLORTERM");
    const char *t = getenv("TERM");
    const char *tp = getenv("TERM_PROGRAM");
    if (getenv("NO_COLOR")) { g_colors = 0; return; }
    if (ct && (strstr(ct, "truecolor") || strstr(ct, "24bit"))) { g_colors = 3; return; }
    /* terminals that do 24-bit but do not set COLORTERM */
    if (tp && (!strcmp(tp, "iTerm.app") || !strcmp(tp, "Apple_Terminal") ||
               !strcmp(tp, "WezTerm") || !strcmp(tp, "vscode"))) { g_colors = 3; return; }
    if (getenv("WT_SESSION")) { g_colors = 3; return; }
    if (t && strstr(t, "256")) { g_colors = 2; return; }
    if (t && strstr(t, "xterm")) { g_colors = 1; return; }
    if (t && (!strcmp(t, "dumb"))) { g_colors = 0; return; }
    g_colors = 1;
}

int term_init(void)
{
    if (g_ready) return 0;
    g_tty = isatty(0) && isatty(1);
    detect_colors();
    if (getenv("PRISM_ASCII")) g_ascii = 1;
    if (!g_tty) { g_ready = 1; return 0; }

    if (tcgetattr(0, &g_orig) == 0) {
        struct termios t;
        t = g_orig;
        t.c_iflag &= (tcflag_t)~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
        t.c_oflag &= (tcflag_t)~OPOST;
        t.c_lflag &= (tcflag_t)~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
        t.c_cflag &= (tcflag_t)~(CSIZE | PARENB);
        t.c_cflag |= CS8;
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        if (tcsetattr(0, TCSAFLUSH, &t) == 0) g_raw = 1;
    }
    /* alternate screen, no cursor, mouse reporting (SGR + button + wheel) */
    const char *enter = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[?1000h\x1b[?1006h\x1b[?2004h";
    term_write(enter, strlen(enter));
    term_flush();
    g_ready = 1;
    return 0;
}

void term_shutdown(void)
{
    if (!g_ready) return;
    if (g_tty) {
        const char *leave = "\x1b[?2004l\x1b[?1006l\x1b[?1000l\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l";
        term_write(leave, strlen(leave));
        term_flush();
    }
    if (g_raw) { tcsetattr(0, TCSAFLUSH, &g_orig); g_raw = 0; }
    g_ready = 0;
}

void term_write(const char *buf, size_t n)
{
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(1, buf + off, n - off);
        if (w <= 0) {
            if (errno == EINTR) continue;
            break;
        }
        off += (size_t)w;
    }
}

void term_flush(void) { /* write() is unbuffered */ }

static int parse_escape(Key *out)
{
    int c = next_byte(30);
    if (c < 0) { out->code = KEY_ESC; return 1; }
    if (c == '[') {
        int params[8];
        int np = 0, cur = -1, last = 0;
        for (;;) {
            int d = next_byte(30);
            if (d < 0) { out->code = KEY_ESC; return 1; }
            if (d >= '0' && d <= '9') {
                if (cur < 0) cur = 0;
                cur = cur * 10 + (d - '0');
            } else if (d == ';') {
                if (np < 8) params[np++] = cur < 0 ? 0 : cur;
                cur = -1;
            } else {
                if (np < 8) params[np++] = cur < 0 ? 0 : cur;
                last = d;
                break;
            }
        }
        int p0 = np > 0 ? params[0] : 0;
        switch (last) {
        case 'A': out->code = KEY_UP; return 1;
        case 'B': out->code = KEY_DOWN; return 1;
        case 'C': out->code = KEY_RIGHT; return 1;
        case 'D': out->code = KEY_LEFT; return 1;
        case 'H': out->code = KEY_HOME; return 1;
        case 'F': out->code = KEY_END; return 1;
        case 'Z': out->code = KEY_BTAB; return 1;
        case 'M': case 'm': {
            /* SGR mouse: <b;x;y M/m  -> packed into ch for the TUI */
            out->code = KEY_MOUSE;
            out->ch = (p0 & 0x7F) | (last == 'M' ? 0 : 0x100);
            out->x = np > 1 ? params[1] : 0;
            out->y = np > 2 ? params[2] : 0;
            return 1;
        }
        case '~':
            switch (p0) {
            case 1: case 7: out->code = KEY_HOME; return 1;
            case 2: out->code = KEY_INSERT; return 1;
            case 3: out->code = KEY_DELETE; return 1;
            case 4: case 8: out->code = KEY_END; return 1;
            case 5: out->code = KEY_PGUP; return 1;
            case 6: out->code = KEY_PGDN; return 1;
            case 11: out->code = KEY_F1; return 1;
            case 12: out->code = KEY_F2; return 1;
            case 13: out->code = KEY_F3; return 1;
            case 14: out->code = KEY_F4; return 1;
            case 15: out->code = KEY_F5; return 1;
            case 17: out->code = KEY_F6; return 1;
            case 18: out->code = KEY_F7; return 1;
            case 19: out->code = KEY_F8; return 1;
            case 20: out->code = KEY_F9; return 1;
            case 21: out->code = KEY_F10; return 1;
            case 200: out->code = KEY_PASTE_ON; return 1;
            case 201: out->code = KEY_PASTE_OFF; return 1;
            }
            out->code = KEY_NONE;
            return 1;
        }
        out->code = KEY_NONE;
        return 1;
    }
    if (c == 'O') {
        int d = next_byte(30);
        switch (d) {
        case 'A': out->code = KEY_UP; return 1;
        case 'B': out->code = KEY_DOWN; return 1;
        case 'C': out->code = KEY_RIGHT; return 1;
        case 'D': out->code = KEY_LEFT; return 1;
        case 'H': out->code = KEY_HOME; return 1;
        case 'F': out->code = KEY_END; return 1;
        case 'P': out->code = KEY_F1; return 1;
        case 'Q': out->code = KEY_F2; return 1;
        case 'R': out->code = KEY_F3; return 1;
        case 'S': out->code = KEY_F4; return 1;
        }
        out->code = KEY_NONE;
        return 1;
    }
    /* Alt-<char>: report as ESC then let the next poll see the char */
    if (c >= 0) { g_bpos--; }
    out->code = KEY_ESC;
    return 1;
}

int term_poll_key(int timeout_ms, Key *out)
{
    memset(out, 0, sizeof *out);
    out->code = KEY_NONE;
    if (!g_tty) return 0;
    int c = next_byte(timeout_ms);
    if (c < 0) return 0;
    if (c == 0x1B) return parse_escape(out);
    if (c == 0x03) { out->code = KEY_CTRL_C; return 1; }
    if (c == '\r' || c == '\n') { out->code = KEY_ENTER; return 1; }
    if (c == '\t') { out->code = KEY_TAB; return 1; }
    if (c == 0x7F || c == 0x08) { out->code = KEY_BACKSPACE; return 1; }
    if (c < 0x20) { out->code = KEY_CTRL_C; out->ch = c; return 1; }
    /* decode UTF-8 */
    unsigned cp = (unsigned)c;
    int extra = 0;
    if ((c & 0xE0) == 0xC0) { cp = (unsigned)(c & 0x1F); extra = 1; }
    else if ((c & 0xF0) == 0xE0) { cp = (unsigned)(c & 0x0F); extra = 2; }
    else if ((c & 0xF8) == 0xF0) { cp = (unsigned)(c & 0x07); extra = 3; }
    int i;
    for (i = 0; i < extra; i++) {
        int d = next_byte(10);
        if (d < 0) break;
        cp = (cp << 6) | (unsigned)(d & 0x3F);
    }
    out->code = KEY_CHAR;
    out->ch = (int)cp;
    return 1;
}

/* ------------------------------------------------------------------ Win32 */
#else

static HANDLE g_out, g_in;
static DWORD  g_orig_in_mode, g_orig_out_mode;
static int    g_out_console = 0;   /* stdout is a console, not a pipe */
static int    g_console_ok = 1;    /* WriteConsoleW has not failed yet */
static int    g_mouse_down = 0;    /* so a release can be reported */

static BOOL WINAPI prism_ctrl_handler(DWORD type);

/* conhost lets the screen buffer be bigger than the window, and ANSI cursor
   addressing is in *buffer* coordinates.  With the default 120x300 buffer and a
   34-row window that means CUP row 34 is below the visible area, the window
   scrolls, and the UI appears to run off the right edge and lose its bottom
   row - exactly what a photograph of the Windows build showed.  Windows Terminal
   and the POSIX terminals do not have this problem because there buffer == window.

   So: whenever the window no longer matches the buffer, shrink the buffer to the
   window.  It is the same thing the alternate screen means everywhere else, and
   it costs two console calls, only when the size actually changed. */
static void win_sync_buffer(void)
{
    static int last_w = -1, last_h = -1;
    CONSOLE_SCREEN_BUFFER_INFO bi;
    if (!g_out || !GetConsoleScreenBufferInfo(g_out, &bi)) return;
    int w = (int)(bi.srWindow.Right - bi.srWindow.Left + 1);
    int h = (int)(bi.srWindow.Bottom - bi.srWindow.Top + 1);
    if (w <= 0 || h <= 0) return;
    if (w == last_w && h == last_h && bi.dwSize.X == w && bi.dwSize.Y == h) return;
    last_w = w;
    last_h = h;
    if (bi.dwSize.X != w || bi.dwSize.Y != h) {
        COORD size;
        size.X = (SHORT)w;
        size.Y = (SHORT)h;
        /* The window has to fit inside the buffer, and SetConsoleScreenBufferSize
           refuses a size smaller than the window, so grow first when the buffer
           is narrower than the window. */
        if (bi.dwSize.X < w) {
            COORD grow;
            grow.X = (SHORT)w;
            grow.Y = (SHORT)(bi.dwSize.Y < h ? h : bi.dwSize.Y);
            SetConsoleScreenBufferSize(g_out, grow);
        }
        SetConsoleScreenBufferSize(g_out, size);   /* best effort: ignore failure */
        GetConsoleScreenBufferInfo(g_out, &bi);    /* the buffer may have snapped */
    }
    /* and make sure the view really is showing the top-left of it */
    if (bi.srWindow.Left != 0 || bi.srWindow.Top != 0) {
        SMALL_RECT win;
        win.Left = 0;
        win.Top = 0;
        win.Right = (SHORT)(w - 1);
        win.Bottom = (SHORT)(h - 1);
        SetConsoleWindowInfo(g_out, TRUE, &win);
    }
}

int term_width(void)
{
    CONSOLE_SCREEN_BUFFER_INFO bi;
    if (g_out && GetConsoleScreenBufferInfo(g_out, &bi)) {
        int w = (int)(bi.srWindow.Right - bi.srWindow.Left + 1);
        if (w > 0 && (bi.dwSize.X != w || bi.dwSize.Y != (int)(bi.srWindow.Bottom - bi.srWindow.Top + 1)))
            win_sync_buffer();
        return w;
    }
    return 80;
}

int term_height(void)
{
    CONSOLE_SCREEN_BUFFER_INFO bi;
    if (g_out && GetConsoleScreenBufferInfo(g_out, &bi))
        return (int)(bi.srWindow.Bottom - bi.srWindow.Top + 1);
    return 24;
}

/* WriteConsoleW is allowed to accept fewer characters than it was given, and
   silently dropping the rest of a frame is exactly the kind of bug that shows
   up as a corrupted screen on a busy console, so loop until it is all out. */
static int win_write(const wchar_t *p, size_t n)
{
    size_t off = 0;
    while (off < n) {
        DWORD wrote = 0;
        if (!WriteConsoleW(g_out, p + off, (DWORD)(n - off), &wrote, NULL) || wrote == 0) return 0;
        off += wrote;
    }
    return 1;
}

void term_write(const char *buf, size_t n)
{
    /* UTF-8 -> WCHAR, written with WriteConsoleW so any console handles it */
    static wchar_t wbuf[16384];
    if (!g_out_console || !g_console_ok) {
        /* piped, redirected, or a console that refuses wide writes: the bytes
           are already UTF-8, so send them as they are instead of dropping them */
        size_t off = 0;
        while (off < n) {
            DWORD wrote = 0;
            if (!WriteFile(g_out, buf + off, (DWORD)(n - off), &wrote, NULL) || wrote == 0) break;
            off += wrote;
        }
        return;
    }
    size_t wp = 0;
    size_t i = 0;
    while (i < n) {
        unsigned cp = (unsigned char)buf[i++];
        int extra = 0;
        if ((cp & 0xE0) == 0xC0) { cp &= 0x1F; extra = 1; }
        else if ((cp & 0xF0) == 0xE0) { cp &= 0x0F; extra = 2; }
        else if ((cp & 0xF8) == 0xF0) { cp &= 0x07; extra = 3; }
        int k;
        for (k = 0; k < extra && i < n; k++) cp = (cp << 6) | ((unsigned char)buf[i++] & 0x3F);
        if (wp > sizeof wbuf / sizeof wbuf[0] - 4) {
            if (!win_write(wbuf, wp)) g_console_ok = 0;
            wp = 0;
        }
        if (cp >= 0x10000 && cp <= 0x10FFFF) {
            cp -= 0x10000;
            wbuf[wp++] = (wchar_t)(0xD800 + (cp >> 10));
            wbuf[wp++] = (wchar_t)(0xDC00 + (cp & 0x3FF));
        } else {
            wbuf[wp++] = (wchar_t)cp;
        }
    }
    if (wp && !win_write(wbuf, wp)) g_console_ok = 0;
}

void term_flush(void) { }

int term_init(void)
{
    if (g_ready) return 0;
    g_out = GetStdHandle(STD_OUTPUT_HANDLE);
    g_in = GetStdHandle(STD_INPUT_HANDLE);
    g_out_console = (g_out != INVALID_HANDLE_VALUE && GetConsoleMode(g_out, &g_orig_out_mode));
    g_tty = (g_out_console && g_in != INVALID_HANDLE_VALUE &&
             GetConsoleMode(g_in, &g_orig_in_mode));

    /* Colour depth on Windows, which is the one place a wrong guess is very
       visible: the classic conhost window is a 16-colour device and paints
       24-bit sequences as whatever it makes of them, so truecolor is only
       claimed when something actually says so.  Windows Terminal sets
       WT_SESSION; ConEmu, ANSICON and friends set COLORTERM or TERM. */
    {   const char *ct = getenv("COLORTERM");
        const char *t = getenv("TERM");
        if (getenv("NO_COLOR")) g_colors = 0;
        else if (ct && (strstr(ct, "truecolor") || strstr(ct, "24bit"))) g_colors = 3;
        else if (getenv("WT_SESSION")) g_colors = 3;
        else if (t && strstr(t, "256")) g_colors = 2;
        else g_colors = 1;
    }
    if (getenv("PRISM_ASCII")) g_ascii = 1;

    if (!g_tty) {
        SetConsoleOutputCP(CP_UTF8);
        g_ready = 1;
        return 0;
    }

    DWORD om = g_orig_out_mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING;
    g_vt = 1;
    if (!SetConsoleMode(g_out, om)) {
        /* Pre-VT console (before Windows 10 1511, or a wrapper that strips the
           flag).  Cursor addressing is not going to work, so say so instead of
           painting escape codes over the screen: the TUI checks term_vt(). */
        SetConsoleMode(g_out, g_orig_out_mode | ENABLE_PROCESSED_OUTPUT);
        g_vt = 0;
    }
    DWORD im = g_orig_in_mode;
    /* processed input off so Ctrl-C arrives as a key event instead of killing
       us; quick-edit off because it swallows the mouse; window input on so a
       resize is delivered as an event. */
    im &= (DWORD)~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT |
                   ENABLE_QUICK_EDIT_MODE);
    im |= ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT;
    SetConsoleMode(g_in, im);

    /* Ctrl-C is a keystroke, not a signal, but Ctrl-Break, closing the window
       and a logout still end the process - put the console back before they do,
       so the user is not left in an alternate screen with no cursor. */
    SetConsoleCtrlHandler(prism_ctrl_handler, TRUE);

    term_set_title("PRISM");
    const char *enter = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[2J\x1b[H";
    term_write(enter, strlen(enter));
    win_sync_buffer();          /* buffer == window, so CUP means what it says */
    g_ready = 1;
    return 0;
}

static BOOL WINAPI prism_ctrl_handler(DWORD type)
{
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        /* Ctrl-C must never kill the UI halfway: it is either a key event
           (processed input is off) or, if it does get here, a request to stop
           that we translate into a clean shutdown. */
        term_shutdown();
        return TRUE;
    }
    if (type == CTRL_CLOSE_EVENT || type == CTRL_LOGOFF_EVENT || type == CTRL_SHUTDOWN_EVENT) {
        term_shutdown();
        return FALSE;       /* let Windows finish the job after we tidy up */
    }
    return FALSE;
}

void term_shutdown(void)
{
    if (!g_ready) return;
    if (g_tty) {
        const char *leave = "\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l";
        win_key_reset();
        term_write(leave, strlen(leave));
        SetConsoleMode(g_in, g_orig_in_mode);
        SetConsoleMode(g_out, g_orig_out_mode);
    }
    g_ready = 0;
}

/* The mapping itself is portable C in win_key.c (and unit-tested there); all
   this does is unpack a console record into a RawKey. */
static int key_from_event(const KEY_EVENT_RECORD *k, Key *out)
{
    RawKey rk;
    if (!k->bKeyDown) return 0;
    rk.vk    = (int)k->wVirtualKeyCode;
    rk.ch    = (int)k->uChar.UnicodeChar;
    rk.ctrl  = (k->dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) ? 1 : 0;
    rk.alt   = (k->dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) ? 1 : 0;
    rk.shift = (k->dwControlKeyState & SHIFT_PRESSED) ? 1 : 0;
    return win_key_from_raw(&rk, out);
}

int term_poll_key(int timeout_ms, Key *out)
{
    memset(out, 0, sizeof *out);
    out->code = KEY_NONE;
    if (!g_tty) return 0;

    /* wait for the first event, then drain whatever else is queued */
    DWORD w = WaitForSingleObject(g_in, (DWORD)(timeout_ms < 0 ? 0 : timeout_ms));
    if (w != WAIT_OBJECT_0) return 0;

    INPUT_RECORD rec[32];
    DWORD got = 0;
    if (!ReadConsoleInputW(g_in, rec, 32, &got)) return 0;
    int found = 0;
    DWORD i;
    for (i = 0; i < got; i++) {
        if (rec[i].EventType == KEY_EVENT) {
            if (key_from_event(&rec[i].Event.KeyEvent, out)) found = 1;
            if (found) break;
        } else if (rec[i].EventType == WINDOW_BUFFER_SIZE_EVENT) {
            out->code = KEY_RESIZE;
            return 1;
        } else if (rec[i].EventType == MOUSE_EVENT) {
            const MOUSE_EVENT_RECORD *m = &rec[i].Event.MouseEvent;
            int held = (m->dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED) ? 1 : 0;
            int bx;
            if (m->dwEventFlags == MOUSE_WHEELED) {
                bx = ((int)(short)HIWORD(m->dwButtonState) < 0) ? 65 : 64;
            } else if (m->dwEventFlags == MOUSE_HWHEELED) {
                continue;                       /* no horizontal scrolling to do */
            } else if (held) {
                /* press *and* drag: a console reports button-down movement as
                   MOUSE_MOVED with the button still set, which is how orbiting
                   by dragging works - dropping those broke drag-to-orbit */
                bx = 0;
                g_mouse_down = 1;
            } else if (m->dwEventFlags == 0 && g_mouse_down) {
                bx = 0 | 0x100;                 /* release, same encoding as SGR */
                g_mouse_down = 0;
            } else {
                continue;
            }
            out->code = KEY_MOUSE;
            out->ch = bx;
            out->x = m->dwMousePosition.X + 1;
            out->y = m->dwMousePosition.Y + 1;
            return 1;
        }
    }
    if (!found) out->code = KEY_NONE;
    return found;
}

#endif
