#include "edit.h"

#include <algorithm>
#include <cwctype>
#include <vector>

#include "text.h"

namespace edit {
using View = std::wstring_view;

std::wstring apply(View doc, const Change& c) {
    std::wstring o(doc.substr(0, c.a));
    o += c.text;
    o += doc.substr(c.b);
    return o;
}

static size_t lineStart(View d, size_t p) {
    size_t n = p ? d.rfind(L'\n', p - 1) : d.npos;
    return n == d.npos ? 0 : n + 1;
}
static size_t lineEnd(View d, size_t p) { return std::min(d.find(L'\n', p), d.size()); }

Sel lineRange(View d, Sel s) {
    // A selection that ends at a line start does not include that line.
    size_t b = s.b > s.a && d[s.b - 1] == L'\n' ? s.b - 1 : s.b;
    return {lineStart(d, s.a), lineEnd(d, std::max(b, s.a))};
}

static std::vector<std::wstring> split(View s) {
    std::vector<std::wstring> out;
    for (size_t a = 0; a <= s.size();) {
        size_t e = lineEnd(s, a);
        out.emplace_back(s.substr(a, e - a));
        a = e + 1;
    }
    return out;
}

// A lone caret keeps its distance from the end of the block; a selection
// covers the new block.
static Change replaceLines(View d, Sel s, const std::vector<std::wstring>& lines) {
    Sel r = lineRange(d, s);
    std::wstring t;
    for (size_t i = 0; i < lines.size(); i++) t += (i ? L"\n" : L"") + lines[i];
    Sel after{r.a, r.a + t.size()};
    if (s.a == s.b) {
        size_t back = std::min(r.b - s.a, t.size());
        after.a = after.b = r.a + t.size() - back;
    }
    return {r.a, r.b, t, after};
}
static std::vector<std::wstring> selected(View d, Sel s) {
    Sel r = lineRange(d, s);
    return split(d.substr(r.a, r.b - r.a));
}

Change toggleWrap(View d, Sel s, View open, View close) {
    auto word = [&](size_t p) { return p < d.size() && (iswalnum(d[p]) || d[p] == L'_' || (d[p] >= 0xD800 && d[p] < 0xE000)); };
    size_t a = s.a, b = s.b;
    if (a == b) {
        while (a && word(a - 1)) a--;
        while (word(b)) b++;
    }
    // Spaces stay outside the marks, or Markdown ignores them.
    while (a < b && iswspace(d[a])) a++;
    while (b > a && iswspace(d[b - 1])) b--;
    View inner = d.substr(a, b - a), left = d.substr(0, a), right = d.substr(b);
    std::wstring twice = std::wstring(open) + std::wstring(open), thrice = twice + std::wstring(open);
    // "*" must not be mistaken for half of "**".
    bool single = open == L"*" || open == L"~";
    bool outside = left.ends_with(open) && right.starts_with(close) && !(single && left.ends_with(twice) && !left.ends_with(thrice));
    bool inside = inner.size() >= open.size() + close.size() && inner.starts_with(open) && inner.ends_with(close) &&
                  !(single && inner.starts_with(twice) && !inner.starts_with(thrice));
    if (outside) return {a - open.size(), b + close.size(), std::wstring(inner), {a - open.size(), b - open.size()}};
    if (inside) {
        std::wstring t(inner.substr(open.size(), inner.size() - open.size() - close.size()));
        return {a, b, t, {a, a + t.size()}};
    }
    return {a, b, std::wstring(open) + std::wstring(inner) + std::wstring(close), {a + open.size(), b + open.size()}};
}

Change setHeading(View d, Sel s, int level) {
    auto lines = selected(d, s);
    for (auto& l : lines) {
        size_t n = std::min(l.find_first_not_of(L'#'), l.size());
        if (n && n <= 6 && (n == l.size() || l[n] == L' ')) l.erase(0, std::min(n + 1, l.size()));
        if (level && (!l.empty() || lines.size() == 1)) l = std::wstring(level, L'#') + L" " + l;
    }
    return replaceLines(d, s, lines);
}

struct Parts {
    size_t indent = 0;   // characters of white space
    Prefix kind = Prefix::None;
    size_t marker = 0;   // length of the marker, with its space
    size_t content = 0;  // where the text starts
    size_t width = 0;    // how far a nested item is indented
};
static Parts parts(View l) {
    Parts p;
    p.indent = std::min(l.find_first_not_of(L" \t"), l.size());
    View r = l.substr(p.indent);
    p.content = p.indent;
    auto set = [&](Prefix k, size_t n, size_t w) { p.kind = k, p.marker = n, p.content = p.indent + n, p.width = w; };
    if (r.starts_with(L">")) set(Prefix::Quote, r.starts_with(L"> ") ? 2 : 1, 2);
    else if (r.size() > 1 && (r[0] == L'-' || r[0] == L'*' || r[0] == L'+') && r[1] == L' ') {
        bool task = r.size() > 5 && r[2] == L'[' && r[4] == L']' && r[5] == L' ' && (r[3] == L' ' || (r[3] | 32) == L'x');
        set(task ? Prefix::Task : Prefix::Bullet, task ? 6 : 2, 2);
    } else {
        size_t n = 0;
        while (n < r.size() && n < 9 && r[n] >= L'0' && r[n] <= L'9') n++;
        if (n && n + 1 < r.size() && (r[n] == L'.' || r[n] == L')') && r[n + 1] == L' ') set(Prefix::Ordered, n + 2, n + 2);
    }
    return p;
}

Change toggleList(View d, Sel s, Prefix kind) {
    auto lines = selected(d, s);
    bool all = true, any = false;
    for (auto& l : lines)
        if (!l.empty()) any = true, all = all && parts(l).kind == kind;
    size_t n = 0;
    for (auto& l : lines) {
        if (l.empty() && lines.size() > 1 && kind != Prefix::Quote) continue;
        Parts p = parts(l);
        if (any && all) {
            l = l.substr(0, p.indent) + l.substr(std::min(p.content, l.size()));
            continue;
        }
        if (kind == Prefix::Quote) {
            l = l.empty() && lines.size() > 1 ? L">" : L"> " + l;
            continue;
        }
        // A quote mark is kept; another kind of list marker is replaced.
        size_t from = p.kind == Prefix::Quote ? p.indent : p.content;
        std::wstring m = kind == Prefix::Bullet ? L"- " : kind == Prefix::Task ? L"- [ ] " : std::to_wstring(++n) + L". ";
        l = l.substr(0, p.indent) + m + l.substr(from);
    }
    return replaceLines(d, s, lines);
}

bool inList(View d, Sel s) {
    size_t a = lineStart(d, s.a);
    auto k = parts(d.substr(a, lineEnd(d, a) - a)).kind;
    return k != Prefix::None && k != Prefix::Quote;
}

Change indent(View d, Sel s, bool out) {
    auto lines = selected(d, s);
    Parts own = parts(lines[0]);
    size_t step = 4;
    std::optional<size_t> number;
    if (own.kind != Prefix::None && own.kind != Prefix::Quote) {
        // A nested item lines up with the text of the item above it.
        step = out ? std::min<size_t>(own.indent, own.width) : own.width;
        auto above = split(d.substr(0, lineRange(d, s).a));
        size_t target = 0;
        bool found = false;
        for (size_t i = above.size(); i-- > 0 && !found;) {
            Parts p = parts(above[i]);
            if (p.kind == Prefix::None && !above[i].empty() && !p.indent) break;
            if (p.kind == Prefix::None || p.kind == Prefix::Quote) continue;
            if (out ? p.indent < own.indent : p.indent <= own.indent) {
                // An item can already be deeper than the one above asks for.
                step = out ? own.indent - p.indent : std::max(p.indent + p.width, own.indent) - own.indent;
                found = true;
            }
        }
        target = out ? own.indent - std::min(step, own.indent) : own.indent + step;
        if (own.kind == Prefix::Ordered) {
            // Carry on the numbering at the new depth.
            number = 1;
            for (size_t i = above.size(); i-- > 0;) {
                Parts p = parts(above[i]);
                if (p.kind == Prefix::None && above[i].empty()) continue;
                if (p.indent < target) break;
                if (p.indent == target && p.kind != Prefix::None) {
                    if (p.kind == Prefix::Ordered) number = wcstoul(above[i].c_str() + p.indent, nullptr, 10) + 1;
                    break;
                }
            }
        }
    }
    for (auto& l : lines) {
        if (l.empty() && lines.size() > 1) continue;
        Parts p = parts(l);
        if (number && p.kind == Prefix::Ordered && p.indent == own.indent) {
            size_t e = l.find_first_not_of(L"0123456789", p.indent);
            l.replace(p.indent, e - p.indent, std::to_wstring((*number)++));
        }
        if (!out) l.insert(0, step, L' ');
        else if (l.starts_with(L"\t")) l.erase(0, 1);
        else l.erase(0, std::min({l.find_first_not_of(L' '), step, l.size()}));
    }
    return replaceLines(d, s, lines);
}

std::optional<Change> moveLines(View d, Sel s, bool up) {
    Sel r = lineRange(d, s);
    std::wstring block(d.substr(r.a, r.b - r.a));
    if (up) {
        if (!r.a) return {};
        size_t p = lineStart(d, r.a - 1), shift = r.a - p;
        return Change{p, r.b, block + L"\n" + std::wstring(d.substr(p, r.a - 1 - p)), {s.a - shift, s.b - shift}};
    }
    if (r.b == d.size()) return {};
    size_t e = lineEnd(d, r.b + 1), shift = e - r.b;
    return Change{r.a, e, std::wstring(d.substr(r.b + 1, e - r.b - 1)) + L"\n" + block, {s.a + shift, s.b + shift}};
}

Change insertBlock(View d, Sel s, View block, size_t caret) {
    Sel r = lineRange(d, {s.b, s.b});
    bool empty = d.substr(r.a, r.b - r.a).find_first_not_of(L" \t") == View::npos;
    size_t a = empty ? r.a : r.b, b = r.b;
    std::wstring lead, tail;
    if (!empty) lead = L"\n\n";
    else if (a && lineStart(d, a - 1) != a - 1) lead = L"\n";
    if (b == d.size()) tail = L"\n";
    else if (b + 1 < d.size() && d[b + 1] != L'\n') tail = L"\n";
    size_t at = a + lead.size() + caret;
    return {a, b, lead + std::wstring(block) + tail, {at, at}};
}

Change codeBlock(View d, Sel s) {
    if (s.a == s.b) return insertBlock(d, s, L"```\n\n```", 4);
    Sel r = lineRange(d, s);
    std::wstring in(d.substr(r.a, r.b - r.a)), fence = L"```";
    while (in.find(fence) != in.npos) fence += L'`';
    return {r.a, r.b, fence + L"\n" + in + L"\n" + fence, {r.a + fence.size(), r.a + fence.size()}};
}

std::optional<Change> enter(View d, Sel s) {
    size_t a = lineStart(d, s.a), e = lineEnd(d, s.a);
    if (s.b > e) return {};
    std::wstring l(d.substr(a, e - a));
    Parts p = parts(l);
    if (p.kind == Prefix::None || s.a < a + p.content) return {};
    // Enter on an empty item ends the list.
    if (l.find_first_not_of(L" \t", p.content) == l.npos) return Change{a, e, L"", {a, a}};
    std::wstring m = l.substr(p.indent, p.marker);
    if (p.kind == Prefix::Task) m[3] = L' ';
    if (p.kind == Prefix::Ordered) {
        size_t n = m.find_first_not_of(L"0123456789");
        m = std::to_wstring(wcstoul(m.c_str(), nullptr, 10) + 1) + m.substr(n);
    }
    std::wstring t = L"\n" + l.substr(0, p.indent) + m;
    return Change{s.a, s.b, t, {s.a + t.size(), s.a + t.size()}};
}

std::optional<Change> toggleTask(View d, size_t p) {
    if (p + 2 >= d.size() || d[p] != L'[' || d[p + 2] != L']') return {};
    return Change{p + 1, p + 2, d[p + 1] == L' ' ? L"x" : L" ", {p + 1, p + 1}};
}

std::wstring newTable(int rows, int cols) {
    std::wstring o = L"|", rule = L"|", row = L"|";
    for (int c = 1; c <= cols; c++) o += L" Column " + std::to_wstring(c) + L" |", rule += L" -------- |", row += L"          |";
    o += L"\n" + rule;
    for (int r = 0; r < rows; r++) o += L"\n" + row;
    return o;
}

struct Finder {
    std::wstring hay, needle;
    bool whole;
    Finder(View d, const Find& f) : hay(f.matchCase ? std::wstring(d) : lower(d)), needle(f.matchCase ? f.what : lower(f.what)), whole(f.wholeWord) {}
    bool ok(size_t p) const {
        auto word = [&](size_t i) { return i < hay.size() && (iswalnum(hay[i]) || hay[i] == L'_'); };
        return !whole || (!(p && word(p - 1)) && !word(p + needle.size()));
    }
    size_t next(size_t p) const {
        while ((p = hay.find(needle, p)) != hay.npos && !ok(p)) p++;
        return p;
    }
    size_t prev(size_t p) const {
        while ((p = hay.rfind(needle, p)) != hay.npos && !ok(p)) {
            if (!p) return hay.npos;
            p--;
        }
        return p;
    }
};

std::optional<Sel> find(View d, const Find& f, Sel from, bool down) {
    if (f.what.empty()) return {};
    Finder x(d, f);
    size_t p;
    if (down) {
        p = x.next(from.b);
        if (p == View::npos) p = x.next(0);  // wrap round
    } else {
        p = from.a ? x.prev(from.a - 1) : View::npos;
        if (p == View::npos) p = x.prev(d.size());
    }
    if (p == View::npos) return {};
    return Sel{p, p + f.what.size()};
}

std::wstring replaceAll(View d, const Find& f, View with, size_t& count) {
    count = 0;
    if (f.what.empty()) return std::wstring(d);
    Finder x(d, f);
    std::wstring o;
    size_t at = 0;
    for (size_t p; (p = x.next(at)) != View::npos; at = p + f.what.size(), count++) {
        o += d.substr(at, p - at);
        o += with;
    }
    o += d.substr(at);
    return o;
}

}  // namespace edit
