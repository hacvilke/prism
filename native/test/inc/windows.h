/* ---------------------------------------------------------------------------
   A declaration-only stand-in for <windows.h>.

   It exists so that `make wintest` can syntax- and type-check the Win32 backend
   in term.c on a machine with no Windows SDK and no mingw-w64. Every signature
   here is copied from the Windows SDK's shape; nothing is implemented, nothing
   is linked, nothing runs. It catches typos, wrong argument counts and type
   mismatches in the Windows code path - it cannot catch a wrong constant value
   or a wrong assumption about console behaviour, so the real check is still
   building on Windows.
   ------------------------------------------------------------------------- */
#ifndef PRISM_WIN32_SHIM_H
#define PRISM_WIN32_SHIM_H

#include <stddef.h>
#include <stdint.h>

#define WINAPI
#define WINBASEAPI
#define CONST const

typedef uint8_t  BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef uint32_t UINT;
typedef int32_t  LONG;
typedef uint32_t ULONG;
typedef int32_t  BOOL;
typedef char     CHAR;
typedef uint16_t WCHAR;

typedef void *HANDLE;
typedef void *LPVOID;
typedef const void *LPCVOID;
typedef DWORD *LPDWORD;
typedef WORD *LPWORD;
typedef WCHAR *LPWSTR;
typedef const WCHAR *LPCWSTR;

#define TRUE  1
#define FALSE 0

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define STD_INPUT_HANDLE  ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)

/* --- console mode flags -------------------------------------------------- */
#define ENABLE_PROCESSED_INPUT       0x0001
#define ENABLE_LINE_INPUT            0x0002
#define ENABLE_ECHO_INPUT            0x0004
#define ENABLE_WINDOW_INPUT          0x0008
#define ENABLE_MOUSE_INPUT           0x0010
#define ENABLE_INSERT_MODE           0x0020
#define ENABLE_QUICK_EDIT_MODE       0x0040
#define ENABLE_EXTENDED_FLAGS        0x0080
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#define ENABLE_PROCESSED_OUTPUT      0x0001
#define ENABLE_WRAP_AT_EOL_OUTPUT    0x0002
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#define DISABLE_NEWLINE_AUTO_RETURN  0x0008

/* --- input records ------------------------------------------------------- */
typedef int16_t SHORT;      /* as in the real SDK */

typedef struct _COORD {
    int16_t X;
    int16_t Y;
} COORD;

typedef struct _SMALL_RECT {
    int16_t Left, Top, Right, Bottom;
} SMALL_RECT;

typedef struct _CONSOLE_SCREEN_BUFFER_INFO {
    COORD      dwSize;
    COORD      dwCursorPosition;
    WORD       wAttributes;
    SMALL_RECT srWindow;
    COORD      dwMaximumWindowSize;
} CONSOLE_SCREEN_BUFFER_INFO, *PCONSOLE_SCREEN_BUFFER_INFO;

typedef struct _KEY_EVENT_RECORD {
    BOOL bKeyDown;
    WORD wRepeatCount;
    WORD wVirtualKeyCode;
    WORD wVirtualScanCode;
    union {
        WCHAR UnicodeChar;
        CHAR  AsciiChar;
    } uChar;
    DWORD dwControlKeyState;
} KEY_EVENT_RECORD;

typedef struct _MOUSE_EVENT_RECORD {
    COORD dwMousePosition;
    DWORD dwButtonState;
    DWORD dwControlKeyState;
    DWORD dwEventFlags;
} MOUSE_EVENT_RECORD;

typedef struct _WINDOW_BUFFER_SIZE_RECORD {
    COORD dwSize;
} WINDOW_BUFFER_SIZE_RECORD;

typedef struct _INPUT_RECORD {
    WORD EventType;
    union {
        KEY_EVENT_RECORD             KeyEvent;
        MOUSE_EVENT_RECORD           MouseEvent;
        WINDOW_BUFFER_SIZE_RECORD    WindowBufferSizeEvent;
    } Event;
} INPUT_RECORD, *PINPUT_RECORD;

#define KEY_EVENT                0x0001
#define MOUSE_EVENT              0x0002
#define WINDOW_BUFFER_SIZE_EVENT 0x0004

/* --- virtual key codes --------------------------------------------------- */
#define VK_BACK   0x08
#define VK_TAB    0x09
#define VK_RETURN 0x0D
#define VK_ESCAPE 0x1B
#define VK_PRIOR  0x21
#define VK_NEXT   0x22
#define VK_END    0x23
#define VK_HOME   0x24
#define VK_LEFT   0x25
#define VK_UP     0x26
#define VK_RIGHT  0x27
#define VK_DOWN   0x28
#define VK_INSERT 0x2D
#define VK_DELETE 0x2E
#define VK_F1     0x70
#define VK_F2     0x71
#define VK_F3     0x72
#define VK_F4     0x73
#define VK_F5     0x74
#define VK_F6     0x75
#define VK_F7     0x76
#define VK_F8     0x77
#define VK_F9     0x78
#define VK_F10    0x79

/* --- control key states -------------------------------------------------- */
#define RIGHT_ALT_PRESSED  0x0001
#define LEFT_ALT_PRESSED   0x0002
#define RIGHT_CTRL_PRESSED 0x0004
#define LEFT_CTRL_PRESSED  0x0008
#define SHIFT_PRESSED      0x0010

/* --- mouse --------------------------------------------------------------- */
#define FROM_LEFT_1ST_BUTTON_PRESSED 0x0001
#define RIGHTMOST_BUTTON_PRESSED     0x0002
#define FROM_LEFT_2ND_BUTTON_PRESSED 0x0004
#define MOUSE_MOVED                  0x0001
#define DOUBLE_CLICK                 0x0002
#define MOUSE_WHEELED                0x0004
#define MOUSE_HWHEELED               0x0008

/* --- console control events --------------------------------------------- */
#define CTRL_C_EVENT        0
#define CTRL_BREAK_EVENT    1
#define CTRL_CLOSE_EVENT    2
#define CTRL_LOGOFF_EVENT   5
#define CTRL_SHUTDOWN_EVENT 6
typedef BOOL (WINAPI *PHANDLER_ROUTINE)(DWORD);

/* --- misc ---------------------------------------------------------------- */
#define CP_UTF8            65001
#define WAIT_OBJECT_0      0x00000000UL
#define WAIT_TIMEOUT       0x00000102UL
#define INFINITE           0xFFFFFFFFUL

typedef union _LARGE_INTEGER {
    struct {
        DWORD LowPart;
        LONG  HighPart;
    } u;
    long long QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

#define LOWORD(l)  ((WORD)(((DWORD)(l)) & 0xFFFF))
#define HIWORD(l)  ((WORD)((((DWORD)(l)) >> 16) & 0xFFFF))
#define MAKEWORD(a, b) ((WORD)(((BYTE)((DWORD)(a) & 0xFF)) | ((WORD)((BYTE)((DWORD)(b) & 0xFF))) << 8))

/* --- functions the console layer uses ------------------------------------ */
HANDLE WINAPI GetStdHandle(DWORD nStdHandle);
BOOL   WINAPI GetConsoleMode(HANDLE hConsoleHandle, LPDWORD lpMode);
BOOL   WINAPI SetConsoleMode(HANDLE hConsoleHandle, DWORD dwMode);
BOOL   WINAPI SetConsoleScreenBufferSize(HANDLE hConsoleOutput, COORD dwSize);
BOOL   WINAPI SetConsoleWindowInfo(HANDLE hConsoleOutput, BOOL absolute, const SMALL_RECT *lpConsoleWindow);
BOOL   WINAPI GetConsoleScreenBufferInfo(HANDLE hConsoleOutput,
                                         PCONSOLE_SCREEN_BUFFER_INFO lpConsoleScreenBufferInfo);
BOOL   WINAPI ReadConsoleInputW(HANDLE hConsoleInput, PINPUT_RECORD lpBuffer,
                                DWORD nLength, LPDWORD lpNumberOfEventsRead);
BOOL   WINAPI WriteConsoleW(HANDLE hConsoleOutput, const void *lpBuffer,
                            DWORD nNumberOfCharsToWrite, LPDWORD lpNumberOfCharsWritten,
                            LPVOID lpReserved);
BOOL   WINAPI SetConsoleCtrlHandler(PHANDLER_ROUTINE handler, BOOL add);
BOOL   WINAPI WriteFile(HANDLE hFile, void *buf, DWORD toWrite, LPDWORD written,
                        void *overlapped);
DWORD  WINAPI WaitForSingleObject(HANDLE hHandle, DWORD dwMilliseconds);
BOOL   WINAPI SetConsoleOutputCP(UINT wCodePageID);
void   WINAPI Sleep(DWORD dwMilliseconds);
BOOL   WINAPI QueryPerformanceFrequency(LARGE_INTEGER *lpFrequency);
BOOL   WINAPI QueryPerformanceCounter(LARGE_INTEGER *lpPerformanceCount);

#endif /* PRISM_WIN32_SHIM_H */
