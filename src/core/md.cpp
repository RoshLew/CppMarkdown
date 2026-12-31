// The Markdown parser: CommonMark's structure plus the GitHub extensions and
// the extra inline marks that RustMark supports. Blocks are found first, by
// recursion over slices of the source; inline text is parsed afterwards, once
// all link definitions are known.
#include "md.h"

#include <algorithm>
#include <cwctype>
#include <optional>

#include "text.h"

namespace md {
namespace {

// Deeper nesting is read as text, which bounds every recursion.
constexpr int MAX_DEPTH = 40;

bool blankChar(wchar_t c) { return c == L' ' || c == L'\t'; }
bool isPunct(wchar_t c) { return iswpunct(c) != 0; }
bool asciiPunct(wchar_t c) { return c < 128 && iswpunct(c); }

struct Ref {
    std::wstring url, title;
};

struct Parser {
    std::wstring_view src;
    std::map<std::wstring, Ref> refs;
    std::set<std::wstring> notes;

    // ---- Lines ------------------------------------------------------------

    std::wstring_view str(Slice s) const { return src.substr(s.a, s.b - s.a); }
    bool blank(Slice s) const {
        auto t = str(s);
        return std::all_of(t.begin(), t.end(), blankChar);
    }
    Slice trim(Slice s) const {
        while (s.a < s.b && blankChar(src[s.a])) s.a++;
        while (s.b > s.a && blankChar(src[s.b - 1])) s.b--;
        return s;
    }
    int columns(Slice s) const {
        int c = 0;
        for (; s.a < s.b && blankChar(src[s.a]); s.a++) c += src[s.a] == L'\t' ? 4 - c % 4 : 1;
        return c;
    }
    Slice strip(Slice s, int cols) const {
        for (int c = 0; s.a < s.b && c < cols && blankChar(src[s.a]); s.a++) c += src[s.a] == L'\t' ? 4 - c % 4 : 1;
        return s;
    }

    // ---- Block starts -----------------------------------------------------

    int headingLevel(Slice s) const {
        if (columns(s) > 3) return 0;
        auto t = str(trim(s));
        size_t n = std::min(t.find_first_not_of(L'#'), t.size());
        return n >= 1 && n <= 6 && (n == t.size() || blankChar(t[n])) ? (int)n : 0;
    }
    // Length of an opening code fence, or 0.
    size_t fence(Slice s) const {
        if (columns(s) > 3) return 0;
        auto t = str(trim(s));
        if (t.empty() || (t[0] != L'`' && t[0] != L'~')) return 0;
        size_t n = std::min(t.find_first_not_of(t[0]), t.size());
        return n < 3 || (t[0] == L'`' && t.find(L'`', n) != t.npos) ? 0 : n;
    }
    bool rule(Slice s) const {
        if (columns(s) > 3) return false;
        auto t = str(trim(s));
        if (t.empty() || (t[0] != L'-' && t[0] != L'*' && t[0] != L'_')) return false;
        size_t n = 0;
        for (wchar_t c : t) {
            if (c == t[0]) n++;
            else if (!blankChar(c)) return false;
        }
        return n >= 3;
    }
    bool quote(Slice s) const { return columns(s) <= 3 && str(trim(s)).starts_with(L">"); }
    // "$$x$$ and more" is a paragraph: its formula ends within the line.
    bool mathFence(Slice s) const {
        auto t = str(trim(s));
        if (columns(s) > 3 || !t.starts_with(L"$$")) return false;
        size_t e = t.find(L"$$", 2);
        return e == t.npos || e + 2 == t.size();
    }

    struct Marker {
        wchar_t ch = 0;  // '-', '*', '+', '.' or ')'
        size_t number = 0;
        int width = 0;   // columns to the content
        Slice mark, content;
        bool ordered() const { return ch == L'.' || ch == L')'; }
    };
    std::optional<Marker> listMarker(Slice s) const {
        int ind = columns(s);
        if (ind > 3) return {};
        while (s.a < s.b && blankChar(src[s.a])) s.a++;
        if (s.a == s.b) return {};
        Marker m;
        size_t p = s.a;
        if (src[p] == L'-' || src[p] == L'*' || src[p] == L'+') m.ch = src[p++];
        else {
            while (p < s.b && p - s.a < 9 && src[p] >= L'0' && src[p] <= L'9') m.number = m.number * 10 + (src[p++] - L'0');
            if (p == s.a || p == s.b || (src[p] != L'.' && src[p] != L')')) return {};
            m.ch = src[p++];
        }
        if (p < s.b && !blankChar(src[p])) return {};
        m.mark = {s.a, p};
        Slice rest{p, s.b};
        int gap = columns(rest);
        // Five or more spaces are one space and an indented code block.
        if (blank(rest) || gap > 4) gap = 1;
        m.content = strip(rest, gap);
        m.width = ind + int(p - s.a) + gap;
        return m;
    }

    // 0 no, 1 ends at a blank line, 2 ends at `until`; `weak` cannot interrupt a paragraph.
    int htmlStart(Slice s, std::wstring& until, bool& weak) const {
        weak = false;
        if (columns(s) > 3) return 0;
        std::wstring t = lower(str(trim(s)));
        if (t.size() < 2 || t[0] != L'<') return 0;
        if (t.starts_with(L"<!--")) return until = L"-->", 2;
        if (t.starts_with(L"<?")) return until = L"?>", 2;
        size_t p = t[1] == L'/' ? 2 : 1, e = p;
        while (e < t.size() && (iswalnum(t[e]) || t[e] == L'-')) e++;
        std::wstring name = t.substr(p, e - p);
        if (name.empty() || !iswalpha(name[0])) return 0;
        for (auto n : {L"script", L"pre", L"style", L"textarea"})
            if (p == 1 && name == n) return until = L"</" + name + L">", 2;
        static const std::set<std::wstring> tags{L"address", L"article", L"aside", L"blockquote", L"body", L"center", L"dd", L"details", L"dialog", L"dir",
            L"div", L"dl", L"dt", L"fieldset", L"figcaption", L"figure", L"footer", L"form", L"h1", L"h2", L"h3", L"h4", L"h5", L"h6", L"head", L"header",
            L"hr", L"html", L"iframe", L"legend", L"li", L"link", L"main", L"menu", L"nav", L"ol", L"optgroup", L"option", L"p", L"param", L"section",
            L"summary", L"table", L"tbody", L"td", L"tfoot", L"th", L"thead", L"title", L"tr", L"track", L"ul"};
        if (tags.contains(name) && (e == t.size() || blankChar(t[e]) || t[e] == L'>' || t[e] == L'/')) return 1;
        // Any other complete tag alone on its line.
        size_t close = tagEnd(t, 0);
        if (close == t.size()) return weak = true, 1;
        return 0;
    }

    // End of the HTML tag starting at `i`, or 0.
    static size_t tagEnd(std::wstring_view t, size_t i) {
        size_t p = i + 1;
        if (p < t.size() && t[p] == L'/') p++;
        if (p >= t.size() || t[p] >= 128 || !iswalpha(t[p])) return 0;
        while (p < t.size() && t[p] < 128 && (iswalnum(t[p]) || t[p] == L'-')) p++;
        if (p < t.size() && !iswspace(t[p]) && t[p] != L'>' && t[p] != L'/') return 0;
        wchar_t q = 0;
        for (; p < t.size(); p++) {
            if (q) q = t[p] == q ? 0 : q;
            else if (t[p] == L'"' || t[p] == L'\'') q = t[p];
            else if (t[p] == L'<') return 0;
            else if (t[p] == L'>') return p + 1;
        }
        return 0;
    }

    // Whether `s` would end a paragraph above it.
    bool interrupts(Slice s) const {
        std::wstring u;
        bool weak;
        if (headingLevel(s) || fence(s) || rule(s) || quote(s) || mathFence(s)) return true;
        if (htmlStart(s, u, weak) && !weak) return true;
        auto m = listMarker(s);
        return m && !blank(m->content) && (!m->ordered() || m->number == 1);
    }
    // Whether an unindented line may continue the paragraph that `prev` ends.
    bool lazy(Slice prev, Slice next) const {
        std::wstring u;
        bool weak;
        if (blank(prev) || blank(next) || interrupts(next) || listMarker(next)) return false;
        return !headingLevel(prev) && !fence(prev) && !rule(prev) && !mathFence(prev) && columns(prev) < 4 && !htmlStart(prev, u, weak);
    }

    std::vector<Slice> cells(Slice s) const {
        s = trim(s);
        if (s.a < s.b && src[s.a] == L'|') s.a++;
        if (s.b > s.a && src[s.b - 1] == L'|' && (s.b - 1 == s.a || src[s.b - 2] != L'\\')) s.b--;
        std::vector<Slice> out;
        size_t from = s.a;
        for (size_t i = s.a; i < s.b; i++) {
            if (src[i] == L'\\') i++;
            else if (src[i] == L'|') out.push_back(trim({from, i})), from = i + 1;
        }
        out.push_back(trim({from, s.b}));
        return out;
    }
    bool tableAt(const std::vector<Slice>& l, size_t i, std::vector<int>* align = nullptr) const {
        if (i + 1 >= l.size() || str(l[i]).find(L'|') == std::wstring_view::npos || columns(l[i]) > 3) return false;
        auto d = str(l[i + 1]);
        if (d.find_first_not_of(L" \t|:-") != d.npos || d.find(L'-') == d.npos) return false;
        auto c = cells(l[i + 1]);
        if (c.size() != cells(l[i]).size()) return false;
        std::vector<int> al;
        for (Slice s : c) {
            auto t = str(s);
            bool left = t.starts_with(L":"), right = t.size() > 1 && t.ends_with(L":");
            if (t.empty() || t.substr(left, t.size() - left - right).find_first_not_of(L'-') != t.npos || t.size() <= size_t(left + right)) return false;
            al.push_back(left && right ? 2 : right ? 3 : left ? 1 : 0);
        }
        if (align) *align = al;
        return true;
    }

    static std::wstring key(std::wstring_view s) {
        std::wstring o;
        for (wchar_t c : s) {
            if (!iswspace(c)) o += c;
            else if (!o.empty() && o.back() != L' ') o += L' ';
        }
        while (!o.empty() && o.back() == L' ') o.pop_back();
        return lower(o);
    }

    // ---- Blocks -----------------------------------------------------------

    std::vector<Block> blocks(const std::vector<Slice>& l, int depth) {
        std::vector<Block> out;
        const size_t n = l.size();
        for (size_t i = 0; i < n;) {
            if (blank(l[i])) {
                i++;
                continue;
            }
            const size_t first = i;
            Block b;
            b.a = l[i].a;
            bool emit = true;
            std::wstring until;
            bool weak = false;
            if (columns(l[i]) >= 4) {
                b.kind = BK::Code;
                size_t end = i;
                for (; i < n && (blank(l[i]) || columns(l[i]) >= 4); i++)
                    if (!blank(l[i])) end = i + 1;
                for (size_t k = first; k < end; k++) b.text.push_back(strip(l[k], 4));
                i = end;
            } else if (size_t f = fence(l[i])) {
                b.kind = BK::Code;
                b.fenced = true;
                int ind = columns(l[i]);
                Slice t = trim(l[i]);
                wchar_t ch = src[t.a];
                b.info = str(trim({t.a + f, t.b}));
                for (i++; i < n; i++) {
                    auto c = str(trim(l[i]));
                    if (columns(l[i]) < 4 && c.size() >= f && c.find_first_not_of(ch) == c.npos) {
                        i++;
                        break;
                    }
                    b.text.push_back(strip(l[i], ind));
                }
            } else if (mathFence(l[i]) && mathBlock(l, i, b)) {
            } else if (int h = headingLevel(l[i])) {
                b.kind = BK::Heading;
                b.level = h;
                Slice t = trim(l[i++]), c = trim({t.a + h, t.b});
                size_t e = c.b;
                while (e > c.a && src[e - 1] == L'#') e--;
                if (e == c.a || (e < c.b && blankChar(src[e - 1]))) c = trim({c.a, e});
                b.marker = {t.a, c.a};
                b.text.push_back(c);
            } else if (rule(l[i])) {
                b.kind = BK::Rule;
                i++;
            } else if (quote(l[i]) && depth < MAX_DEPTH) {
                b.kind = BK::Quote;
                std::vector<Slice> in;
                bool open = false;  // inside a code fence
                for (; i < n; i++) {
                    if (quote(l[i])) {
                        Slice s = l[i];
                        while (src[s.a] != L'>') s.a++;
                        s.a++;
                        s = strip(s, 1);
                        if (fence(s)) open = !open;
                        in.push_back(s);
                    } else if (!open && lazy(in.back(), l[i])) in.push_back(l[i]);
                    else break;
                }
                auto t = lower(str(trim(in[0])));
                for (auto k : {L"note", L"tip", L"important", L"warning", L"caution"})
                    if (t == L"[!" + std::wstring(k) + L"]") b.info = k;
                if (!b.info.empty()) b.marker = trim(in[0]), in.erase(in.begin());
                b.kids = blocks(in, depth + 1);
            } else if (auto m = listMarker(l[i]); m && depth < MAX_DEPTH) {
                list(l, i, *m, b, depth);
            } else if (int html = htmlStart(l[i], until, weak)) {
                b.kind = BK::Html;
                for (; i < n; i++) {
                    if (html == 1 && blank(l[i])) break;
                    b.text.push_back(l[i]);
                    if (html == 2 && lower(str(l[i])).find(until) != std::wstring::npos) {
                        i++;
                        break;
                    }
                }
            } else if (tableAt(l, i, &b.align)) {
                b.kind = BK::Table;
                b.cellText.push_back(cells(l[i]));
                for (i += 2; i < n && !blank(l[i]) && !interrupts(l[i]); i++) {
                    b.cellText.push_back(cells(l[i]));
                    b.cellText.back().resize(b.align.size());
                }
            } else if (footnote(l, i, b, depth) || definition(l[i])) {
                emit = b.kind == BK::FootDef;
                if (!emit) i++;
            } else {
                for (; i < n && !blank(l[i]); i++) {
                    if (i > first) {
                        auto t = str(trim(l[i]));
                        if (columns(l[i]) < 4 && (t.find_first_not_of(L'=') == t.npos || t.find_first_not_of(L'-') == t.npos)) {
                            b.kind = BK::Heading;
                            b.setext = true;
                            b.level = t[0] == L'=' ? 1 : 2;
                            i++;
                            break;
                        }
                        if (interrupts(l[i]) || tableAt(l, i)) break;
                    }
                    b.text.push_back(l[i]);
                }
            }
            if (emit) {
                b.b = l[i - 1].b;
                out.push_back(std::move(b));
            }
        }
        return out;
    }

    bool mathBlock(const std::vector<Slice>& l, size_t& i, Block& b) const {
        Slice t = trim(l[i]);
        if (t.b - t.a > 4 && str(t).ends_with(L"$$")) {
            b.text.push_back({t.a + 2, t.b - 2});
            i++;
        } else {
            size_t e = i + 1;
            while (e < l.size() && !str(trim(l[e])).ends_with(L"$$")) e++;
            if (e == l.size()) return false;
            if (t.b > t.a + 2) b.text.push_back({t.a + 2, t.b});
            for (size_t k = i + 1; k < e; k++) b.text.push_back(l[k]);
            Slice z = trim(l[e]);
            if (z.b - z.a > 2) b.text.push_back({z.a, z.b - 2});
            i = e + 1;
        }
        b.kind = BK::Math;
        return true;
    }

    void list(const std::vector<Slice>& l, size_t& i, Marker m, Block& b, int depth) {
        b.kind = BK::List;
        b.ordered = m.ordered();
        b.number = m.number;
        for (;;) {
            Block item;
            item.kind = BK::Item;
            item.a = l[i].a;
            item.marker = m.mark;
            Slice c = m.content;
            auto t = str(c);
            if (t.size() > 3 && t[0] == L'[' && t[2] == L']' && blankChar(t[3]) && (t[1] == L' ' || t[1] == L'x' || t[1] == L'X')) {
                item.task = t[1] != L' ';
                item.taskMark = {c.a, c.a + 3};
                c.a += 4;
            }
            std::vector<Slice> in{c};
            bool open = fence(c) > 0;
            size_t end = ++i;  // after the last line with text
            for (; i < l.size(); i++) {
                if (blank(l[i])) {
                    // An empty item cannot start with a blank line.
                    if (in.size() == 1 && blank(in[0])) break;
                    in.push_back({l[i].b, l[i].b});
                    continue;
                }
                if (columns(l[i]) >= m.width) {
                    in.push_back(strip(l[i], m.width));
                    if (fence(in.back())) open = !open;
                } else if (!open && lazy(in.back(), l[i])) in.push_back(l[i]);
                else break;
                end = i + 1;
            }
            in.resize(in.size() - (i - end > in.size() - 1 ? in.size() - 1 : i - end));
            item.b = l[end - 1].b;
            item.kids = blocks(in, depth + 1);
            // Blank lines between an item's own blocks make the list loose.
            for (size_t k = 1; k < item.kids.size(); k++) {
                auto gap = src.substr(item.kids[k - 1].b, item.kids[k].a - item.kids[k - 1].b);
                if (std::count(gap.begin(), gap.end(), L'\n') > 1) b.loose = true;
            }
            b.kids.push_back(std::move(item));
            size_t next = i;
            while (next < l.size() && blank(l[next])) next++;
            std::optional<Marker> nm;
            if (next < l.size() && !rule(l[next])) nm = listMarker(l[next]);
            if (!nm || nm->ch != m.ch) {
                i = end;
                return;
            }
            if (next > end) b.loose = true;
            i = next;
            m = *nm;
        }
    }

    bool footnote(const std::vector<Slice>& l, size_t& i, Block& b, int depth) {
        Slice t = trim(l[i]);
        auto s = str(t);
        size_t e = s.find(L"]:");
        if (!s.starts_with(L"[^") || e == s.npos || e == 2 || s.substr(1, e - 1).find_first_of(L" \t[") != s.npos) return false;
        b.kind = BK::FootDef;
        b.info = s.substr(2, e - 2);
        b.marker = {t.a, t.a + e + 2};
        notes.insert(lower(b.info));
        std::vector<Slice> in{trim({t.a + e + 2, t.b})};
        size_t end = ++i;
        for (; i < l.size(); i++) {
            if (blank(l[i])) in.push_back(l[i]);
            else if (columns(l[i]) >= 4) in.push_back(strip(l[i], 4)), end = i + 1;
            else if (lazy(in.back(), l[i]) && !str(trim(l[i])).starts_with(L"[^")) in.push_back(l[i]), end = i + 1;
            else break;
        }
        i = end;
        b.kids = depth < MAX_DEPTH ? blocks(in, depth + 1) : std::vector<Block>{};
        return true;
    }

    // [name]: address "title"
    bool definition(Slice l) {
        auto s = str(trim(l));
        size_t e = s.find(L"]:");
        if (!s.starts_with(L"[") || s.starts_with(L"[^") || e == s.npos || e < 2) return false;
        // "[a](b) and [c]: d" is text: a name holds no brackets of its own.
        for (size_t i = 1; i < e; i++) {
            if (s[i] == L'\\') i++;
            else if (s[i] == L'[' || s[i] == L']') return false;
        }
        std::wstring name = key(s.substr(1, e - 1));
        if (name.empty()) return false;
        std::wstring rest(s.substr(e + 2));
        size_t p = 0;
        Ref r;
        while (p < rest.size() && iswspace(rest[p])) p++;
        if (p == rest.size() || !destination(rest, p, r.url, r.title) || p != rest.size()) return false;
        refs.emplace(name, r);
        return true;
    }

    // Reads an address and optional title, leaving `p` after trailing space.
    static bool destination(std::wstring_view t, size_t& p, std::wstring& url, std::wstring& title) {
        auto space = [&] {
            size_t q = p;
            while (p < t.size() && iswspace(t[p])) p++;
            return p > q;
        };
        auto escaped = [&](std::wstring& to) {
            size_t e = 0;
            if (t[p] == L'&')
                if (auto s = Scanner::entity(t, p, e); !s.empty()) {
                    to += s;
                    p = e;
                    return;
                }
            if (t[p] == L'\\' && p + 1 < t.size() && asciiPunct(t[p + 1])) p++;
            to += t[p++];
        };
        space();
        if (p < t.size() && t[p] == L'<') {
            for (p++; p < t.size() && t[p] != L'>' && t[p] != L'\n';) escaped(url);
            if (p >= t.size() || t[p] != L'>') return false;
            p++;
        } else {
            for (int deep = 0; p < t.size() && !iswspace(t[p]);) {
                if (t[p] == L'(') deep++;
                if (t[p] == L')' && deep-- == 0) break;
                escaped(url);
            }
        }
        if (space() && p < t.size() && (t[p] == L'"' || t[p] == L'\'' || t[p] == L'(')) {
            wchar_t q = t[p] == L'(' ? L')' : t[p];
            for (p++; p < t.size() && t[p] != q;) escaped(title);
            if (p >= t.size()) return false;
            p++;
            space();
        }
        return true;
    }

    // ---- Inline text ------------------------------------------------------

    struct Buffer {
        std::wstring t;
        std::vector<size_t> at;  // source offset of each character, plus the end
    };
    Buffer gather(const std::vector<Slice>& lines, bool cell) const {
        Buffer o;
        for (size_t k = 0; k < lines.size(); k++) {
            Slice s = lines[k];
            while (s.a < s.b && blankChar(src[s.a])) s.a++;
            if (k + 1 == lines.size())
                while (s.b > s.a && blankChar(src[s.b - 1])) s.b--;
            for (size_t i = s.a; i < s.b; i++) {
                if (cell && src[i] == L'\\' && i + 1 < s.b && src[i + 1] == L'|') continue;
                o.t += src[i];
                o.at.push_back(i);
            }
            if (k + 1 < lines.size()) o.t += L'\n', o.at.push_back(s.b);
            else o.at.push_back(s.b);
        }
        if (o.at.empty()) o.at.push_back(0);
        return o;
    }

    struct Node {
        Inline in;
        int depth = 0;
        wchar_t delim = 0;  // delimiter run still to be matched
        size_t pos = 0, n = 0, whole = 0;
        bool open = false, close = false;
        bool bracket = false, image = false, active = true;
    };

    struct Scanner {
        const Parser& p;
        const Buffer& buf;
        std::wstring_view t;
        const std::vector<size_t>& at;
        int nesting;
        bool noTags = false;  // no ">" in the rest of the text

        Node text(size_t a, size_t b, std::wstring s) const {
            Node n;
            n.in.a = n.in.ca = at[a];
            n.in.b = n.in.cb = at[b];
            n.in.text = std::move(s);
            return n;
        }
        Node wrap(IK k, size_t a, size_t ca, size_t cb, size_t b) const {
            Node n;
            n.in.kind = k;
            n.in.a = at[a], n.in.ca = at[ca], n.in.cb = at[cb], n.in.b = at[b];
            return n;
        }
        static void append(std::vector<Node>& out, Node n) {
            // Join neighbouring text.
            if (!out.empty() && n.in.kind == IK::Text && !n.delim && !n.bracket) {
                Node& last = out.back();
                if (last.in.kind == IK::Text && !last.delim && !last.bracket && last.in.b == n.in.a) {
                    last.in.text += n.in.text;
                    last.in.b = last.in.cb = n.in.b;
                    return;
                }
            }
            out.push_back(std::move(n));
        }
        Node plainDelim(const Node& d) const { return text(d.pos, d.pos + d.n, std::wstring(d.n, d.delim)); }

        // Matches emphasis in nodes[from..] and returns the finished elements.
        std::vector<Inline> resolve(std::vector<Node>& nodes, size_t from, int& depth) const {
            std::vector<Node> st;
            std::map<wchar_t, int> openers;
            for (size_t k = from; k < nodes.size(); k++) {
                Node d = std::move(nodes[k]);
                if (!d.delim) {
                    append(st, std::move(d));
                    continue;
                }
                while (d.close && d.n && openers[d.delim] > 0) {
                    size_t j = st.size();
                    bool found = false;
                    while (j-- > 0) {
                        Node& o = st[j];
                        if (o.delim != d.delim) continue;
                        bool strong = d.delim == L'*' || d.delim == L'_';
                        if (strong && (o.close || d.open) && (o.whole + d.whole) % 3 == 0 && (o.whole % 3 || d.whole % 3)) continue;
                        found = true;
                        break;
                    }
                    if (!found) break;
                    size_t use = st[j].n >= 2 && d.n >= 2 ? 2 : 1;
                    IK kind = d.delim == L'~' ? IK::Strike : d.delim == L'=' ? IK::Mark : use == 2 ? IK::Strong : IK::Em;
                    size_t openEnd = st[j].pos + st[j].n;
                    Node w = wrap(kind, openEnd - use, openEnd, d.pos, d.pos + use);
                    for (size_t q = j + 1; q < st.size(); q++) w.depth = std::max(w.depth, st[q].depth);
                    if (++w.depth > MAX_DEPTH) break;
                    std::vector<Node> kids;
                    for (size_t q = j + 1; q < st.size(); q++) {
                        if (st[q].delim) openers[st[q].delim]--;
                        append(kids, st[q].delim ? plainDelim(st[q]) : std::move(st[q]));
                    }
                    for (Node& c : kids) w.in.kids.push_back(std::move(c.in));
                    st.resize(j + 1);
                    st[j].n -= use;
                    if (!st[j].n) openers[d.delim]--, st.pop_back();
                    st.push_back(std::move(w));
                    d.pos += use;
                    d.n -= use;
                }
                if (!d.n) continue;
                if (d.open) openers[d.delim]++, st.push_back(std::move(d));
                else append(st, plainDelim(d));
            }
            std::vector<Node> flat;
            for (Node& s : st) {
                depth = std::max(depth, s.depth);
                append(flat, s.delim ? plainDelim(s) : std::move(s));
            }
            std::vector<Inline> out;
            for (Node& s : flat) out.push_back(std::move(s.in));
            pairTags(out);
            return out;
        }

        // <u>, <mark>, <sup> and <sub> become styled elements.
        static void pairTags(std::vector<Inline>& v) {
            static const std::pair<const wchar_t*, IK> names[] = {{L"u", IK::Under}, {L"mark", IK::Mark}, {L"sup", IK::Sup}, {L"sub", IK::Sub}};
            std::map<IK, std::vector<size_t>> open;
            for (size_t i = 0; i < v.size(); i++) {
                if (v[i].kind != IK::Html) continue;
                for (auto& [n, k] : names) {
                    if (v[i].text == L"<" + std::wstring(n) + L">") open[k].push_back(i);
                    else if (v[i].text == L"</" + std::wstring(n) + L">" && !open[k].empty()) {
                        size_t j = open[k].back();
                        Inline w;
                        w.kind = k;
                        w.a = v[j].a, w.ca = v[j].b, w.cb = v[i].a, w.b = v[i].b;
                        w.kids.assign(std::make_move_iterator(v.begin() + j + 1), std::make_move_iterator(v.begin() + i));
                        v.erase(v.begin() + j + 1, v.begin() + i + 1);
                        v[j] = std::move(w);
                        for (auto& [_, s] : open) std::erase_if(s, [&](size_t x) { return x >= j; });
                        i = j;
                    }
                }
            }
        }

        static std::wstring entity(std::wstring_view t, size_t i, size_t& end) {
            size_t e = t.substr(0, i + 11).find(L';', i);
            if (e == t.npos || e == i + 1) return {};
            std::wstring n(t.substr(i + 1, e - i - 1));
            end = e + 1;
            if (n[0] == L'#' && n.size() > 1) {
                bool hex = n[1] == L'x' || n[1] == L'X';
                wchar_t* stop;
                unsigned long c = wcstoul(n.c_str() + (hex ? 2 : 1), &stop, hex ? 16 : 10);
                if (*stop || stop == n.c_str() + (hex ? 2 : 1)) return {};
                if (c < 32 || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000)) c = 0xFFFD;
                if (c < 0x10000) return std::wstring(1, (wchar_t)c);
                c -= 0x10000;
                return {wchar_t(0xD800 + (c >> 10)), wchar_t(0xDC00 + (c & 0x3FF))};
            }
            static const std::map<std::wstring, int> named{{L"amp", L'&'}, {L"lt", L'<'}, {L"gt", L'>'}, {L"quot", L'"'}, {L"apos", L'\''}, {L"nbsp", 0xA0},
                {L"copy", 0xA9}, {L"reg", 0xAE}, {L"trade", 0x2122}, {L"deg", 0xB0}, {L"plusmn", 0xB1}, {L"micro", 0xB5}, {L"middot", 0xB7}, {L"times", 0xD7},
                {L"divide", 0xF7}, {L"ndash", 0x2013}, {L"mdash", 0x2014}, {L"hellip", 0x2026}, {L"bull", 0x2022}, {L"euro", 0x20AC}, {L"larr", 0x2190},
                {L"rarr", 0x2192}, {L"le", 0x2264}, {L"ge", 0x2265}, {L"ne", 0x2260}};
            auto it = named.find(n);
            return it == named.end() ? std::wstring() : std::wstring(1, (wchar_t)it->second);
        }

        std::vector<Inline> run(size_t i, const size_t end, int& depth) {
            std::vector<Node> nodes;
            std::vector<size_t> brackets;
            std::set<size_t> noTicks;  // backtick runs known to have no partner
            size_t from = i;
            auto flush = [&](size_t upto) {
                if (upto > from) append(nodes, text(from, upto, std::wstring(t.substr(from, upto - from))));
            };
            auto put = [&](Node n, size_t start, size_t next) {
                flush(start);
                append(nodes, std::move(n));
                from = i = next;
            };
            while (i < end) {
                wchar_t c = t[i];
                if (c == L'\\' && i + 1 < end) {
                    if (t[i + 1] == L'\n') {
                        put(wrap(IK::Hard, i, i, i, i + 2), i, i + 2);
                        continue;
                    }
                    if (asciiPunct(t[i + 1])) {
                        // Shown as written: the marker stays in the editor.
                        put(text(i, i + 2, std::wstring(1, t[i + 1])), i, i + 2);
                        continue;
                    }
                } else if (c == L'\n') {
                    size_t s = i;
                    while (s > from && t[s - 1] == L' ') s--;
                    put(wrap(i - s >= 2 ? IK::Hard : IK::Soft, s, s, s, i + 1), s, i + 1);
                    continue;
                } else if (c == L'`') {
                    size_t n = std::min(t.find_first_not_of(L'`', i), end) - i;
                    size_t e = noTicks.contains(n) ? end : i + n;
                    while (e < end) {
                        e = std::min(t.find(L'`', e), end);
                        size_t m = std::min(t.find_first_not_of(L'`', e), end) - e;
                        if (e < end && m == n) break;
                        e += m;
                    }
                    if (e >= end) {
                        noTicks.insert(n);
                        i += n;
                        continue;
                    }
                    Node w = wrap(IK::Code, i, i + n, e, e + n);
                    std::wstring s(t.substr(i + n, e - i - n));
                    std::replace(s.begin(), s.end(), L'\n', L' ');
                    if (s.size() > 2 && s.front() == L' ' && s.back() == L' ' && s.find_first_not_of(L' ') != s.npos) s = s.substr(1, s.size() - 2);
                    w.in.text = s;
                    put(std::move(w), i, e + n);
                    continue;
                } else if (c == L'$' && i + 1 < end) {
                    size_t n = t[i + 1] == L'$' ? 2 : 1;
                    size_t e = i + n < end && !iswspace(t[i + n]) ? t.find(n == 2 ? L"$$" : L"$", i + n) : t.npos;
                    if (e != t.npos && e + n <= end && e > i + n && !iswspace(t[e - 1]) && (n == 2 || e + 1 >= end || !iswdigit(t[e + 1]))) {
                        Node w = wrap(IK::Math, i, i + n, e, e + n);
                        w.in.text = t.substr(i + n, e - i - n);
                        put(std::move(w), i, e + n);
                        continue;
                    }
                    i += n;
                    continue;
                } else if (c == L'&') {
                    size_t e = 0;
                    if (auto s = entity(t.substr(0, end), i, e); !s.empty()) {
                        put(text(i, e, s), i, e);
                        continue;
                    }
                } else if (c == L'<') {
                    if (angle(i, end, put)) continue;
                } else if (c == L'[' || (c == L'!' && i + 1 < end && t[i + 1] == L'[')) {
                    if (c == L'[' && i + 2 < end && t[i + 1] == L'^') {
                        size_t e = t.find(L']', i);
                        if (e != t.npos && e < end && p.notes.contains(lower(t.substr(i + 2, e - i - 2)))) {
                            Node w = wrap(IK::FootRef, i, i, e + 1, e + 1);
                            w.in.text = t.substr(i + 2, e - i - 2);
                            put(std::move(w), i, e + 1);
                            continue;
                        }
                    }
                    size_t n = c == L'!' ? 2 : 1;
                    Node b = text(i, i + n, std::wstring(t.substr(i, n)));
                    b.bracket = true;
                    b.image = n == 2;
                    b.pos = i;
                    put(std::move(b), i, i + n);
                    brackets.push_back(nodes.size() - 1);
                    continue;
                } else if (c == L']' && !brackets.empty()) {
                    flush(i);
                    from = i;
                    size_t k = brackets.back();
                    brackets.pop_back();
                    size_t open = nodes[k].pos, inner = open + (nodes[k].image ? 2 : 1), e = i + 1;
                    Ref r;
                    bool ok = nodes[k].active && tail(inner, i, end, e, r);
                    nodes[k].bracket = false;
                    if (ok) {
                        Node w = wrap(nodes[k].image ? IK::Image : IK::Link, open, inner, i, e);
                        w.in.url = r.url;
                        w.in.title = r.title;
                        w.in.kids = resolve(nodes, k + 1, w.depth);
                        if (++w.depth <= MAX_DEPTH) {
                            if (w.in.kind == IK::Link) {
                                // Links do not nest.
                                std::vector<Inline> flat;
                                for (auto& x : w.in.kids) {
                                    if (x.kind != IK::Link) flat.push_back(std::move(x));
                                    else flat.insert(flat.end(), std::make_move_iterator(x.kids.begin()), std::make_move_iterator(x.kids.end()));
                                }
                                w.in.kids = std::move(flat);
                                for (size_t q : brackets)
                                    if (!nodes[q].image) nodes[q].active = false;
                            }
                        } else {
                            w = text(open, e, std::wstring(t.substr(open, e - open)));
                        }
                        nodes.resize(k);
                        nodes.push_back(std::move(w));
                        from = i = e;
                        continue;
                    }
                } else if (c == L'^' || (c == L'~' && (i + 1 >= end || t[i + 1] != L'~'))) {
                    // No spaces inside, so that "x^2 + y^2" stays as it is.
                    size_t e = i + 1;
                    while (e < end && t[e] != c && !iswspace(t[e])) e++;
                    if (e < end && t[e] == c && e > i + 1 && nesting < MAX_DEPTH) {
                        Node w = wrap(c == L'^' ? IK::Sup : IK::Sub, i, i + 1, e, e + 1);
                        Scanner s{p, buf, t, at, nesting + 1};
                        w.in.kids = s.run(i + 1, e, w.depth);
                        w.depth++;
                        put(std::move(w), i, e + 1);
                        continue;
                    }
                } else if (c == L'*' || c == L'_' || c == L'~' || c == L'=') {
                    size_t n = std::min(t.find_first_not_of(c, i), end) - i;
                    if ((c == L'~' || c == L'=') && n != 2) {
                        i += n;
                        continue;
                    }
                    wchar_t before = i ? t[i - 1] : L' ', after = i + n < t.size() ? t[i + n] : L' ';
                    bool bs = iswspace(before), as = iswspace(after), bp = isPunct(before), ap = isPunct(after);
                    bool left = !as && (!ap || bs || bp), right = !bs && (!bp || as || ap);
                    Node d = text(i, i + n, L"");
                    d.delim = c;
                    d.pos = i;
                    d.n = d.whole = n;
                    d.open = c == L'_' ? left && (!right || bp) : left;
                    d.close = c == L'_' ? right && (!left || ap) : right;
                    put(std::move(d), i, i + n);
                    continue;
                } else if ((c == L'h' || c == L'w') && (i == 0 || !iswalnum(t[i - 1]))) {
                    auto r = t.substr(i, end - i);
                    size_t skip = r.starts_with(L"http://") ? 7 : r.starts_with(L"https://") ? 8 : r.starts_with(L"www.") ? 4 : 0;
                    size_t e = i + skip;
                    if (skip && e < end && iswalnum(t[e])) {
                        int deep = 0;
                        for (; e < end && !iswspace(t[e]) && t[e] != L'<' && t[e] != L'`' && !(t[e] == L']' && !brackets.empty()); e++) {
                            if (t[e] == L'(') deep++;
                            if (t[e] == L')' && --deep < 0) break;
                        }
                        while (std::wstring_view(L"?!.,:;*_~'\"").find(t[e - 1]) != std::wstring_view::npos) e--;
                        Node w = wrap(IK::Link, i, i, e, e);
                        std::wstring s(t.substr(i, e - i));
                        w.in.url = skip == 4 ? L"http://" + s : s;
                        w.in.kids.push_back(text(i, e, s).in);
                        put(std::move(w), i, e);
                        continue;
                    }
                }
                i++;
            }
            flush(end);
            return resolve(nodes, 0, depth);
        }

        template <class Put>
        bool angle(size_t i, size_t end, Put& put) {
            size_t e = noTags ? t.npos : t.find(L'>', i);
            if (noTags || e == t.npos) return noTags = true, false;
            if (e < end) {
                std::wstring s(t.substr(i + 1, e - i - 1));
                bool gap = s.find_first_of(L" \n<") != s.npos;
                size_t colon = s.find(L':'), mail = s.find(L'@');
                bool scheme = colon != s.npos && colon > 1 && colon < 32 && std::all_of(s.begin(), s.begin() + colon, [](wchar_t c) { return c < 128 && (iswalnum(c) || c == L'+' || c == L'-' || c == L'.'); });
                bool address = !scheme && mail != s.npos && mail > 0 && s.find(L'.', mail) != s.npos && s.find_first_of(L"/\"'=") == s.npos;
                if (!gap && (scheme || address)) {
                    Node w = wrap(IK::Link, i, i + 1, e, e + 1);
                    w.in.url = address ? L"mailto:" + s : s;
                    w.in.kids.push_back(text(i + 1, e, s).in);
                    put(std::move(w), i, e + 1);
                    return true;
                }
            }
            size_t stop = t.substr(i, 4) == L"<!--" ? t.find(L"-->", i + 4) : t.npos;
            stop = stop != t.npos ? stop + 3 : tagEnd(t.substr(0, end), i);
            if (!stop || stop > end) return false;
            Node w = wrap(IK::Html, i, i, stop, stop);
            w.in.text = t.substr(i, stop - i);
            put(std::move(w), i, stop);
            return true;
        }

        // What follows "[...]": an address, a reference, or a defined name.
        bool tail(size_t inner, size_t close, size_t end, size_t& e, Ref& r) const {
            if (e < end && t[e] == L'(') {
                size_t q = e + 1;
                auto s = t.substr(0, end);
                if (destination(s, q, r.url, r.title) && q < end && t[q] == L')') return e = q + 1, true;
                r = {};
            }
            std::wstring name(t.substr(inner, close - inner));
            size_t after = e;
            if (e < end && t[e] == L'[') {
                size_t z = t.find(L']', e);
                if (z != t.npos && z < end) {
                    if (z > e + 1) name = t.substr(e + 1, z - e - 1);
                    after = z + 1;
                }
            }
            auto it = p.refs.find(key(name));
            if (it == p.refs.end()) return false;
            r = it->second;
            e = after;
            return true;
        }
    };

    std::vector<Inline> inlines(const std::vector<Slice>& s, bool cell) const {
        Buffer b = gather(s, cell);
        Scanner sc{*this, b, b.t, b.at, 0};
        int depth = 0;
        return sc.run(0, b.t.size(), depth);
    }
    void fill(std::vector<Block>& v) const {
        for (Block& b : v) {
            if (b.kind == BK::Para || b.kind == BK::Heading) b.inl = inlines(b.text, false);
            for (auto& row : b.cellText) {
                b.cells.emplace_back();
                for (Slice c : row) b.cells.back().push_back(inlines({c}, true));
            }
            fill(b.kids);
        }
    }
};

}  // namespace

std::vector<Piece> pieces(std::wstring_view src, size_t a, size_t b, std::wstring_view text, bool code) {
    if (text.size() == b - a) return {{text.size(), a, b - a}};
    std::vector<Piece> out;
    size_t p = a;
    for (size_t i = 0; i < text.size();) {
        Piece x{1, p, 1};
        size_t e = 0;
        std::wstring s;
        if (!code && p < b && src[p] == L'&') s = Parser::Scanner::entity(src.substr(0, b), p, e);
        if (!s.empty() && text.substr(i, s.size()) == s) x = {s.size(), p, e - p};
        else if (!code && p + 1 < b && src[p] == L'\\' && src[p + 1] == text[i] && asciiPunct(text[i])) x.slen = 2;
        else {
            // Left out of code: a padding space, or the "\" of "\|" in a table.
            while (p < b && src[p] != text[i] && !(src[p] == L'\n' && text[i] == L' ')) p++;
            x.src = p;
            if (p >= b) x.slen = 0;
        }
        i += x.vlen;
        p = x.src + x.slen;
        if (!out.empty() && x.vlen == x.slen && out.back().vlen == out.back().slen && out.back().src + out.back().slen == x.src) out.back().vlen += x.vlen, out.back().slen += x.slen;
        else out.push_back(x);
    }
    return out;
}

Doc parse(std::wstring_view src) {
    Doc d;
    d.src = src;
    Parser p;
    p.src = d.src;
    std::vector<Slice> lines;
    for (size_t a = 0; a <= src.size();) {
        size_t e = std::min(src.find(L'\n', a), src.size());
        lines.push_back({a, e});
        a = e + 1;
    }
    Block front;
    size_t skip = 0;
    if (p.str(lines[0]) == L"---") {
        for (size_t i = 1; i < lines.size(); i++) {
            auto t = p.str(lines[i]);
            if (i == 1 && p.blank(lines[i])) break;
            if (t != L"---" && t != L"...") continue;
            front.kind = BK::Front;
            front.b = lines[i].b;
            front.text.assign(lines.begin() + 1, lines.begin() + i);
            skip = i + 1;
            break;
        }
    }
    lines.erase(lines.begin(), lines.begin() + skip);
    d.blocks = p.blocks(lines, 0);
    p.fill(d.blocks);
    if (skip) d.blocks.insert(d.blocks.begin(), std::move(front));
    return d;
}

}  // namespace md
