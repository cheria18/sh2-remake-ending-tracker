// Native Win32 entry point (wWinMain) for SH2 Remake Ending Tracker.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

#include "gui.hpp"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, PWSTR /*lpCmdLine*/, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetCurrentProcessExplicitAppUserModelID(L"SH2Remake.EndingTracker.1");

    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    std::wstring initial_file;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        if (argc > 1 && argv[1] && argv[1][0] != L'\0') {
            initial_file = argv[1];
        }
        LocalFree(argv);
    }

    int exit_code = 1;
    {
        sh2::AppWindow app;
        if (app.create(hInstance, nCmdShow, initial_file)) {
            exit_code = app.message_loop();
        }
    }

    if (SUCCEEDED(coHr)) {
        CoUninitialize();
    }
    return exit_code;
}
