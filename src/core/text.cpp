#include "text.h"

#include <windows.h>

#include <algorithm>
#include <fstream>

const wchar_t* label(Encoding e) {
    switch (e) {
        case Encoding::Utf8Bom: return L"UTF-8 with BOM";
        case Encoding::Utf16Le: return L"UTF-16 LE";
        case Encoding::Utf16Be: return L"UTF-16 BE";
        case Encoding::Ansi: return L"ANSI";
        default: return L"UTF-8";
    }
}
const wchar_t* label(LineEnding e) {
    return e == LineEnding::Crlf ? L"CRLF" : e == LineEnding::Lf ? L"LF" : L"CR";
}

static std::wstring widen(UINT cp, DWORD flags, std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), w.data(), n);
    return w;
}
std::wstring fromUtf8(std::string_view s) { return widen(CP_UTF8, 0, s); }

std::string toUtf8(std::wstring_view s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string o(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), o.data(), n, nullptr, nullptr);
    return o;
}

// Simple case mapping, which never changes the length.
std::wstring lower(std::wstring_view s) {
    std::wstring o(s);
    if (!o.empty()) CharLowerBuffW(o.data(), (DWORD)o.size());
    return o;
}

Decoded decode(std::string_view b) {
    Decoded d;
    std::wstring t;
    auto wide = [&](bool big) {
        b.remove_prefix(2);
        for (size_t i = 0; i + 1 < b.size(); i += 2) {
            unsigned char x = b[i], y = b[i + 1];
            t += big ? wchar_t(x << 8 | y) : wchar_t(y << 8 | x);
        }
    };
    if (b.starts_with("\xEF\xBB\xBF")) {
        d.encoding = Encoding::Utf8Bom;
        t = fromUtf8(b.substr(3));
    } else if (b.starts_with("\xFF\xFE")) {
        d.encoding = Encoding::Utf16Le;
        wide(false);
    } else if (b.starts_with("\xFE\xFF")) {
        d.encoding = Encoding::Utf16Be;
        wide(true);
    } else {
        t = widen(CP_UTF8, MB_ERR_INVALID_CHARS, b);
        if (t.empty() && !b.empty()) {
            d.encoding = Encoding::Ansi;
            t = widen(1252, 0, b);
        }
    }
    size_t crlf = 0, lf = 0, cr = 0;
    d.text.reserve(t.size());
    for (size_t i = 0; i < t.size(); i++) {
        if (t[i] == L'\r') {
            if (i + 1 < t.size() && t[i + 1] == L'\n') i++, crlf++;
            else cr++;
            d.text += L'\n';
        } else {
            lf += t[i] == L'\n';
            d.text += t[i];
        }
    }
    if (lf > crlf && lf >= cr) d.ending = LineEnding::Lf;
    else if (cr > crlf) d.ending = LineEnding::Cr;
    return d;
}

std::string encode(std::wstring_view text, Encoding e, LineEnding l, bool* lossy) {
    std::wstring t;
    t.reserve(text.size() + text.size() / 16);
    for (wchar_t c : text) {
        if (c != L'\n') t += c;
        else t += l == LineEnding::Crlf ? L"\r\n" : l == LineEnding::Lf ? L"\n" : L"\r";
    }
    if (lossy) *lossy = false;
    std::string o;
    switch (e) {
        case Encoding::Utf8: return toUtf8(t);
        case Encoding::Utf8Bom: return "\xEF\xBB\xBF" + toUtf8(t);
        case Encoding::Utf16Le:
            o = "\xFF\xFE";
            for (wchar_t c : t) o += char(c & 0xFF), o += char(c >> 8);
            return o;
        case Encoding::Utf16Be:
            o = "\xFE\xFF";
            for (wchar_t c : t) o += char(c >> 8), o += char(c & 0xFF);
            return o;
        case Encoding::Ansi: {
            if (t.empty()) return o;
            BOOL bad = FALSE;
            int n = WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, t.data(), (int)t.size(), nullptr, 0, nullptr, nullptr);
            o.resize(n);
            WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, t.data(), (int)t.size(), o.data(), n, nullptr, &bad);
            if (lossy) *lossy = bad;
        }
    }
    return o;
}

std::optional<std::string> readFile(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec)) return {};
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string s((std::istreambuf_iterator<char>(f)), {});
    if (f.bad()) return {};
    return s;
}

static DWORD writeAll(const std::wstring& path, std::string_view bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    DWORD err = 0;
    while (!bytes.empty() && !err) {
        DWORD done = 0, n = (DWORD)std::min<size_t>(bytes.size(), 1 << 20);
        if (!WriteFile(h, bytes.data(), n, &done, nullptr)) err = GetLastError();
        else if (!done) err = ERROR_WRITE_FAULT;
        bytes.remove_prefix(done);
    }
    if (!err && !FlushFileBuffers(h)) err = GetLastError();
    CloseHandle(h);
    return err;
}

unsigned long writeFile(const std::filesystem::path& p, std::string_view bytes) {
    DWORD attrs = GetFileAttributesW(p.c_str());
    bool exists = attrs != INVALID_FILE_ATTRIBUTES;
    if (exists && (attrs & FILE_ATTRIBUTE_READONLY)) return ERROR_ACCESS_DENIED;
    std::wstring tmp = p.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    DWORD err = writeAll(tmp, bytes);
    if (err) {
        DeleteFileW(tmp.c_str());
        // A folder that takes no new files may still allow changing this one.
        return exists && err == ERROR_ACCESS_DENIED ? writeAll(p, bytes) : err;
    }
    // ReplaceFile keeps the original's attributes and permissions.
    if (exists ? ReplaceFileW(p.c_str(), tmp.c_str(), nullptr, 0, nullptr, nullptr) : MoveFileExW(tmp.c_str(), p.c_str(), 0)) return 0;
    err = GetLastError();
    // Some file systems cannot swap files. The new text is safe in `tmp`
    // until the direct write has worked.
    if (exists && GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) err = writeAll(p, bytes);
    else if (MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) return 0;
    if (!err) DeleteFileW(tmp.c_str());
    return err;
}

std::wstring percentDecode(std::wstring_view s) {
    std::string in = toUtf8(s), out;
    auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; };
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '%' && i + 2 < in.size() && hex(in[i + 1]) >= 0 && hex(in[i + 2]) >= 0) {
            out += char(hex(in[i + 1]) * 16 + hex(in[i + 2]));
            i += 2;
        } else out += in[i];
    }
    return fromUtf8(out);
}

bool isNetworkPath(std::wstring_view s) {
    // Either slash will do, in any mixture.
    auto slash = [](wchar_t c) { return c == L'/' || c == L'\\'; };
    if (s.size() > 1 && slash(s[0]) && slash(s[1])) return true;
    // "\??\UNC\server" is the system's own spelling of "\\server".
    return s.size() > 3 && slash(s[0]) && s[1] == L'?' && s[2] == L'?' && slash(s[3]);
}

std::wstring pathToLink(std::wstring path) {
    std::wstring o;
    for (wchar_t c : path) {
        switch (c) {
            case L'\\': o += L'/'; break;
            case L' ': o += L"%20"; break;
            case L'%': o += L"%25"; break;
            case L'#': o += L"%23"; break;
            case L'(': o += L"%28"; break;
            case L')': o += L"%29"; break;
            default: o += c;
        }
    }
    return o;
}

std::wstring fileUrl(const std::filesystem::path& p) {
    std::wstring s = pathToLink(p.wstring());
    return s.starts_with(L"//") ? L"file:" + s : L"file:///" + s;
}
