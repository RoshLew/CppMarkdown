// Clipboard, pictures, printing and PDF.
#include "app.h"

#include <objidl.h>
#include <shlwapi.h>

#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

bool systemDark() {
    DWORD light = 1, n = sizeof light;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &n);
    return !light;
}

std::wstring errorText(DWORD code) {
    wchar_t* p = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, (LPWSTR)&p, 0, nullptr);
    std::wstring s = p ? p : L"Error " + std::to_wstring(code);
    LocalFree(p);
    return s;
}

// ---- Clipboard --------------------------------------------------------------

namespace {
struct Clipboard {
    bool open = false;
    explicit Clipboard(HWND h) {
        // Another program may hold it for a moment.
        for (int i = 0; i < 10 && !(open = OpenClipboard(h)); i++) Sleep(10);
    }
    ~Clipboard() {
        if (open) CloseClipboard();
    }
};
void put(UINT format, const void* data, size_t bytes) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!g) return;
    if (void* p = GlobalLock(g)) memcpy(p, data, bytes), GlobalUnlock(g);
    if (!SetClipboardData(format, g)) GlobalFree(g);
}
}  // namespace

// The header of the "HTML Format" clipboard type gives byte offsets.
std::string clipboardHtml(const std::string& fragment) {
    const std::string open = "<html><body>\r\n<!--StartFragment-->", close = "<!--EndFragment-->\r\n</body></html>";
    char head[128];
    const char* f = "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n";
    size_t n = snprintf(head, sizeof head, f, (size_t)0, (size_t)0, (size_t)0, (size_t)0);
    size_t a = n + open.size(), b = a + fragment.size();
    snprintf(head, sizeof head, f, n, b + close.size(), a, b);
    return head + open + fragment + close;
}

bool setClipboard(HWND owner, const std::wstring& text, const std::string& html) {
    Clipboard c(owner);
    if (!c.open || !EmptyClipboard()) return false;
    std::wstring t;
    for (wchar_t ch : text) t += ch == L'\n' ? L"\r\n" : std::wstring(1, ch);
    put(CF_UNICODETEXT, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
    if (!html.empty()) {
        std::string h = clipboardHtml(html);
        put(RegisterClipboardFormatW(L"HTML Format"), h.c_str(), h.size() + 1);
    }
    return true;
}

std::wstring clipboardText(HWND owner) {
    Clipboard c(owner);
    std::wstring s;
    HANDLE h = c.open ? GetClipboardData(CF_UNICODETEXT) : nullptr;
    if (auto* p = h ? (const wchar_t*)GlobalLock(h) : nullptr) {
        s.assign(p, wcsnlen(p, GlobalSize(h) / sizeof(wchar_t)));
        GlobalUnlock(h);
    }
    std::wstring o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == L'\r') {
            o += L'\n';
            if (i + 1 < s.size() && s[i + 1] == L'\n') i++;
        } else o += s[i];
    }
    return o;
}

std::vector<fs::path> clipboardFiles(HWND owner) {
    Clipboard c(owner);
    std::vector<fs::path> out;
    if (auto d = c.open ? (HDROP)GetClipboardData(CF_HDROP) : nullptr)
        for (UINT i = 0, n = DragQueryFileW(d, UINT_MAX, nullptr, 0); i < n; i++) {
            std::wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0);
            s.resize(DragQueryFileW(d, i, s.data(), (UINT)s.size()));
            out.push_back(s);
        }
    return out;
}

// ---- Pictures ---------------------------------------------------------------

static const CLSID PNG{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};

bool saveClipboardPicture(HWND owner, const fs::path& png) {
    Clipboard c(owner);
    auto b = c.open ? (HBITMAP)GetClipboardData(CF_BITMAP) : nullptr;
    if (!b) return false;
    Gdiplus::Bitmap bmp(b, nullptr);
    return bmp.GetLastStatus() == Gdiplus::Ok && bmp.Save(png.c_str(), &PNG, nullptr) == Gdiplus::Ok;
}

bool saveWindowPicture(HWND w, const fs::path& png) {
    RECT r;
    GetWindowRect(w, &r);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    HBITMAP b = CreateCompatibleBitmap(screen, r.right - r.left, r.bottom - r.top);
    HGDIOBJ old = SelectObject(dc, b);
    BOOL ok = PrintWindow(w, dc, 2 /* PW_RENDERFULLCONTENT */);
    SelectObject(dc, old);
    if (ok) {
        Gdiplus::Bitmap bmp(b, nullptr);
        ok = bmp.Save(png.c_str(), &PNG, nullptr) == Gdiplus::Ok;
    }
    DeleteObject(b);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return ok;
}

bool isPicture(const fs::path& p) {
    std::wstring e = lower(p.extension().wstring());
    for (auto x : {L".png", L".jpg", L".jpeg", L".gif", L".bmp", L".tif", L".tiff", L".ico"})
        if (e == x) return true;
    return false;
}

static std::map<std::wstring, md::Picture> pictures;
void forgetPictures() {
    if (pictures.size() > 200) pictures.clear();
}

const md::Picture* loadPicture(const fs::path& file, int maxTwips, double scale, uint32_t background) {
    std::error_code ec;
    auto size = fs::file_size(file, ec);
    if (ec || size > 50'000'000 || !isPicture(file)) return nullptr;
    auto time = fs::last_write_time(file, ec).time_since_epoch().count();
    std::wstring key = file.wstring() + L"|" + std::to_wstring(time) + L"|" + std::to_wstring(maxTwips) + L"|" + std::to_wstring(scale) + L"|" + std::to_wstring(background);
    if (auto it = pictures.find(key); it != pictures.end()) return it->second.png.empty() ? nullptr : &it->second;
    md::Picture& out = pictures[key];  // failures are remembered too
    auto bytes = readFile(file);
    if (!bytes) return nullptr;
    // Read from memory, so that the file is not held open.
    IStream* in = SHCreateMemStream((const BYTE*)bytes->data(), (UINT)bytes->size());
    if (!in) return nullptr;
    IStream* mem = nullptr;
    {
        Gdiplus::Bitmap src(in);
        double w = src.GetWidth(), h = src.GetHeight();
        if (src.GetLastStatus() == Gdiplus::Ok && w > 0 && h > 0 && w * h <= 80e6) {
            double tw = w * 15, fit = std::min({1.0, maxTwips / tw, 14400 / (h * 15)});
            int gw = std::max(int(tw * fit), 15), gh = std::max(int(h * 15 * fit), 15);
            int pw = std::clamp(int(gw * scale + 0.5), 1, 4000), ph = std::clamp(int(gh * scale + 0.5), 1, 4000);
            Gdiplus::Bitmap dst(pw, ph, PixelFormat24bppRGB);
            {
                Gdiplus::Graphics g(&dst);
                g.Clear(Gdiplus::Color(0xFF000000 | background));
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
                g.DrawImage(&src, 0, 0, pw, ph);
            }
            mem = SHCreateMemStream(nullptr, 0);
            if (mem && dst.Save(mem, &PNG, nullptr) == Gdiplus::Ok) {
                STATSTG st{};
                mem->Stat(&st, STATFLAG_NONAME);
                std::string png((size_t)st.cbSize.QuadPart, 0);
                mem->Seek({}, STREAM_SEEK_SET, nullptr);
                ULONG got = 0;
                mem->Read(png.data(), (ULONG)png.size(), &got);
                png.resize(got);
                out = {png, gw, gh};
            }
        }
    }
    if (mem) mem->Release();
    in->Release();
    return out.png.empty() ? nullptr : &out;
}

bool convertMetafile(const std::string& bytes, const fs::path& png) {
    IStream* in = SHCreateMemStream((const BYTE*)bytes.data(), (UINT)bytes.size());
    if (!in) return false;
    bool ok = false;
    {
        Gdiplus::Image src(in);
        double w = src.GetWidth() / std::max(src.GetHorizontalResolution(), 1.f), h = src.GetHeight() / std::max(src.GetVerticalResolution(), 1.f);  // inches
        if (src.GetLastStatus() == Gdiplus::Ok && w > 0 && h > 0) {
            double dpi = std::min({192.0, 4000 / w, 4000 / h});
            Gdiplus::Bitmap dst(std::max(int(w * dpi), 1), std::max(int(h * dpi), 1), PixelFormat24bppRGB);
            dst.SetResolution((float)dpi, (float)dpi);
            Gdiplus::Graphics g(&dst);
            g.Clear(Gdiplus::Color(255, 255, 255));
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            ok = g.DrawImage(&src, 0, 0, (int)dst.GetWidth(), (int)dst.GetHeight()) == Gdiplus::Ok && dst.Save(png.c_str(), &PNG, nullptr) == Gdiplus::Ok;
        }
    }
    in->Release();
    return ok;
}

// ---- PDF --------------------------------------------------------------------

static fs::path edge() {
    for (auto v : {L"ProgramFiles(x86)", L"ProgramFiles", L"LOCALAPPDATA"}) {
        wchar_t b[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(v, b, MAX_PATH);
        std::error_code ec;
        if (fs::path p = fs::path(b) / L"Microsoft\\Edge\\Application\\msedge.exe"; n && n < MAX_PATH && fs::is_regular_file(p, ec)) return p;
    }
    return {};
}

static std::wstring runEdge(const fs::path& exe, const fs::path& dir, const std::wstring& page, const fs::path& target) {
    fs::path html = dir / L"page.html", pdf = dir / L"page.pdf", profile = dir / L"profile";
    if (DWORD e = writeFile(html, toUtf8(page))) return L"The document could not be prepared.\n\n" + errorText(e);
    std::wstring cmd = L"\"" + exe.wstring() + L"\" --headless --disable-gpu --no-first-run --disable-extensions --no-pdf-header-footer \"--user-data-dir=" + profile.wstring() +
                       L"\" \"--print-to-pdf=" + pdf.wstring() + L"\" \"" + fileUrl(html) + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return L"Microsoft Edge could not be started.\n\n" + errorText(GetLastError());
    CloseHandle(pi.hThread);
    // Edge may hand the work to another process and exit at once. It keeps a
    // lock file in its profile for as long as it is really running.
    const ULONGLONG start = GetTickCount64();
    ULONGLONG exited = 0;
    bool started = false;
    std::wstring error;
    for (;;) {
        std::error_code ec;
        DWORD code = 0;
        if (!exited && WaitForSingleObject(pi.hProcess, 30) == WAIT_OBJECT_0) exited = GetTickCount64();
        else if (exited) Sleep(30);
        bool running = fs::exists(profile / L"lockfile", ec);
        started |= running;
        if (exited && !running) {
            GetExitCodeProcess(pi.hProcess, &code);
            if (started || code || fs::exists(pdf, ec) || GetTickCount64() - exited > 10000) break;
        }
        if (GetTickCount64() - start > 60000) {
            TerminateProcess(pi.hProcess, 1);
            error = L"Microsoft Edge took too long to lay out the document.";
            break;
        }
    }
    CloseHandle(pi.hProcess);
    if (!error.empty()) return error;
    auto bytes = readFile(pdf);
    if (!bytes || !bytes->starts_with("%PDF")) return L"Microsoft Edge did not produce a PDF. A company policy may block its headless mode.";
    if (DWORD e = writeFile(target, *bytes)) return L"The PDF could not be saved.\n\n" + errorText(e);
    return {};
}

std::wstring htmlToPdf(const std::wstring& page, const fs::path& target) {
    fs::path exe = edge();
    if (exe.empty()) return L"PDF export needs Microsoft Edge, which was not found.";
    std::error_code ec;
    static int job = 0;
    fs::path dir = fs::temp_directory_path(ec) / (L"cppmark-pdf-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++job));
    if (!fs::create_directories(dir, ec)) return L"The document could not be prepared: no temporary folder.";
    std::wstring error = runEdge(exe, dir, page, target);
    // Edge can hold its profile for a moment after it has exited.
    for (int i = 0; i < 20; i++) {
        fs::remove_all(dir, ec);
        if (!ec) break;
        Sleep(100);
    }
    return error;
}

// ---- Printing ---------------------------------------------------------------

std::wstring printRtf(HWND owner, const std::wstring& title, const std::function<md::Rendered(int)>& render) {
    PRINTDLGW pd{sizeof pd};
    pd.hwndOwner = owner;
    pd.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION | PD_USEDEVMODECOPIESANDCOLLATE;
    if (!PrintDlgW(&pd)) return CommDlgExtendedError() ? L"The printer could not be opened." : L"";
    if (pd.hDevMode) GlobalFree(pd.hDevMode);
    if (pd.hDevNames) GlobalFree(pd.hDevNames);
    auto twips = [&](int v, int cap) { return MulDiv(GetDeviceCaps(pd.hDC, v), 1440, GetDeviceCaps(pd.hDC, cap)); };
    const int margin = 1080, w = twips(PHYSICALWIDTH, LOGPIXELSX), h = twips(PHYSICALHEIGHT, LOGPIXELSY);
    const int ox = twips(PHYSICALOFFSETX, LOGPIXELSX), oy = twips(PHYSICALOFFSETY, LOGPIXELSY);
    HWND e = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_POPUP | ES_MULTILINE | ES_READONLY, 0, 0, 100, 100, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(e, EM_EXLIMITTEXT, 0, 0x7FFFFFFE);
    auto doc = render(w - 2 * margin);
    streamRtf(e, doc.rtf, false);
    insertPictures(e, doc);
    GETTEXTLENGTHEX gl{GTL_NUMCHARS | GTL_PRECISE, 1200};
    const LONG end = (LONG)SendMessageW(e, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0);
    DOCINFOW di{sizeof di, title.c_str()};
    bool ok = StartDocW(pd.hDC, &di) > 0, cancelled = !ok && GetLastError() == ERROR_CANCELLED;
    for (LONG at = 0; ok && at < end;) {
        FORMATRANGE fr{pd.hDC, pd.hDC, {margin - ox, margin - oy, w - margin - ox, h - margin - oy}, {0, 0, w, h}, {at, -1}};
        ok = StartPage(pd.hDC) > 0;
        LONG next = (LONG)SendMessageW(e, EM_FORMATRANGE, TRUE, (LPARAM)&fr);
        ok = ok && EndPage(pd.hDC) > 0;
        if (next <= at) break;
        at = next;
    }
    SendMessageW(e, EM_FORMATRANGE, FALSE, 0);
    if (ok) EndDoc(pd.hDC);
    else if (!cancelled) AbortDoc(pd.hDC);
    DestroyWindow(e);
    DeleteDC(pd.hDC);
    return ok || cancelled ? L"" : L"Printing failed before the document was complete.";
}
