// Per-line styling for the live editor.
#include <algorithm>

#include "md.h"

namespace md {

std::vector<Line> plainLines(std::wstring_view src) {
    std::vector<Line> out;
    for (size_t a = 0; a <= src.size();) {
        size_t e = std::min(src.find(L'\n', a), src.size());
        Line l;
        l.start = a;
        l.len = e - a;
        out.push_back(l);
        a = e + 1;
    }
    return out;
}

namespace {
struct Styler {
    const Doc& d;
    std::vector<Line> lines;

    size_t lineOf(size_t p) const {
        auto it = std::upper_bound(lines.begin(), lines.end(), p, [](size_t v, const Line& l) { return v < l.start; });
        return size_t(it - lines.begin()) - 1;
    }
    void add(size_t a, size_t b, Style s) {
        for (size_t i = lineOf(a); a < b && i < lines.size() && lines[i].start < b; i++) {
            Line& l = lines[i];
            size_t x = std::min(a > l.start ? a - l.start : 0, l.len), y = std::min(b - l.start, l.len);
            if (x < y) l.spans.push_back({x, y, s});
        }
    }
    void kind(size_t a, size_t b, LineKind k, int level = 0) {
        for (size_t i = lineOf(a); i <= lineOf(b); i++) lines[i].kind = k, lines[i].level = level;
    }

    void inl(const std::vector<Inline>& v) {
        for (const Inline& n : v) {
            auto mark = [&](Style s) {
                add(n.ca, n.cb, s);
                add(n.a, n.ca, Style::Marker);
                add(n.cb, n.b, Style::Marker);
            };
            switch (n.kind) {
                case IK::Strong: mark(Style::Bold); break;
                case IK::Em: mark(Style::Italic); break;
                case IK::Strike: mark(Style::Strike); break;
                case IK::Mark: mark(Style::Highlight); break;
                case IK::Under: mark(Style::Underline); break;
                case IK::Sup: mark(Style::Sup); break;
                case IK::Sub: mark(Style::Sub); break;
                case IK::Code: mark(Style::Code); break;
                case IK::Math: mark(Style::Math); break;
                case IK::Link:
                case IK::Image:
                    // With nothing to click on, the whole source stays visible.
                    if (n.ca == n.cb) add(n.a, n.b, Style::Dim);
                    else mark(Style::Link);
                    break;
                case IK::FootRef: add(n.a, n.b, Style::Link); break;
                case IK::Html: add(n.a, n.b, Style::Dim); break;
                default: break;
            }
            inl(n.kids);
        }
    }

    void walk(const std::vector<Block>& v, int list, int quote) {
        for (const Block& b : v) {
            switch (b.kind) {
                case BK::Heading:
                    kind(b.a, b.b, LineKind::Heading, b.level);
                    if (b.setext) add(lines[lineOf(b.b)].start, b.b, Style::Dim);
                    else if (b.text[0].a == b.text[0].b) add(b.a, b.b, Style::Dim);
                    else add(b.marker.a, b.marker.b, Style::Marker), add(b.text[0].b, b.b, Style::Marker);
                    break;
                case BK::Code:
                    kind(b.a, b.b, LineKind::Code);
                    if (b.fenced) {
                        size_t first = lineOf(b.a), last = lineOf(b.b);
                        add(b.a, lines[first].start + lines[first].len, Style::Dim);
                        if (last - first == b.text.size() + 1) add(lines[last].start, b.b, Style::Dim);
                    }
                    break;
                case BK::Math:
                    kind(b.a, b.b, LineKind::Math);
                    break;
                case BK::Front:
                    kind(b.a, b.b, LineKind::Front);
                    break;
                case BK::Rule:
                    kind(b.a, b.b, LineKind::Rule);
                    add(b.a, b.b, Style::Dim);
                    break;
                case BK::Html:
                    add(b.a, b.b, Style::Dim);
                    break;
                case BK::Table:
                    kind(b.a, b.b, LineKind::Table);
                    for (size_t i = b.a; i < b.b; i++)
                        if (d.src[i] == L'|' && (i == 0 || d.src[i - 1] != L'\\')) add(i, i + 1, Style::Dim);
                    for (auto& row : b.cells)
                        for (auto& c : row) inl(c);
                    break;
                case BK::Quote: {
                    kind(b.a, b.b, LineKind::Quote, quote + 1);
                    if (!quote) {
                        for (size_t i = lineOf(b.a); i <= lineOf(b.b); i++) {
                            size_t s = std::max(lines[i].start, b.a), e = s, stop = lines[i].start + lines[i].len;
                            while (e < stop && (d.src[e] == L'>' || d.src[e] == L' ')) e++;
                            // A lazy line, or an empty one, has nothing to hide.
                            if (d.src.substr(s, e - s).find(L'>') != std::wstring::npos && e < stop) add(s, e, Style::Marker);
                        }
                    }
                    if (!b.info.empty()) add(b.marker.a, b.marker.b, Style::Bold);
                    walk(b.kids, list, quote + 1);
                    break;
                }
                case BK::List:
                    kind(b.a, b.b, LineKind::List, list + 1);
                    walk(b.kids, list + 1, quote);
                    break;
                case BK::Item:
                    add(b.marker.a, b.marker.b, Style::Dim);
                    if (b.task >= 0) add(b.taskMark.a, b.taskMark.b, Style::Link);
                    walk(b.kids, list, quote);
                    break;
                case BK::FootDef:
                    add(b.marker.a, b.marker.b, Style::Dim);
                    walk(b.kids, list, quote);
                    break;
                default: break;
            }
            inl(b.inl);
        }
    }
};
}  // namespace

std::vector<Line> style(const Doc& d) {
    Styler s{d, plainLines(d.src)};
    s.walk(d.blocks, 0, 0);
    return std::move(s.lines);
}

}  // namespace md
