#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include "win32/app.h"

#include <cwchar>

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\EdgeDesktop_SingleInstance_v1");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        // Bring up the existing instance's Settings window
        HWND existing = FindWindowW(edgedesktop::win32::kMessageWindowClassName, nullptr);
        if (existing) {
            PostMessageW(existing, edgedesktop::win32::WM_APP_SHOW_SETTINGS, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    bool forceMinimized = false;
    if (lpCmdLine && wcsstr(lpCmdLine, L"--minimized") != nullptr) {
        forceMinimized = true;
    }

    edgedesktop::win32::App app;
    int exitCode = app.Run(hInstance, forceMinimized);

    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return exitCode;
}
