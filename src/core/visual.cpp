#include "visual.h"

#include <algorithm>
#include <cwctype>

namespace visual {
using md::BK, md::Block, md::IK, md::Inline, md::Leaf, md::LeafKind, md::Rendered, md::Seg, md::Slice;
using View = std::wstring_view;
using Path = std::vector<const Inline*>;
constexpr size_t npos = View::npos;

// ---- Positions --------------------------------------------------------------

static size_t segAt(const Rendered& r, size_t src) {
    auto it = std::upper_bound(r.map.begin(), r.map.end(), src, [](size_t v, const Seg& s) { return v < s.src; });
    return it == r.map.begin() ? 0 : size_t(it - r.map.begin()) - 1;
}
size_t toView(const Rendered& r, size_t src) {
    if (r.map.empty()) return 0;
    const Seg& s = r.map[segAt(r, src)];
    if (src <= s.src) return s.view;
    return s.view + (s.vlen == s.slen ? std::min(src - s.src, s.vlen) : s.vlen);
}
// The first and last stretches that `view` is in or beside.
static std::pair<const Seg*, const Seg*> around(const Rendered& r, size_t view) {
    auto e = std::upper_bound(r.map.begin(), r.map.end(), view, [](size_t v, const Seg& s) { return v < s.view; });
    const Seg *a = nullptr, *b = nullptr;
    for (auto it = e; it != r.map.begin();) {
        --it;
        if (it->view + it->vlen < view) break;
        a = &*it;
        if (!b) b = a;
    }
    return {a, b};
}
bool onText(const Rendered& r, size_t view) { return around(r, view).first; }
size_t toSource(const Rendered& r, size_t view, bool back) {
    if (r.map.empty()) return 0;
    auto [a, b] = around(r, view);
    if (const Seg* s = back ? a : b) return s->vlen == s->slen ? s->src + (view - s->view) : view == s->view ? s->src : view == s->view + s->vlen ? s->src + s->slen : s->src;
    return toSource(r, snap(r, view, 0), back);
}
size_t snap(const Rendered& r, size_t view, int dir) {
    if (r.map.empty() || onText(r, view)) return view;
    auto e = std::upper_bound(r.map.begin(), r.map.end(), view, [](size_t v, const Seg& s) { return v < s.view; });
    if (e == r.map.end()) dir = -1;
    else if (e == r.map.begin()) dir = 1;
    else if (dir == 0 || dir == -1) {
        // Beside a bullet the text of that paragraph is meant.
        auto gap = View(r.text).substr(std::min(view, r.text.size()), e->view - view);
        if (dir == 0 || gap.find_first_of(L"\n\a") == npos) dir = 1;
    }
    if (dir > 0) return e->view;
    --e;
    return e->view + e->vlen;
}
edit::Sel toSource(const Rendered& r, edit::Sel v, size_t length) {
    if (v.a == v.b) {
        size_t p = std::min(toSource(r, v.a, true), length);
        return {p, p};
    }
    if (r.map.empty() || (v.a <= r.map.front().view && v.b >= r.map.back().view + r.map.back().vlen && r.leaves.size() > 1)) return {0, length};
    size_t a = toSource(r, v.a, false), b;
    if (onText(r, v.b)) b = toSource(r, v.b, true);
    else b = toSource(r, snap(r, v.b, 1), true);
    return {std::min(a, length), std::min(std::max(a, b), length)};
}

// ---- Finding things ---------------------------------------------------------

static bool blankChar(wchar_t c) { return c == L' ' || c == L'\t'; }
static size_t lineStart(View d, size_t p) {
    size_t n = p ? d.rfind(L'\n', p - 1) : npos;
    return n == npos ? 0 : n + 1;
}
static size_t lineEnd(View d, size_t p) { return std::min(d.find(L'\n', p), d.size()); }
static bool empty(View s) { return s.find_first_not_of(L" \t>") == npos; }
static View cut(View d, size_t a, size_t b) { return d.substr(a, b - a); }

static std::vector<const Block*> pathTo(const md::Doc& d, size_t p) {
    std::vector<const Block*> out;
    for (const std::vector<Block>* v = &d.blocks; v;) {
        const std::vector<Block>* next = nullptr;
        for (const Block& b : *v)
            if (b.a <= p && p <= b.b) out.push_back(&b), next = &b.kids;
        v = next;
    }
    return out;
}
static void inlinePath(const std::vector<Inline>& v, size_t p, Path& out) {
    for (const Inline& n : v) {
        if (n.kind == IK::Text || n.kind == IK::Soft || n.kind == IK::Hard || n.kind == IK::Html || n.kind == IK::FootRef || n.kind == IK::Image) continue;
        if (n.ca > p || p > n.cb) continue;
        out.push_back(&n);
        return inlinePath(n.kids, p, out);
    }
}

// Where a source offset is.
struct Place {
    size_t seg = 0, leaf = 0;
    const Leaf* l = nullptr;
    std::vector<const Block*> blocks;
    const std::vector<Inline>* inl = nullptr;

    const Block* block() const { return blocks.empty() ? nullptr : blocks.back(); }
    Path path(size_t p) const {
        Path out;
        if (inl) inlinePath(*inl, p, out);
        return out;
    }
};
static Place placeOf(const Page& g, size_t leaf) {
    Place w;
    w.leaf = leaf;
    w.l = &g.view.leaves[leaf];
    w.blocks = pathTo(g.doc, w.l->a);
    if (auto* b = w.block()) {
        if (w.l->kind == LeafKind::Cell) w.inl = &b->cells[w.l->row][w.l->col];
        else if (w.l->kind == LeafKind::Text) w.inl = &b->inl;
        // A blank at the very end is after its block, not in it.
        if (w.l->kind == LeafKind::Blank && b->kind != BK::Quote) w.blocks.clear();
    }
    return w;
}
static Place at(const Page& g, size_t src) {
    size_t s = segAt(g.view, src);
    Place w = placeOf(g, g.view.map[s].leaf);
    w.seg = s;
    return w;
}
static size_t firstSeg(const Rendered& r, size_t leaf) {
    return std::lower_bound(r.map.begin(), r.map.end(), leaf, [](const Seg& s, size_t l) { return s.leaf < l; }) - r.map.begin();
}
// A leaf the caret cannot go to has no stretch of its own.
static size_t startOf(const Rendered& r, size_t leaf) { return r.map[firstSeg(r, leaf)].src; }
static size_t endOf(const Rendered& r, size_t leaf) {
    const Seg& s = r.map[firstSeg(r, leaf + 1) - 1];
    return s.src + s.slen;
}
static bool vacant(const Rendered& r, size_t leaf) { return firstSeg(r, leaf + 1) - firstSeg(r, leaf) == 1 && !r.map[firstSeg(r, leaf)].vlen; }

static size_t lead(const Block& item) { return item.marker.a - item.a; }
static size_t itemWidth(const md::Doc& d, const Block& i) {
    size_t e = lineEnd(d.src, i.marker.b), gap = 0;
    while (i.marker.b + gap < e && blankChar(d.src[i.marker.b + gap])) gap++;
    if (gap > 4 || !gap || i.marker.b + gap == e) gap = 1;
    return lead(i) + (i.marker.b - i.marker.a) + gap;
}
// What a further line has to start with inside `path`, up to `n` blocks deep.
static std::wstring prefix(const md::Doc& d, const std::vector<const Block*>& path, size_t n = npos) {
    std::wstring o;
    for (size_t i = 0; i < std::min(n, path.size()); i++) {
        const Block& b = *path[i];
        if (b.kind == BK::Quote) o += L"> ";
        if (b.kind == BK::Item) o += std::wstring(itemWidth(d, b), L' ');
        if (b.kind == BK::FootDef) o += L"    ";
    }
    return o;
}
static std::wstring trimmed(std::wstring s) {
    while (!s.empty() && blankChar(s.back())) s.pop_back();
    return s;
}
// Between two paragraphs.
static std::wstring apart(const std::wstring& pre) { return L"\n" + trimmed(pre) + L"\n" + pre; }

static State put(const State& s, size_t a, size_t b, std::wstring_view text, size_t caret) {
    State o{s.text.substr(0, a), {}, {}};
    o.text += text;
    o.text += View(s.text).substr(b);
    o.sel = {a + caret, a + caret};
    return o;
}
static State put(const State& s, size_t a, size_t b, std::wstring_view text) { return put(s, a, b, text, text.size()); }

// A page for text that is not on screen yet.
struct Fresh {
    md::Doc doc;
    Rendered view;
    explicit Fresh(const State& s) : doc(md::parse(s.text)), view(md::rtf(doc, {}, 9000, {}, s.sel.b)) {}
    operator Page() const { return {doc, view}; }
};

// Keeps text that has moved to the start of a paragraph from turning into a
// heading, a list or the like.
static State guard(State s, size_t start) {
    if (start >= s.text.size()) return s;
    size_t p = start;
    while (p < s.text.size() && blankChar(s.text[p])) p++;
    if (p >= s.text.size() || s.text[p] == L'\n') return s;
    // Only looks at the line itself; what is around it has not changed.
    auto alone = md::parse(s.text.substr(p, lineEnd(s.text, p) - p));
    if (alone.blocks.size() == 1 && alone.blocks[0].kind == BK::Para && !md::isToc(alone, alone.blocks[0])) return s;
    size_t q = p;
    while (q < s.text.size() && iswdigit(s.text[q])) q++;
    if (q == s.text.size() || s.text[q] >= 128 || !iswpunct(s.text[q])) return s;
    s.text.insert(q, L"\\");
    if (s.sel.a > q) s.sel.a++;
    if (s.sel.b > q) s.sel.b++;
    return s;
}

// ---- Removing text ----------------------------------------------------------

static std::wstring closing(View d, const Path& p, size_t from) {
    std::wstring o;
    for (size_t i = p.size(); i-- > from;) o += cut(d, p[i]->cb, p[i]->b);
    return o;
}
static std::wstring opening(View d, const Path& p, size_t from) {
    std::wstring o;
    for (size_t i = from; i < p.size(); i++) o += cut(d, p[i]->a, p[i]->ca);
    return o;
}

// Removes a..b, where `A` holds the elements that `a` is in and `B` those of
// `b`. Marks that lose their partner are completed, and empty ones go.
static State remove(const State& s, Path A, Path B, size_t a, size_t b) {
    const View d = s.text;
    size_t k = 0;
    while (k < A.size() && k < B.size() && A[k] == B[k]) k++;
    while (A.size() > k && a <= A.back()->ca) a = std::min(a, A.back()->a), A.pop_back();
    while (B.size() > k && b >= B.back()->cb) b = std::max(b, B.back()->b), B.pop_back();
    if (A.size() == k && B.size() == k)
        while (k && a <= A[k - 1]->ca && b >= A[k - 1]->cb) a = A[k - 1]->a, b = A[k - 1]->b, A.pop_back(), B.pop_back(), k--;
    std::wstring close = closing(d, A, k), open = opening(d, B, k);
    // "**a**" + "**b**" is "**ab**".
    for (size_t j = k; j < A.size() && j < B.size() && A[j]->kind == B[j]->kind && A[j]->kind != IK::Link; j++) {
        std::wstring c(cut(d, A[j]->cb, A[j]->b)), o(cut(d, B[j]->a, B[j]->ca));
        if (cut(d, A[j]->a, A[j]->ca) != o || !close.ends_with(c) || !open.starts_with(o)) break;
        close.erase(close.size() - c.size()), open.erase(0, o.size());
    }
    // Spaces cannot be beside a mark on its inner side.
    std::wstring before, after;
    if (close.empty() && open.empty())
        for (size_t j = k; j-- > 0 && b == A[j]->cb;) close += cut(d, A[j]->cb, A[j]->b), b = A[j]->b;
    const bool shared = A.size() == k && B.size() == k && !close.empty();
    if (!close.empty()) {
        size_t least = A.empty() ? 0 : A.back()->ca;
        while (a > least && blankChar(d[a - 1])) before.insert(0, 1, d[--a]);
    }
    if (close.empty() && open.empty() && k && a == A[k - 1]->ca && b < d.size() && blankChar(d[b])) {
        while (b < d.size() && blankChar(d[b])) after += d[b++];
        for (size_t j = k; j-- > 0 && a == A[j]->ca;) open.insert(0, cut(d, A[j]->a, A[j]->ca)), a = A[j]->a;
    }
    State o = put(s, a, b, close + before + after + open, before.empty() ? 0 : close.size() + before.size());
    if (shared && !before.empty()) o.ink.resume = close;
    return o;
}
static State removeIn(const Place& w, const State& s, size_t a, size_t b) { return remove(s, w.path(a), w.path(b), a, b); }

// Link definitions do not show, so they must not go with what is around them.
static std::wstring definitions(const md::Doc& d, size_t a, size_t b) {
    std::wstring o;
    for (size_t p = lineEnd(d.src, a) + 1; p < b && lineEnd(d.src, p) < b; p = lineEnd(d.src, p) + 1) {
        View l = cut(d.src, p, lineEnd(d.src, p));
        if (l.find_first_not_of(L" \t") == npos) continue;
        if (std::none_of(d.blocks.begin(), d.blocks.end(), [&](const Block& k) { return k.a <= p + l.size() && p <= k.b; })) o += L"\n" + std::wstring(l);
    }
    return o;
}
static State keep(State s, const std::wstring& defs) {
    if (!defs.empty()) s.text += (s.text.ends_with(L"\n") ? L"" : L"\n") + defs + L"\n";
    return s;
}
static State join(const Page& g, const State& s, const Place& A, const Place& B, size_t a, size_t b) {
    State o = keep(remove(s, A.path(a), B.path(b), a, b), definitions(g.doc, a, b));
    return a <= startOf(g.view, A.leaf) && A.block() && A.block()->kind == BK::Para ? guard(o, o.sel.a) : o;
}

// Takes away the empty paragraph at `p` and the line that parts it.
static State removeBlank(const State& s, size_t p) {
    const View d = s.text;
    size_t l = lineStart(d, p), e = lineEnd(d, p);
    if (l && !empty(cut(d, lineStart(d, l - 1), l - 1))) return put(s, l - 1, e, L"");
    if (l > 1) return put(s, lineStart(d, l - 1) - 1 < d.size() ? lineStart(d, l - 1) - 1 : 0, e, L"");
    size_t n = e < d.size() ? lineEnd(d, e + 1) + 1 : e;
    return put(s, l, std::min(n, d.size()), L"");
}

static State removeSel(const Page& g, const State& s) {
    const Rendered& r = g.view;
    auto [a, b] = s.sel;
    if (a == b || r.map.empty()) return s;
    if (a == 0 && b >= g.doc.src.size()) return {L"", {0, 0}, {}};
    size_t i = segAt(r, a), j = segAt(r, b);
    if (a > r.map[i].src + r.map[i].slen && i + 1 < r.map.size()) i++;
    Place A = placeOf(g, r.map[i].leaf), B = placeOf(g, r.map[j].leaf);
    a = std::max(a, r.map[i].src);
    b = std::max(a, std::min(b, r.map[j].src + r.map[j].slen));
    auto flow = [](const Place& w) { return w.l->kind == LeafKind::Text || w.l->kind == LeafKind::Blank; };
    if (A.leaf == B.leaf) {
        State o = removeIn(A, s, a, b);
        return a <= startOf(r, A.leaf) && A.l->kind == LeafKind::Text && A.block() && A.block()->kind == BK::Para ? guard(o, o.sel.a) : o;
    }
    if (flow(A) && flow(B)) {
        // Whole paragraphs, up to the start of another: that one stays as it is.
        if (a == startOf(r, A.leaf) && b == startOf(r, B.leaf) && !vacant(r, B.leaf)) {
            size_t x = lineStart(s.text, a), y = lineStart(s.text, b);
            State o = keep(put(s, x, y, L""), definitions(g.doc, a, b));
            o.sel.a = o.sel.b = x + (b - y);
            return o;
        }
        return join(g, s, A, B, a, b);
    }
    // From one table, code block or text to another: each part is emptied, and
    // blocks that are selected from end to end go.
    State o = s;
    size_t caret = a;
    for (size_t l = B.leaf + 1; l-- > A.leaf;) {
        Place w = placeOf(g, l);
        size_t from = std::max(a, startOf(r, l)), to = std::min(b, endOf(r, l));
        const Block* t = w.blocks.empty() ? nullptr : w.blocks.back();
        if (t && !flow(w)) {
            size_t first = l, last = l;
            while (first && r.leaves[first - 1].kind == w.l->kind && r.leaves[first - 1].a >= t->a) first--;
            while (last + 1 < r.leaves.size() && r.leaves[last + 1].kind == w.l->kind && r.leaves[last + 1].a <= t->b) last++;
            const bool all = a <= startOf(r, first) && b >= endOf(r, last) && (first > A.leaf || last < B.leaf);
            if (all || (w.l->kind == LeafKind::Solid && from <= t->a && to >= t->b)) {
                o = put(o, t->a, t->b, L"");
                caret = std::min(caret, t->a);
                l = first;
                if (!l) break;
                continue;
            }
        }
        if (from < to && w.l->kind != LeafKind::Blank) {
            State q = removeIn(w, o, from, to);
            if (l == A.leaf) caret = q.sel.a;
            o = std::move(q);
        }
    }
    o.sel = {caret, caret};
    o.ink = {};
    return o;
}

// ---- Block marks ------------------------------------------------------------

// Joins the lines of a paragraph, and gives a heading its short form.
static State straighten(const State& s, const Block& b, size_t* start = nullptr) {
    State o = s;
    auto drop = [&](size_t a, size_t e, View with) {
        o.text.replace(a, e - a, with);
        for (size_t* p : {&o.sel.a, &o.sel.b})
            if (*p >= e) *p -= e - a, *p += with.size();
            else if (*p > a) *p = a + with.size();
    };
    if (b.kind == BK::Heading && b.setext) {
        size_t e = b.text.back().b;
        drop(e, b.b, L"");
    } else if (b.kind == BK::Heading && b.text[0].a < b.text[0].b && b.text[0].b < b.b) drop(b.text[0].b, b.b, L"");
    for (size_t i = b.text.size(); i-- > 1;) {
        size_t a = b.text[i - 1].b, e = b.text[i].a;
        while (a > b.text[i - 1].a && blankChar(s.text[a - 1])) a--;
        while (e < b.text[i].b && blankChar(s.text[e])) e++;
        // A line break is kept as one that needs no line of its own.
        const bool hard = b.text[i - 1].b - a >= 2 || (a > b.text[i - 1].a && s.text[a - 1] == L'\\');
        if (hard && s.text[a - 1] == L'\\') a--;
        drop(a, e, hard ? L"<br>" : L" ");
    }
    if (b.kind == BK::Heading && b.setext) {
        std::wstring m = std::wstring(b.level, L'#') + L" ";
        o.text.insert(b.text[0].a, m);
        o.sel.a += m.size(), o.sel.b += m.size();
    }
    if (start) *start = b.text.empty() ? b.a : b.text[0].a;
    return o;
}

// The item whose first text this leaf is.
static const Block* ownItem(const Place& w) {
    for (size_t i = w.blocks.size(); i-- > 0;) {
        if (w.blocks[i]->kind == BK::Item) return w.blocks[i];
        if (i && !w.blocks[i - 1]->kids.empty() && &w.blocks[i - 1]->kids[0] != w.blocks[i]) return nullptr;
        if (i && w.blocks[i]->kind == BK::List) return nullptr;
    }
    return nullptr;
}
static size_t indexOf(const Place& w, const Block* b) { return std::find(w.blocks.begin(), w.blocks.end(), b) - w.blocks.begin(); }

// Turns an item into a paragraph; what it holds moves out with it.
static State unlist(const Page& g, const State& s, const Place& w, const Block& i) {
    const size_t depth = indexOf(w, &i), width = itemWidth(g.doc, i);
    const std::wstring pre = prefix(g.doc, w.blocks, depth);
    State o = s;
    auto drop = [&](size_t a, size_t n) {
        o.text.erase(a, n);
        for (size_t* p : {&o.sel.a, &o.sel.b})
            if (*p > a) *p -= std::min(n, *p - a);
    };
    auto add = [&](size_t a, const std::wstring& t) {
        o.text.insert(a, t);
        for (size_t* p : {&o.sel.a, &o.sel.b})
            if (*p >= a) *p += t.size();
    };
    // A following item would otherwise carry on the paragraph.
    if (i.b < s.text.size() && !empty(cut(s.text, i.b + 1, lineEnd(s.text, i.b + 1))) && i.kids.size() < 2) {
        o.text.insert(i.b, L"\n" + trimmed(pre));
    }
    std::vector<size_t> lines;
    for (size_t p = lineEnd(s.text, i.marker.b) + 1; p < i.b; p = lineEnd(s.text, p) + 1) lines.push_back(p);
    for (size_t k = lines.size(); k-- > 0;) {
        size_t p = std::min(lines[k] + pre.size(), lineEnd(s.text, lines[k])), n = 0;
        while (n < width && p + n < s.text.size() && s.text[p + n] == L' ') n++;
        drop(p, n);
    }
    size_t e = i.task >= 0 ? i.taskMark.b : i.marker.b;
    while (e < lineEnd(s.text, i.marker.b) && blankChar(s.text[e])) e++;
    drop(i.a, e - i.a);
    size_t l = lineStart(o.text, i.a);
    if (l && !empty(cut(o.text, lineStart(o.text, l - 1), l - 1))) add(l, trimmed(pre) + L"\n");
    return o;
}

static State shift(const State& s, const Block& i, bool out) {
    const View d = s.text;
    size_t a = lineStart(d, i.marker.a);
    edit::Change c = edit::indent(d, {a, std::max(i.b, a)}, out);
    State o{edit::apply(d, c), {}, {}};
    // The caret keeps its distance from the end of the first line.
    size_t p = s.sel.b, was = lineEnd(d, a), now = lineEnd(o.text, a);
    p = p <= was ? now - std::min(was - p, now - a) : std::min(p + o.text.size() - d.size(), o.text.size());
    o.sel = {p, p};
    return o;
}
static const Block* outerItem(const Place& w, const Block* i) {
    for (size_t k = indexOf(w, i); k-- > 0;)
        if (w.blocks[k]->kind == BK::Item) return w.blocks[k];
    return nullptr;
}

// Takes one level of ">" off the lines a..b.
static State unquote(const State& s, size_t a, size_t b, size_t skip) {
    State o = s;
    std::vector<size_t> lines;
    for (size_t p = lineStart(s.text, a); p <= b && p <= s.text.size(); p = lineEnd(s.text, p) + 1) lines.push_back(p);
    for (size_t k = lines.size(); k-- > 0;) {
        size_t p = lines[k], e = lineEnd(s.text, p), depth = 0, q = p, last = npos;
        for (; q < e && (blankChar(s.text[q]) || s.text[q] == L'>'); q++)
            if (s.text[q] == L'>' && depth++ == skip) last = q;
        if (last == npos) continue;
        size_t n = last + 1 < e && s.text[last + 1] == L' ' ? 2 : 1;
        o.text.erase(last, n);
        for (size_t* c : {&o.sel.a, &o.sel.b})
            if (*c > last) *c -= std::min(n, *c - last);
    }
    return o;
}

// ---- Typing -----------------------------------------------------------------

static const std::pair<View, View>& marks(IK k) {
    static const std::pair<View, View> none{}, all[] = {{L"**", L"**"}, {L"*", L"*"}, {L"~~", L"~~"}, {L"==", L"=="}, {L"<u>", L"</u>"}, {L"`", L"`"}, {L"<sup>", L"</sup>"}, {L"<sub>", L"</sub>"}};
    switch (k) {
        case IK::Strong: return all[0];
        case IK::Em: return all[1];
        case IK::Strike: return all[2];
        case IK::Mark: return all[3];
        case IK::Under: return all[4];
        case IK::Code: return all[5];
        case IK::Sup: return all[6];
        case IK::Sub: return all[7];
        default: return none;
    }
}

// Puts whole lines into an empty paragraph, apart from what is around it.
static State fillBlank(const Page& g, const State& s, const Place& w, View text, size_t caret) {
    const View d = s.text;
    const std::wstring pre = prefix(g.doc, w.blocks);
    size_t p = w.l->a, l = lineStart(d, p), e = lineEnd(d, p);
    std::wstring a, z;
    if (w.l->hollow) a = L"\n" + pre;
    else if (!empty(cut(d, l, e))) p = e, a = apart(pre);
    else {
        if (l && !empty(cut(d, lineStart(d, l - 1), l - 1)) && !View(d).substr(lineStart(d, l - 1)).starts_with(L"> [!")) a = L"\n" + pre;
        p = e;
        if (a.empty() && p > l && d[p - 1] == L'>') a = L" ";
    }
    size_t n = lineEnd(d, p);
    if (n < d.size() && !empty(cut(d, n + 1, lineEnd(d, n + 1)))) z = L"\n" + trimmed(pre);
    std::wstring body;
    size_t at = a.size() + caret;
    for (size_t i = 0; i < text.size(); i++) {
        body += text[i];
        if (text[i] == L'\n' && !pre.empty()) {
            body += pre;
            if (i < caret) at += pre.size();
        }
    }
    return put(s, p, p, a + body + z, at);
}

static State typeAt(const Page& g, const State& s, std::wstring t) {
    if (g.view.map.empty()) return put(s, s.sel.a, s.sel.a, t);
    size_t p = s.sel.b;
    const View d = s.text;
    Place w = at(g, p);
    const Seg& sg = g.view.map[w.seg];
    const bool space = t.find_first_not_of(L" \t") == npos;
    Ink ink = s.ink;
    std::wstring open, close;
    if (!space)
        for (IK k : ink.add) open += marks(k).first, close.insert(0, marks(k).second);
    switch (w.l->kind) {
        case LeafKind::Blank: {
            if (space) return s;  // it would not show
            std::wstring in = open + t + close;
            State o = fillBlank(g, s, w, in, in.size() - close.size());
            return o;
        }
        case LeafKind::Solid: {
            const Block& b = *w.block();
            const std::wstring pre = prefix(g.doc, w.blocks);
            size_t e = b.b;
            const bool tight = e < d.size() && !empty(cut(d, e + 1, lineEnd(d, e + 1)));
            std::wstring in = apart(pre) + open + t;
            return put(s, e, e, in + close + (tight ? L"\n" + trimmed(pre) : L""), in.size());
        }
        case LeafKind::Code:
            if (w.l->hollow) t = L"\n" + prefix(g.doc, w.blocks) + t;
            return put(s, p, p, t);
        case LeafKind::Cell: {
            std::wstring u;
            for (wchar_t c : t) {
                if (c == L'|') u += L'\\';
                u += c;
            }
            t = u;
            if (w.l->missing) {
                size_t e = lineEnd(d, p), z = e;
                while (z && blankChar(d[z - 1])) z--;
                std::wstring in = d[z - 1] == L'|' ? L"" : L" |";
                for (int i = 1; i < w.l->missing; i++) in += L"  |";
                in += L" " + open + t;
                return put(s, z, e, in + close + L" |", in.size());
            }
            break;
        }
        case LeafKind::Text: break;
    }
    // A caret put after a link is not in it.
    Path path = w.path(p);
    while (!path.empty() && path.back()->kind == IK::Link && p == path.back()->cb && path.back()->b > p) p = path.back()->b, path.pop_back();
    if (space) {
        const bool start = p <= startOf(g.view, w.leaf) && !(p && !iswspace(d[p - 1]) && sg.vlen == 0);
        if (start) return s;  // Markdown drops it
        if (!path.empty() && p == path.back()->cb) {
            // The space goes after the marks; the next letter brings them back.
            std::wstring tail;
            size_t e = p;
            for (size_t j = path.size(); j-- > 0 && path[j]->cb == e;) tail += cut(d, path[j]->cb, path[j]->b), e = path[j]->b;
            if (e > p) {
                State o = put(s, e, e, t);
                o.ink = {ink.add, tail};
                return o;
            }
        }
        State o = put(s, p, p, t);
        o.ink = ink;
        return o;
    }
    if (!ink.resume.empty()) {
        size_t q = p;
        while (q && blankChar(d[q - 1])) q--;
        const size_t n = ink.resume.size();
        if (q >= n && cut(d, q - n, q) == ink.resume) {
            std::wstring in = std::wstring(cut(d, q, p)) + open + t;
            return put(s, q - n, p, in + close + ink.resume, in.size());
        }
    }
    return put(s, p, p, open + t + close, open.size() + t.size());
}

State type(const Page& g, const State& given, std::wstring_view chars) {
    const std::wstring t(chars);
    if (given.sel.a != given.sel.b) {
        State s = removeSel(g, given);
        if (s.ink.empty()) s.ink = given.ink;
        Fresh f(s);
        if (s.ink.empty() && !g.view.map.empty()) {
            // Typing over a bold word is bold, also when nothing of it is left.
            Place w = at(g, given.sel.a), n = at(f, s.sel.b);
            Path was = w.path(given.sel.a), end = w.path(given.sel.b), now = n.path(s.sel.b);
            for (size_t i = 0; i < was.size() && i < end.size() && was[i] == end[i]; i++)
                if (!marks(was[i]->kind).first.empty() && std::none_of(now.begin(), now.end(), [&](const Inline* x) { return x->kind == was[i]->kind; })) s.ink.add.push_back(was[i]->kind);
        }
        return typeAt(f, s, t);
    }
    State o = typeAt(g, given, t);
    // A code fence would swallow the rest of the document until it is closed.
    if (t == L"`") {
        size_t l = lineStart(o.text, o.sel.b), e = lineEnd(o.text, o.sel.b);
        Place w = at(g, given.sel.b);
        const std::wstring pre = prefix(g.doc, w.blocks);
        View line = cut(o.text, l, e);
        if ((w.l->kind == LeafKind::Text || w.l->kind == LeafKind::Blank) && o.sel.b == e && line.ends_with(L"```") && line.size() >= 3 &&
            (line.size() == 3 || line.substr(0, line.size() - 3).find_first_not_of(L" \t>-*+.0123456789") == npos) && (line.size() < 4 || line[line.size() - 4] != L'`')) {
            std::wstring in = L"\n" + pre;
            return put(o, e, e, in + in + L"```", in.size());
        }
    }
    return o;
}

State paste(const Page& g, const State& given, std::wstring t) {
    if (given.sel.a != given.sel.b) {
        State s = removeSel(g, given);
        return paste(Fresh(s), s, std::move(t));
    }
    if (t.empty()) return given;
    Place w = at(g, given.sel.b);
    const std::wstring pre = prefix(g.doc, w.blocks);
    auto indented = [&] {
        std::wstring o;
        for (wchar_t c : t) {
            o += c;
            if (c == L'\n') o += pre;
        }
        return o;
    };
    if (w.l->kind == LeafKind::Cell) {
        while (t.ends_with(L"\n")) t.pop_back();
        for (size_t p = 0; (p = t.find(L'\n', p)) != t.npos; p += 4) t.replace(p, 1, L"<br>");
        return t.empty() ? given : typeAt(g, given, t);
    }
    if (w.l->kind == LeafKind::Code) {
        if (w.block() && w.block()->kind == BK::Code && !w.block()->fenced) {
            std::wstring o;
            for (wchar_t c : t) {
                o += c;
                if (c == L'\n') o += L"    ";
            }
            t = o;
        }
        t = indented();
        return typeAt(g, given, t);
    }
    if (t.find(L'\n') == t.npos) return typeAt(g, given, t);
    while (t.ends_with(L"\n")) t.pop_back();
    while (t.starts_with(L"\n")) t.erase(0, 1);
    if (t.empty()) return given;
    if (w.l->kind == LeafKind::Blank) return fillBlank(g, given, w, t, t.size());
    auto d = md::parse(t);
    const bool simple = w.l->kind == LeafKind::Text && d.blocks.size() == 1 && d.blocks[0].kind == BK::Para;
    if (simple) return typeAt(g, given, indented());
    // Blocks go between paragraphs, not into one.
    State s = given;
    if (w.l->kind == LeafKind::Solid) return typeAt(g, given, indented());
    s = enter(g, given, false);
    Fresh f(s);
    Place x = at(f, s.sel.b);
    if (x.l->kind == LeafKind::Blank) return fillBlank(f, s, x, t, t.size());
    size_t top = x.blocks.empty() ? s.sel.b : lineStart(s.text, x.blocks[0]->a);
    if (x.blocks.empty() || x.blocks[0]->kind == BK::List || x.blocks[0]->kind == BK::Quote) return put(s, s.sel.b, s.sel.b, indented());
    return put(s, top, top, t + L"\n\n", t.size());
}

// ---- Backspace and Delete ---------------------------------------------------

static bool wordChar(wchar_t c) { return iswalnum(c) || c == L'_' || (c >= 0xD800 && c < 0xE000); }

State backspace(const Page& g, const State& s, bool word) {
    const Rendered& r = g.view;
    if (s.sel.a != s.sel.b) return removeSel(g, s);
    if (r.map.empty()) return s;
    const size_t p = s.sel.b, v = toView(r, p);
    Place w = at(g, p);
    const size_t first = firstSeg(r, w.leaf), begin = r.map[first].view;
    if (v > begin && w.l->kind != LeafKind::Blank) {
        size_t q = v - 1;
        if (word) {
            while (q > begin && iswspace(r.text[q])) q--;
            while (q > begin && wordChar(r.text[q]) && wordChar(r.text[q - 1])) q--;
        } else if (r.text[q] >= 0xDC00 && r.text[q] < 0xE000 && q > begin) q--;
        // Something that goes as a whole starts where it starts.
        size_t a = toSource(r, q, false);
        State o = s;
        o.sel = {a, std::max(a, toSource(r, v, true))};
        if (w.l->kind == LeafKind::Solid) return put(s, w.block()->a, w.block()->b, L"");
        return removeSel(g, o);
    }
    const Block* b = w.block();
    // Moves the caret to the end of the leaf before, if nothing else is to be done.
    auto step = [&](State o) {
        size_t e = w.leaf ? endOf(r, w.leaf - 1) : p;
        o.sel = {e, e};
        return o;
    };
    if (w.l->kind == LeafKind::Blank) {
        if (b && b->kids.empty()) {
            State o = unquote(s, b->a, b->b, 0);
            if (!b->info.empty()) o.text.erase(lineStart(s.text, b->a), b->marker.b - b->marker.a + 1), o.sel.a = o.sel.b = lineStart(s.text, b->a);
            return o;
        }
        if (!empty(cut(s.text, lineStart(s.text, p), lineEnd(s.text, p)))) return step(s);
        State o = removeBlank(s, w.l->a);
        if (!w.leaf) return o;
        return step(o);
    }
    if (w.l->kind == LeafKind::Cell || w.l->kind == LeafKind::Solid) return s;
    if (w.l->kind == LeafKind::Code) {
        if (!vacant(r, w.leaf)) return s;
        return put(s, b->a, b->b, L"");
    }
    if (b && b->kind == BK::Heading) {
        State o = straighten(s, *b);
        size_t a = b->setext ? b->text[0].a : b->marker.a, e = a;
        while (e < o.text.size() && o.text[e] == L'#') e++;
        while (e < o.text.size() && blankChar(o.text[e])) e++;
        return guard(put(o, a, e, L""), a);
    }
    if (const Block* i = ownItem(w)) {
        if (outerItem(w, i)) return shift(s, *i, true);
        return unlist(g, s, w, *i);
    }
    for (size_t k = w.blocks.size(); k-- > 1;) {
        const Block& q = *w.blocks[k - 1];
        if (&q.kids[0] != w.blocks[k]) break;
        if (q.kind != BK::Quote) continue;
        size_t depth = 0;
        for (size_t j = 0; j < k - 1; j++) depth += w.blocks[j]->kind == BK::Quote;
        State o = unquote(s, b->a, b->b, depth);
        size_t l = lineStart(o.text, o.sel.b);
        if (l && !empty(cut(o.text, lineStart(o.text, l - 1), l - 1))) o.text.insert(l, L"\n"), o.sel.a++, o.sel.b++;
        return o;
    }
    if (!w.leaf) return s;
    Place x = placeOf(g, w.leaf - 1);
    switch (x.l->kind) {
        case LeafKind::Text: {
            size_t e = endOf(r, x.leaf);
            return join(g, s, x, w, e, p);
        }
        case LeafKind::Blank: {
            State o = removeBlank(s, x.l->a);
            size_t n = s.text.size() - o.text.size();
            o.sel.a = o.sel.b = p - n;
            return o;
        }
        case LeafKind::Solid: {
            State o = put(s, x.block()->a, x.block()->b, L"");
            size_t l = lineStart(o.text, o.sel.a), n = s.text.size() - o.text.size(), more = 0;
            // The line that parted them goes too.
            if (l == o.sel.a && o.text.substr(l, 2) == L"\n\n") o.text.erase(l, 2), more = 2;
            o.sel.a = o.sel.b = p - n - more;
            return o;
        }
        default:
            if (vacant(r, w.leaf)) return step(put(s, b->a, b->b, L""));
            return step(s);
    }
}

State del(const Page& g, const State& s, bool word) {
    const Rendered& r = g.view;
    if (s.sel.a != s.sel.b) return removeSel(g, s);
    if (r.map.empty()) return s;
    const size_t p = s.sel.b, v = toView(r, p);
    Place w = at(g, p);
    const Seg& last = r.map[firstSeg(r, w.leaf + 1) - 1];
    const size_t end = last.view + last.vlen;
    if (v < end) {
        if (w.l->kind == LeafKind::Solid) return put(s, w.block()->a, w.block()->b, L"");
        size_t q = v + 1;
        if (word) {
            while (q < end && wordChar(r.text[q - 1]) && wordChar(r.text[q])) q++;
            while (q < end && iswspace(r.text[q])) q++;
        } else if (r.text[v] >= 0xD800 && r.text[v] < 0xDC00 && q < end) q++;
        State o = s;
        size_t a = toSource(r, v, false), b = toSource(r, q, true);
        // Something that goes as a whole does.
        if (b <= a) b = r.map[segAt(r, a)].src + r.map[segAt(r, a)].slen;
        o.sel = {a, b};
        return removeSel(g, o);
    }
    if (w.leaf + 1 >= r.leaves.size() || w.l->kind == LeafKind::Cell || w.l->kind == LeafKind::Code) return s;
    Place n = placeOf(g, w.leaf + 1);
    const size_t start = startOf(r, n.leaf);
    if (w.l->kind == LeafKind::Blank) {
        State o = removeBlank(s, w.l->a);
        size_t gone = s.text.size() - o.text.size();
        if (gone) o.sel.a = o.sel.b = start - std::min(start, gone);
        return o;
    }
    if (n.l->kind == LeafKind::Blank) {
        State o = removeBlank(s, n.l->a);
        o.sel.a = o.sel.b = std::min(p, endOf(r, w.leaf));
        return o;
    }
    if (n.l->kind == LeafKind::Solid) {
        State o = put(s, n.block()->a, n.block()->b, L"");
        o.sel.a = o.sel.b = std::min(p, endOf(r, w.leaf));
        return o;
    }
    if (w.l->kind != LeafKind::Text || n.l->kind != LeafKind::Text) return s;
    return join(g, s, w, n, std::max(p, endOf(r, w.leaf)), start);
}

// ---- Enter and Tab ----------------------------------------------------------

static size_t cellLeaf(const Place& w, int rows, int cols) {
    const Block& b = *w.block();
    int n = (int)b.align.size(), i = ((int)w.l->row + rows) * n + (int)w.l->col + cols;
    if (i < 0 || i >= n * (int)b.cellText.size()) return npos;
    return w.leaf + i - (w.l->row * n + w.l->col);
}
static std::wstring emptyRow(const Block& b) {
    std::wstring o = L"|";
    for (size_t i = 0; i < b.align.size(); i++) o += L"  |";
    return o;
}

State enter(const Page& g, const State& given, bool lineBreak) {
    if (given.sel.a != given.sel.b) {
        State s = removeSel(g, given);
        s.ink = {};
        return enter(Fresh(s), s, lineBreak);
    }
    const Rendered& r = g.view;
    State s = given;
    s.ink = {};
    if (r.map.empty()) return s;
    size_t p = s.sel.b;
    const View d = s.text;
    Place w = at(g, p);
    const Block* b = w.block();
    const std::wstring pre = prefix(g.doc, w.blocks);
    if (w.l->kind == LeafKind::Code) {
        std::wstring in = L"\n" + pre;
        if (b->kind == BK::Code && !b->fenced) in += L"    ";
        if (w.l->hollow) in += in;
        return put(s, p, p, in);
    }
    if (w.l->kind == LeafKind::Cell) {
        if (lineBreak && !w.l->missing) return put(s, p, p, L"<br>");
        size_t next = cellLeaf(w, 1, 0);
        if (next != npos) {
            size_t e = endOf(r, next);
            s.sel = {e, e};
            return s;
        }
        // Another row, with the caret in the same column.
        return put(s, b->b, b->b, L"\n" + prefix(g.doc, w.blocks) + emptyRow(*b), 1 + pre.size() + 2 + 3 * w.l->col);
    }
    if (w.l->kind == LeafKind::Solid) return typeAt(g, s, L"");
    if (w.l->kind == LeafKind::Blank) {
        if (w.l->hollow) return put(s, w.l->a, w.l->a, L"\n" + pre);
        if (b && b->kids.empty() && b->info.empty()) return backspace(g, s, false);
        size_t l = lineStart(d, p), e = lineEnd(d, p);
        if (b && e >= b->b) {
            // Enter on an empty last line leaves the quote.
            size_t up = l ? lineStart(d, l - 1) : 0;
            const std::wstring outer = prefix(g.doc, w.blocks, w.blocks.size() - 1);
            if (up > b->a) return put(s, up, e, trimmed(outer) + L"\n" + outer);
        }
        if (!empty(cut(d, l, e))) return put(s, e, e, L"\n\n\n\n");
        return put(s, e, e, apart(pre));
    }
    if (lineBreak) return typeAt(g, s, L"<br>");

    if (b && b->kind == BK::Heading && (b->setext || (b->text[0].b < b->b && b->text[0].a < b->text[0].b && cut(d, b->text[0].b, b->b).find(L'#') != npos))) {
        State o = straighten(s, *b);
        return enter(Fresh(o), o, false);
    }
    if (b && b->kind == BK::Para && b->text.size() == 1 && cut(d, b->text[0].a, b->text[0].b) == L"$$") {
        std::wstring in = L"\n" + pre;
        return put(s, b->b, b->b, in + in + L"$$", in.size());
    }
    const Block* item = ownItem(w);
    if (item && vacant(r, w.leaf) && (item->kids.empty() || w.block() == item)) {
        if (outerItem(w, item)) return shift(s, *item, true);
        if (item->kids.empty()) {
            // An empty item becomes an empty paragraph after the list.
            const std::wstring outer = prefix(g.doc, w.blocks, indexOf(w, item));
            size_t l = lineStart(d, item->marker.a);
            const bool more = l && !empty(cut(d, lineStart(d, l - 1), l - 1));
            State o = put(s, item->a, item->b, more ? L"\n" + outer : L"");
            if (more && !outer.empty()) o.text.erase(item->a - (outer.size() - trimmed(outer).size()), outer.size() - trimmed(outer).size()), o.sel.a = o.sel.b = o.sel.b - (outer.size() - trimmed(outer).size());
            return o;
        }
    }
    std::wstring sep = apart(pre);
    if (item) {
        const size_t depth = indexOf(w, item);
        const std::wstring outer = prefix(g.doc, w.blocks, depth);
        std::wstring m(cut(d, item->marker.a, item->marker.b));
        const bool ordered = depth && w.blocks[depth - 1]->ordered, loose = depth && w.blocks[depth - 1]->loose;
        const bool start = p <= startOf(r, w.leaf);
        if (ordered && !start) {
            size_t n = m.find_first_not_of(L"0123456789");
            m = std::to_wstring(wcstoul(m.c_str(), nullptr, 10) + 1) + m.substr(n);
        }
        m = std::wstring(lead(*item), L' ') + m + (item->task >= 0 ? L" [ ] " : L" ");
        sep = loose ? apart(outer) : L"\n" + outer;
        if (start && !vacant(r, w.leaf)) {
            // An empty item above; the caret stays with the text.
            State o = put(s, item->a, item->a, m + sep);
            o.sel.a = o.sel.b = p + m.size() + sep.size();
            return o;
        }
        sep += m;
    } else if (p <= startOf(r, w.leaf) && !vacant(r, w.leaf)) {
        size_t a = b->a;
        while (blankChar(d[a])) a++;
        State o = put(s, a, a, sep);
        o.sel.a = o.sel.b = p + sep.size();
        return o;
    }
    // Styles end with one paragraph and start again in the next.
    Path path = w.path(p);
    while (!path.empty() && p >= path.back()->cb) p = std::max(p, path.back()->b), path.pop_back();
    while (!path.empty() && p <= path.back()->ca) p = std::min(p, path.back()->a), path.pop_back();
    size_t a = p, e = p;
    const size_t least = path.empty() ? startOf(r, w.leaf) : path.back()->ca;
    const size_t eol = lineEnd(d, p);
    while (a > least && blankChar(d[a - 1])) a--;
    while (e < eol && blankChar(d[e])) e++;
    // In front of a line break inside the paragraph: that goes instead.
    if (e == eol && b && b->kind == BK::Para && e < b->b && p > startOf(r, w.leaf)) {
        for (const Slice& t : b->text)
            if (t.a > e) {
                e = t.a;
                break;
            }
    }
    std::wstring in = closing(d, path, 0) + sep;
    const size_t caret = in.size();
    State o = put(s, a, e, in + opening(d, path, 0), caret + opening(d, path, 0).size());
    if (e < s.text.size() && s.text[e] != L'\n' && path.empty()) o = guard(o, o.sel.b);
    return o;
}

State leave(const Page& g, const State& s) {
    if (g.view.map.empty()) return s;
    Place w = at(g, s.sel.b);
    if (w.blocks.empty()) return enter(g, s, false);
    size_t e = w.blocks[0]->b;
    return put(s, e, e, L"\n\n");
}

State tab(const Page& g, const State& s, bool back) {
    const Rendered& r = g.view;
    if (r.map.empty()) return s;
    Place w = at(g, s.sel.b);
    if (w.l->kind == LeafKind::Cell) {
        size_t next = cellLeaf(w, 0, back ? -1 : 1);
        State o = s;
        if (next != npos) o.sel = {startOf(r, next), endOf(r, next)};
        else if (!back) {
            const Block& b = *w.block();
            const std::wstring pre = prefix(g.doc, w.blocks);
            return put(s, b.b, b.b, L"\n" + pre + emptyRow(b), 1 + pre.size() + 2);
        }
        return o;
    }
    if (w.l->kind == LeafKind::Code) {
        size_t l = lineStart(s.text, s.sel.b);
        if (!back) return type(g, s, L"    ");
        size_t a = l;
        for (const Slice& t : w.block()->text)
            if (t.a <= s.sel.b && s.sel.b <= t.b) a = t.a;
        size_t n = 0;
        while (n < 4 && a + n < s.text.size() && s.text[a + n] == L' ') n++;
        State o = put(s, a, a + n, L"");
        o.sel.a = o.sel.b = s.sel.b - std::min(n, s.sel.b - a);
        return o;
    }
    for (size_t k = w.blocks.size(); k-- > 1;) {
        if (w.blocks[k]->kind != BK::Item) continue;
        const Block& i = *w.blocks[k];
        if (back) return outerItem(w, &i) ? shift(s, i, true) : unlist(g, s, w, i);
        // Only an item with another above it can go under that one.
        return &w.blocks[k - 1]->kids[0] == &i ? s : shift(s, i, false);
    }
    if (back || s.sel.a != s.sel.b || toView(r, s.sel.b) == r.map[firstSeg(r, w.leaf)].view) return s;
    return type(g, s, L"    ");
}

// ---- Styles -----------------------------------------------------------------

static bool allStyled(const std::vector<Inline>& v, size_t a, size_t b, IK k, bool in) {
    for (const Inline& n : v) {
        if (n.b <= a || n.a >= b) continue;
        bool now = in || n.kind == k;
        if (now) continue;
        if (n.kids.empty()) {
            if (n.kind == IK::Html || n.kind == IK::Soft || n.kind == IK::Hard) continue;
            // Spaces may be left out of the marks.
            if (n.kind == IK::Text && n.text.find_first_not_of(L" \t") == npos) continue;
            return false;
        }
        if (!allStyled(n.kids, a, b, k, now)) return false;
    }
    return true;
}
static void collect(const std::vector<Inline>& v, size_t a, size_t b, IK k, std::vector<const Inline*>& out) {
    for (const Inline& n : v) {
        if (n.b < a || n.a > b) continue;
        if (n.kind == k) out.push_back(&n);
        collect(n.kids, a, b, k, out);
    }
}

// Styles or clears a..b, which lies in one leaf. `b` is set to its new end.
static std::wstring restyled(View d, const Place& w, size_t& a, size_t& b, IK k, bool on) {
    std::vector<const Inline*> same;
    collect(*w.inl, a, b, k, same);
    std::erase_if(same, [&](const Inline* n) { return n->cb <= a || n->ca >= b ? !on : false; });
    size_t x = a, y = b;
    if (on)
        for (auto* n : same) x = std::min(x, n->a), y = std::max(y, n->b);
    else {
        // Spaces next to the range must not be left beside a mark.
        for (auto* n : same) {
            while (x > n->ca && x <= n->cb && blankChar(d[x - 1])) x--;
            while (y < n->cb && y >= n->ca && blankChar(d[y])) y++;
        }
    }
    // Steps out of elements that the range covers to their edge.
    Path A = w.path(x), B = w.path(y);
    auto drop = [&](Path& p) { std::erase_if(p, [&](const Inline* n) { return n->kind == k; }); };
    size_t c = 0;
    while (c < A.size() && c < B.size() && A[c] == B[c]) c++;
    while (A.size() > c && x <= A.back()->ca) x = A.back()->a, A.pop_back();
    while (B.size() > c && y >= B.back()->cb) y = B.back()->b, B.pop_back();
    if (A.size() == c && B.size() == c)
        while (c && x <= A[c - 1]->ca && y >= A[c - 1]->cb) x = A[c - 1]->a, y = A[c - 1]->b, A.pop_back(), B.pop_back(), c--;
    // The middle, without marks of this kind.
    std::vector<Slice> gone;
    for (auto* n : same) {
        if (n->a >= x && n->ca <= y) gone.push_back({n->a, n->ca});
        if (n->cb >= x && n->b <= y) gone.push_back({n->cb, n->b});
    }
    std::sort(gone.begin(), gone.end(), [](Slice p, Slice q) { return p.a < q.a; });
    std::wstring mid;
    size_t at = x;
    for (Slice g : gone)
        if (g.a >= at) mid += cut(d, at, g.a), at = g.b;
    mid += cut(d, at, y);
    // Spaces stay outside.
    std::wstring l, t;
    while (!mid.empty() && blankChar(mid.front())) l += mid.front(), mid.erase(0, 1);
    while (!mid.empty() && blankChar(mid.back())) t.insert(0, 1, mid.back()), mid.pop_back();
    a = x, b = y;
    auto [open, close] = marks(k);
    if (on) {
        std::wstring ca = closing(d, A, c), oa = opening(d, A, c), cb = closing(d, B, c), ob = opening(d, B, c);
        return ca + l + std::wstring(open) + oa + mid + cb + std::wstring(close) + t + ob;
    }
    // Clearing: the elements of this kind around the range end before it and
    // start again after it.
    Path pa = w.path(x), pb = w.path(y);
    size_t f = 0, h = 0;
    while (f < pa.size() && (pa[f]->kind != k || pa[f]->cb < x)) f++;
    while (h < pb.size() && (pb[h]->kind != k || pb[h]->ca > y)) h++;
    std::wstring left, right;
    if (f < pa.size()) {
        Path in(pa.begin() + f, pa.end()), keep = in;
        drop(keep);
        left = closing(d, in, 0) + l + opening(d, keep, 0);
        l.clear();
    }
    if (h < pb.size()) {
        Path in(pb.begin() + h, pb.end()), keep = in;
        drop(keep);
        right = closing(d, keep, 0) + t + opening(d, in, 0);
        t.clear();
    }
    return left + l + mid + t + right;
}

// The text without its marks: what formatting must never change.
static std::wstring seen(const Rendered& r) {
    std::wstring o;
    for (wchar_t c : r.text)
        if (!iswspace(c)) o += c;
    return o;
}

std::optional<State> style(const Page& g, const State& s, IK k) {
    const Rendered& r = g.view;
    if (r.map.empty()) return s;
    auto [a, b] = s.sel;
    if (a == b) {
        Place w = at(g, a);
        if (!w.inl && w.l->kind != LeafKind::Blank) return {};
        size_t v = toView(r, a), x = v, y = v;
        const size_t first = r.map[firstSeg(r, w.leaf)].view, last = r.map[firstSeg(r, w.leaf + 1) - 1].view + r.map[firstSeg(r, w.leaf + 1) - 1].vlen;
        while (x > first && wordChar(r.text[x - 1])) x--;
        while (y < last && wordChar(r.text[y])) y++;
        if (x < v && v < y) {
            // Inside a word: the word is meant, and the caret stays where it is.
            State q = s;
            q.sel = {toSource(r, x, false), toSource(r, y, true)};
            auto o = style(g, q, k);
            if (!o) return o;
            size_t p = toSource(md::rtf(md::parse(o->text), {}, 9000, {}, a), v, true);
            o->sel = {p, p};
            return o;
        }
        State o = s;
        auto& add = o.ink.add;
        if (auto it = std::find(add.begin(), add.end(), k); it != add.end()) return add.erase(it), o;
        Path path = w.path(a);
        for (size_t i = path.size(); i-- > 0;) {
            if (path[i]->kind != k) continue;
            if (path[i]->cb == a || (i + 1 < path.size() && path[i + 1]->b == path[i]->cb && path.back()->cb == a)) {
                // At its end: carry on without it.
                o.sel = {path[i]->b, path[i]->b};
                for (size_t j = i + 1; j < path.size(); j++) add.push_back(path[j]->kind);
            }
            return o;
        }
        if (!o.ink.resume.empty()) {
            // After a space that has left the marks behind.
            if (View(o.ink.resume).find(marks(k).second) != npos) return o.ink.resume.clear(), o;
        }
        add.push_back(k);
        return o;
    }
    size_t i = segAt(r, a), j = segAt(r, b);
    if (a >= r.map[i].src + r.map[i].slen && i + 1 < r.map.size() && r.map[i].slen) i++;
    if (j > i && b <= r.map[j].src) j--;
    const size_t first = r.map[i].leaf, last = r.map[j].leaf;
    struct Part {
        Place w;
        size_t a, b;
    };
    std::vector<Part> parts;
    bool all = true;
    for (size_t l = first; l <= last; l++) {
        Place w = placeOf(g, l);
        if (!w.inl || vacant(r, l)) continue;
        Part p{w, std::max(a, startOf(r, l)), std::min(b, endOf(r, l))};
        if (p.a >= p.b) continue;
        all = all && allStyled(*w.inl, p.a, p.b, k, false);
        parts.push_back(std::move(p));
    }
    if (parts.empty()) return {};
    State o = s;
    o.ink = {};
    for (size_t n = parts.size(); n-- > 0;) {
        auto& p = parts[n];
        std::wstring t = restyled(g.doc.src, p.w, p.a, p.b, k, !all);
        o.text.replace(p.a, p.b - p.a, t);
    }
    // The page must read as before, with the same words selected.
    Rendered now = md::rtf(md::parse(o.text), {}, 9000, {}, s.sel.b), was = md::rtf(g.doc, {}, 9000, {}, s.sel.b);
    if (seen(now) != seen(was)) return {};
    size_t x = toView(was, a), y = toView(was, b);
    x = toSource(now, x, false);
    o.sel = {x, std::max(x, toSource(now, y, true))};
    return o;
}

// ---- Kinds of block ---------------------------------------------------------

// The leaves of the selection, first to last.
static std::pair<size_t, size_t> chosen(const Page& g, edit::Sel s) {
    const Rendered& r = g.view;
    size_t i = segAt(r, s.a), j = segAt(r, s.b);
    if (s.a != s.b && s.a > r.map[i].src + r.map[i].slen && i + 1 < r.map.size()) i++;
    if (j > i && s.b <= r.map[j].src && r.map[j].leaf > r.map[i].leaf) j--;
    return {r.map[i].leaf, r.map[j].leaf};
}

State heading(const Page& g, const State& s, int level) {
    const Rendered& r = g.view;
    if (r.map.empty()) return s;
    const std::wstring m = level ? std::wstring(level, L'#') + L" " : L"";
    auto [first, last] = chosen(g, s.sel);
    State o = s;
    o.ink = {};
    for (size_t l = last + 1; l-- > first;) {
        Place w = placeOf(g, l);
        if (w.l->kind == LeafKind::Blank && first == last && level) return fillBlank(g, s, w, m, m.size());
        if (w.l->kind != LeafKind::Text) continue;
        const Block& b = *w.block();
        size_t p = b.kind == BK::Item ? startOf(r, l) : b.a, n = 0;
        if (b.kind == BK::Para || b.kind == BK::Heading) {
            o = straighten(o, b);
            p = b.kind == BK::Heading && !b.setext ? b.marker.a : b.text[0].a;
            while (p < o.text.size() && blankChar(o.text[p])) p++;
            if (b.kind == BK::Heading) {
                while (p + n < o.text.size() && o.text[p + n] == L'#') n++;
                while (p + n < o.text.size() && blankChar(o.text[p + n])) n++;
            }
        }
        o.text.replace(p, n, m);
        for (size_t* c : {&o.sel.a, &o.sel.b})
            if (*c >= p + n) *c += m.size(), *c -= n;
            else if (*c >= p) *c = p + m.size();
        if (!level && n) o = guard(o, p);
    }
    return o;
}

State list(const Page& g, const State& s, edit::Prefix kind) {
    using edit::Prefix;
    const Rendered& r = g.view;
    if (r.map.empty()) return s;
    auto [first, last] = chosen(g, s.sel);
    auto marker = [&](size_t n) { return kind == Prefix::Bullet ? std::wstring(L"- ") : kind == Prefix::Task ? std::wstring(L"- [ ] ") : std::to_wstring(n) + L". "; };
    auto kindOf = [&](const Place& w) {
        const Block* i = ownItem(w);
        if (!i) return Prefix::None;
        return i->task >= 0 ? Prefix::Task : w.blocks[indexOf(w, i) - 1]->ordered ? Prefix::Ordered : Prefix::Bullet;
    };
    std::vector<size_t> leaves;
    bool all = true;
    for (size_t l = first; l <= last; l++) {
        Place w = placeOf(g, l);
        if (w.l->kind == LeafKind::Blank && first == last) return fillBlank(g, s, w, marker(1), marker(1).size());
        if (w.l->kind != LeafKind::Text || !w.block()) continue;
        leaves.push_back(l);
        all = all && kindOf(w) == kind;
    }
    if (leaves.empty()) return s;
    State o = s;
    o.ink = {};
    if (all) {
        // One at a time, the last first, so that what is above stays in place.
        for (size_t k = leaves.size(); k-- > 0;) {
            Fresh f(o);
            Place w = placeOf(f, leaves[k]);
            if (const Block* i = ownItem(w)) o = unlist(f, o, w, *i);
        }
        return o;
    }
    for (size_t k = leaves.size(); k-- > 0;) {
        Place w = placeOf(g, leaves[k]);
        const Block& b = *w.block();
        size_t p, n = 0;
        if (const Block* i = ownItem(w)) {
            p = i->marker.a, n = (i->task >= 0 ? i->taskMark.b : i->marker.b) - p;
            if (p + n < o.text.size() && blankChar(o.text[p + n])) n++;
        } else {
            if (b.kind == BK::Para) o = straighten(o, b);
            p = b.a;
            while (p < o.text.size() && blankChar(o.text[p])) p++;
        }
        const std::wstring m = marker(k + 1);
        o.text.replace(p, n, m);
        for (size_t* c : {&o.sel.a, &o.sel.b})
            if (*c >= p + n) *c += m.size(), *c -= n;
            else if (*c >= p) *c = p + m.size();
        // Paragraphs that become items close up.
        if (k && leaves[k - 1] + 1 == leaves[k] && !ownItem(w)) {
            Place u = placeOf(g, leaves[k - 1]);
            const std::wstring pre = prefix(g.doc, w.blocks);
            if (!ownItem(u) && u.blocks.size() == w.blocks.size() && cut(o.text, u.block()->b, b.a) == apart(pre)) {
                size_t x = u.block()->b, len = 1 + trimmed(pre).size();
                o.text.erase(x, len);
                for (size_t* c : {&o.sel.a, &o.sel.b})
                    if (*c > x) *c -= std::min(len, *c - x);
            }
        }
    }
    return o;
}

State quote(const Page& g, const State& s) {
    const Rendered& r = g.view;
    if (r.map.empty()) return s;
    auto [first, last] = chosen(g, s.sel);
    Place A = placeOf(g, first), B = placeOf(g, last);
    if (A.l->kind == LeafKind::Blank && A.blocks.empty()) return fillBlank(g, s, A, L"> ", 2);
    if (A.blocks.empty() || B.blocks.empty()) return s;
    const Block &x = *A.blocks[0], &y = *B.blocks[0];
    if (&x == &y && x.kind == BK::Quote) {
        State o = unquote(s, x.a, x.b, 0);
        if (!x.info.empty()) {
            size_t l = lineStart(o.text, x.a), n = std::min(lineEnd(o.text, l) + 1, o.text.size()) - l;
            o.text.erase(l, n);
            for (size_t* c : {&o.sel.a, &o.sel.b}) *c -= std::min(n, *c - std::min(*c, l));
        }
        return o;
    }
    State o = s;
    o.ink = {};
    std::vector<size_t> lines;
    for (size_t p = lineStart(s.text, x.a); p <= y.b; p = lineEnd(s.text, p) + 1) lines.push_back(p);
    for (size_t k = lines.size(); k-- > 0;) {
        const bool bare = lines[k] == lineEnd(s.text, lines[k]);
        View m = bare ? L">" : L"> ";
        o.text.insert(lines[k], m);
        for (size_t* c : {&o.sel.a, &o.sel.b})
            if (*c >= lines[k]) *c += m.size();
    }
    return o;
}

State block(const Page& g, const State& s, std::wstring_view text, size_t caret) {
    if (g.view.map.empty()) return put(s, 0, 0, text, caret);
    Place w = at(g, s.sel.b);
    if (w.l->kind == LeafKind::Blank && !w.l->hollow) return fillBlank(g, s, w, text, caret);
    if (w.blocks.empty()) return s;
    size_t e = w.blocks[0]->b;
    const bool tight = e < s.text.size() && !empty(cut(s.text, e + 1, lineEnd(s.text, e + 1)));
    return put(s, e, e, L"\n\n" + std::wstring(text) + (tight ? L"\n" : L""), 2 + caret);
}

std::wstring linkUrl(const Page& g, size_t src) {
    if (g.view.map.empty()) return {};
    for (auto* n : at(g, src).path(src))
        if (n->kind == IK::Link) return n->url;
    return {};
}
State link(const Page& g, const State& s, const std::wstring& url) {
    const std::wstring to = L"](" + (url.find_first_of(L" ()") == url.npos ? url : L"<" + url + L">") + L")";
    if (g.view.map.empty()) return s;
    if (s.sel.a == s.sel.b) {
        for (auto* n : at(g, s.sel.b).path(s.sel.b)) {
            if (n->kind != IK::Link) continue;
            State o = put(s, n->cb, n->b, to);
            if (s.text[n->a] != L'[') o.text.replace(n->a, n->ca - n->a, L"[");
            return o;
        }
        return typeAt(g, s, L"[" + url + to);
    }
    std::wstring what = copy(g, s.sel);
    if (what.find(L'\n') != what.npos) return s;
    State o = removeSel(g, s);
    o.ink = {};
    return typeAt(Fresh(o), o, L"[" + what + to);
}

std::wstring copy(const Page& g, edit::Sel s) {
    const Rendered& r = g.view;
    const View d = g.doc.src;
    if (s.a == s.b || r.map.empty()) return {};
    size_t i = segAt(r, s.a), j = segAt(r, s.b);
    if (s.a > r.map[i].src + r.map[i].slen && i + 1 < r.map.size()) i++;
    Place A = placeOf(g, r.map[i].leaf), B = placeOf(g, r.map[j].leaf);
    size_t a = s.a, b = s.b;
    Path x = A.path(a), y = B.path(b);
    size_t c = 0;
    while (c < x.size() && c < y.size() && x[c] == y[c]) c++;
    while (x.size() > c && a <= x.back()->ca) a = x.back()->a, x.pop_back();
    while (y.size() > c && b >= y.back()->cb) b = y.back()->b, y.pop_back();
    if (A.leaf == B.leaf) {
        // A stretch of bold text is copied as bold.
        if (A.l->kind == LeafKind::Code) return std::wstring(cut(d, a, b));
        if (x.size() == c && y.size() == c)
            while (c && a <= x[c - 1]->ca && b >= x[c - 1]->cb) a = x[c - 1]->a, b = x[c - 1]->b, x.pop_back(), y.pop_back(), c--;
        c = 0;
    } else if (a <= startOf(r, A.leaf) && A.l->kind != LeafKind::Cell) a = lineStart(d, a), x.clear();
    return opening(d, x, A.leaf == B.leaf ? c : 0) + std::wstring(cut(d, a, b)) + closing(d, y, A.leaf == B.leaf ? c : 0);
}

State move(const Page& g, const State& s, bool up) {
    if (g.view.map.empty()) return s;
    Place w = at(g, s.sel.b);
    if (w.blocks.empty()) return s;
    size_t k = w.blocks.size() - 1;
    while (k && w.blocks[k]->kind != BK::Item) k--;
    const std::vector<Block>& all = k ? w.blocks[k - 1]->kids : g.doc.blocks;
    size_t i = w.blocks[k] - all.data();
    if (up ? i == 0 : i + 1 >= all.size()) return s;
    const Block &x = all[up ? i - 1 : i], &y = all[up ? i : i + 1];
    if (x.kind == BK::Front) return s;
    std::wstring p(cut(s.text, x.a, x.b)), mid(cut(s.text, x.b, y.a)), q(cut(s.text, y.a, y.b));
    // Blocks that touched may run together the other way round.
    if (!k && std::count(mid.begin(), mid.end(), L'\n') < 2) mid += L"\n";
    State o = put(s, x.a, y.b, q + mid + p);
    size_t shift = q.size() + mid.size();
    for (size_t n : {0, 1}) {
        size_t c = n ? s.sel.b : s.sel.a;
        (n ? o.sel.b : o.sel.a) = up ? x.a + (std::clamp(c, y.a, y.b) - y.a) : std::clamp(c, x.a, x.b) + shift;
    }
    return o;
}

// ---- Tables -----------------------------------------------------------------

bool inTable(const Page& g, size_t src) { return !g.view.map.empty() && at(g, src).l->kind == LeafKind::Cell; }

// Where the cells of a line lie, between their bars.
static std::vector<Slice> bars(View d, size_t a, size_t e) {
    while (a < e && blankChar(d[a])) a++;
    while (e > a && blankChar(d[e - 1])) e--;
    std::vector<Slice> out;
    if (a < e && d[a] == L'|') a++;
    size_t from = a;
    for (size_t i = a; i < e; i++) {
        if (d[i] == L'\\') i++;
        else if (d[i] == L'|') out.push_back({from, i}), from = i + 1;
    }
    if (from < e) out.push_back({from, e});
    return out;
}

State table(const Page& g, const State& s, Table what) {
    if (!inTable(g, s.sel.b)) return s;
    Place w = at(g, s.sel.b);
    const Block& b = *w.block();
    const View d = s.text;
    const std::wstring pre = prefix(g.doc, w.blocks);
    // The heading, the line of dashes, then the rows.
    std::vector<Slice> lines;
    for (size_t p = b.a; p <= b.b;) {
        size_t e = std::min(lineEnd(d, p), b.b), from = p;
        if (!lines.empty()) {
            // Behind the marks of a quote or list around the table.
            size_t n = 0;
            while (n < pre.size() && from < e && (blankChar(d[from]) || d[from] == L'>')) from++, n++;
        }
        lines.push_back({from, e});
        p = e + 1;
    }
    const size_t row = w.l->row ? w.l->row + 1 : 0, col = w.l->col;
    if (what == Table::RowBelow) {
        size_t e = lines[std::max<size_t>(row, 1)].b;
        return put(s, e, e, L"\n" + pre + emptyRow(b), 1 + pre.size() + 2 + 3 * col);
    }
    if (what == Table::DeleteRow) {
        if (!row) return s;  // a table cannot be without its heading
        size_t up = lines[row - 1].b;
        State o = put(s, up, lines[row].b, L"");
        size_t to = endOf(g.view, w.leaf - b.align.size());
        o.sel = {to, to};
        return o;
    }
    if (what == Table::DeleteColumn && b.align.size() < 2) return s;
    State o = s;
    size_t caret = s.sel.b;
    for (size_t k = lines.size(); k-- > 0;) {
        auto c = bars(d, lines[k].a, lines[k].b);
        if (col >= c.size()) continue;
        size_t x, n = 0;
        std::wstring in;
        if (what == Table::ColumnRight) {
            x = c[col].b;
            const bool closed = x < lines[k].b && d[x] == L'|';
            in = k == 1 ? L"| --- " : L"|  ";
            if (!closed && !blankChar(d[x - 1])) in = L" " + in;
            o.text.insert(x, in);
            if (k == row) caret = x + in.size() - 1;
            else if (k < row) caret += in.size();
        } else {
            // With the bar after it, or the one before the last.
            x = c[col].a, n = c[col].b - x;
            if (c[col].b < lines[k].b && d[c[col].b] == L'|') n++;
            else if (x) x--, n++;
            o.text.erase(x, n);
            if (k == row) caret = x;
            else if (k < row) caret -= n;
        }
    }
    o.sel = {caret, caret};
    o.ink = {};
    return o;
}

}  // namespace visual
