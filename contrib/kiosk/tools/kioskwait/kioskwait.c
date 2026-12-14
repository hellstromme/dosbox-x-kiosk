/* KIOSKWAIT.EXE - Windows 9x "run, wait, power off" helper for the DOSBox-X Kiosk.
 *
 * Usage (started by KIOSKGO.BAT as `WIN.COM C:\KIOSKWAIT.EXE <program> [arguments]`):
 *   starts <program> through the shell (so App Paths, documents and shortcuts resolve),
 *   waits for the started process to exit, then shuts Windows down. On APM guests that
 *   powers the machine off, which the kiosk traps to return to the carousel.
 *
 * Freestanding Win32: no CRT, no SDK headers, only kernel32/user32/shell32 imports that exist
 * on Windows 95. Rebuild with build.sh and paste the output into kioskwait_bin.h.
 */
typedef unsigned long DWORD;
typedef int BOOL;
typedef void *HANDLE;
typedef char *LPSTR;

typedef struct {
    DWORD cbSize, fMask;
    HANDLE hwnd;
    const char *lpVerb, *lpFile, *lpParameters, *lpDirectory;
    int nShow;
    HANDLE hInstApp;
    void *lpIDList;
    const char *lpClass;
    HANDLE hkeyClass;
    DWORD dwHotKey;
    HANDLE hIcon;
    HANDLE hProcess;
} SHELLEXECUTEINFO_;

#define SEE_MASK_NOCLOSEPROCESS 0x40
#define SEE_MASK_FLAG_NO_UI 0x400
#define EWX_SHUTDOWN 1

__declspec(dllimport) LPSTR __stdcall GetCommandLineA(void);
__declspec(dllimport) DWORD __stdcall WaitForSingleObject(HANDLE, DWORD);
__declspec(dllimport) BOOL __stdcall CloseHandle(HANDLE);
__declspec(dllimport) void __stdcall ExitProcess(unsigned int);
__declspec(dllimport) BOOL __stdcall ExitWindowsEx(unsigned int, DWORD);
__declspec(dllimport) BOOL __stdcall ShellExecuteExA(SHELLEXECUTEINFO_ *);

static char g_cmd[1024];

void __stdcall kioskwait_start(void) {
    char *p = GetCommandLineA();
    int n = 0;
    char *file;
    char *args;
    SHELLEXECUTEINFO_ sei;
    char *z = (char *)&sei;
    unsigned i;

    /* Skip our own name (optionally quoted), then spaces. */
    if (*p == '"') {
        for (p++; *p && *p != '"'; p++) {}
        if (*p) p++;
    } else {
        while (*p && *p != ' ') p++;
    }
    while (*p == ' ') p++;
    while (*p && n < (int)sizeof(g_cmd) - 1) g_cmd[n++] = *p++;
    g_cmd[n] = 0;

    /* First token (optionally quoted) is the program, the rest its arguments. */
    file = g_cmd;
    if (*file == '"') {
        file++;
        for (args = file; *args && *args != '"'; args++) {}
    } else {
        for (args = file; *args && *args != ' '; args++) {}
    }
    if (*args) *args++ = 0;
    while (*args == ' ') args++;

    for (i = 0; i < sizeof(sei); i++) z[i] = 0;
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpFile = file;
    sei.lpParameters = *args ? args : 0;
    sei.nShow = 1;

    if (*file && ShellExecuteExA(&sei) && sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 0xFFFFFFFFUL);
        CloseHandle(sei.hProcess);
    }
    /* Also shut down when the launch failed, so the kiosk is never left on a desktop. */
    ExitWindowsEx(EWX_SHUTDOWN, 0);
    ExitProcess(0);
}
