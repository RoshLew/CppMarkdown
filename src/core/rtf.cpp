// The rendered preview, as RTF for a read-only RichEdit control. Character
// positions are counted while writing, so that scrolling and clicks can be
// matched to the source without asking the control.
#include <algorithm>
#include <cwctype>

#include "md.h"
#include "text.h"

namespace md {

void rtfText(std::string& out, std::wstring_view s) {
    for (wchar_t c : s) {
        if (c == L'\\' || c == L'{' || c == L'}') out += '\\', out += (char)c;
        else if (c == L'\t') out += "\\tab ";
        else if (c >= 32 && c < 127) out += (char)c;
        else out += "\\u" + std::to_string((short)c) + " ";
    }
}

namespace {
struct Fmt {
    bool b = false, i = false, u = false, s = false, sup = false, sub = false;
    int font = 0, size = 24;  // half points
    uint32_t colour = 0;
    int64_t back = -1;
};
struct Ctx {
    int indent = 0;
    uint32_t colour;
    bool tight = false;
    const Block* item = nullptr;  // list item whose marker is still to be written
    std::wstring marker;
};

struct Rtf {
    const Doc& d;
    const Theme& t;
    int width;
    const PictureSource& pictures;
    Rendered r;
    std::string o;
    std::vector<uint32_t> colours;
    std::vector<Heading> heads = outline(d);

    std::string col(uint32_t c) {
        auto it = std::find(colours.begin(), colours.end(), c);
        if (it == colours.end()) it = colours.insert(colours.end(), c);
        return std::to_string(it - colours.begin() + 1);
    }
    static std::string num(int n) { return std::to_string(n); }

    void run(std::wstring_view s, const Fmt& f) {
        if (s.empty()) return;
        o += "{\\f" + num(f.font) + "\\fs" + num(f.size) + "\\cf" + col(f.colour);
        if (f.back >= 0) o += "\\highlight" + col((uint32_t)f.back);
        if (f.b) o += "\\b";
        if (f.i) o += "\\i";
        if (f.u) o += "\\ul";
        if (f.s) o += "\\strike";
        if (f.sup) o += "\\super";
        else if (f.sub) o += "\\sub";
        o += " ";
        // A line break inside a paragraph is one character.
        for (size_t a = 0; a <= s.size();) {
            size_t e = std::min(s.find(L'\n', a), s.size());
            rtfText(o, s.substr(a, e - a));
            if (e < s.size()) o += "\\line ";
            a = e + 1;
        }
        o += "}";
        r.length += s.size();
    }

    void inl(const std::vector<Inline>& v, Fmt f, int room) {
        for (const Inline& n : v) {
            Fmt g = f;
            switch (n.kind) {
                case IK::Text: run(n.text, f); break;
                case IK::Soft: run(L" ", f); break;
                case IK::Hard: run(L"\n", f); break;
                case IK::Code: g.font = 1, g.colour = t.codeText, g.back = t.codeBackground, run(n.text, g); break;
                case IK::Math: g.font = 2, g.i = true, run(n.text, g); break;
                case IK::Html:
                    if (lower(n.text).starts_with(L"<br")) run(L"\n", f);
                    break;
                case IK::FootRef: g.sup = true, g.colour = t.link, run(n.text, g); break;
                case IK::Image: {
                    size_t at = r.length;
                    if (auto* p = pictures ? pictures(n.url, room) : nullptr) r.pictures.emplace_back(at, p), run(L" ", f);
                    else {
                        g.colour = t.faded, g.i = true;
                        run(L"[", g), inl(n.kids, g, room), run(L"]", g);
                    }
                    if (!n.url.empty()) r.hits.push_back({at, r.length, n.url, 0});
                    break;
                }
                case IK::Link: {
                    size_t at = r.length;
                    g.colour = t.link, g.u = true;
                    inl(n.kids, g, room);
                    if (!n.url.empty()) r.hits.push_back({at, r.length, n.url, 0});
                    break;
                }
                default:
                    if (n.kind == IK::Strong) g.b = true;
                    if (n.kind == IK::Em) g.i = true;
                    if (n.kind == IK::Strike) g.s = true;
                    if (n.kind == IK::Under) g.u = true;
                    if (n.kind == IK::Sup) g.sup = true;
                    if (n.kind == IK::Sub) g.sub = true;
                    if (n.kind == IK::Mark) g.back = t.highlight;
                    inl(n.kids, g, room);
            }
        }
    }

    Fmt base(const Ctx& c) const {
        Fmt f;
        f.size = t.size * 2;
        f.colour = c.colour;
        return f;
    }
    // Starts a paragraph, writing a waiting list marker first.
    void open(Ctx& c, int before, int after) {
        o += "\\pard\\sb" + num(before) + "\\sa" + num(after);
        if (c.item) {
            o += "\\li" + num(c.indent) + "\\fi-360\\tx" + num(c.indent) + " ";
            Fmt f = base(c);
            if (c.item->task >= 0) {
                f.colour = t.link;
                r.hits.push_back({r.length, r.length + 1, L"", c.item->taskMark.a});
                f.font = 3;
            }
            run(c.marker, f);
            run(L"\t", f);
            c.item = nullptr;
        } else o += "\\li" + num(c.indent) + " ";
    }
    void close() { o += "\\par\n", r.length++; }

    // A table row. Each cell end is one character and each row has two more
    // at either end.
    template <class F>
    void row(const std::vector<int>& widths, int left, uint32_t border, int64_t back, F cell) {
        o += "\\trowd\\trgaph90\\trleft" + num(left);
        int x = left;
        for (int w : widths) {
            for (auto s : {"t", "l", "b", "r"}) o += std::string("\\clbrdr") + s + "\\brdrs\\brdrw10\\brdrcf" + col(border);
            if (back >= 0) o += "\\clcbpat" + col((uint32_t)back);
            o += "\\cellx" + num(x += w);
        }
        r.length += 2;
        for (size_t i = 0; i < widths.size(); i++) {
            cell(i);
            o += "\\cell ";
            r.length++;
        }
        o += "\\row\n";
        r.length += 2;
    }
    // Keeps neighbouring tables apart.
    void gap() { o += "\\pard\\sb0\\sa0\\fs8\\par\n", r.length++; }

    void code(const Block& b, Ctx& c, int font) {
        if (c.item) open(c, 0, 0), close();
        int w = std::max(width - c.indent, 1000);
        row({w}, c.indent, t.codeBackground, t.codeBackground, [&](size_t) {
            Fmt f = base(c);
            f.font = font;
            f.size = font == 1 ? t.size * 2 - 2 : f.size;
            f.i = font == 2;
            f.colour = b.kind == BK::Html ? t.faded : t.text;
            o += "\\pard\\intbl\\sb60\\sa60 ";
            for (size_t i = 0; i < b.text.size(); i++) {
                r.sync.emplace_back(b.text[i].a, r.length);
                if (i) run(L"\n", f);
                run(std::wstring_view(d.src).substr(b.text[i].a, b.text[i].b - b.text[i].a), f);
            }
        });
        gap();
    }

    void table(const Block& b, Ctx& c) {
        if (c.item) open(c, 0, 0), close();
        size_t n = b.align.size();
        int room = std::max(width - c.indent, 1000);
        // Columns share the width by the length of their longest cell.
        std::vector<int> need(n, 3), w;
        for (auto& r2 : b.cellText)
            for (size_t i = 0; i < n; i++) need[i] = std::max(need[i], std::min((int)(r2[i].b - r2[i].a), 60));
        int sum = 0;
        for (int x : need) sum += x;
        int unit = t.size * 13;  // about one character
        for (int x : need) w.push_back(std::max(int(int64_t(std::min(sum * unit + int(n) * 240, room)) * x / sum), 120));
        for (size_t k = 0; k < b.cells.size(); k++) {
            size_t src = b.a;
            for (Slice s : b.cellText[k])
                if (s.a) { src = s.a; break; }
            r.sync.emplace_back(src, r.length);
            row(w, c.indent, t.faded, k ? -1 : (int64_t)t.codeBackground, [&](size_t i) {
                const char* al[] = {"\\ql", "\\ql", "\\qc", "\\qr"};
                o += std::string("\\pard\\intbl\\sb30\\sa30") + al[b.align[i]] + " ";
                Fmt f = base(c);
                f.b = !k;
                inl(b.cells[k][i], f, w[i] - 200);
            });
        }
        gap();
    }

    void blocks(const std::vector<Block>& v, Ctx& c) {
        for (const Block& b : v) {
            if (b.kind != BK::List && b.kind != BK::Quote && b.kind != BK::Table) r.sync.emplace_back(b.a, r.length);
            Fmt f = base(c);
            int after = c.tight ? t.spacing / 4 : t.spacing + 40;
            switch (b.kind) {
                case BK::Para:
                    if (b.text.size() == 1 && lower(std::wstring_view(d.src).substr(b.text[0].a, b.text[0].b - b.text[0].a)) == L"[toc]") {
                        for (auto& h : heads) {
                            Ctx in{c.indent + (h.level - 1) * 300, t.link};
                            open(in, 0, 20);
                            size_t at = r.length;
                            Fmt g = base(in);
                            run(h.text, g);
                            r.hits.push_back({at, r.length, L"#" + h.slug, 0});
                            close();
                        }
                        break;
                    }
                    open(c, 0, after);
                    inl(b.inl, f, std::max(width - c.indent, 1000));
                    close();
                    break;
                case BK::Heading:
                    f.size = t.size * 2 * t.headings[b.level - 1] / 100;
                    f.b = true;
                    f.colour = t.heading;
                    open(c, 160, t.spacing + 40);
                    inl(b.inl, f, std::max(width - c.indent, 1000));
                    close();
                    break;
                case BK::Code: code(b, c, 1); break;
                case BK::Math: code(b, c, 2); break;
                case BK::Html: code(b, c, 1); break;
                case BK::Table: table(b, c); break;
                case BK::Rule: {
                    if (c.item) open(c, 0, 0), close();
                    f.colour = t.faded;
                    f.s = true;  // a struck run of no-break spaces draws a line
                    f.size = 12;
                    open(c, 60, 120);
                    run(std::wstring(size_t(std::clamp((width - c.indent) / 36, 10, 400)), 0xA0), f);
                    close();
                    break;
                }
                case BK::Quote: {
                    if (c.item) open(c, 0, 0), close();
                    Ctx in{c.indent + 360, t.quote};
                    if (!b.info.empty()) {
                        std::wstring name = b.info;
                        name[0] = towupper(name[0]);
                        const std::pair<const wchar_t*, uint32_t> tint[] = {{L"note", 0x2F81F7}, {L"tip", 0x2DA44E}, {L"important", 0x8957E5}, {L"warning", 0xBF8700}, {L"caution", 0xDA3633}};
                        Fmt g = base(in);
                        g.b = true;
                        for (auto& [k, x] : tint)
                            if (b.info == k) g.colour = x;
                        r.sync.emplace_back(b.a, r.length);
                        open(in, 0, 40);
                        run(name, g);
                        close();
                    }
                    blocks(b.kids, in);
                    break;
                }
                case BK::List: {
                    if (c.item) open(c, 0, 0), close();
                    size_t n = b.number;
                    for (const Block& i : b.kids) {
                        Ctx in{c.indent + 360, c.colour, !b.loose, &i};
                        in.marker = i.task >= 0 ? (i.task ? L"\x2611" : L"\x2610") : b.ordered ? std::to_wstring(n) + L"." : L"\x2022";
                        n++;
                        blocks(i.kids, in);
                        if (in.item) r.sync.emplace_back(i.a, r.length), open(in, 0, 0), close();
                    }
                    break;
                }
                case BK::FootDef: {
                    Ctx in{c.indent + 360, t.quote, true, &b};
                    in.marker = b.info + L".";
                    blocks(b.kids, in);
                    if (in.item) open(in, 0, 0), close();
                    break;
                }
                default: break;
            }
        }
    }
};

void fontName(std::string& o, const std::wstring& n) {
    for (wchar_t c : n)
        if (c >= 32 && c < 127 && c != L'\\' && c != L'{' && c != L'}' && c != L';') o += (char)c;
}
}  // namespace

Rendered rtf(const Doc& d, const Theme& t, int width, const PictureSource& pictures) {
    Rtf w{d, t, width, pictures};
    Ctx c{0, t.text};
    w.blocks(d.blocks, c);
    std::string head = "{\\rtf1\\ansi\\uc0{\\fonttbl{\\f0 ";
    fontName(head, t.font);
    head += ";}{\\f1 ";
    fontName(head, t.codeFont);
    head += ";}{\\f2 Cambria Math;}{\\f3 Segoe UI Symbol;}}{\\colortbl;";
    for (uint32_t x : w.colours) head += "\\red" + std::to_string(x >> 16) + "\\green" + std::to_string(x >> 8 & 255) + "\\blue" + std::to_string(x & 255) + ";";
    w.r.rtf = head + "}\n" + w.o + "}";
    return std::move(w.r);
}

}  // namespace md
