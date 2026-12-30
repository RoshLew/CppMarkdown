#include "app.h"

#include <objidl.h>

#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

#pragma comment(lib, "comctl32")
#pragma comment(lib, "comdlg32")
#pragma comment(lib, "dwmapi")
#pragma comment(lib, "gdiplus")
#pragma comment(lib, "ole32")
#pragma comment(lib, "shell32")
#pragma comment(lib, "shlwapi")
#pragma comment(lib, "uxtheme")

extern "C" int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int show) {
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
    if (FAILED(OleInitialize(nullptr)) || !LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) return 1;
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_TAB_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&ic);
    ULONG_PTR gdi = 0;
    Gdiplus::GdiplusStartupInput in;
    Gdiplus::GdiplusStartup(&gdi, &in, nullptr);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int code = 1;
    if (argc == 3 && !wcscmp(argv[1], L"--selftest")) code = selfTest(argv[2]);
    else if (app.create(show)) {
        for (int i = 1; i < argc; i++) app.open(argv[i]);
        code = app.loop();
    }
    LocalFree(argv);
    Gdiplus::GdiplusShutdown(gdi);
    OleUninitialize();
    return code;
}
