// HTML and plain text output, the outline, and lookups in the parsed document.
#include <algorithm>
#include <cwctype>

#include "md.h"
#include "text.h"

namespace md {

std::wstring escapeHtml(std::wstring_view s) {
    std::wstring o;
    for (wchar_t c : s) {
        if (c == L'&') o += L"&amp;";
        else if (c == L'<') o += L"&lt;";
        else if (c == L'>') o += L"&gt;";
        else if (c == L'"') o += L"&quot;";
        else o += c;
    }
    return o;
}

static void words(const std::vector<Inline>& v, std::wstring& o, bool notes) {
    for (const Inline& n : v) {
        switch (n.kind) {
            case IK::Text: case IK::Code: case IK::Math: o += n.text; break;
            case IK::Soft: o += L' '; break;
            case IK::Hard: o += L'\n'; break;
            case IK::FootRef: if (notes) o += L"[" + n.text + L"]"; break;
            default: words(n.kids, o, notes);
        }
    }
}

static void headings(const std::vector<Block>& v, std::vector<Heading>& out, std::set<std::wstring>& used) {
    for (const Block& b : v) {
        if (b.kind == BK::Heading) {
            Heading h{b.level, b.a, L"", L""};
            words(b.inl, h.text, false);
            std::wstring slug;
            for (wchar_t c : lower(h.text)) {
                if (iswalnum(c) || c == L'-' || c == L'_') slug += c;
                else if (c == L' ') slug += L'-';
            }
            if (slug.empty()) slug = L"section";
            h.slug = slug;
            for (int n = 1; !used.insert(h.slug).second; n++) h.slug = slug + L"-" + std::to_wstring(n);
            out.push_back(std::move(h));
        }
        headings(b.kids, out, used);
    }
}
std::vector<Heading> outline(const Doc& d) {
    std::vector<Heading> out;
    std::set<std::wstring> used;
    headings(d.blocks, out, used);
    return out;
}

bool isToc(const Doc& d, const Block& b) {
    if (b.kind != BK::Para || b.text.size() != 1) return false;
    auto t = std::wstring_view(d.src).substr(b.text[0].a, b.text[0].b - b.text[0].a);
    while (!t.empty() && iswspace(t.front())) t.remove_prefix(1);
    while (!t.empty() && iswspace(t.back())) t.remove_suffix(1);
    return lower(t) == L"[toc]";
}

namespace {
struct Html {
    const Doc& d;
    std::vector<Heading> heads = outline(d);
    std::wstring o;
    std::vector<const Block*> notes;

    void inl(const std::vector<Inline>& v) {
        auto tag = [&](const wchar_t* t, const Inline& n) {
            o += std::wstring(L"<") + t + L">";
            inl(n.kids);
            o += std::wstring(L"</") + t + L">";
        };
        for (const Inline& n : v) {
            std::wstring title = n.title.empty() ? L"" : L" title=\"" + escapeHtml(n.title) + L"\"";
            switch (n.kind) {
                case IK::Text: o += escapeHtml(n.text); break;
                case IK::Code: o += L"<code>" + escapeHtml(n.text) + L"</code>"; break;
                case IK::Math: o += L"<span class=\"math\">" + escapeHtml(n.text) + L"</span>"; break;
                case IK::Strong: tag(L"strong", n); break;
                case IK::Em: tag(L"em", n); break;
                case IK::Strike: tag(L"del", n); break;
                case IK::Mark: tag(L"mark", n); break;
                case IK::Sup: tag(L"sup", n); break;
                case IK::Sub: tag(L"sub", n); break;
                case IK::Under: tag(L"u", n); break;
                case IK::Link: o += L"<a href=\"" + escapeHtml(n.url) + L"\"" + title + L">", inl(n.kids), o += L"</a>"; break;
                case IK::Image: {
                    std::wstring alt;
                    words(n.kids, alt, false);
                    o += L"<img src=\"" + escapeHtml(n.url) + L"\" alt=\"" + escapeHtml(alt) + L"\"" + title + L" />";
                    break;
                }
                case IK::FootRef: {
                    std::wstring k = escapeHtml(lower(n.text));
                    o += L"<sup><a href=\"#fn-" + k + L"\">" + escapeHtml(n.text) + L"</a></sup>";
                    break;
                }
                case IK::Html: o += n.text; break;
                case IK::Soft: o += L"\n"; break;
                case IK::Hard: o += L"<br />\n"; break;
            }
        }
    }
    void raw(const Block& b, bool escape) {
        for (Slice s : b.text) {
            auto t = std::wstring_view(d.src).substr(s.a, s.b - s.a);
            o += escape ? escapeHtml(t) : std::wstring(t);
            o += L'\n';
        }
    }
    bool toc(const Block& b) {
        if (!isToc(d, b)) return false;
        o += L"<ul class=\"toc\">\n";
        for (auto& h : heads) o += L"<li class=\"toc" + std::to_wstring(h.level) + L"\"><a href=\"#" + escapeHtml(h.slug) + L"\">" + escapeHtml(h.text) + L"</a></li>\n";
        o += L"</ul>\n";
        return true;
    }
    void blocks(const std::vector<Block>& v, bool tight) {
        for (const Block& b : v) {
            switch (b.kind) {
                case BK::Para:
                    if (toc(b)) break;
                    if (tight) inl(b.inl), o += L"\n";
                    else o += L"<p>", inl(b.inl), o += L"</p>\n";
                    break;
                case BK::Heading: {
                    std::wstring n = std::to_wstring(b.level), slug;
                    // By place, not by count: footnotes are written out of order.
                    auto h = std::lower_bound(heads.begin(), heads.end(), b.a, [](const Heading& x, size_t a) { return x.offset < a; });
                    if (h != heads.end() && h->offset == b.a) slug = h->slug;
                    o += L"<h" + n + L" id=\"" + escapeHtml(slug) + L"\">";
                    inl(b.inl);
                    o += L"</h" + n + L">\n";
                    break;
                }
                case BK::Code:
                    o += L"<pre><code";
                    if (!b.info.empty()) o += L" class=\"language-" + escapeHtml(b.info.substr(0, b.info.find(L' '))) + L"\"";
                    o += L">";
                    raw(b, true);
                    o += L"</code></pre>\n";
                    break;
                case BK::Html: raw(b, false); break;
                case BK::Math:
                    o += L"<p class=\"math\">";
                    raw(b, true);
                    o += L"</p>\n";
                    break;
                case BK::Quote:
                    if (b.info.empty()) o += L"<blockquote>\n";
                    else {
                        std::wstring name = b.info;
                        name[0] = towupper(name[0]);
                        o += L"<blockquote class=\"alert " + b.info + L"\">\n<p class=\"alert-title\">" + name + L"</p>\n";
                    }
                    blocks(b.kids, false);
                    o += L"</blockquote>\n";
                    break;
                case BK::List:
                    o += !b.ordered ? L"<ul>\n" : b.number == 1 ? L"<ol>\n" : L"<ol start=\"" + std::to_wstring(b.number) + L"\">\n";
                    for (const Block& i : b.kids) {
                        o += i.task < 0 ? L"<li>" : i.task ? L"<li class=\"task\"><input type=\"checkbox\" disabled checked /> " : L"<li class=\"task\"><input type=\"checkbox\" disabled /> ";
                        blocks(i.kids, !b.loose);
                        o += L"</li>\n";
                    }
                    o += b.ordered ? L"</ol>\n" : L"</ul>\n";
                    break;
                case BK::Table:
                    o += L"<table>\n";
                    for (size_t r = 0; r < b.cells.size(); r++) {
                        if (r < 2) o += r ? L"<tbody>\n" : L"<thead>\n";
                        o += L"<tr>";
                        for (size_t c = 0; c < b.cells[r].size(); c++) {
                            const wchar_t* al[] = {L"", L" style=\"text-align:left\"", L" style=\"text-align:center\"", L" style=\"text-align:right\""};
                            o += (r ? L"<td" : L"<th") + std::wstring(al[b.align[c]]) + L">";
                            inl(b.cells[r][c]);
                            o += r ? L"</td>" : L"</th>";
                        }
                        o += L"</tr>\n";
                        if (!r) o += L"</thead>\n";
                    }
                    o += b.cells.size() > 1 ? L"</tbody>\n</table>\n" : L"</table>\n";
                    break;
                case BK::Rule: o += L"<hr />\n"; break;
                case BK::FootDef: notes.push_back(&b); break;
                default: break;
            }
        }
    }
};
}  // namespace

std::wstring html(const Doc& d) {
    Html h{d};
    h.blocks(d.blocks, false);
    if (!h.notes.empty()) {
        h.o += L"<hr />\n<ol class=\"footnotes\">\n";
        for (size_t i = 0; i < h.notes.size(); i++) {
            const Block* n = h.notes[i];
            h.o += L"<li id=\"fn-" + escapeHtml(lower(n->info)) + L"\">";
            h.blocks(n->kids, false);
            h.o += L"</li>\n";
        }
        h.o += L"</ol>\n";
    }
    return h.o;
}

static const wchar_t* const CSS =
    LR"(body{font:16px/1.6 'Segoe UI',sans-serif;max-width:50em;margin:2em auto;padding:0 1em;color:#24292f}
h1,h2{border-bottom:1px solid #d0d7de;padding-bottom:.2em}
code,pre{font-family:Consolas,monospace;background:#f6f8fa;border-radius:4px}code{padding:.1em .3em}pre{padding:1em;overflow:auto}pre code{padding:0}
blockquote{border-left:4px solid #d0d7de;margin-left:0;padding-left:1em;color:#57606a}
table{border-collapse:collapse}th,td{border:1px solid #d0d7de;padding:.3em .8em}
img{max-width:100%}mark{background:#fff1a8}.math{font-family:'Cambria Math',serif;font-style:italic}p.math{text-align:center;white-space:pre-wrap}
li.task{list-style:none;margin-left:-1.4em}.footnotes{font-size:.9em}
ul.toc{list-style:none;padding:0}.toc2{margin-left:1em}.toc3{margin-left:2em}.toc4,.toc5,.toc6{margin-left:3em}
.alert-title{font-weight:600}.note{border-color:#0969da}.tip{border-color:#1a7f37}.important{border-color:#8250df}.warning{border-color:#9a6700}.caution{border-color:#cf222e}
)";

std::wstring htmlPage(const std::wstring& title, const std::wstring& body, const std::wstring& head, const std::wstring& css) {
    return L"<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n" + head +
           L"<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n<title>" + escapeHtml(title) + L"</title>\n<style>\n" + CSS + css +
           L"</style>\n</head>\n<body>\n" + body + L"</body>\n</html>\n";
}

static void plainBlocks(const Doc& d, const std::vector<Block>& v, const std::wstring& indent, std::wstring& o, bool tight) {
    for (const Block& b : v) {
        auto line = [&](std::wstring s) {
            for (size_t p = 0; (p = s.find(L'\n', p)) != s.npos; p += 1 + indent.size()) s.insert(p + 1, indent);
            o += indent + s + L"\n";
        };
        switch (b.kind) {
            case BK::Para: case BK::Heading: {
                std::wstring s;
                words(b.inl, s, true);
                line(s);
                break;
            }
            case BK::Code: case BK::Math:
                for (Slice s : b.text) line(d.src.substr(s.a, s.b - s.a));
                break;
            case BK::Table:
                for (auto& r : b.cells) {
                    std::wstring s;
                    for (size_t c = 0; c < r.size(); c++) {
                        if (c) s += L"\t";
                        words(r[c], s, true);
                    }
                    line(s);
                }
                break;
            case BK::List: {
                size_t n = b.number;
                for (const Block& i : b.kids) {
                    std::wstring m = b.ordered ? std::to_wstring(n++) + L". " : L"- ";
                    if (i.task >= 0) m += i.task ? L"[x] " : L"[ ] ";
                    size_t at = o.size();
                    plainBlocks(d, i.kids, indent + std::wstring(m.size(), L' '), o, !b.loose);
                    if (at == o.size()) o += indent + m + L"\n";
                    else o.replace(at + indent.size(), m.size(), m);
                }
                break;
            }
            case BK::Quote: plainBlocks(d, b.kids, indent + L"    ", o, tight); break;
            case BK::FootDef: {
                size_t at = o.size();
                plainBlocks(d, b.kids, indent, o, true);
                o.insert(at, indent + L"[" + b.info + L"] ");
                break;
            }
            default: continue;
        }
        if (!tight) o += L"\n";
    }
}
std::wstring plain(const Doc& d) {
    std::wstring o;
    plainBlocks(d, d.blocks, L"", o, false);
    while (o.ends_with(L"\n\n")) o.pop_back();
    return o;
}

size_t countWords(std::wstring_view s) {
    size_t n = 0;
    bool in = false;
    for (wchar_t c : s) {
        // Each ideograph or kana is a word.
        if ((c >= 0x3040 && c < 0x3100) || (c >= 0x3400 && c < 0xA000)) n++, in = false;
        else if (iswalnum(c) || (c >= 0xD800 && c < 0xE000)) n += !in, in = true;
        else if (c != L'\'' && c != 0x2019 && c != L'-' && c != L'_') in = false;
    }
    return n;
}

static void mapInl(std::vector<Inline>& v, const std::function<std::wstring(const std::wstring&)>& f) {
    for (Inline& n : v) {
        if (n.kind == IK::Image) n.url = f(n.url);
        mapInl(n.kids, f);
    }
}
static void mapBlocks(std::vector<Block>& v, const std::function<std::wstring(const std::wstring&)>& f) {
    for (Block& b : v) {
        mapInl(b.inl, f);
        for (auto& r : b.cells)
            for (auto& c : r) mapInl(c, f);
        mapBlocks(b.kids, f);
    }
}
void mapImages(Doc& d, const std::function<std::wstring(const std::wstring&)>& f) { mapBlocks(d.blocks, f); }

static const Inline* find(const std::vector<Inline>& v, size_t p) {
    for (const Inline& n : v) {
        if (p < n.a || p >= n.b) continue;
        if (n.kind == IK::Link || n.kind == IK::Image) return &n;
        if (auto* f = find(n.kids, p)) return f;
    }
    return nullptr;
}
static const Inline* find(const std::vector<Block>& v, size_t p) {
    for (const Block& b : v) {
        if (p < b.a || p > b.b) continue;
        if (auto* f = find(b.inl, p)) return f;
        for (auto& r : b.cells)
            for (auto& c : r)
                if (auto* f = find(c, p)) return f;
        if (auto* f = find(b.kids, p)) return f;
    }
    return nullptr;
}
std::wstring linkAt(const Doc& d, size_t p) {
    auto* f = find(d.blocks, p);
    return f ? f->url : L"";
}

}  // namespace md
