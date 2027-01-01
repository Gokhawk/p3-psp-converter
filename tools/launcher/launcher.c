/* launcher.c: P3-Converter.exe, does what start_windows.bat does, without the black window.
   First start: downloads a portable Python (address and SHA-256 below, the same as in start_windows.bat), unpacks it with the tar.exe of
   Windows and lets pip fetch the two packages of tools\windows_requirements.txt (checked by hash). All of it goes into windows_python
   beside this file. Later starts: opens tools\convert_gui.py. Nothing is installed and nothing is sent. Built by tools/make_launcher.py. */
#ifndef UNICODE
#define UNICODE
#endif
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>

#define HOST L"github.com"
#define FILE_PATH L"/astral-sh/python-build-standalone/releases/download/20261215/cpython-3.13.18%2B20261215-x86_64-pc-windows-msvc-install_only.tar.gz"
#define SUM "92289fa6f7d1a60d0f2d16518af4e18061a6a2f9408876ff8b74a7c7e87c212b"
#define TITLE L"P3 PSP Converter"
#define PY L"windows_python\\python\\python.exe"
#define DONE L"windows_python\\complete"
#define ARCHIVE L"windows_python\\python.tar.gz"
#define LOG L"windows_python\\starter.log"

enum { WM_STEP = WM_APP, WM_PERCENT, WM_END };
static HWND win, label, bar;
static HANDLE job;
static volatile LONG stop;
static wchar_t fault[512];

static int exists(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }

static int fail(const wchar_t *text, DWORD code)
{
    if (!fault[0])
        _snwprintf(fault, 511, code ? L"%ls (error %lu)" : L"%ls", text, code);
    return 0;
}

/* cmd in the folder of this program, no console window, its text to the log; the exit code, or -1 */
static int run(wchar_t *cmd, HANDLE in_job, int fresh)
{
    SECURITY_ATTRIBUTES sa = { sizeof sa, 0, TRUE };
    HANDLE log = CreateFileW(LOG, FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, fresh ? CREATE_ALWAYS : OPEN_ALWAYS, 0, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, 0);
    STARTUPINFOW si = { .cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdInput = nul, .hStdOutput = log, .hStdError = log };
    PROCESS_INFORMATION pi;
    DWORD code = (DWORD)-1;
    if (log == INVALID_HANDLE_VALUE)
        fail(L"The folder windows_python cannot be written to", GetLastError());
    else if (!CreateProcessW(0, cmd, 0, 0, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, 0, 0, &si, &pi))
        fail(L"A program could not be started", GetLastError());
    else {
        if (in_job)
            AssignProcessToJobObject(in_job, pi.hProcess);
        else
            AllowSetForegroundWindow(pi.dwProcessId);
        ResumeThread(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    }
    if (log != INVALID_HANDLE_VALUE)
        CloseHandle(log);
    CloseHandle(nul);
    return (int)code;
}

static int download(void)
{
    static BYTE buf[1 << 16];
    BYTE sum[32];
    char hex[65];
    DWORD n, size = 0, status = 0, len = sizeof(DWORD), put, got = 0;
    int ok = 0, last = -1;
    BCRYPT_ALG_HANDLE alg = 0;
    BCRYPT_HASH_HANDLE hash = 0;
    HANDLE f = CreateFileW(ARCHIVE, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (f == INVALID_HANDLE_VALUE)
        return fail(L"The folder windows_python cannot be written to", GetLastError());
    HINTERNET s = WinHttpOpen(L"p3-psp-convert", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, 0, 0, 0);
    HINTERNET c = s ? WinHttpConnect(s, HOST, INTERNET_DEFAULT_HTTPS_PORT, 0) : 0;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", FILE_PATH, 0, 0, 0, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE) : 0;
    if (!r || !WinHttpSendRequest(r, 0, 0, 0, 0, 0, 0) || !WinHttpReceiveResponse(r, 0)) {
        fail(L"Python could not be downloaded. Is there an internet connection?", GetLastError());
        goto end;
    }
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, 0, &status, &len, 0);
    len = sizeof size;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, 0, &size, &len, 0);
    if (status != 200) {
        fail(L"Python could not be downloaded, the server's answer was not 200", status);
        goto end;
    }
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, 0, 0) || BCryptCreateHash(alg, &hash, 0, 0, 0, 0, 0)) {
        fail(L"SHA-256 is not available", 0);
        goto end;
    }
    for (;;) {
        if (stop)
            goto end;
        if (!WinHttpReadData(r, buf, sizeof buf, &n)) {
            fail(L"The download was cut off", GetLastError());
            goto end;
        }
        if (!n)
            break;
        if (!WriteFile(f, buf, n, &put, 0) || put != n) {
            fail(L"The download could not be saved. Is the disk full?", GetLastError());
            goto end;
        }
        BCryptHashData(hash, buf, n, 0);
        got += n;
        int p = size ? (int)(100ull * got / size) : 0;
        if (p != last)
            PostMessageW(win, WM_PERCENT, last = p, 0);
    }
    BCryptFinishHash(hash, sum, 32, 0);
    for (int i = 0; i < 32; i++)
        sprintf(hex + 2 * i, "%02x", sum[i]);
    if (!(ok = !strcmp(hex, SUM)))
        fail(L"The download is not the expected file. Try again", 0);
end:
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    CloseHandle(f);
    return ok;
}

static int prepare(void)
{
    wchar_t dir[MAX_PATH], cmd[MAX_PATH + 200];
    if (exists(L"windows_python")) { /* a first start that did not end */
        SHFILEOPSTRUCTW op = { .wFunc = FO_DELETE, .pFrom = L"windows_python\0", .fFlags = FOF_NO_UI };
        wchar_t full[MAX_PATH + 2] = { 0 };
        GetFullPathNameW(L"windows_python", MAX_PATH, full, 0);
        op.pFrom = full;
        if (SHFileOperationW(&op) || exists(L"windows_python"))
            return fail(L"The old folder windows_python cannot be removed. Close the converter and delete the folder", 0);
    }
    if (!CreateDirectoryW(L"windows_python", 0))
        return fail(L"This folder cannot be written to. Unpack the ZIP to another place, for example C:\\p3psp", GetLastError());
    PostMessageW(win, WM_STEP, 0, (LPARAM)L"Downloading Python (48 MB) ...");
    if (!download() || stop)
        return 0;
    PostMessageW(win, WM_STEP, 1, (LPARAM)L"Unpacking Python ...");
    GetSystemDirectoryW(dir, MAX_PATH);
    _snwprintf(cmd, MAX_PATH + 199, L"\"%ls\\tar.exe\" -xzf " ARCHIVE L" -C windows_python", dir);
    if (run(cmd, job, 1) || !exists(PY))
        return fail(L"Python could not be unpacked", 0);
    DeleteFileW(ARCHIVE);
    if (stop)
        return 0;
    PostMessageW(win, WM_STEP, 1, (LPARAM)L"Downloading two Python packages (numpy, Pillow) ...");
    wchar_t pip[] = L"\"" PY L"\" -I -m pip install --disable-pip-version-check --no-warn-script-location --only-binary :all: --require-hashes -r tools\\windows_requirements.txt";
    if (run(pip, job, 0))
        return fail(L"The Python packages could not be downloaded", 0);
    if (stop)
        return 0;
    HANDLE f = CreateFileW(DONE, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    if (f == INVALID_HANDLE_VALUE)
        return fail(L"The folder windows_python cannot be written to", GetLastError());
    CloseHandle(f);
    return 1;
}

static DWORD WINAPI work(void *arg)
{
    (void)arg;
    int ok = prepare();
    PostMessageW(win, WM_END, ok, 0);
    return 0;
}

static LRESULT CALLBACK proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    switch (m) {
    case WM_STEP: /* a: no percentage for this one */
        SetWindowTextW(label, (const wchar_t *)b);
        SetWindowLongPtrW(bar, GWL_STYLE, WS_CHILD | WS_VISIBLE | (a ? PBS_MARQUEE : 0));
        SendMessageW(bar, PBM_SETMARQUEE, a, 0);
        return 0;
    case WM_PERCENT:
        SendMessageW(bar, PBM_SETPOS, a, 0);
        return 0;
    case WM_END:
        PostQuitMessage((int)a);
        return 0;
    case WM_CLOSE: /* the next start begins again */
        InterlockedExchange(&stop, 1);
        SetWindowTextW(label, L"Stopping ...");
        TerminateJobObject(job, 1);
        return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

/* 1: Python is there */
static int first_start(HINSTANCE self)
{
    HANDLE one = CreateMutexW(0, TRUE, L"Local\\p3-psp-convert-first-start");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(0, L"The first start is still running in another window.", TITLE, MB_ICONINFORMATION);
        return 0;
    }
    INITCOMMONCONTROLSEX ic = { sizeof ic, ICC_PROGRESS_CLASS };
    InitCommonControlsEx(&ic);
    WNDCLASSEXW wc = { .cbSize = sizeof wc, .lpfnWndProc = proc, .hInstance = self, .lpszClassName = L"p3start", .hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1),
                       .hCursor = LoadCursorW(0, (LPCWSTR)IDC_ARROW), .hIcon = LoadIconW(self, MAKEINTRESOURCEW(1)) };
    RegisterClassExW(&wc);
    int dpi = GetDpiForSystem();
#define D(x) MulDiv(x, dpi, 96)
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = { 0, 0, D(440), D(112) };
    AdjustWindowRect(&r, style, FALSE);
    int w = r.right - r.left, h = r.bottom - r.top;
    win = CreateWindowExW(0, L"p3start", TITLE L": first start", style, (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, 0, 0, self, 0);
    label = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE, D(20), D(18), D(400), D(20), win, 0, self, 0);
    bar = CreateWindowExW(0, PROGRESS_CLASSW, 0, WS_CHILD | WS_VISIBLE, D(20), D(44), D(400), D(18), win, 0, self, 0);
    HWND note = CreateWindowExW(0, L"STATIC", L"Only once. Everything stays in the folder windows_python.", WS_CHILD | WS_VISIBLE, D(20), D(76), D(400), D(20), win, 0, self, 0);
    NONCLIENTMETRICSW nm = { .cbSize = sizeof nm };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
    HFONT font = CreateFontIndirectW(&nm.lfMessageFont);
    SendMessageW(label, WM_SETFONT, (WPARAM)font, 0);
    SendMessageW(note, WM_SETFONT, (WPARAM)font, 0);
    ShowWindow(win, SW_SHOWNORMAL);
    job = CreateJobObjectW(0, 0); /* closed or killed: what was started ends as well */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li = { .BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE };
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    HANDLE t = CreateThread(0, 0, work, 0, 0, 0);
    MSG msg;
    while (GetMessageW(&msg, 0, 0, 0) > 0)
        TranslateMessage(&msg), DispatchMessageW(&msg);
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t), CloseHandle(job);
    DestroyWindow(win);
    ReleaseMutex(one), CloseHandle(one);
    return (int)msg.wParam && !stop;
}

/* what went wrong, with the last lines of the log */
static void show_fault(const wchar_t *text)
{
    static char raw[1201];
    static wchar_t tail[1201], all[2200];
    DWORD n = 0;
    HANDLE f = CreateFileW(LOG, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD size = GetFileSize(f, 0);
        SetFilePointer(f, size > 1200 ? (LONG)(size - 1200) : 0, 0, FILE_BEGIN);
        ReadFile(f, raw, 1200, &n, 0);
        CloseHandle(f);
    }
    MultiByteToWideChar(CP_UTF8, 0, raw, (int)n, tail, 1200);
    _snwprintf(all, 2199, n ? L"%ls.\n\n%ls\n\nAll of it: " LOG : L"%ls.", text, tail);
    MessageBoxW(0, all, TITLE, MB_ICONERROR);
}

int WINAPI wWinMain(HINSTANCE self, HINSTANCE before, PWSTR args, int show)
{
    (void)before, (void)args, (void)show;
    static wchar_t at[32768];
    GetModuleFileNameW(0, at, 32767);
    wchar_t *end = wcsrchr(at, L'\\');
    if (end)
        *end = 0;
    if (!SetCurrentDirectoryW(at) || !exists(L"tools\\convert_gui.py")) {
        MessageBoxW(0, L"The folder \"tools\" is not beside this program. Unpack the whole ZIP first and start the program from the unpacked folder.", TITLE, MB_ICONERROR);
        return 1;
    }
    if (!exists(DONE) || !exists(PY)) {
        if (!first_start(self)) {
            if (fault[0] && !stop)
                show_fault(fault);
            return 1;
        }
    }
    wchar_t gui[] = L"\"" PY L"\" -I -X utf8 tools\\convert_gui.py";
    int code = run(gui, 0, 1);
    if (code)
        show_fault(fault[0] ? fault : L"The converter's window closed with an error");
    return code != 0;
}
