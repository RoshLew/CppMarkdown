// The rendered page, as RTF for a RichEdit control. Character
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
    std::optional<size_t> caret;  // set when the page is for editing
    bool mapping = true;
    size_t mark = 0;              // where the current leaf starts in the map

    bool blankIn(size_t a, size_t b) const {
        for (; a < b; a++)
            if (d.src[a] != L' ' && d.src[a] != L'\t') return false;
        return true;
    }
    void leaf(Leaf l) {
        if (caret) r.leaves.push_back(l), mark = r.map.size();
    }
    void seg(size_t vlen, size_t src, size_t slen) {
        if (caret && mapping && !r.leaves.empty()) r.map.push_back({r.length, vlen, src, slen, r.leaves.size() - 1});
    }
    // Gives a leaf without text a place for the caret.
    void slot(size_t src) {
        if (caret && r.map.size() == mark) seg(0, src, 0);
    }
    // Writes text that stands for src[a..b).
    void text(const std::wstring& s, const Fmt& f, size_t a, size_t b, bool code = false) {
        if (caret && mapping) {
            size_t at = r.length;
            for (Piece p : pieces(d.src, a, b, s, code)) seg(p.vlen, p.src, p.slen), r.length += p.vlen;
            r.length = at;
        }
        run(s, f);
    }
    // Something that can only be deleted as a whole.
    void whole(const std::wstring& s, const Fmt& f, size_t a, size_t b) { seg(s.size(), a, b - a), run(s, f); }
    // Blanks that Markdown drops, but which are there while typing.
    void trailing(size_t a, size_t b, const Fmt& f) {
        if (caret && a < b && blankIn(a, b)) text(d.src.substr(a, b - a), f, a, b);
    }
    static size_t itemStart(const Block& i, size_t end) { return std::min((i.task >= 0 ? i.taskMark.b : i.marker.b) + 1, end); }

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
        if (caret) {
            r.text += s;
            std::replace(r.text.end() - s.size(), r.text.end(), L'\n', L'\v');
        }
    }

    void inl(const std::vector<Inline>& v, Fmt f, int room) {
        for (size_t k = 0; k < v.size(); k++) {
            const Inline& n = v[k];
            // A line break takes along the marks that start the next line.
            const size_t next = k + 1 < v.size() ? std::max(v[k + 1].a, n.b) : n.b;
            Fmt g = f;
            switch (n.kind) {
                case IK::Text: text(n.text, f, n.a, n.b); break;
                case IK::Soft: whole(L" ", f, n.a, next); break;
                case IK::Hard: whole(L"\n", f, n.a, next); break;
                case IK::Code: g.font = 1, g.colour = t.codeText, g.back = t.codeBackground, text(n.text, g, n.ca, n.cb, true); break;
                case IK::Math: g.font = 2, g.i = true, text(n.text, g, n.ca, n.cb, true); break;
                case IK::Html:
                    if (lower(n.text).starts_with(L"<br")) whole(L"\n", f, n.a, n.b);
                    // While editing, nothing that is there may be out of sight.
                    else if (caret) g.colour = t.faded, text(n.text, g, n.a, n.b, true);
                    break;
                case IK::FootRef: g.sup = true, g.colour = t.link, whole(n.text, g, n.a, n.b); break;
                case IK::Image: {
                    size_t at = r.length;
                    if (auto* p = pictures ? pictures(n.url, room) : nullptr) r.pictures.emplace_back(at, p), whole(L" ", f, n.a, n.b);
                    else {
                        g.colour = t.faded, g.i = true;
                        const size_t place = r.map.size();
                        const bool was = mapping;
                        seg(0, n.a, n.b - n.a);
                        mapping = false;
                        run(L"[", g), inl(n.kids, g, room), run(L"]", g);
                        mapping = was;
                        if (place < r.map.size()) r.map[place].vlen = r.length - at;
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
    void end(size_t n, const wchar_t* s) {
        r.length += n;
        if (caret) r.text += s;
    }
    void close(int size = 0) {
        // The break sets the height of a paragraph that is still empty.
        if (caret && size) o += "{\\f0\\fs" + num(size) + "\\par}\n";
        else o += "\\par\n";
        end(1, L"\n");
    }
    // An item whose own text is missing, before whatever it does hold.
    void lone(const Block& b, Ctx& c) {
        if (!c.item) return;
        const Block& i = *c.item;
        open(c, 0, 0);
        size_t eol = std::min(d.src.find(L'\n', i.marker.b), d.src.size());
        if (b.kind == BK::List && b.a > eol) leaf({LeafKind::Text, i.marker.b}), slot(itemStart(i, eol));
        close(t.size * 2);
    }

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
        end(2, L"\xFFF9\n");
        for (size_t i = 0; i < widths.size(); i++) {
            cell(i);
            o += "\\cell ";
            end(1, L"\a");
        }
        o += "\\row\n";
        end(2, L"\xFFFB\n");
    }
    // Keeps neighbouring tables apart.
    void gap() { o += "\\pard\\sb0\\sa0\\fs8\\par\n", end(1, L"\n"); }

    void code(const Block& b, Ctx& c, int font) {
        lone(b, c);
        int w = std::max(width - c.indent, 1000);
        row({w}, c.indent, t.codeBackground, t.codeBackground, [&](size_t) {
            Fmt f = base(c);
            f.font = font;
            f.size = font == 1 ? t.size * 2 - 2 : f.size;
            f.i = font == 2;
            f.colour = b.kind == BK::Html ? t.faded : t.text;
            o += "\\pard\\intbl\\sb60\\sa60\\f" + num(f.font) + "\\fs" + num(f.size) + " ";
            leaf({LeafKind::Code, b.a, 0, 0, 0, b.text.empty()});
            for (size_t i = 0; i < b.text.size(); i++) {
                r.sync.emplace_back(b.text[i].a, r.length);
                if (i) whole(L"\n", f, b.text[i - 1].b, b.text[i].a);
                seg(b.text[i].b - b.text[i].a, b.text[i].a, b.text[i].b - b.text[i].a);
                run(std::wstring_view(d.src).substr(b.text[i].a, b.text[i].b - b.text[i].a), f);
            }
            slot(std::min(d.src.find(L'\n', b.a), d.src.size()));
        });
        gap();
    }

    void cellLeaf(const Block& b, size_t row, size_t col) {
        Slice s = b.cellText[row][col];
        size_t at = s.a;
        int missing = 0;
        if (col && !s.a) {
            // The row is too short; this is where it would go on.
            size_t last = col;
            while (last && !b.cellText[row][last].a) last--;
            missing = int(col - last);
            at = std::min(d.src.find(L'\n', b.cellText[row][last].a), d.src.size());
            while (at && (d.src[at - 1] == L' ' || d.src[at - 1] == L'\t')) at--;
            // Only the next cell can be written, and only after a closing bar.
            if (missing > 1 || !at || d.src[--at] != L'|') return leaf({LeafKind::Cell, at, row, col, missing});
        } else if (s.a == s.b) {
            while (at && (d.src[at - 1] == L' ' || d.src[at - 1] == L'\t')) at--;
            at = std::min(at + 1, s.a);
        }
        leaf({LeafKind::Cell, at, row, col, missing});
        if (s.a == s.b) slot(at);
    }

    void table(const Block& b, Ctx& c) {
        lone(b, c);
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
                if (caret) cellLeaf(b, k, i), o += "\\f0\\fs" + num(f.size) + " ";
                inl(b.cells[k][i], f, w[i] - 200);
                const Slice s = b.cellText[k][i];
                if (caret && s.a < s.b && *caret > s.b && *caret <= d.src.size()) trailing(s.b, *caret, f);
            });
        }
        gap();
    }

    void blankPara(size_t src, const Ctx& from, bool hollow = false) {
        Ctx c{from.indent, from.colour};
        open(c, 0, t.spacing + 40);
        leaf({LeafKind::Blank, src, 0, 0, 0, hollow});
        slot(src);
        close(t.size * 2);
    }
    // The lines from `a` up to `b` hold no block. One blank line only parts two
    // blocks; every two more are an empty paragraph.
    bool blanks(size_t a, size_t b, bool first, bool some, const Ctx& c) {
        if (!caret || a > b) return false;
        std::vector<size_t> ends;
        bool shown = false;
        auto flush = [&] {
            for (size_t i = first ? 0 : 1; i + (first ? 1 : 0) < ends.size(); i += 2) blankPara(ends[i], c), shown = true;
        };
        for (size_t p = a; p <= b;) {
            size_t e = std::min(d.src.find(L'\n', p), d.src.size()), s = p;
            while (s < e && (d.src[s] == L' ' || d.src[s] == L'\t' || d.src[s] == L'>')) s++;
            if (s == e) ends.push_back(e);
            else flush(), ends.clear(), first = false;  // a link definition
            p = e + 1;
        }
        flush();
        if (some && !shown) blankPara(std::min(b, d.src.size()), c), shown = true;
        return shown;
    }
    // Blocks with the empty paragraphs between them. `a` is where a line starts.
    void spaced(const std::vector<Block>& v, size_t a, size_t b, bool first, bool top, Ctx& c) {
        auto chunk = [&] { if (caret && top) r.chunks.push_back({o.size(), r.length, {}}); };
        for (const Block& k : v) {
            chunk();
            size_t line = k.a ? d.src.rfind(L'\n', k.a - 1) : d.src.npos;
            if (line != d.src.npos && line >= a) blanks(a, line, first, false, c);
            one(k, c);
            a = k.b + 1, first = false;
        }
        chunk();
        const BK last = v.empty() ? BK::Front : v.back().kind;
        const bool solid = last == BK::Table || last == BK::Code || last == BK::Html || last == BK::Math || last == BK::Rule || last == BK::Front;
        bool shown = a <= b && blanks(a, b, first, v.empty(), c);
        if (caret && !shown && top && solid) blankPara(d.src.size(), c);
        if (caret && !top && a > b && v.empty()) blankPara(b, c, true);
        chunk();
    }
    void blocks(const std::vector<Block>& v, Ctx& c) {
        for (const Block& b : v) one(b, c);
    }
    void one(const Block& b, Ctx& c) {
        {
            if (b.kind != BK::List && b.kind != BK::Quote && b.kind != BK::Table) r.sync.emplace_back(b.a, r.length);
            Fmt f = base(c);
            int after = c.tight ? t.spacing / 4 : t.spacing + 40;
            switch (b.kind) {
                case BK::Para:
                    if (isToc(d, b)) {
                        leaf({LeafKind::Solid, b.a});
                        const size_t place = r.map.size(), from = r.length;
                        seg(0, b.a, b.b - b.a);
                        if (caret && heads.empty()) f.colour = t.faded, open(c, 0, after), run(L"[TOC]", f), close();
                        for (auto& h : heads) {
                            Ctx in{c.indent + (h.level - 1) * 300, t.link};
                            open(in, 0, 20);
                            size_t at = r.length;
                            Fmt g = base(in);
                            run(h.text, g);
                            r.hits.push_back({at, r.length, L"#" + h.slug, 0});
                            close();
                        }
                        if (place < r.map.size()) r.map[place].vlen = r.length - from - 1;
                        break;
                    }
                    open(c, 0, after);
                    leaf({LeafKind::Text, b.a});
                    inl(b.inl, f, std::max(width - c.indent, 1000));
                    if (caret) {
                        size_t e = b.text.back().b, s = e;
                        while (s > b.text.back().a && blankIn(s - 1, s)) s--;
                        trailing(s, e, f);
                        slot(e);
                    }
                    close(f.size);
                    break;
                case BK::Heading:
                    f.size = t.size * 2 * t.headings[b.level - 1] / 100;
                    f.b = true;
                    f.colour = t.heading;
                    open(c, 160, t.spacing + 40);
                    leaf({LeafKind::Text, b.a});
                    inl(b.inl, f, std::max(width - c.indent, 1000));
                    if (caret && !b.setext && b.text[0].a < b.text[0].b) trailing(b.text[0].b, b.b, f);
                    slot(b.setext ? b.text.back().b : std::min(b.marker.a + b.level + 1, b.b));
                    close(f.size);
                    break;
                case BK::Code: code(b, c, 1); break;
                case BK::Math: code(b, c, 2); break;
                case BK::Html: code(b, c, 1); break;
                case BK::Table: table(b, c); break;
                case BK::Rule: {
                    lone(b, c);
                    f.colour = t.faded;
                    f.s = true;  // a struck run of no-break spaces draws a line
                    f.size = 12;
                    open(c, 60, 120);
                    leaf({LeafKind::Solid, b.a});
                    whole(std::wstring(size_t(std::clamp((width - c.indent) / 36, 10, 400)), 0xA0), f, b.a, b.b);
                    close();
                    break;
                }
                case BK::Quote: {
                    lone(b, c);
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
                    spaced(b.kids, b.info.empty() ? b.a : b.marker.b + 1, b.b, b.info.empty(), false, in);
                    break;
                }
                case BK::List: {
                    lone(b, c);
                    size_t n = b.number;
                    for (const Block& i : b.kids) {
                        Ctx in{c.indent + 360, c.colour, !b.loose, &i};
                        in.marker = i.task >= 0 ? (i.task ? L"\x2611" : L"\x2610") : b.ordered ? std::to_wstring(n) + L"." : L"\x2022";
                        n++;
                        blocks(i.kids, in);
                        if (in.item) {
                            r.sync.emplace_back(i.a, r.length);
                            open(in, 0, caret ? (b.loose ? t.spacing + 40 : t.spacing / 4) : 0);
                            leaf({LeafKind::Text, i.marker.b});
                            slot(itemStart(i, i.b));
                            close(f.size);
                        }
                    }
                    break;
                }
                case BK::FootDef: {
                    Ctx in{c.indent + 360, t.quote, true, &b};
                    in.marker = b.info + L".";
                    blocks(b.kids, in);
                    if (in.item) open(in, 0, 0), leaf({LeafKind::Text, b.marker.b}), slot(std::min(b.marker.b + 1, b.b)), close(f.size);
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

Rendered rtf(const Doc& d, const Theme& t, int width, const PictureSource& pictures, std::optional<size_t> caret) {
    Rtf w{d, t, width, pictures};
    w.caret = caret;
    Ctx c{0, t.text};
    if (caret) {
        // The same numbers whatever the text uses, so that chunks compare equal.
        for (uint32_t x : {t.text, t.heading, t.link, t.codeText, t.codeBackground, t.quote, t.faded, t.highlight}) w.col(x);
        for (uint32_t x : {0x2F81F7, 0x2DA44E, 0x8957E5, 0xBF8700, 0xDA3633}) w.col(x);
        w.spaced(d.blocks, 0, d.src.size(), true, true, c);
        // A last paragraph that never changes: the control treats its own last
        // paragraph differently from the others.
        w.o += "\\pard\\sb0\\sa0\\fs2\\par\n", w.end(1, L"\n");
        for (auto& [at, p] : w.r.pictures) {
            w.r.text[at] = 0xFFFC;
            auto i = std::upper_bound(w.r.chunks.begin(), w.r.chunks.end(), at, [](size_t v, const Chunk& k) { return v < k.view; }) - 1;
            i->pictures += std::to_string(at - i->view) + ":" + std::to_string(p->width) + "x" + std::to_string(p->height) + "#" + std::to_string((size_t)p) + " ";
        }
    } else w.blocks(d.blocks, c);
    std::string head = "{\\rtf1\\ansi\\uc0{\\fonttbl{\\f0 ";
    fontName(head, t.font);
    head += ";}{\\f1 ";
    fontName(head, t.codeFont);
    head += ";}{\\f2 Cambria Math;}{\\f3 Segoe UI Symbol;}}{\\colortbl;";
    for (uint32_t x : w.colours) head += "\\red" + std::to_string(x >> 16) + "\\green" + std::to_string(x >> 8 & 255) + "\\blue" + std::to_string(x & 255) + ";";
    w.r.head = head.size() + 2;
    w.r.rtf = head + "}\n" + w.o + "}";
    return std::move(w.r);
}

}  // namespace md
