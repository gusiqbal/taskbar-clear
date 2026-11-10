// taskbar.c: makes the Windows 11 (22H2+) taskbar fully transparent.
// Loads taptb.dll into the Explorer that owns the taskbar, then blocks in GetMessage
// until Explorer restarts (TaskbarCreated), so it uses no CPU while idle.
//
// Build (macOS/Linux): zig cc -target x86_64-windows-gnu -Os -s -Wl,--subsystem,windows -o taskbar.exe taskbar.c -lole32 -luser32
// Build (MSVC):        cl /O1 taskbar.c ole32.lib user32.lib /link /subsystem:windows
// Turn off: end taskbar.exe in Task Manager, then restart "Windows Explorer" there.

#include <windows.h>
#include <wchar.h>

// Must match CLSID_TAP in taptb.cpp.
static const CLSID CLSID_TAP = {0xbb148876, 0x770e, 0x4173, {0xa6, 0x51, 0x4a, 0x7f, 0xbc, 0x48, 0x98, 0xba}};

typedef HRESULT(WINAPI *InitXamlDiagEx)(PCWSTR, DWORD, PCWSTR, PCWSTR, CLSID, PCWSTR);

static UINT taskbar_created;
static DWORD injected_pid;
static int tries;

static HRESULT inject(void) {
    static InitXamlDiagEx ixde;
    if (!ixde) {
        HMODULE wux = LoadLibraryExW(L"Windows.UI.Xaml.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!wux || !(ixde = (InitXamlDiagEx)GetProcAddress(wux, "InitializeXamlDiagnosticsEx")))
            return HRESULT_FROM_WIN32(GetLastError());
    }

    DWORD pid = 0;
    HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!tray || !GetWindowThreadProcessId(tray, &pid)) return E_PENDING; // Explorer not up yet
    if (pid == injected_pid) return S_OK;

    WCHAR dll[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, dll, MAX_PATH);
    WCHAR *slash = wcsrchr(dll, L'\\');
    if (!n || n == MAX_PATH || !slash || (slash - dll) + 11 > MAX_PATH) return E_FAIL;
    lstrcpyW(slash + 1, L"taptb.dll"); // DLL sits next to the exe

    HRESULT hr = ixde(L"VisualDiagConnection1", pid, L"", dll, CLSID_TAP, NULL);
    if (SUCCEEDED(hr)) injected_pid = pid;
    return hr;
}

static void attempt(HWND w) {
    HRESULT hr = inject();
    if (SUCCEEDED(hr)) {
        KillTimer(w, 1);
        tries = 0;
    } else if (++tries < 20) {
        // ponytail: at logon Explorer's XAML may not be loaded yet; retry every 3 s for one minute.
        SetTimer(w, 1, 3000, NULL);
    } else {
        KillTimer(w, 1);
        tries = 0;
        WCHAR msg[64];
        wsprintfW(msg, L"Could not load taptb.dll into Explorer (0x%08lX).", hr);
        MessageBoxW(NULL, msg, L"Taskbar", MB_ICONWARNING);
    }
}

static LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == taskbar_created) { tries = 0; attempt(w); return 0; } // Explorer restarted
    if (m == WM_TIMER) { attempt(w); return 0; }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(w, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev; (void)cmd; (void)show;
    CreateMutexW(NULL, FALSE, L"Local\\TaskbarClear");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0; // already running

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.lpszClassName = L"TaskbarClear";
    RegisterClassW(&wc);
    // Hidden top-level window: message-only windows do not receive the TaskbarCreated broadcast.
    HWND w = CreateWindowExW(0, wc.lpszClassName, NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    if (!w) return 1;

    attempt(w);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}
