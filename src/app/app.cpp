// The main window: tabs, files, commands and the preview.
#include "app.h"

#include <dwmapi.h>
#include <shlobj.h>
#include <uxtheme.h>

#include <algorithm>

App app;

namespace {
constexpr UINT WM_UPDATE = WM_APP + 1, WM_SYNC = WM_APP + 2;
constexpr UINT_PTR TIMER_SLOW = 1;
const UINT FIND_MESSAGE = RegisterWindowMessageW(FINDMSGSTRINGW);
const wchar_t MD_FILTER[] = L"Markdown (*.md)\0*.md;*.markdown;*.mdown;*.mkd\0Text (*.txt)\0*.txt\0All files\0*.*\0";

LRESULT CALLBACK mainProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) app.hwnd = h;
    return app.onMessage(m, w, l);
}
LRESULT CALLBACK editProc(HWND, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR t) { return app.onEdit(*(Tab*)t, m, w, l); }
LRESULT CALLBACK previewProc(HWND, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) { return app.onPreview(m, w, l); }

fs::file_time_type stampOf(const fs::path& p) {
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    return ec ? fs::file_time_type{} : t;
}
bool under(const fs::path& p, const fs::path& dir) {
    std::wstring a = lower(p.wstring()), b = lower(dir.wstring());
    if (!b.empty() && b.back() != L'\\') b += L'\\';
    return !dir.empty() && a.starts_with(b);
}
}  // namespace

// ---- Start-up and layout ----------------------------------------------------

bool App::create(int show) {
    settings = Settings::load(configDir() / L"settings.ini");
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{sizeof wc};
    wc.lpfnWndProc = mainProc;
    wc.hInstance = inst;
    wc.hIcon = wc.hIconSm = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"CppMarkWindow";
    RegisterClassExW(&wc);
    int x = CW_USEDEFAULT, y = 0, w = 1100, h = 760;
    if (settings.window) {
        auto& r = *settings.window;
        RECT rc{r[0], r[1], r[0] + r[2], r[1] + r[3]};
        // The monitor it was on may be gone.
        if (MonitorFromRect(&rc, MONITOR_DEFAULTTONULL)) x = r[0], y = r[1], w = r[2], h = r[3];
    }
    if (!CreateWindowExW(WS_EX_ACCEPTFILES, wc.lpszClassName, L"CppMark", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h, nullptr, nullptr, inst, nullptr)) return false;
    dpi = GetDpiForWindow(hwnd);
    if (!settings.window) SetWindowPos(hwnd, nullptr, 0, 0, px(w), px(h), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    auto child = [&](const wchar_t* cls, DWORD style) { return CreateWindowExW(0, cls, L"", WS_CHILD | WS_CLIPSIBLINGS | style, 0, 0, 0, 0, hwnd, nullptr, inst, nullptr); };
    tabs = child(WC_TABCONTROLW, WS_VISIBLE | TCS_FOCUSNEVER);
    side = child(WC_TREEVIEWW, TVS_HASBUTTONS | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_NOHSCROLL);
    status = child(STATUSCLASSNAMEW, SBARS_SIZEGRIP);
    preview = makeEdit(true);
    SetWindowSubclass(preview, previewProc, 1, 0);
    accel = buildAccelerators();
    fonts();
    newTab();
    applyTheme();
    if (settings.onTop) SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ShowWindow(hwnd, settings.maximized && (show == SW_SHOWDEFAULT || show == SW_SHOWNORMAL) ? SW_SHOWMAXIMIZED : show);
    layout();
    refresh();
    refreshSlow();
    return true;
}

int App::loop() {
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (findDialog && IsDialogMessageW(findDialog, &m)) continue;
        if (TranslateAcceleratorW(hwnd, accel, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return (int)m.wParam;
}

HWND App::makeEdit(bool readOnly) {
    HWND h = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | WS_CLIPSIBLINGS | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL | (readOnly ? ES_READONLY : 0), 0, 0, 0, 0, hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, EM_EXLIMITTEXT, 0, 0x7FFFFFFE);
    SendMessageW(h, EM_SETTEXTMODE, TM_RICHTEXT | TM_MULTILEVELUNDO, 0);
    SendMessageW(h, EM_SETUNDOLIMIT, readOnly ? 0 : 1000, 0);
    // Straight quotes and plain input: no automatic fonts or link detection.
    SendMessageW(h, EM_SETLANGOPTIONS, 0, SendMessageW(h, EM_GETLANGOPTIONS, 0, 0) & ~(IMF_AUTOFONT | IMF_AUTOFONTSIZEADJUST | IMF_AUTOKEYBOARD));
    SendMessageW(h, EM_SETEVENTMASK, 0, readOnly ? 0 : ENM_CHANGE | ENM_SELCHANGE);
    // Dropped files go to the window; dropped rich text is not wanted.
    RevokeDragDrop(h);
    DragAcceptFiles(h, TRUE);
    return h;
}

void App::fonts() {
    NONCLIENTMETRICSW n{sizeof n};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof n, &n, 0, dpi);
    if (font) DeleteObject(font);
    font = CreateFontIndirectW(&n.lfMessageFont);
    for (HWND h : {tabs, side, status}) SendMessageW(h, WM_SETFONT, (WPARAM)font, TRUE);
}

void App::layout() {
    if (!status || docs.empty()) return;
    RECT r;
    GetClientRect(hwnd, &r);
    const bool chrome = !full;
    setPaged(pageWanted());
    ShowWindow(status, chrome && settings.statusBar ? SW_SHOWNA : SW_HIDE);
    if (chrome && settings.statusBar) {
        SendMessageW(status, WM_SIZE, 0, 0);
        RECT s;
        GetWindowRect(status, &s);
        r.bottom -= s.bottom - s.top;
        int w = r.right, parts[] = {w - px(430), w - px(300), w - px(180), w - px(110), -1};
        SendMessageW(status, SB_SETPARTS, std::size(parts), (LPARAM)parts);
    }
    RECT t{0, 0, 100, 0};
    TabCtrl_AdjustRect(tabs, TRUE, &t);
    int th = chrome ? -t.top : 0;
    ShowWindow(tabs, chrome ? SW_SHOWNA : SW_HIDE);
    SetWindowPos(tabs, HWND_BOTTOM, 0, 0, r.right, th, SWP_NOACTIVATE);
    r.top = th;
    ShowWindow(side, settings.sidebar ? SW_SHOWNA : SW_HIDE);
    if (settings.sidebar) {
        int w = std::min<int>(px(240), r.right / 3);
        MoveWindow(side, 0, r.top, w, r.bottom - r.top, TRUE);
        r.left = w + 1;
    }
    int mid = r.right;
    splitter = {};
    if (paged) MoveWindow(preview, r.left, r.top, std::max<int>(r.right - r.left, 0), r.bottom - r.top, TRUE);
    else if (settings.split) {
        mid = r.left + MulDiv(r.right - r.left, settings.splitPercent, 100);
        splitter = {mid, r.top, mid + px(5), r.bottom};
        MoveWindow(preview, splitter.right, r.top, std::max<int>(r.right - splitter.right, 0), r.bottom - r.top, TRUE);
    }
    ShowWindow(preview, paged || settings.split ? SW_SHOWNA : SW_HIDE);
    for (size_t i = 0; i < docs.size(); i++) {
        if (i == current) MoveWindow(docs[i]->edit, r.left, r.top, std::max<int>(mid - r.left, 0), r.bottom - r.top, TRUE);
        ShowWindow(docs[i]->edit, i == current && !paged ? SW_SHOWNA : SW_HIDE);
    }
    InvalidateRect(hwnd, nullptr, TRUE);
}

void App::applyTheme() {
    themeNames = Theme::list(themesDir());
    bool system = settings.theme == L"System";
    theme = Theme::load(themesDir(), system ? (systemDark() ? L"Dark" : L"Light") : settings.theme);
    BOOL dark = theme.dark;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    const wchar_t* scroll = dark ? L"DarkMode_Explorer" : L"Explorer";
    SetWindowTheme(side, scroll, nullptr);
    SetWindowTheme(preview, scroll, nullptr);
    SendMessageW(preview, EM_SETBKGNDCOLOR, 0, colour(theme.background));
    TreeView_SetBkColor(side, colour(theme.codeBackground));
    TreeView_SetTextColor(side, colour(theme.text));
    for (auto& t : docs) {
        SetWindowTheme(t->edit, scroll, nullptr);
        SendMessageW(t->edit, EM_SETBKGNDCOLOR, 0, colour(theme.background));
        t->cache.clear();
    }
    rebuildMenu();
    later();
}

void App::rebuildMenu() {
    HMENU old = menu;
    menu = buildMenu(settings.recentFiles, themeNames);
    if (!full) SetMenu(hwnd, menu);
    if (old) DestroyMenu(old);
}

void App::checkMenu() {
    auto check = [&](int id, bool on) { CheckMenuItem(menu, id, on ? MF_CHECKED : MF_UNCHECKED); };
    check(CMD_VISUAL, paged), check(CMD_SOURCE, settings.sourceMode), check(CMD_SPLIT, settings.split && !paged), check(CMD_FOCUS, settings.focus && !paged), check(CMD_SIDEBAR, settings.sidebar);
    check(CMD_FILES, settings.sidebar && settings.sidebarFiles), check(CMD_OUTLINE, settings.sidebar && !settings.sidebarFiles), check(CMD_STATUS, settings.statusBar);
    check(CMD_ON_TOP, settings.onTop), check(CMD_THEME_SYSTEM, settings.theme == L"System");
    for (size_t i = 0; i < themeNames.size(); i++) check(CMD_THEME + (int)i, themeNames[i] == settings.theme);
    auto enable = [&](int id, bool on) { EnableMenuItem(menu, id, on ? MF_ENABLED : MF_GRAYED); };
    enable(CMD_UNDO, SendMessageW(tab().edit, EM_CANUNDO, 0, 0)), enable(CMD_REDO, SendMessageW(tab().edit, EM_CANREDO, 0, 0));
    enable(CMD_REVERT, !tab().path.empty());
    enable(CMD_FOCUS, !paged);
    const bool cell = paged && !tab().dirty && visual::inTable({tab().doc, rendered}, getSel(tab().edit).b);
    for (int id : {CMD_ROW_BELOW, CMD_COLUMN_RIGHT, CMD_DELETE_ROW, CMD_DELETE_COLUMN}) enable(id, cell);
}

void App::toggleFull() {
    full = !full;
    DWORD style = GetWindowLongW(hwnd, GWL_STYLE);
    if (full) {
        MONITORINFO mi{sizeof mi};
        GetWindowPlacement(hwnd, &placement);
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        SetMenu(hwnd, nullptr);
        SetWindowLongW(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        auto& r = mi.rcMonitor;
        SetWindowPos(hwnd, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetMenu(hwnd, menu);
        SetWindowPlacement(hwnd, &placement);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    layout();
}

void App::setZoom(int z) {
    settings.zoom = std::clamp(z, 30, 500);
    for (auto& t : docs) SendMessageW(t->edit, EM_SETZOOM, settings.zoom, 100);
    SendMessageW(preview, EM_SETZOOM, settings.zoom, 100);
    SetTimer(hwnd, TIMER_SLOW, 100, nullptr);
}

void App::saveSettings() {
    if (!full) GetWindowPlacement(hwnd, &placement);
    auto& r = placement.rcNormalPosition;
    // Placement uses work area coordinates; the difference is the taskbar's.
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi);
    int dx = mi.rcWork.left - mi.rcMonitor.left, dy = mi.rcWork.top - mi.rcMonitor.top;
    settings.window = {r.left + dx, r.top + dy, r.right - r.left, r.bottom - r.top};
    settings.maximized = placement.showCmd == SW_SHOWMAXIMIZED;
    settings.save(configDir() / L"settings.ini");
}

// ---- Prompts ----------------------------------------------------------------

int App::message(const std::wstring& text, UINT flags) {
    lastMessage = text;
    return testing ? answer : MessageBoxW(hwnd, text.c_str(), L"CppMark", flags);
}

struct Ask {
    const std::wstring &title, &label;
    std::wstring value;
};
static INT_PTR CALLBACK askProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_INITDIALOG) {
        auto* a = (Ask*)l;
        SetWindowLongPtrW(h, DWLP_USER, l);
        SetWindowTextW(h, a->title.c_str());
        SetDlgItemTextW(h, IDC_LABEL, a->label.c_str());
        SetDlgItemTextW(h, IDC_TEXT, a->value.c_str());
        SendDlgItemMessageW(h, IDC_TEXT, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(h, IDC_TEXT));
        return FALSE;
    }
    if (m != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDOK) {
        HWND e = GetDlgItem(h, IDC_TEXT);
        std::wstring s(GetWindowTextLengthW(e) + 1, 0);
        s.resize(GetWindowTextW(e, s.data(), (int)s.size()));
        ((Ask*)GetWindowLongPtrW(h, DWLP_USER))->value = s;
    }
    if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) EndDialog(h, LOWORD(w));
    return TRUE;
}
std::wstring App::ask(const std::wstring& title, const std::wstring& label, const std::wstring& value) {
    Ask a{title, label, value};
    return !testing && DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_INPUT), hwnd, askProc, (LPARAM)&a) == IDOK ? a.value : L"";
}

struct Quick {
    fs::path root, chosen;
    std::vector<fs::path> all;
    std::vector<size_t> shown;
};
static void fillQuick(HWND h, Quick& q) {
    wchar_t text[200];
    GetDlgItemTextW(h, IDC_TEXT, text, 200);
    std::vector<std::pair<int, size_t>> found;
    for (size_t i = 0; i < q.all.size(); i++)
        if (auto s = fuzzy(text, q.all[i].lexically_relative(q.root).wstring())) found.push_back({-*s, i});
    std::sort(found.begin(), found.end());
    if (found.size() > 200) found.resize(200);
    HWND l = GetDlgItem(h, IDC_ITEMS);
    SendMessageW(l, WM_SETREDRAW, FALSE, 0);
    SendMessageW(l, LB_RESETCONTENT, 0, 0);
    q.shown.clear();
    for (auto& [_, i] : found) q.shown.push_back(i), SendMessageW(l, LB_ADDSTRING, 0, (LPARAM)q.all[i].lexically_relative(q.root).c_str());
    SendMessageW(l, LB_SETCURSEL, 0, 0);
    SendMessageW(l, WM_SETREDRAW, TRUE, 0);
}
static INT_PTR CALLBACK quickProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* q = (Quick*)GetWindowLongPtrW(h, DWLP_USER);
    if (m == WM_INITDIALOG) {
        SetWindowLongPtrW(h, DWLP_USER, l);
        fillQuick(h, *(Quick*)l);
        // The arrow keys move through the list while typing.
        SetWindowSubclass(GetDlgItem(h, IDC_TEXT), [](HWND e, UINT m2, WPARAM w2, LPARAM l2, UINT_PTR, DWORD_PTR) -> LRESULT {
            if (m2 == WM_KEYDOWN && (w2 == VK_UP || w2 == VK_DOWN || w2 == VK_PRIOR || w2 == VK_NEXT)) return SendDlgItemMessageW(GetParent(e), IDC_ITEMS, m2, w2, l2);
            return DefSubclassProc(e, m2, w2, l2);
        }, 1, 0);
        SetFocus(GetDlgItem(h, IDC_TEXT));
        return FALSE;
    }
    if (m != WM_COMMAND || !q) return FALSE;
    if (LOWORD(w) == IDC_TEXT && HIWORD(w) == EN_CHANGE) fillQuick(h, *q);
    if (LOWORD(w) == IDOK || (LOWORD(w) == IDC_ITEMS && HIWORD(w) == LBN_DBLCLK)) {
        auto i = (size_t)SendDlgItemMessageW(h, IDC_ITEMS, LB_GETCURSEL, 0, 0);
        if (i < q->shown.size()) q->chosen = q->all[q->shown[i]];
        EndDialog(h, IDOK);
    }
    if (LOWORD(w) == IDCANCEL) EndDialog(h, IDCANCEL);
    return TRUE;
}
void App::quickOpen() {
    Quick q;
    q.root = !settings.folder.empty() ? fs::path(settings.folder) : tab().path.parent_path();
    if (q.root.empty()) {
        pickFolder();
        q.root = settings.folder;
        if (q.root.empty()) return;
    }
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    q.all = documents(q.root, 20000);
    SetCursor(old);
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_QUICK), hwnd, quickProc, (LPARAM)&q);
    if (!q.chosen.empty()) open(q.chosen);
}

std::vector<fs::path> App::pickOpen(bool pictures) {
    std::vector<wchar_t> b(32768);
    OPENFILENAMEW o{sizeof o};
    o.hwndOwner = hwnd;
    o.lpstrFilter = pictures ? L"Pictures\0*.png;*.jpg;*.jpeg;*.gif;*.bmp;*.tif;*.tiff;*.svg;*.webp\0All files\0*.*\0" : L"Documents\0*.md;*.markdown;*.mdown;*.mkd;*.txt;*.docx\0All files\0*.*\0";
    o.lpstrFile = b.data();
    o.nMaxFile = (DWORD)b.size();
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_EXPLORER | (pictures ? 0 : OFN_ALLOWMULTISELECT);
    std::vector<fs::path> out;
    if (!GetOpenFileNameW(&o)) return out;
    fs::path first = b.data();
    const wchar_t* p = b.data() + wcslen(b.data()) + 1;
    if (!*p || pictures) return {first};
    for (; *p; p += wcslen(p) + 1) out.push_back(first / p);
    return out;
}
fs::path App::pickSave(const std::wstring& name, const wchar_t* filter, const wchar_t* ext) {
    std::vector<wchar_t> b(32768);
    wcscpy_s(b.data(), b.size(), name.c_str());
    const fs::path& from = tab().path.empty() ? tab().source : tab().path;
    std::wstring dir = from.empty() ? settings.folder : from.parent_path().wstring();
    OPENFILENAMEW o{sizeof o};
    o.hwndOwner = hwnd;
    o.lpstrFilter = filter;
    o.lpstrFile = b.data();
    o.nMaxFile = (DWORD)b.size();
    o.lpstrInitialDir = dir.empty() ? nullptr : dir.c_str();
    o.lpstrDefExt = ext;
    o.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST;
    return GetSaveFileNameW(&o) ? b.data() : L"";
}
void App::pickFolder() {
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    IShellItem* item = nullptr;
    wchar_t* path = nullptr;
    if (SUCCEEDED(d->Show(hwnd)) && SUCCEEDED(d->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        settings.folder = path;
        settings.sidebar = settings.sidebarFiles = true;
        CoTaskMemFree(path);
        layout();
        fillSide();
    }
    if (item) item->Release();
    d->Release();
}

// ---- Tabs and files ---------------------------------------------------------

void Tab::dropMedia() {
    std::error_code ec;
    if (!media.empty()) fs::remove_all(media, ec);
    media.clear();
}

// Writes the pictures of a Word document where the preview can find them.
static fs::path unpack(const std::vector<docx::Picture>& pictures) {
    static int count = 0;
    std::error_code ec;
    if (pictures.empty()) return {};
    fs::path dir = fs::temp_directory_path(ec) / (L"cppmark-word-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++count));
    fs::create_directories(dir / L"images", ec);
    for (auto& p : pictures) {
        fs::path to = dir / L"images" / p.name;
        if (!p.metafile) writeFile(to, p.bytes);
        else convertMetafile(p.bytes, to);
    }
    return dir;
}

void App::newTab() {
    auto t = std::make_unique<Tab>();
    t->edit = makeEdit(false);
    SetWindowSubclass(t->edit, editProc, 1, (DWORD_PTR)t.get());
    SetWindowTheme(t->edit, theme.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    SendMessageW(t->edit, EM_SETBKGNDCOLOR, 0, colour(theme.background));
    SendMessageW(t->edit, EM_SETZOOM, settings.zoom, 100);
    docs.push_back(std::move(t));
    TCITEMW it{TCIF_TEXT};
    it.pszText = const_cast<wchar_t*>(L"Untitled");
    TabCtrl_InsertItem(tabs, (int)docs.size() - 1, &it);
    select(docs.size() - 1);
}

void App::select(size_t i) {
    if (i >= docs.size()) return;
    current = i;
    TabCtrl_SetCurSel(tabs, (int)i);
    layout();
    if (IsWindowVisible(hwnd)) SetFocus(active());
    syncedAt = {-1, -1};
    checkDisk();
    refresh();
    refreshSlow();
}

void App::tabTitle(size_t i) {
    std::wstring s = (SendMessageW(docs[i]->edit, EM_GETMODIFY, 0, 0) ? L"*" : L"") + docs[i]->name, now(300, 0);
    TCITEMW it{TCIF_TEXT};
    it.pszText = now.data();
    it.cchTextMax = (int)now.size();
    TabCtrl_GetItem(tabs, (int)i, &it);
    if (s == now.c_str()) return;
    it.pszText = s.data();
    TabCtrl_SetItem(tabs, (int)i, &it);
}
void App::titles() {
    for (size_t i = 0; i < docs.size(); i++) tabTitle(i);
    std::wstring s = (SendMessageW(tab().edit, EM_GETMODIFY, 0, 0) ? L"*" : L"") + tab().name + L" - CppMark", now(400, 0);
    now.resize(GetWindowTextW(hwnd, now.data(), (int)now.size()));
    if (now != s) SetWindowTextW(hwnd, s.c_str());
}

bool App::open(const fs::path& given) {
    std::error_code ec;
    fs::path p = fs::weakly_canonical(given, ec);
    if (ec) p = fs::absolute(given, ec);
    for (size_t i = 0; i < docs.size(); i++)
        if (lower(docs[i]->path.wstring()) == lower(p.wstring()) || lower(docs[i]->source.wstring()) == lower(p.wstring())) return select(i), true;
    auto bytes = readFile(p);
    if (!bytes) {
        message(L"This file could not be opened:\n\n" + p.wstring(), MB_OK | MB_ICONWARNING);
        std::erase_if(settings.recentFiles, [&](const fs::path& r) { return lower(r.wstring()) == lower(p.wstring()); });
        rebuildMenu();
        return false;
    }
    Decoded d;
    docx::Result word;
    if (isWord(p)) {
        HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
        word = docx::read(*bytes, p.stem().wstring());
        SetCursor(old);
        if (!word.error.empty()) {
            message(L"This Word document could not be opened:\n\n" + p.wstring() + L"\n\n" + word.error, MB_OK | MB_ICONWARNING);
            return false;
        }
        d.text = std::move(word.text);
    } else d = decode(*bytes);
    if (d.text.find(L'\0') != d.text.npos) {
        message(L"This does not look like a text file:\n\n" + p.wstring(), MB_OK | MB_ICONWARNING);
        return false;
    }
    // An untouched empty tab is used again.
    Tab& c = tab();
    if (!c.path.empty() || SendMessageW(c.edit, EM_GETMODIFY, 0, 0) || !getText(c.edit).empty()) newTab();
    Tab& t = tab();
    if (isWord(p)) {
        // A new document made from the old one, which is never written to.
        t.source = p;
        t.name = p.stem().wstring() + L" (from Word)";
        t.media = unpack(word.pictures);
    } else {
        t.path = p;
        t.name = p.filename().wstring();
        t.stamp = stampOf(p);
    }
    t.noPage = false;
    t.encoding = d.encoding;
    t.ending = d.ending;
    setSel(t.edit, 0, LONG_MAX);
    insertText(t.edit, d.text);
    SendMessageW(t.edit, EM_EMPTYUNDOBUFFER, 0, 0);
    SendMessageW(t.edit, EM_SETMODIFY, FALSE, 0);
    setSel(t.edit, 0, 0);
    t.dirty = true;
    t.cache.clear();
    remember(settings.recentFiles, p);
    rebuildMenu();
    refresh();
    refreshSlow();
    if (t.doc.src != d.text) message(L"Some special characters in this file cannot be edited here. Saving it would change them.", MB_OK | MB_ICONWARNING);
    return true;
}

// Copies the pictures of a converted document into `dir`\images. Nothing there
// is overwritten: a picture whose name is taken gets another.
bool App::keepPictures(Tab& t, const fs::path& dir) {
    std::error_code ec;
    std::wstring text = getText(t.edit);
    const std::wstring before = text;
    for (fs::directory_iterator it(t.media / L"images", ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path from = it->path();
        const std::wstring link = pathToLink(L"images/" + from.filename().wstring());
        auto bytes = readFile(from);
        if (!bytes || text.find(link) == text.npos) continue;
        std::error_code e2;
        fs::path to = dir / L"images" / from.filename();
        for (int n = 2; fs::exists(to, e2) && readFile(to) != bytes; n++) to = dir / L"images" / (from.stem().wstring() + L"-" + std::to_wstring(n) + from.extension().wstring());
        fs::create_directories(dir / L"images", e2);
        DWORD e = fs::exists(to, e2) ? 0 : writeFile(to, *bytes);
        if (e) {
            message(L"A picture could not be saved:\n\n" + to.wstring() + L"\n\n" + errorText(e), MB_OK | MB_ICONERROR);
            return false;
        }
        size_t count = 0;
        if (to.filename() != from.filename()) text = edit::replaceAll(text, {link, true}, pathToLink(L"images/" + to.filename().wstring()), count);
    }
    if (text != before) {
        auto s = getSel(t.edit);
        setSel(t.edit, 0, LONG_MAX);
        insertText(t.edit, text);
        setSel(t.edit, s.a, s.b);
    }
    return true;
}

bool App::saveTo(Tab& t, const fs::path& p) {
    if (isWord(p)) {
        message(L"CppMark can open Word documents but not write them. Save it with a name that ends in .md instead.", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (!t.media.empty() && !keepPictures(t, p.parent_path())) return false;
    std::wstring text = getText(t.edit);
    bool lossy = false;
    std::string bytes = encode(text, t.encoding, t.ending, &lossy);
    if (lossy) {
        // ANSI cannot hold the text. UTF-8 can.
        if (message(L"This document has characters that its ANSI encoding cannot hold. Save it as UTF-8?", MB_OKCANCEL | MB_ICONQUESTION) == IDCANCEL) return false;
        t.encoding = Encoding::Utf8;
        bytes = encode(text, t.encoding, t.ending);
    }
    if (DWORD e = writeFile(p, bytes)) {
        message(L"The document could not be saved:\n\n" + p.wstring() + L"\n\n" + errorText(e), MB_OK | MB_ICONERROR);
        return false;
    }
    const bool moved = lower(t.path.wstring()) != lower(p.wstring());
    t.source.clear();
    t.dropMedia();
    t.path = p;
    t.name = p.filename().wstring();
    t.stamp = stampOf(p);
    // The file list may now be missing a file.
    if (moved && settings.sidebarFiles) treeMode = -1, fillSide();
    SendMessageW(t.edit, EM_SETMODIFY, FALSE, 0);
    remember(settings.recentFiles, p);
    rebuildMenu();
    titles();
    if (lower(p.wstring()) == lower((configDir() / L"settings.ini").wstring())) {
        // Preferences take effect when saved.
        auto s = Settings::fromIni(text);
        s.window = settings.window;
        s.recentFiles = settings.recentFiles;
        settings = s;
        setZoom(settings.zoom);
        applyTheme();
        layout();
        fillSide();
    }
    return true;
}

bool App::save(size_t i, bool as) {
    Tab& t = *docs[i];
    if (!as && !t.path.empty()) {
        if (auto now = stampOf(t.path); now != fs::file_time_type{} && now != t.stamp &&
            message(t.name + L" was changed by another program. Overwrite those changes?", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return false;
        return saveTo(t, t.path);
    }
    if (testing) return false;
    if (i != current) select(i);
    std::wstring name = !t.path.empty() ? t.path.filename().wstring() : t.source.stem().wstring();
    if (name.empty() && !heads.empty())
        for (wchar_t c : heads[0].text.substr(0, 60))
            if (c >= 32 && !wcschr(L"\\/:*?\"<>|", c)) name += c;
    while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) name.pop_back();
    fs::path p = pickSave(name.empty() ? L"Untitled" : name, MD_FILTER, L"md");
    return !p.empty() && saveTo(t, p);
}

bool App::confirmClose(size_t i) {
    if (!SendMessageW(docs[i]->edit, EM_GETMODIFY, 0, 0)) return true;
    if (!testing) select(i);
    int a = message(L"Save changes to " + docs[i]->name + L"?", MB_YESNOCANCEL | MB_ICONQUESTION);
    return a == IDNO || (a == IDYES && save(i, false));
}

bool App::closeTab(size_t i) {
    if (!confirmClose(i)) return false;
    if (docs.size() == 1) newTab();
    // The control goes first: its last messages still use the tab.
    DestroyWindow(docs[i]->edit);
    docs.erase(docs.begin() + i);
    TabCtrl_DeleteItem(tabs, (int)i);
    select(i < current ? current - 1 : std::min(current, docs.size() - 1));
    return true;
}

// Takes over changes made by other programs, unless there are edits to lose.
bool App::checkDisk() {
    Tab& t = tab();
    if (t.path.empty() || SendMessageW(t.edit, EM_GETMODIFY, 0, 0)) return false;
    auto now = stampOf(t.path);
    if (now == fs::file_time_type{}) return false;
    if (now == t.stamp) return true;
    auto b = readFile(t.path);
    if (!b) return false;
    Decoded d = decode(*b);
    if (d.text.find(L'\0') != d.text.npos) return false;
    t.stamp = now;
    t.encoding = d.encoding, t.ending = d.ending;
    if (d.text == getText(t.edit)) return true;
    auto s = getSel(t.edit);
    // An ordinary edit, so that Undo brings the old text back.
    setSel(t.edit, 0, LONG_MAX);
    insertText(t.edit, d.text);
    setSel(t.edit, s.a, s.b);
    SendMessageW(t.edit, EM_SETMODIFY, FALSE, 0);
    later();
    return true;
}

// ---- Keeping the view up to date --------------------------------------------

void App::later() {
    if (!updating) updating = true, PostMessageW(hwnd, WM_UPDATE, 0, 0);
}

void App::refresh() {
    updating = false;
    Tab& t = tab();
    if (t.composing) return;
    const bool changed = t.dirty;
    if (t.dirty) {
        std::wstring s = getText(t.edit);
        if (s.size() <= LIVE_LIMIT) t.doc = md::parse(s);
        else t.doc = {s, {}};
        t.dirty = false;
        SetTimer(hwnd, TIMER_SLOW, s.size() > 100'000 ? 500 : 120, nullptr);
    }
    if (pageWanted() != paged) layout();
    auto sel = getSel(t.edit);
    size_t caret = std::min(sel.b, t.doc.src.size());
    size_t line = std::count(t.doc.src.begin(), t.doc.src.begin() + caret, L'\n');
    // Behind a page the source is plain: marks that are hidden in it would push
    // its selection about. Once is enough, and more would break up Undo.
    if (!paged || t.cache.empty()) restyle(t.edit, {theme, settings.sourceMode || paged, settings.focus && !paged}, t.doc, line, t.cache);
    if (paged) {
        if (changed || renderedFor != &t) renderPreview();
        if (paged && !(synced == getSel(t.edit))) place(true);
    }
    titles();
    statusText();
}

void App::statusText() {
    Tab& t = tab();
    auto sel = getSel(t.edit);
    size_t caret = std::min(sel.b, t.doc.src.size());
    std::wstring_view s = t.doc.src;
    size_t line = std::count(s.begin(), s.begin() + caret, L'\n'), n = caret ? s.rfind(L'\n', caret - 1) : s.npos;
    size_t col = caret - (n == s.npos ? 0 : n + 1);
    std::wstring first = L" " + std::to_wstring(words) + L" words, " + std::to_wstring(s.size()) + L" characters";
    if (sel.b > sel.a) first += L"  (" + std::to_wstring(md::countWords(s.substr(sel.a, std::min(sel.b, s.size()) - sel.a))) + L" words selected)";
    if (s.size() > LIVE_LIMIT) first += L"  - too long for live preview";
    std::wstring parts[] = {first, L"Ln " + std::to_wstring(line + 1) + L", Col " + std::to_wstring(col + 1), label(t.encoding), label(t.ending), paged ? L"WYSIWYG" : settings.sourceMode ? L"Source" : L"Live"};
    for (size_t i = 0; i < std::size(parts); i++) SendMessageW(status, SB_SETTEXTW, i, (LPARAM)parts[i].c_str());
}

void App::refreshSlow() {
    KillTimer(hwnd, TIMER_SLOW);
    heads = md::outline(tab().doc);
    words = md::countWords(tab().doc.blocks.empty() ? tab().doc.src : md::plain(tab().doc));
    fillSide();
    statusText();
    renderPreview();
}

fs::path App::resolve(const std::wstring& url) const {
    std::wstring s = url.substr(0, url.find_first_of(L"#?"));
    if (lower(s).starts_with(L"file:///")) s = s.substr(8);
    s = percentDecode(s);
    fs::path p = s;
    // Never touch the network for a picture: that could reveal who is reading.
    if (s.empty() || isNetworkPath(s) || (s.find(L':') != s.npos && s.find(L':') != 1)) return {};
    const Tab& t = *docs[current];
    const fs::path base = t.path.empty() ? t.media : t.path.parent_path();
    if (p.is_relative() && base.empty()) return {};
    return (p.is_absolute() ? p : base / p).lexically_normal();
}

void App::renderPreview() {
    if (!paged && !settings.split) return;
    RECT r;
    GetClientRect(preview, &r);
    double scale = dpi / 1440.0 * settings.zoom / 100;  // pixels in a twip
    int width = std::max(int((r.right - 2 * px(20)) / scale) - 60, 1500);
    forgetPictures();
    Tab& t = tab();
    auto picture = [&](const std::wstring& url, int most) -> const md::Picture* {
        fs::path p = resolve(url);
        return p.empty() ? nullptr : loadPicture(p, most, scale, theme.background);
    };
    if (paged) {
        const bool other = renderedFor != &t;
        auto next = md::rtf(t.doc, theme, width, picture, getSel(t.edit).b);
        if (other) previewExact = false;
        const bool replaced = stream(next);
        rendered = std::move(next);
        renderedFor = &t;
        if (!previewExact) {
            // Never edit on a page that does not agree with the source.
            t.noPage = true;
            layout();
            later();
            return;
        }
        if (replaced) place(false);
        return;
    }
    renderedFor = &t;
    if (t.doc.src.size() > LIVE_LIMIT) rendered = {"{\\rtf1 This document is too long to preview.}", 0, {}, {}, {}};
    else rendered = md::rtf(t.doc, theme, width, picture);
    POINT at{};
    SendMessageW(preview, EM_GETSCROLLPOS, 0, (LPARAM)&at);
    SendMessageW(preview, WM_SETREDRAW, FALSE, 0);
    streamRtf(preview, rendered.rtf, false);
    std::string().swap(rendered.rtf);
    insertPictures(preview, rendered);
    GETTEXTLENGTHEX gl{GTL_NUMCHARS | GTL_PRECISE, 1200};
    auto length = (size_t)SendMessageW(preview, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
    // The control may drop the last paragraph break.
    previewExact = length == rendered.length || length + 1 == rendered.length;
    SendMessageW(preview, EM_SETSCROLLPOS, 0, (LPARAM)&at);
    syncPreview(true);
    SendMessageW(preview, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(preview, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
}

// ---- Editing on the page ----------------------------------------------------

bool App::pageWanted() {
    const Tab& t = tab();
    const std::wstring x = lower(t.path.extension().wstring());
    // Settings and other plain text are not Markdown.
    const bool markdown = t.path.empty() || x == L".md" || x == L".markdown" || x == L".mdown" || x == L".mkd";
    return settings.visual && !settings.sourceMode && markdown && !t.noPage && t.doc.src.size() <= PAGE_LIMIT;
}

void App::setPaged(bool on) {
    if (on == paged) return;
    paged = on;
    rendered = {};
    renderedFor = nullptr;
    previewExact = false;
    ink = {};
    SendMessageW(preview, EM_SETREADONLY, !on, 0);
    SendMessageW(preview, EM_SETEVENTMASK, 0, on ? ENM_SELCHANGE : 0);
    // The source is styled in one mode and plain in the other.
    for (auto& t : docs) t->cache.clear();
    if (IsWindowVisible(hwnd) && (GetFocus() == preview || GetFocus() == tab().edit)) PostMessageW(hwnd, WM_SETFOCUS, 0, 0);
    later();
    SetTimer(hwnd, TIMER_SLOW, 10, nullptr);
}

// Shows `next` by replacing only the blocks that differ from what is there.
// Returns whether anything was replaced.
bool App::stream(const md::Rendered& next) {
    const auto& old = rendered;
    const size_t n = old.chunks.size(), m = next.chunks.size();
    auto part = [](const md::Rendered& r, size_t i) {
        size_t a = r.head + r.chunks[i].rtf, b = i + 1 < r.chunks.size() ? r.head + r.chunks[i + 1].rtf : r.rtf.size();
        return std::string_view(r.rtf).substr(a, b - a);
    };
    auto same = [&](size_t i, size_t j) { return part(old, i) == part(next, j) && old.chunks[i].pictures == next.chunks[j].pictures; };
    // The control may drop the last paragraph break.
    auto exact = [&] {
        std::wstring s = getText(preview, true);
        return s == next.text || s + L"\n" == next.text;
    };
    size_t first = 0, tail = 0;
    bool partly = previewExact && n && m && old.rtf.substr(0, old.head) == next.rtf.substr(0, next.head);
    if (partly) {
        while (first < std::min(n, m) && same(first, first)) first++;
        while (tail < std::min(n, m) - first && same(n - 1 - tail, m - 1 - tail)) tail++;
        if (first == n && first == m) return false;
        partly = tail > 0;  // the control's own last paragraph is left alone
    }
    POINT at{};
    SendMessageW(preview, EM_GETSCROLLPOS, 0, (LPARAM)&at);
    if (renderedFor != &tab()) at = {};
    const LRESULT mask = SendMessageW(preview, EM_SETEVENTMASK, 0, 0);
    SendMessageW(preview, WM_SETREDRAW, FALSE, 0);
    if (partly) {
        const size_t a = old.chunks[first].view, b = old.chunks[n - tail].view;
        const size_t x = next.head + next.chunks[first].rtf, y = next.head + next.chunks[m - tail].rtf;
        setSel(preview, a, b);
        if (x < y) streamRtf(preview, next.rtf.substr(0, next.head) + next.rtf.substr(x, y - x) + "}", true);
        else SendMessageW(preview, EM_REPLACESEL, FALSE, (LPARAM)L"");
        insertPictures(preview, next, a, next.chunks[m - tail].view);
        partly = exact();
    }
    previewExact = partly;
    if (!partly) {
        streamRtf(preview, next.rtf, false);
        insertPictures(preview, next);
        previewExact = exact();
    }
    SendMessageW(preview, EM_SETSCROLLPOS, 0, (LPARAM)&at);
    SendMessageW(preview, WM_SETREDRAW, TRUE, 0);
    SendMessageW(preview, EM_SETEVENTMASK, 0, mask);
    InvalidateRect(preview, nullptr, FALSE);
    return true;
}

// Puts the page's selection where the source's is.
void App::place(bool scroll) {
    synced = getSel(tab().edit);
    size_t a = visual::toView(rendered, synced.a), b = synced.a == synced.b ? a : std::max(a, visual::toView(rendered, synced.b));
    const LRESULT mask = SendMessageW(preview, EM_SETEVENTMASK, 0, 0);
    setSel(preview, a, b);
    if (scroll) SendMessageW(preview, EM_SCROLLCARET, 0, 0);
    SendMessageW(preview, EM_SETEVENTMASK, 0, mask);
    placed = getSel(preview);
}

// The user moved the caret or selected something on the page.
void App::pageMoved() {
    auto s = getSel(preview);
    if (s == placed || !previewExact || tab().dirty) return;
    placed = s;
    ink = {};
    setSel(tab().edit, 0, 0);
    auto at = visual::toSource(rendered, s, tab().doc.src.size());
    setSel(tab().edit, at.a, at.b);
    synced = getSel(tab().edit);
    statusText();
}

void App::change(const visual::State& s) {
    Tab& t = tab();
    const std::wstring& was = t.doc.src;
    if (s.text != was) {
        size_t a = 0, tail = 0;
        const size_t most = std::min(was.size(), s.text.size()), more = s.text.size() - was.size();
        while (a < most && was[a] == s.text[a]) a++;
        // Of the same letters in a row, the one before the caret is new.
        if (s.text.size() > was.size() && s.sel.b >= more && s.sel.b - more < a) a = s.sel.b - more;
        while (tail < most - a && was[was.size() - 1 - tail] == s.text[s.text.size() - 1 - tail]) tail++;
        const std::wstring in = s.text.substr(a, s.text.size() - tail - a);
        const auto sel = getSel(t.edit);
        // Typed as if in the source, so that Undo takes back whole words.
        if (in.size() == 1 && in[0] >= 32 && a + tail == was.size() && sel.a == a && sel.b == a) SendMessageW(t.edit, WM_CHAR, in[0], 1);
        else {
            // Up to the very end, or the control keeps a line break there.
            setSel(t.edit, a, tail ? was.size() - tail : LONG_MAX);
            insertText(t.edit, in);
        }
        t.dirty = true;
    }
    if (!(getSel(t.edit) == s.sel)) setSel(t.edit, s.sel.a, s.sel.b);
    ink = s.ink;
    refresh();
    if (paged) place(true);
}

// Commands that mean something else on the page than in the source.
bool App::pageCommand(int id) {
    using namespace visual;
    using enum md::IK;
    auto style = [&](md::IK k) {
        bool ok = true;
        onSource([&](const Page& p, const State& s) {
            auto o = visual::style(p, s, k);
            ok = o.has_value();
            return o.value_or(s);
        });
        if (!ok) MessageBeep(MB_OK);
    };
    auto put = [&](const std::wstring& text, size_t caret) { onSource([&](const Page& p, const State& s) { return block(p, s, text, caret); }); };
    auto alert = [&](const wchar_t* k) {
        std::wstring s = std::wstring(L"> [!") + k + L"]\n> ";
        put(s, s.size());
    };
    auto makeList = [&](edit::Prefix k) { onSource([&](const Page& p, const State& s) { return list(p, s, k); }); };
    auto change = [&](Table k) { onSource([&](const Page& p, const State& s) { return table(p, s, k); }); };
    switch (id) {
        case CMD_CUT:
        case CMD_COPY: {
            if (tab().dirty) refresh();
            std::wstring s = copy({tab().doc, rendered}, getSel(tab().edit));
            if (!s.empty() && setClipboard(hwnd, s, toUtf8(md::html(md::parse(s)))) && id == CMD_CUT) pageCommand(CMD_DELETE);
            return true;
        }
        case CMD_DELETE: onSource([](const Page& p, const State& s) { return del(p, s, false); }); return true;
        case CMD_SELECT_ALL: setSel(preview, 0, LONG_MAX), pageMoved(); return true;
        case CMD_LINE_UP:
        case CMD_LINE_DOWN: onSource([&](const Page& p, const State& s) { return visual::move(p, s, id == CMD_LINE_UP); }); return true;
        case CMD_H0: case CMD_H1: case CMD_H2: case CMD_H3: case CMD_H4: case CMD_H5: case CMD_H6:
            onSource([&](const Page& p, const State& s) { return heading(p, s, id - CMD_H0); });
            return true;
        case CMD_LIST_BULLET: makeList(edit::Prefix::Bullet); return true;
        case CMD_LIST_ORDERED: makeList(edit::Prefix::Ordered); return true;
        case CMD_LIST_TASK: makeList(edit::Prefix::Task); return true;
        case CMD_QUOTE: onSource([](const Page& p, const State& s) { return quote(p, s); }); return true;
        case CMD_INDENT:
        case CMD_OUTDENT: onSource([&](const Page& p, const State& s) { return visual::tab(p, s, id == CMD_OUTDENT); }); return true;
        case CMD_CODE_BLOCK: put(L"```\n\n```", 4); return true;
        case CMD_MATH_BLOCK: put(L"$$\n\n$$", 3); return true;
        case CMD_TABLE: {
            std::wstring s = askTable();
            if (!s.empty()) put(s, 2);
            return true;
        }
        case CMD_RULE: put(L"---", 3); return true;
        case CMD_TOC: put(L"[TOC]", 5); return true;
        case CMD_ALERT_NOTE: alert(L"NOTE"); return true;
        case CMD_ALERT_TIP: alert(L"TIP"); return true;
        case CMD_ALERT_IMPORTANT: alert(L"IMPORTANT"); return true;
        case CMD_ALERT_WARNING: alert(L"WARNING"); return true;
        case CMD_ALERT_CAUTION: alert(L"CAUTION"); return true;
        case CMD_BOLD: style(Strong); return true;
        case CMD_ITALIC: style(Em); return true;
        case CMD_UNDERLINE: style(Under); return true;
        case CMD_STRIKE: style(Strike); return true;
        case CMD_CODE: style(Code); return true;
        case CMD_HIGHLIGHT: style(Mark); return true;
        case CMD_SUP: style(Sup); return true;
        case CMD_SUB: style(Sub); return true;
        case CMD_LINK: {
            if (tab().dirty) refresh();
            const std::wstring now = linkUrl({tab().doc, rendered}, getSel(tab().edit).b);
            std::wstring u = ask(L"Hyperlink", L"Address:", now.empty() ? L"https://" : now);
            if (!u.empty()) onSource([&](const Page& p, const State& s) { return link(p, s, u); });
            return true;
        }
        case CMD_ROW_BELOW: change(Table::RowBelow); return true;
        case CMD_COLUMN_RIGHT: change(Table::ColumnRight); return true;
        case CMD_DELETE_ROW: change(Table::DeleteRow); return true;
        case CMD_DELETE_COLUMN: change(Table::DeleteColumn); return true;
        case CMD_FOCUS: return true;
    }
    return false;
}

std::wstring App::askTable() {
    std::wstring s = ask(L"Insert Table", L"Rows and columns, for example 3 x 4:", L"3 x 3");
    wchar_t* end = nullptr;
    int rows = (int)wcstol(s.c_str(), &end, 10);
    while (end && *end && !iswdigit(*end)) end++;
    int cols = end ? _wtoi(end) : 0;
    return rows > 0 && cols > 0 ? edit::newTable(std::min(rows, 200), std::min(cols, 40)) : L"";
}

LRESULT App::onPage(UINT m, WPARAM w, LPARAM l) {
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
    using visual::Page, visual::State;
    auto typed = [&](std::wstring s) { onSource([&](const Page& p, const State& x) { return visual::type(p, x, s); }); };
    switch (m) {
        case WM_KEYDOWN:
            half = 0;
            if (w == VK_RETURN && !alt) return onSource([&](const Page& p, const State& s) { return ctrl ? visual::leave(p, s) : visual::enter(p, s, shift); }), 0;
            if (w == VK_TAB && !ctrl && !alt) return onSource([&](const Page& p, const State& s) { return visual::tab(p, s, shift); }), 0;
            if (w == VK_BACK && !alt) return onSource([&](const Page& p, const State& s) { return visual::backspace(p, s, ctrl); }), 0;
            if (w == VK_DELETE && !shift) return onSource([&](const Page& p, const State& s) { return visual::del(p, s, ctrl); }), 0;
            if (w == VK_INSERT) return 0;
            if (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN || w == VK_HOME || w == VK_END || w == VK_PRIOR || w == VK_NEXT) {
                const auto from = getSel(preview);
                LRESULT r = DefSubclassProc(preview, m, w, l);
                auto s = getSel(preview);
                if (s.a == s.b && !visual::onText(rendered, s.a)) {
                    const int dir = w == VK_LEFT ? -2 : w == VK_UP || w == VK_PRIOR ? -1 : w == VK_HOME || w == VK_END ? 0 : 1;
                    size_t to = visual::snap(rendered, s.a, dir);
                    // Nothing further that way.
                    if ((dir < 0 && to > from.a) || (dir > 0 && to < from.b)) to = from.a;
                    setSel(preview, to, to);
                }
                pageMoved();
                return r;
            }
            // The control's own formatting shortcuts would change only the page.
            if (ctrl && !alt && w != VK_CONTROL && w != VK_SHIFT) return 0;
            break;
        case WM_CHAR:
            if (w < 32 || w == 127) return 0;
            if (w >= 0xD800 && w < 0xDC00) return half = (wchar_t)w, 0;
            if (w >= 0xDC00 && w < 0xE000) {
                if (half) typed({half, (wchar_t)w});
                return half = 0, 0;
            }
            typed(std::wstring(1, (wchar_t)w));
            return 0;
        case WM_UNICHAR:
            if (w == UNICODE_NOCHAR) return TRUE;
            if (w >= 0x10000) typed({wchar_t(0xD800 + ((w - 0x10000) >> 10)), wchar_t(0xDC00 + ((w - 0x10000) & 0x3FF))});
            else if (w >= 32) typed(std::wstring(1, (wchar_t)w));
            return 0;
        // Input methods compose in a window of their own and then send letters.
        case WM_IME_STARTCOMPOSITION: case WM_IME_COMPOSITION: case WM_IME_ENDCOMPOSITION: case WM_IME_CHAR: return DefWindowProcW(preview, m, w, l);
        case WM_PASTE: paste(); return 0;
        case WM_COPY: command(CMD_COPY); return 0;
        case WM_CUT: command(CMD_CUT); return 0;
        case WM_CLEAR: command(CMD_DELETE); return 0;
        case WM_UNDO: case EM_UNDO: command(CMD_UNDO); return 0;
        case WM_CONTEXTMENU: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (l == -1) {
                SendMessageW(preview, EM_POSFROMCHAR, (WPARAM)&p, getSel(preview).b);
                ClientToScreen(preview, &p);
            }
            checkMenu();
            HMENU extra = nullptr;
            if (!tab().dirty && visual::inTable({tab().doc, rendered}, getSel(tab().edit).b)) {
                extra = CreatePopupMenu();
                for (auto [id, text] : {std::pair{CMD_CUT, L"Cu&t"}, {CMD_COPY, L"&Copy"}, {CMD_PASTE, L"&Paste"}, {CMD_EXIT, L""}, {CMD_ROW_BELOW, L"Insert &Row Below"}, {CMD_COLUMN_RIGHT, L"Insert Column to the Ri&ght"}, {CMD_DELETE_ROW, L"&Delete Row"}, {CMD_DELETE_COLUMN, L"Delete C&olumn"}})
                    AppendMenuW(extra, *text ? MF_STRING : MF_SEPARATOR, *text ? id : 0, text);
            }
            TrackPopupMenu(extra ? extra : GetSubMenu(menu, 1), TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, nullptr);
            if (extra) DestroyMenu(extra);
            return 0;
        }
    }
    return -1;  // for the caller to go on with
}

// Puts the caret's block, or the top one when the caret is out of view, at the
// same height in the preview as in the source.
void App::syncPreview(bool force) {
    if (paged || !settings.split || !previewExact || rendered.sync.empty()) return;
    HWND e = tab().edit;
    POINT scroll{}, p{}, q{};
    SendMessageW(e, EM_GETSCROLLPOS, 0, (LPARAM)&scroll);
    RECT r;
    GetClientRect(e, &r);
    size_t anchor = getSel(e).b;
    SendMessageW(e, EM_POSFROMCHAR, (WPARAM)&p, anchor);
    if (p.y < 0 || p.y >= r.bottom) {
        POINTL top{px(24), px(16)};
        anchor = (size_t)SendMessageW(e, EM_CHARFROMPOS, 0, (LPARAM)&top);
    }
    POINT key{scroll.y, (LONG)anchor};
    if (!force && key.x == syncedAt.x && key.y == syncedAt.y) return;
    syncedAt = key;
    auto it = std::upper_bound(rendered.sync.begin(), rendered.sync.end(), anchor, [](size_t a, auto& s) { return a < s.first; });
    if (it != rendered.sync.begin()) --it;
    SendMessageW(e, EM_POSFROMCHAR, (WPARAM)&p, it->first);
    SendMessageW(preview, EM_POSFROMCHAR, (WPARAM)&q, it->second);
    POINT to{};
    SendMessageW(preview, EM_GETSCROLLPOS, 0, (LPARAM)&to);
    SCROLLINFO si{sizeof si, SIF_RANGE | SIF_PAGE};
    GetScrollInfo(preview, SB_VERT, &si);
    to.y = std::clamp<LONG>(to.y + q.y - p.y, 0, std::max<LONG>(si.nMax - (LONG)si.nPage, 0));
    SendMessageW(preview, EM_SETSCROLLPOS, 0, (LPARAM)&to);
}

void App::fillFolder(HTREEITEM parent, const fs::path& dir) {
    std::vector<std::pair<bool, fs::path>> v;  // files after folders
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        bool folder = it->is_directory(e2);
        if (it->path().filename().wstring().starts_with(L".") || (!folder && !isDocument(it->path()))) continue;
        v.push_back({!folder, it->path()});
    }
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.first != b.first ? a.first < b.first : lower(a.second.wstring()) < lower(b.second.wstring()); });
    for (auto& [file, p] : v) {
        nodes.push_back(p);
        std::wstring n = p.filename().wstring();
        TVINSERTSTRUCTW in{parent, TVI_LAST, {{TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN}}};
        in.item.pszText = n.data();
        in.item.lParam = (LPARAM)nodes.size() - 1;
        in.item.cChildren = !file;
        TreeView_InsertItem(side, &in);
    }
}

void App::fillSide() {
    if (!settings.sidebar) return;
    int mode = settings.sidebarFiles;
    if (mode) {
        std::wstring dir = !settings.folder.empty() ? settings.folder : (tab().path.empty() ? tab().source : tab().path).parent_path().wstring();
        if (treeMode == mode && treeFolder == dir) return;
        treeFolder = dir;
    } else {
        std::wstring sign;
        for (auto& h : heads) sign += std::to_wstring(h.level) + h.text + L"\n";
        if (treeMode == mode && treeFolder == sign) return;
        treeFolder = sign;
    }
    treeMode = mode;
    filling = true;
    SendMessageW(side, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(side);
    nodes.clear();
    if (mode) {
        if (!treeFolder.empty()) fillFolder(TVI_ROOT, treeFolder);
    } else {
        std::vector<std::pair<int, HTREEITEM>> up;
        std::vector<HTREEITEM> all;
        for (size_t i = 0; i < heads.size(); i++) {
            while (!up.empty() && up.back().first >= heads[i].level) up.pop_back();
            std::wstring s = heads[i].text.empty() ? L"(empty)" : heads[i].text;
            TVINSERTSTRUCTW in{up.empty() ? TVI_ROOT : up.back().second, TVI_LAST, {{TVIF_TEXT | TVIF_PARAM}}};
            in.item.pszText = s.data();
            in.item.lParam = (LPARAM)i;
            HTREEITEM h = TreeView_InsertItem(side, &in);
            up.push_back({heads[i].level, h});
            all.push_back(h);
        }
        for (HTREEITEM h : all) TreeView_Expand(side, h, TVE_EXPAND);
    }
    SendMessageW(side, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(side, nullptr, TRUE);
    filling = false;
}

// ---- Editing ----------------------------------------------------------------

void App::apply(const edit::Change& c) {
    HWND h = tab().edit;
    ink = {};
    setSel(h, c.a, c.b);
    insertText(h, c.text);
    setSel(h, c.sel.a, c.sel.b);
    SendMessageW(h, EM_SCROLLCARET, 0, 0);
}

void App::go(size_t p) {
    HWND h = tab().edit;
    // From the end, so that the place comes to the top of the window.
    setSel(h, LONG_MAX, LONG_MAX);
    SendMessageW(h, EM_SCROLLCARET, 0, 0);
    setSel(h, p, p);
    SendMessageW(h, EM_SCROLLCARET, 0, 0);
    if (paged) {
        refresh();
        const LRESULT mask = SendMessageW(preview, EM_SETEVENTMASK, 0, 0);
        setSel(preview, LONG_MAX, LONG_MAX);
        SendMessageW(preview, EM_SCROLLCARET, 0, 0);
        SendMessageW(preview, EM_SETEVENTMASK, 0, mask);
        place(true);
    }
    if (IsWindowVisible(hwnd)) SetFocus(active());
}

void App::openLink(const std::wstring& url) {
    if (url.starts_with(L"#")) {
        std::wstring s = lower(percentDecode(url.substr(1)));
        for (auto& h : heads)
            if (h.slug == s) return go(h.offset);
        return;
    }
    std::wstring l = lower(url);
    if (l.starts_with(L"http://") || l.starts_with(L"https://") || l.starts_with(L"mailto:")) {
        if (testing) lastMessage = url;
        else ShellExecuteW(hwnd, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    fs::path p = resolve(url);
    std::error_code ec;
    if (p.empty() || !fs::exists(p, ec)) {
        message(L"This link does not lead to a file that exists:\n\n" + url);
        return;
    }
    if (isDocument(p) && fs::is_regular_file(p, ec)) {
        if (open(p))
            if (size_t n = url.find(L'#'); n != url.npos) openLink(url.substr(n));
        return;
    }
    // A document must not be able to start programs: only show the file.
    if (!testing) ShellExecuteW(hwnd, nullptr, L"explorer.exe", (L"/select,\"" + p.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

void App::insertPicture(const fs::path& file) {
    Tab& t = tab();
    if (t.path.empty()) {
        message(L"Save the document first, so that pictures can be kept beside it.");
        if (!save(current, true)) return;
    }
    fs::path dir = t.path.parent_path(), p = file;
    std::error_code ec;
    if (!under(p, dir)) {
        fs::create_directories(dir / L"images", ec);
        p = dir / L"images" / file.filename();
        for (int n = 2; fs::exists(p, ec); n++) p = dir / L"images" / (file.stem().wstring() + L"-" + std::to_wstring(n) + file.extension().wstring());
        if (!fs::copy_file(file, p, ec)) {
            message(L"The picture could not be copied to:\n\n" + p.wstring(), MB_OK | MB_ICONWARNING);
            return;
        }
    }
    std::wstring s = L"![" + p.stem().wstring() + L"](" + pathToLink(p.lexically_relative(dir).wstring()) + L")";
    if (paged) return onSource([&](const visual::Page& g, const visual::State& x) { return visual::type(g, x, s); });
    auto sel = getSel(t.edit);
    apply({sel.a, sel.b, s, {sel.a + s.size(), sel.a + s.size()}});
}

void App::paste() {
    HWND h = tab().edit;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        std::wstring s = clipboardText(hwnd);
        if (s.empty()) return;
        if (paged) return onSource([&](const visual::Page& g, const visual::State& x) { return visual::paste(g, x, s); });
        insertText(h, s), SendMessageW(h, EM_SCROLLCARET, 0, 0);
    } else if (IsClipboardFormatAvailable(CF_HDROP)) {
        for (auto& f : clipboardFiles(hwnd))
            if (isPicture(f)) insertPicture(f);
    } else if (IsClipboardFormatAvailable(CF_BITMAP)) {
        Tab& t = tab();
        if (t.path.empty()) {
            message(L"Save the document first, so that pictures can be kept beside it.");
            if (!save(current, true)) return;
        }
        fs::path dir = t.path.parent_path() / L"images", p;
        std::error_code ec;
        fs::create_directories(dir, ec);
        for (int n = 1; fs::exists(p = dir / (L"picture-" + std::to_wstring(n) + L".png"), ec); n++) {}
        if (saveClipboardPicture(hwnd, p)) insertPicture(p);
        else message(L"The picture could not be saved to:\n\n" + p.wstring(), MB_OK | MB_ICONWARNING);
    }
}

// ---- Find -------------------------------------------------------------------

void App::showFind(bool replace) {
    if (findDialog) DestroyWindow(findDialog), findDialog = nullptr;
    auto s = getSel(tab().edit);
    std::wstring t = tab().doc.src.substr(std::min(s.a, tab().doc.src.size()), s.b - s.a);
    if (!t.empty() && t.size() < 200 && t.find(L'\n') == t.npos) wcscpy_s(findWhat, t.c_str());
    DWORD keep = find.Flags & (FR_MATCHCASE | FR_WHOLEWORD);
    find = {sizeof find, hwnd};
    find.Flags = FR_DOWN | keep;
    find.lpstrFindWhat = findWhat;
    find.wFindWhatLen = (WORD)std::size(findWhat);
    find.lpstrReplaceWith = findWith;
    find.wReplaceWithLen = (WORD)std::size(findWith);
    findDialog = replace ? ReplaceTextW(&find) : FindTextW(&find);
}

bool App::findNext(bool down) {
    if (lastFind.what.empty()) return showFind(false), false;
    HWND h = tab().edit;
    auto r = edit::find(getText(h), lastFind, getSel(h), down);
    if (!r) return message(L"\"" + lastFind.what + L"\" was not found."), false;
    setSel(h, r->a, r->b);
    SendMessageW(h, EM_SCROLLCARET, 0, 0);
    return true;
}

void App::onFind() {
    if (find.Flags & FR_DIALOGTERM) {
        findDialog = nullptr;
        return;
    }
    lastFind = {findWhat, (find.Flags & FR_MATCHCASE) != 0, (find.Flags & FR_WHOLEWORD) != 0};
    if (lastFind.what.empty()) return;
    HWND h = tab().edit;
    if (find.Flags & FR_REPLACEALL) {
        size_t n = 0;
        std::wstring old = getText(h), s = edit::replaceAll(old, lastFind, findWith, n);
        auto at = getSel(h);
        if (n) apply({0, old.size(), s, {std::min(at.a, s.size()), std::min(at.a, s.size())}});
        message(std::to_wstring(n) + (n == 1 ? L" replacement made." : L" replacements made."));
        return;
    }
    if (find.Flags & FR_REPLACE) {
        // Replace only what a search has selected.
        auto s = getSel(h);
        std::wstring text = getText(h);
        if (auto r = edit::find(text, lastFind, {s.a, s.a}, true); r && *r == s) {
            std::wstring with = findWith;
            apply({s.a, s.b, with, {s.a + with.size(), s.a + with.size()}});
        }
    }
    findNext((find.Flags & FR_DOWN) || (find.Flags & FR_REPLACE));
}

// ---- Export -----------------------------------------------------------------

// Picture addresses that would not work from `target` are made absolute.
md::Doc App::exportDoc(const fs::path& target) {
    md::Doc d = md::parse(getText(tab().edit));
    std::error_code ec;
    if (target.empty() || !fs::equivalent(target, tab().path.parent_path(), ec))
        md::mapImages(d, [&](const std::wstring& u) {
            fs::path p = resolve(u);
            return p.empty() ? u : fileUrl(p);
        });
    return d;
}
std::wstring App::exportHtml(const fs::path& target) {
    std::wstring page = md::htmlPage(tab().stem(), md::html(exportDoc(target.parent_path())));
    DWORD e = writeFile(target, toUtf8(page));
    return e ? L"The document could not be exported.\n\n" + errorText(e) : L"";
}
std::wstring App::exportPdf(const fs::path& target) {
    HCURSOR old = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
    // A document from elsewhere must not run scripts or read other files.
    std::wstring head = L"<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; img-src file: data: http: https:; style-src 'unsafe-inline'\">\n";
    std::wstring css = L"@page{size:A4;margin:20mm}*{print-color-adjust:exact}body{font-size:11pt;max-width:none;margin:0;padding:0;overflow-wrap:break-word}"
                       L"pre{white-space:pre-wrap}h1,h2,h3,h4,h5,h6{break-after:avoid}tr,img,blockquote{break-inside:avoid}\n";
    std::wstring page = md::htmlPage(tab().stem(), md::html(exportDoc({})), head, css);
    std::wstring e = htmlToPdf(page, target);
    SetCursor(old);
    return e;
}

// ---- Commands ---------------------------------------------------------------

void App::command(int id) {
    Tab& t = tab();
    HWND h = t.edit;
    if (id >= CMD_RECENT && id < CMD_RECENT + (int)settings.recentFiles.size()) {
        fs::path p = settings.recentFiles[id - CMD_RECENT];
        open(p);
        return;
    }
    if (id >= CMD_THEME && id < CMD_THEME + (int)themeNames.size()) {
        settings.theme = themeNames[id - CMD_THEME];
        applyTheme();
        SetTimer(hwnd, TIMER_SLOW, 10, nullptr);
        return;
    }
    if (paged && pageCommand(id)) return;
    const std::wstring text = getText(h);
    auto sel = getSel(h);
    sel.b = std::min(sel.b, text.size()), sel.a = std::min(sel.a, sel.b);
    const std::wstring chosen = text.substr(sel.a, sel.b - sel.a);
    auto wrap = [&](const wchar_t* a, const wchar_t* b) { apply(edit::toggleWrap(text, sel, a, b)); };
    auto list = [&](edit::Prefix k) { apply(edit::toggleList(text, sel, k)); };
    auto block = [&](const std::wstring& s, size_t caret) { apply(edit::insertBlock(text, sel, s, caret)); };
    auto alert = [&](const wchar_t* k) { std::wstring s = std::wstring(L"> [!") + k + L"]\n> "; block(s, s.size()); };
    auto report = [&](const std::wstring& e) { if (!e.empty()) message(e, MB_OK | MB_ICONWARNING); };
    auto name = [&] { return t.stem(); };
    auto view = [&](bool& flag) { flag = !flag, layout(), later(), SetTimer(hwnd, TIMER_SLOW, 10, nullptr); };

    switch (id) {
        case CMD_NEW: newTab(); break;
        case CMD_NEW_WINDOW: {
            wchar_t exe[MAX_PATH];
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            ShellExecuteW(nullptr, nullptr, exe, nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case CMD_OPEN: for (auto& p : pickOpen(false)) open(p); break;
        case CMD_OPEN_FOLDER: pickFolder(); break;
        case CMD_QUICK: quickOpen(); break;
        case CMD_CLEAR_RECENT: settings.recentFiles.clear(), rebuildMenu(); break;
        case CMD_CLOSE: closeTab(current); break;
        case CMD_SAVE: save(current, false); break;
        case CMD_SAVE_AS: save(current, true); break;
        case CMD_SAVE_ALL:
            for (size_t i = 0; i < docs.size(); i++)
                if (SendMessageW(docs[i]->edit, EM_GETMODIFY, 0, 0) && !save(i, false)) break;
            break;
        case CMD_REVERT:
            if (!t.path.empty() && (!SendMessageW(h, EM_GETMODIFY, 0, 0) || message(L"Discard the changes to " + t.name + L"?", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES)) {
                const auto modified = SendMessageW(h, EM_GETMODIFY, 0, 0);
                const auto stamp = t.stamp;
                SendMessageW(h, EM_SETMODIFY, FALSE, 0);
                t.stamp = {};
                if (!checkDisk()) {
                    // The edits are still here, so they still need saving.
                    t.stamp = stamp;
                    SendMessageW(h, EM_SETMODIFY, modified, 0);
                    message(L"The saved document could not be read:\n\n" + t.path.wstring(), MB_OK | MB_ICONWARNING);
                }
                later();
            }
            break;
        case CMD_EXPORT_PDF: if (auto p = pickSave(name(), L"PDF\0*.pdf\0", L"pdf"); !p.empty()) report(exportPdf(p)); break;
        case CMD_EXPORT_HTML:
            if (!t.media.empty()) {
                // The page would point at pictures that are about to go.
                message(L"Save the document first, so that its pictures can be kept beside it.");
                if (!save(current, true)) break;
            }
            if (auto p = pickSave(name(), L"HTML\0*.html;*.htm\0", L"html"); !p.empty()) report(exportHtml(p)); break;
        case CMD_EXPORT_TEXT:
            if (auto p = pickSave(name(), L"Text\0*.txt\0", L"txt"); !p.empty())
                if (DWORD e = writeFile(p, encode(md::plain(md::parse(text)), Encoding::Utf8, t.ending))) report(L"The document could not be exported.\n\n" + errorText(e));
            break;
        case CMD_PRINT:
            report(printRtf(hwnd, t.name, [&](int width) {
                return md::rtf(md::parse(text), Theme::builtIn(L"Light"), width, [&](const std::wstring& u, int most) -> const md::Picture* {
                    fs::path p = resolve(u);
                    return p.empty() ? nullptr : loadPicture(p, most, 200 / 1440.0, 0xFFFFFF);
                });
            }));
            break;
        case CMD_PREFERENCES: saveSettings(), open(configDir() / L"settings.ini"); break;
        case CMD_EXIT: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;

        case CMD_UNDO: SendMessageW(h, EM_UNDO, 0, 0); break;
        case CMD_REDO: SendMessageW(h, EM_REDO, 0, 0); break;
        case CMD_CUT:
        case CMD_COPY:
            if (GetFocus() == preview) SendMessageW(preview, WM_COPY, 0, 0);
            else if (!chosen.empty() && setClipboard(hwnd, chosen) && id == CMD_CUT) insertText(h, L"");
            break;
        case CMD_COPY_HTML: {
            std::wstring s = md::html(md::parse(chosen.empty() ? text : chosen));
            setClipboard(hwnd, s, toUtf8(s));
            break;
        }
        case CMD_COPY_PLAIN: setClipboard(hwnd, md::plain(md::parse(chosen.empty() ? text : chosen))); break;
        case CMD_PASTE: paste(); break;
        case CMD_DELETE:
            if (chosen.empty()) SendMessageW(h, WM_KEYDOWN, VK_DELETE, 0);
            else insertText(h, L"");
            break;
        case CMD_SELECT_ALL: setSel(GetFocus() == preview ? preview : h, 0, LONG_MAX); break;
        case CMD_FIND: showFind(false); break;
        case CMD_REPLACE: showFind(true); break;
        case CMD_FIND_NEXT: findNext(true); break;
        case CMD_FIND_PREV: findNext(false); break;
        case CMD_GOTO:
            if (int n = _wtoi(ask(L"Go to Line", L"Line number:", L"").c_str()); n > 0) {
                auto lines = md::plainLines(text);
                go(lines[std::min((size_t)n, lines.size()) - 1].start);
            }
            break;
        case CMD_LINE_UP:
        case CMD_LINE_DOWN:
            if (auto c = edit::moveLines(text, sel, id == CMD_LINE_UP)) apply(*c);
            break;

        case CMD_H0: case CMD_H1: case CMD_H2: case CMD_H3: case CMD_H4: case CMD_H5: case CMD_H6: apply(edit::setHeading(text, sel, id - CMD_H0)); break;
        case CMD_LIST_BULLET: list(edit::Prefix::Bullet); break;
        case CMD_LIST_ORDERED: list(edit::Prefix::Ordered); break;
        case CMD_LIST_TASK: list(edit::Prefix::Task); break;
        case CMD_QUOTE: list(edit::Prefix::Quote); break;
        case CMD_INDENT: apply(edit::indent(text, sel, false)); break;
        case CMD_OUTDENT: apply(edit::indent(text, sel, true)); break;
        case CMD_CODE_BLOCK: apply(edit::codeBlock(text, sel)); break;
        case CMD_MATH_BLOCK: block(L"$$\n\n$$", 3); break;
        case CMD_TABLE: {
            std::wstring s = askTable();
            if (!s.empty()) block(s, 2);
            break;
        }
        case CMD_RULE: block(L"---", 3); break;
        case CMD_TOC: block(L"[TOC]", 5); break;
        case CMD_ALERT_NOTE: alert(L"NOTE"); break;
        case CMD_ALERT_TIP: alert(L"TIP"); break;
        case CMD_ALERT_IMPORTANT: alert(L"IMPORTANT"); break;
        case CMD_ALERT_WARNING: alert(L"WARNING"); break;
        case CMD_ALERT_CAUTION: alert(L"CAUTION"); break;

        case CMD_BOLD: wrap(L"**", L"**"); break;
        case CMD_ITALIC: wrap(L"*", L"*"); break;
        case CMD_UNDERLINE: wrap(L"<u>", L"</u>"); break;
        case CMD_STRIKE: wrap(L"~~", L"~~"); break;
        case CMD_CODE: wrap(L"`", L"`"); break;
        case CMD_HIGHLIGHT: wrap(L"==", L"=="); break;
        case CMD_SUP: wrap(L"<sup>", L"</sup>"); break;
        case CMD_SUB: wrap(L"<sub>", L"</sub>"); break;
        case CMD_LINK: {
            std::wstring u = ask(L"Hyperlink", L"Address:", lower(chosen).starts_with(L"http") ? chosen : L"https://");
            if (u.empty()) break;
            std::wstring s = L"[" + (chosen.empty() ? u : chosen) + L"](" + (u.find_first_of(L" ()") == u.npos ? u : L"<" + u + L">") + L")";
            apply({sel.a, sel.b, s, {sel.a + s.size(), sel.a + s.size()}});
            break;
        }
        case CMD_IMAGE: for (auto& p : pickOpen(true)) insertPicture(p); break;

        case CMD_SOURCE: view(settings.sourceMode); break;
        case CMD_VISUAL:
            // From source mode it is meant to be switched on.
            if (settings.sourceMode) settings.sourceMode = false, settings.visual = false;
            t.noPage = false;
            view(settings.visual);
            break;
        case CMD_SPLIT:
            // Side by side is source and preview, so it ends WYSIWYG.
            if (paged) settings.visual = settings.split = false;
            view(settings.split);
            break;
        case CMD_FOCUS: view(settings.focus); break;
        case CMD_SIDEBAR: view(settings.sidebar); break;
        case CMD_STATUS: view(settings.statusBar); break;
        case CMD_FILES:
        case CMD_OUTLINE:
            settings.sidebar = true;
            settings.sidebarFiles = id == CMD_FILES;
            layout();
            treeMode = -1;  // choosing it again reads the folder again
            fillSide();
            break;
        case CMD_ZOOM_IN: setZoom(settings.zoom + 10); break;
        case CMD_ZOOM_OUT: setZoom(settings.zoom - 10); break;
        case CMD_ZOOM_RESET: setZoom(100); break;
        case CMD_FULL_SCREEN: toggleFull(); break;
        case CMD_ESCAPE: if (full) toggleFull(); break;
        case CMD_ON_TOP:
            settings.onTop = !settings.onTop;
            SetWindowPos(hwnd, settings.onTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
            break;
        case CMD_THEME_SYSTEM: settings.theme = L"System", applyTheme(), SetTimer(hwnd, TIMER_SLOW, 10, nullptr); break;
        case CMD_THEMES_RELOAD: applyTheme(), SetTimer(hwnd, TIMER_SLOW, 10, nullptr); break;
        case CMD_THEMES_FOLDER: {
            std::error_code ec;
            fs::create_directories(themesDir(), ec);
            ShellExecuteW(hwnd, L"explore", themesDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        }
        case CMD_TAB_NEXT: select((current + 1) % docs.size()); break;
        case CMD_TAB_PREV: select((current + docs.size() - 1) % docs.size()); break;
        case CMD_ABOUT: message(L"CppMark 0.1.0\n\nA WYSIWYG Markdown editor for Windows, written in C++ with the Win32 API."); break;
    }
}

// ---- Messages ---------------------------------------------------------------

static void padding(HWND h, int x, int y) {
    RECT r;
    GetClientRect(h, &r);
    InflateRect(&r, -x, 0);
    r.top += y;
    if (r.right > r.left && r.bottom > r.top) SendMessageW(h, EM_SETRECT, 0, (LPARAM)&r);
}

LRESULT App::onEdit(Tab& t, UINT m, WPARAM w, LPARAM l) {
    HWND h = t.edit;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
    switch (m) {
        case WM_KEYDOWN:
            t.swallow = 0;
            if (w == VK_RETURN && !ctrl && !alt) {
                t.swallow = L'\r';
                auto c = shift ? std::nullopt : edit::enter(getText(h), getSel(h));
                if (c) apply(*c);
                else insertText(h, L"\n"), SendMessageW(h, EM_SCROLLCARET, 0, 0);
                return 0;
            }
            if (w == VK_TAB && !ctrl && !alt) {
                t.swallow = L'\t';
                std::wstring s = getText(h);
                auto sel = getSel(h);
                // Select All also takes in the control's own final break.
                sel.b = std::min(sel.b, s.size()), sel.a = std::min(sel.a, sel.b);
                if (shift || edit::inList(s, sel) || s.substr(sel.a, sel.b - sel.a).find(L'\n') != s.npos) apply(edit::indent(s, sel, shift));
                else insertText(h, L"    ");
                return 0;
            }
            // The control has formatting shortcuts of its own; keep only those
            // for moving and deleting.
            if (ctrl && !alt && w != VK_CONTROL && w != VK_SHIFT) {
                static const WPARAM keep[] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_HOME, VK_END, VK_PRIOR, VK_NEXT, VK_BACK, VK_DELETE};
                if (std::find(std::begin(keep), std::end(keep), w) == std::end(keep)) return 0;
            }
            break;
        case WM_CHAR:
            if (t.swallow && w == t.swallow) return t.swallow = 0, 0;
            if (ctrl && !alt && w < 32) return 0;
            break;
        case WM_PASTE: paste(); return 0;
        case WM_COPY: command(CMD_COPY); return 0;
        case WM_CUT: command(CMD_CUT); return 0;
        case WM_IME_STARTCOMPOSITION: t.composing = true; break;
        case WM_IME_ENDCOMPOSITION: t.composing = false, later(); break;
        case WM_LBUTTONDOWN:
            if (ctrl) {
                POINTL p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                auto at = (size_t)DefSubclassProc(h, EM_CHARFROMPOS, 0, (LPARAM)&p);
                if (auto u = md::linkAt(t.doc, at); !u.empty()) return openLink(u), 0;
            }
            break;
        case WM_MOUSEWHEEL:
            if (ctrl) return setZoom(settings.zoom + (GET_WHEEL_DELTA_WPARAM(w) > 0 ? 10 : -10)), 0;
            PostMessageW(hwnd, WM_SYNC, 0, 0);
            break;
        case WM_VSCROLL: PostMessageW(hwnd, WM_SYNC, 0, 0); break;
        case WM_CONTEXTMENU: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (l == -1) {
                SendMessageW(h, EM_POSFROMCHAR, (WPARAM)&p, getSel(h).b);
                ClientToScreen(h, &p);
            }
            checkMenu();
            TrackPopupMenu(GetSubMenu(menu, 1), TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, nullptr);
            return 0;
        }
        case WM_DROPFILES: return SendMessageW(hwnd, m, w, l);
        case WM_SIZE: {
            LRESULT r = DefSubclassProc(h, m, w, l);
            padding(h, px(24), px(16));
            return r;
        }
    }
    return DefSubclassProc(h, m, w, l);
}

LRESULT App::onPreview(UINT m, WPARAM w, LPARAM l) {
    if (paged)
        if (LRESULT r = onPage(m, w, l); r != -1) return r;
    auto hit = [&](POINT p) -> const md::Hit* {
        if (!previewExact) return nullptr;
        POINTL q{p.x, p.y};
        auto at = (size_t)DefSubclassProc(preview, EM_CHARFROMPOS, 0, (LPARAM)&q);
        for (auto& h : rendered.hits) {
            if (at < h.a || at >= h.b) continue;
            // The nearest character may be far from the pointer.
            POINT c{};
            DefSubclassProc(preview, EM_POSFROMCHAR, (WPARAM)&c, at);
            return p.x >= c.x - px(4) && p.y >= c.y ? &h : nullptr;
        }
        return nullptr;
    };
    switch (m) {
        case WM_SETCURSOR: {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(preview, &p);
            if (auto* x = LOWORD(l) == HTCLIENT ? hit(p) : nullptr; x && (!paged || x->url.empty() || GetKeyState(VK_CONTROL) < 0)) return SetCursor(LoadCursorW(nullptr, IDC_HAND)), TRUE;
            break;
        }
        case WM_LBUTTONDOWN:
            // On the page a link is text to edit; with Ctrl it is followed.
            if (paged && (w & MK_CONTROL)) {
                if (auto* h = hit({GET_X_LPARAM(l), GET_Y_LPARAM(l)}); h && !h->url.empty()) openLink(std::wstring(h->url));
                return 0;
            }
            break;
        case WM_LBUTTONUP: {
            LRESULT r = DefSubclassProc(preview, m, w, l);
            auto s = getSel(preview);
            if (s.a != s.b) return r;
            if (paged && !visual::onText(rendered, s.a)) {
                size_t to = visual::snap(rendered, s.a, 0);
                setSel(preview, to, to);
                pageMoved();
            }
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (auto* h = hit(p)) {
                // Copied: following a link can redraw the preview.
                md::Hit x = *h;
                if (!x.url.empty()) {
                    if (!paged) openLink(x.url);
                } else if (auto c = edit::toggleTask(getText(tab().edit), x.task)) {
                    c->sel = getSel(tab().edit);
                    apply(*c);
                }
            }
            return r;
        }
        case WM_MOUSEWHEEL:
            if (GetKeyState(VK_CONTROL) < 0) return setZoom(settings.zoom + (GET_WHEEL_DELTA_WPARAM(w) > 0 ? 10 : -10)), 0;
            break;
        case WM_DROPFILES: return SendMessageW(hwnd, m, w, l);
        case WM_SIZE: {
            LRESULT r = DefSubclassProc(preview, m, w, l);
            padding(preview, px(20), px(16));
            if (LOWORD(l)) SetTimer(hwnd, TIMER_SLOW, 150, nullptr);
            return r;
        }
    }
    return DefSubclassProc(preview, m, w, l);
}

LRESULT App::onMessage(UINT m, WPARAM w, LPARAM l) {
    if (m == FIND_MESSAGE && FIND_MESSAGE) return onFind(), 0;
    if (docs.empty()) return DefWindowProcW(hwnd, m, w, l);
    switch (m) {
        case WM_UPDATE: refresh(), syncPreview(false); return 0;
        case WM_SYNC: syncPreview(false); return 0;
        case WM_TIMER:
            if (w == TIMER_SLOW) refresh(), refreshSlow();
            return 0;
        case WM_SIZE: layout(); return 0;
        case WM_SETFOCUS: SetFocus(active()); return 0;
        case WM_ACTIVATE:
            if (LOWORD(w) != WA_INACTIVE && !closing) checkDisk();
            break;
        case WM_INITMENUPOPUP: checkMenu(); break;
        case WM_COMMAND:
            if (l) {
                for (auto& t : docs)
                    if ((HWND)l == t->edit && HIWORD(w) == EN_CHANGE) t->dirty = true, later();
                return 0;
            }
            command(LOWORD(w));
            return 0;
        case WM_NOTIFY: {
            auto* n = (NMHDR*)l;
            if (n->hwndFrom == tabs && n->code == TCN_SELCHANGE) select(TabCtrl_GetCurSel(tabs));
            if (n->hwndFrom == tab().edit && n->code == EN_SELCHANGE) later();
            if (n->hwndFrom == preview && n->code == EN_SELCHANGE && paged) pageMoved();
            if (n->hwndFrom == side && !filling) {
                auto* v = (NMTREEVIEWW*)l;
                if (n->code == TVN_ITEMEXPANDINGW && treeMode == 1 && v->action == TVE_EXPAND && !TreeView_GetChild(side, v->itemNew.hItem)) {
                    fs::path dir = nodes[v->itemNew.lParam];
                    fillFolder(v->itemNew.hItem, dir);
                }
                if (n->code == TVN_SELCHANGEDW && v->action != TVC_UNKNOWN) {
                    size_t i = (size_t)v->itemNew.lParam;
                    std::error_code ec;
                    if (treeMode == 0 && i < heads.size()) go(heads[i].offset);
                    else if (treeMode == 1 && i < nodes.size() && fs::is_regular_file(nodes[i], ec)) open(fs::path(nodes[i]));
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN:
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (m == WM_LBUTTONDOWN && PtInRect(&splitter, p)) dragging = true, SetCapture(hwnd);
            else if (dragging) {
                RECT r;
                GetClientRect(hwnd, &r);
                int left = settings.sidebar ? std::min<int>(px(240), r.right / 3) + 1 : 0;
                settings.splitPercent = std::clamp(MulDiv(p.x - left, 100, std::max<int>(r.right - left, 1)), 15, 85);
                layout();
            }
            return 0;
        }
        case WM_LBUTTONUP: if (dragging) ReleaseCapture(); return 0;
        case WM_CAPTURECHANGED: dragging = false; return 0;
        case WM_SETCURSOR: {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd, &p);
            if ((HWND)w == hwnd && LOWORD(l) == HTCLIENT && PtInRect(&splitter, p)) return SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)), TRUE;
            break;
        }
        case WM_ERASEBKGND: {
            RECT r;
            GetClientRect(hwnd, &r);
            HBRUSH b = CreateSolidBrush(colour(theme.dark ? 0x3A3C41 : 0xD9DCE0));
            FillRect((HDC)w, &r, b);
            DeleteObject(b);
            return 1;
        }
        case WM_DROPFILES: {
            auto d = (HDROP)w;
            std::vector<fs::path> files;
            for (UINT i = 0, n = DragQueryFileW(d, UINT_MAX, nullptr, 0); i < n; i++) {
                std::wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0);
                s.resize(DragQueryFileW(d, i, s.data(), (UINT)s.size()));
                files.push_back(s);
            }
            DragFinish(d);
            for (auto& f : files) isPicture(f) ? insertPicture(f) : (void)open(f);
            return 0;
        }
        case WM_DPICHANGED: {
            dpi = HIWORD(w);
            auto* r = (RECT*)l;
            fonts();
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout();
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (settings.theme == L"System" && l && !wcscmp((const wchar_t*)l, L"ImmersiveColorSet") && systemDark() != theme.dark) command(CMD_THEME_SYSTEM);
            break;
        case WM_QUERYENDSESSION:
        case WM_CLOSE:
            for (size_t i = 0; i < docs.size(); i++)
                if (!confirmClose(i)) return 0;
            // Windows may end the program without closing its window.
            if (m == WM_QUERYENDSESSION) return saveSettings(), TRUE;
            closing = true;
            saveSettings();
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, m, w, l);
}
