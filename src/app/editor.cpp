// The live editor: a RichEdit control that always holds the Markdown source,
// with formatting painted over it. Styling never changes the text.
#include "app.h"

#include <shlwapi.h>
#include <tom.h>

#include <algorithm>

#ifdef __MINGW32__
__CRT_UUID_DECL(ITextDocument, 0x8cc497c0, 0xa1df, 0x11ce, 0x80, 0x98, 0x00, 0xaa, 0x00, 0x47, 0xbe, 0x5d)
#endif

COLORREF colour(uint32_t rgb) { return RGB(rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255); }

edit::Sel getSel(HWND h) {
    CHARRANGE r{};
    SendMessageW(h, EM_EXGETSEL, 0, (LPARAM)&r);
    return {(size_t)std::max(r.cpMin, 0L), (size_t)std::max(r.cpMax, 0L)};
}
void setSel(HWND h, size_t a, size_t b) {
    CHARRANGE r{(LONG)std::min<size_t>(a, LONG_MAX), (LONG)std::min<size_t>(b, LONG_MAX)};
    SendMessageW(h, EM_EXSETSEL, 0, (LPARAM)&r);
}

std::wstring getText(HWND h, bool raw) {
    GETTEXTLENGTHEX gl{GTL_NUMCHARS | GTL_PRECISE, 1200};
    size_t n = (size_t)std::max<LRESULT>(SendMessageW(h, EM_GETTEXTLENGTHEX, (WPARAM)&gl, 0), 0);
    std::wstring s(n + 2, 0);
    GETTEXTEX g{DWORD(s.size() * sizeof(wchar_t)), DWORD(raw ? GT_RAWTEXT : GT_DEFAULT), 1200, nullptr, nullptr};
    size_t got = (size_t)std::max<LRESULT>(SendMessageW(h, EM_GETTEXTEX, (WPARAM)&g, (LPARAM)s.data()), 0);
    s.resize(std::min(got, n));
    std::replace(s.begin(), s.end(), L'\r', L'\n');
    return s;
}

void insertText(HWND h, std::wstring_view s) {
    std::wstring t(s);
    std::replace(t.begin(), t.end(), L'\n', L'\r');
    const wchar_t* p = t.c_str();
    // The control would read text that starts like RTF; send its brace alone.
    if (t.starts_with(L"{\\rtf") || t.starts_with(L"{\\urtf")) SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)L"{"), p++;
    SendMessageW(h, EM_REPLACESEL, TRUE, (LPARAM)p);
}

static DWORD CALLBACK readChunk(DWORD_PTR cookie, LPBYTE buf, LONG cb, LONG* done) {
    auto& s = *(std::string_view*)cookie;
    size_t n = std::min(s.size(), (size_t)cb);
    memcpy(buf, s.data(), n);
    s.remove_prefix(n);
    *done = (LONG)n;
    return 0;
}
void streamRtf(HWND h, const std::string& rtf, bool selectionOnly) {
    std::string_view s = rtf;
    EDITSTREAM es{(DWORD_PTR)&s, 0, readChunk};
    SendMessageW(h, EM_STREAMIN, SF_RTF | (selectionOnly ? SFF_SELECTION : 0), (LPARAM)&es);
}

namespace {

// Runs `f` without it being seen, undoable or counted as a change.
template <class F>
void quietly(HWND h, F f) {
    IUnknown* ole = nullptr;
    ITextDocument* doc = nullptr;
    SendMessageW(h, EM_GETOLEINTERFACE, 0, (LPARAM)&ole);
    if (ole) ole->QueryInterface(__uuidof(ITextDocument), (void**)&doc), ole->Release();
    LRESULT modified = SendMessageW(h, EM_GETMODIFY, 0, 0), mask = SendMessageW(h, EM_SETEVENTMASK, 0, 0);
    POINT scroll{};
    SendMessageW(h, EM_GETSCROLLPOS, 0, (LPARAM)&scroll);
    auto sel = getSel(h);
    long n;
    if (doc) doc->Freeze(&n), doc->Undo(tomSuspend, nullptr);
    f();
    setSel(h, sel.a, sel.b);
    SendMessageW(h, EM_SETSCROLLPOS, 0, (LPARAM)&scroll);
    if (doc) doc->Undo(tomResume, nullptr), doc->Unfreeze(&n), doc->Release();
    SendMessageW(h, EM_SETMODIFY, modified, 0);
    SendMessageW(h, EM_SETEVENTMASK, 0, mask);
}

void face(CHARFORMAT2W& cf, const std::wstring& name) { wcsncpy_s(cf.szFaceName, name.c_str(), _TRUNCATE); }

struct Painter {
    const LiveView& v;
    const Theme& t = v.theme;

    CHARFORMAT2W base(const md::Line& l, bool dimmed) const {
        using K = md::LineKind;
        CHARFORMAT2W cf{};
        cf.cbSize = sizeof cf;
        cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_STRIKEOUT | CFM_HIDDEN | CFM_SUBSCRIPT | CFM_BACKCOLOR;
        int size = t.size * 20;
        uint32_t fg = t.text, bg = t.background;
        std::wstring font = v.source ? t.codeFont : t.font;
        if (!v.source) switch (l.kind) {
            case K::Heading: size = size * t.headings[std::clamp(l.level, 1, 6) - 1] / 100, cf.dwEffects |= CFE_BOLD, fg = t.heading; break;
            case K::Code: font = t.codeFont, bg = t.codeBackground; break;
            case K::Front: font = t.codeFont, fg = t.faded; break;
            case K::Table: font = t.codeFont; break;
            case K::Math: font = L"Cambria Math", cf.dwEffects |= CFE_ITALIC; break;
            case K::Quote: fg = t.quote; break;
            default: break;
        }
        face(cf, font);
        cf.yHeight = size;
        cf.crTextColor = colour(dimmed ? t.faded : fg);
        cf.crBackColor = colour(bg);
        return cf;
    }

    void add(CHARFORMAT2W& cf, md::Style s, bool revealed) const {
        using enum md::Style;
        switch (s) {
            case Bold: cf.dwEffects |= CFE_BOLD; break;
            case Italic: cf.dwEffects |= CFE_ITALIC; break;
            case Strike: cf.dwEffects |= CFE_STRIKEOUT; break;
            case Underline: cf.dwEffects |= CFE_UNDERLINE; break;
            case Sup: cf.dwEffects |= CFE_SUPERSCRIPT; break;
            case Sub: cf.dwEffects |= CFE_SUBSCRIPT; break;
            case Link: cf.dwEffects |= CFE_UNDERLINE, cf.crTextColor = colour(t.link); break;
            case Code: face(cf, t.codeFont), cf.crTextColor = colour(t.codeText), cf.crBackColor = colour(t.codeBackground); break;
            case Math: face(cf, L"Cambria Math"), cf.dwEffects |= CFE_ITALIC; break;
            case Highlight: cf.crBackColor = colour(t.highlight); break;
            case Dim: cf.crTextColor = colour(t.faded); break;
            case Marker:
                cf.crTextColor = colour(t.faded);
                if (!revealed) cf.dwEffects |= CFE_HIDDEN;
                break;
        }
    }

    struct Run {
        size_t a, b;
        CHARFORMAT2W cf;
    };
    // The stretches of a line that differ from its base format.
    std::vector<Run> runs(const md::Line& l, const CHARFORMAT2W& base, bool dimmed, bool revealed) const {
        std::vector<size_t> cuts;
        for (auto& s : l.spans) cuts.push_back(s.a), cuts.push_back(s.b);
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
        std::vector<Run> out;
        // Lines with very many marks are shown plain rather than slowly.
        if (l.spans.size() > 2000) return out;
        for (size_t i = 0; i + 1 < cuts.size(); i++) {
            CHARFORMAT2W cf = base;
            bool any = false;
            for (auto& s : l.spans)
                if (s.a <= cuts[i] && s.b >= cuts[i + 1]) add(cf, s.style, revealed), any = true;
            if (dimmed) cf.crTextColor = colour(t.faded);
            if (any) out.push_back({cuts[i], cuts[i + 1], cf});
        }
        return out;
    }

    PARAFORMAT2 paragraph(const md::Line& l) const {
        using K = md::LineKind;
        PARAFORMAT2 pf{};
        pf.cbSize = sizeof pf;
        pf.dwMask = PFM_STARTINDENT | PFM_OFFSET | PFM_SPACEAFTER | PFM_SPACEBEFORE;
        if (v.source) return pf;
        switch (l.kind) {
            case K::Quote: pf.dxStartIndent = 360 * std::min(l.level, 10); break;
            case K::Code: case K::Math: pf.dxStartIndent = 240; break;
            case K::Heading: pf.dySpaceBefore = 120, pf.dySpaceAfter = t.spacing; break;
            case K::Paragraph: pf.dySpaceAfter = t.spacing / 2; break;
            default: break;
        }
        return pf;
    }
};

// Many lines go in as one piece of RTF. Formatting them one call at a time
// takes seconds in a long document.
struct RtfLines {
    std::vector<std::wstring> fonts;
    std::vector<COLORREF> colours;
    std::string body;

    template <class T>
    static std::string index(std::vector<T>& v, const T& x, int first) {
        auto it = std::find(v.begin(), v.end(), x);
        if (it == v.end()) it = v.insert(v.end(), x);
        return std::to_string(it - v.begin() + first);
    }
    void run(const CHARFORMAT2W& cf, std::wstring_view s) {
        if (s.empty()) return;
        body += "{\\f" + index(fonts, std::wstring(cf.szFaceName), 0) + "\\fs" + std::to_string(cf.yHeight / 10) + "\\cf" + index(colours, cf.crTextColor, 1) + "\\highlight" + index(colours, cf.crBackColor, 1);
        const std::pair<DWORD, const char*> words[] = {{CFE_BOLD, "\\b"}, {CFE_ITALIC, "\\i"}, {CFE_UNDERLINE, "\\ul"}, {CFE_STRIKEOUT, "\\strike"}, {CFE_HIDDEN, "\\v"}, {CFE_SUPERSCRIPT, "\\super"}, {CFE_SUBSCRIPT, "\\sub"}};
        for (auto& [e, w] : words)
            if (cf.dwEffects & e) body += w;
        body += " ";
        md::rtfText(body, s);
        body += "}";
    }
    std::string finish() const {
        std::string o = "{\\rtf1\\ansi\\uc0{\\fonttbl";
        for (size_t i = 0; i < fonts.size(); i++) {
            o += "{\\f" + std::to_string(i) + " ";
            for (wchar_t c : fonts[i])
                if (c >= 32 && c < 127 && !strchr("\\{};", c)) o += (char)c;
            o += ";}";
        }
        o += "}{\\colortbl;";
        for (COLORREF c : colours) o += "\\red" + std::to_string(GetRValue(c)) + "\\green" + std::to_string(GetGValue(c)) + "\\blue" + std::to_string(GetBValue(c)) + ";";
        return o + "}" + body + "}";
    }
};

void format(HWND h, size_t a, size_t b, const CHARFORMAT2W& cf) {
    setSel(h, a, b);
    SendMessageW(h, EM_SETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
}

}  // namespace

void restyle(HWND h, const LiveView& v, const md::Doc& doc, size_t reveal, std::vector<size_t>& cache) {
    const std::wstring_view text = doc.src;
    const bool live = !v.source && text.size() <= LIVE_LIMIT;
    auto lines = live ? md::style(doc) : md::plainLines(text);
    // Focus mode fades all but the block of lines around the caret.
    size_t from = 0, to = lines.size();
    if (v.focus && reveal < lines.size()) {
        from = reveal, to = reveal + 1;
        if (lines[reveal].len) {
            while (from && lines[from - 1].len) from--;
            while (to < lines.size() && lines[to].len) to++;
        }
    }
    auto dimmed = [&](size_t i) { return i < from || i >= to; };
    std::vector<size_t> now(lines.size());
    for (size_t i = 0; i < lines.size(); i++) {
        auto& l = lines[i];
        size_t x = std::hash<std::wstring_view>{}(text.substr(l.start, l.len));
        auto mix = [&](size_t n) { x = (x ^ n) * 0x100000001B3 + (x >> 29); };
        mix((size_t)l.kind * 64 + l.level), mix(live && i == reveal), mix(dimmed(i)), mix(live);
        for (auto& s : l.spans) mix(s.a), mix(s.b), mix((size_t)s.style);
        now[i] = x;
    }
    if (now == cache) return;
    size_t first = 0, tail = 0, most = std::min(now.size(), cache.size());
    while (first < most && now[first] == cache[first]) first++;
    while (tail < most - first && now[now.size() - 1 - tail] == cache[cache.size() - 1 - tail]) tail++;
    size_t end = now.size() - tail;

    Painter p{v};
    quietly(h, [&] {
        if (!live && first == 0 && end == lines.size() && from == 0 && to == end) {
            format(h, 0, text.size() + 1, p.base(lines[0], false));
            auto pf = p.paragraph(lines[0]);
            SendMessageW(h, EM_SETPARAFORMAT, 0, (LPARAM)&pf);
            return;
        }
        size_t start = first;
        if (end - first > 60) {
            // All but the last line, whose break may be the end of the text.
            RtfLines r;
            for (size_t i = first; i < end - 1; i++) {
                auto& l = lines[i];
                auto line = text.substr(l.start, l.len);
                auto base = p.base(l, dimmed(i));
                auto pf = p.paragraph(l);
                r.body += "\\pard\\li" + std::to_string(pf.dxStartIndent) + "\\sb" + std::to_string(pf.dySpaceBefore) + "\\sa" + std::to_string(pf.dySpaceAfter) + " ";
                size_t at = 0;
                for (auto& u : p.runs(l, base, dimmed(i), i == reveal)) {
                    r.run(base, line.substr(at, u.a - at));
                    r.run(u.cf, line.substr(u.a, u.b - u.a));
                    at = u.b;
                }
                r.run(base, line.substr(at));
                // The break carries the line's font, which sets its height.
                r.body += "{\\f" + RtfLines::index(r.fonts, std::wstring(base.szFaceName), 0) + "\\fs" + std::to_string(base.yHeight / 10) + "\\par}\n";
            }
            setSel(h, lines[first].start, lines[end - 1].start);
            streamRtf(h, r.finish(), true);
            start = end - 1;
            // The source must never change. Put it back if it did.
            if (getText(h) != text) {
                setSel(h, 0, LONG_MAX);
                insertText(h, text);
                start = 0, end = lines.size();
            }
        }
        for (size_t i = start; i < end; i++) {
            auto& l = lines[i];
            auto base = p.base(l, dimmed(i));
            // Includes the line break, so that new text takes the line's style.
            format(h, l.start, l.start + l.len + 1, base);
            auto pf = p.paragraph(l);
            setSel(h, l.start, l.start + l.len);
            SendMessageW(h, EM_SETPARAFORMAT, 0, (LPARAM)&pf);
            for (auto& u : p.runs(l, base, dimmed(i), i == reveal)) format(h, l.start + u.a, l.start + u.b, u.cf);
        }
    });
    cache = std::move(now);
}

CHARFORMAT2W formatAt(HWND h, size_t pos) {
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof cf;
    quietly(h, [&] {
        setSel(h, pos, pos + 1);
        SendMessageW(h, EM_GETCHARFORMAT, SCF_SELECTION, (LPARAM)&cf);
    });
    // A selection moves off hidden text, so that is asked for another way.
    IUnknown* ole = nullptr;
    ITextDocument* doc = nullptr;
    ITextRange* range = nullptr;
    ITextFont* font = nullptr;
    long hidden = 0;
    SendMessageW(h, EM_GETOLEINTERFACE, 0, (LPARAM)&ole);
    if (ole) ole->QueryInterface(__uuidof(ITextDocument), (void**)&doc), ole->Release();
    if (doc) doc->Range((long)pos, (long)pos + 1, &range), doc->Release();
    if (range) range->GetFont(&font), range->Release();
    if (font) font->GetHidden(&hidden), font->Release();
    cf.dwEffects = hidden == tomTrue ? cf.dwEffects | CFE_HIDDEN : cf.dwEffects & ~CFE_HIDDEN;
    return cf;
}

// RichEdit does not read PNG pictures from RTF, but it can be given them.
void insertPictures(HWND h, const md::Rendered& r, size_t from, size_t to) {
    if (r.pictures.empty()) return;
    const bool locked = GetWindowLongW(h, GWL_STYLE) & ES_READONLY;
    if (locked) SendMessageW(h, EM_SETREADONLY, FALSE, 0);
    for (auto& [at, p] : r.pictures) {
        if (at < from || at >= to) continue;
        IStream* s = SHCreateMemStream((const BYTE*)p->png.data(), (UINT)p->png.size());
        if (!s) continue;
        RICHEDIT_IMAGE_PARAMETERS ip{MulDiv(p->width, 2540, 1440), MulDiv(p->height, 2540, 1440), 0, TA_BASELINE, L"", s};
        setSel(h, at, at + 1);
        SendMessageW(h, EM_INSERTIMAGE, 0, (LPARAM)&ip);
        s->Release();
    }
    setSel(h, 0, 0);
    if (locked) SendMessageW(h, EM_SETREADONLY, TRUE, 0);
}
