#include "docx.h"

#include <windows.h>

#include <msopc.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <xmllite.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <map>
#include <optional>
#include <set>

#include "md.h"
#include "text.h"

#pragma comment(lib, "ole32")
#pragma comment(lib, "oleaut32")
#pragma comment(lib, "shlwapi")
#pragma comment(lib, "xmllite")

namespace docx {
namespace {
using Microsoft::WRL::ComPtr;

// A small file can unpack to a huge one.
constexpr size_t MAX_XML = 64 << 20, MAX_PICTURE = 50 << 20, MAX_PICTURES = 300 << 20;
// Stand-ins for the address of a heading, which is known only at the end.
constexpr wchar_t ANCHOR = 0xE000, ANCHOR_END = 0xE001;

// ---- XML --------------------------------------------------------------------

struct Node {
    std::wstring name;  // "w:p", whatever prefix the file itself uses
    std::vector<std::pair<std::wstring, std::wstring>> attrs;
    std::wstring text;
    std::vector<Node> kids;

    const Node* kid(std::wstring_view n) const {
        for (auto& k : kids)
            if (k.name == n) return &k;
        return nullptr;
    }
    std::wstring attr(std::wstring_view n) const {
        for (auto& [k, v] : attrs)
            if (k == n) return v;
        return {};
    }
    // The w:val of a child element.
    std::wstring val(std::wstring_view n) const {
        auto* k = kid(n);
        return k ? k->attr(L"w:val") : L"";
    }
};

const wchar_t* prefix(std::wstring_view uri) {
    auto has = [&](const wchar_t* s) { return uri.find(s) != uri.npos; };
    if (has(L"wordprocessingml")) return L"w:";
    if (has(L"/word/2010/wordml")) return L"w14:";
    if (has(L"wordprocessingDrawing")) return L"wp:";
    if (has(L"officeDocument") && uri.ends_with(L"relationships")) return L"r:";
    if (has(L"officeDocument") && uri.ends_with(L"math")) return L"m:";
    if (has(L"drawingml") && uri.ends_with(L"main")) return L"a:";
    if (has(L"markup-compatibility")) return L"mc:";
    if (uri == L"urn:schemas-microsoft-com:vml") return L"v:";
    return uri.empty() ? L"" : L"?:";
}

std::optional<Node> parseXml(const std::string& bytes) {
    ComPtr<IStream> in;
    in.Attach(SHCreateMemStream((const BYTE*)bytes.data(), (UINT)bytes.size()));
    ComPtr<IXmlReader> x;
    if (!in || FAILED(CreateXmlReader(__uuidof(IXmlReader), (void**)x.GetAddressOf(), nullptr)) || FAILED(x->SetInput(in.Get()))) return {};
    auto name = [&] {
        const wchar_t *uri = L"", *local = L"";
        x->GetNamespaceUri(&uri, nullptr), x->GetLocalName(&local, nullptr);
        return std::wstring(prefix(uri)) + local;
    };
    Node root;
    // Only the last child of each open element grows, so the pointers hold.
    // The reader itself refuses documents that nest too deeply.
    std::vector<Node*> open{&root};
    XmlNodeType type;
    HRESULT hr;
    while ((hr = x->Read(&type)) == S_OK) {
        if (type == XmlNodeType_Element) {
            Node n;
            n.name = name();
            const bool empty = x->IsEmptyElement();
            for (HRESULT a = x->MoveToFirstAttribute(); a == S_OK; a = x->MoveToNextAttribute()) {
                const wchar_t* v = L"";
                x->GetValue(&v, nullptr);
                n.attrs.emplace_back(name(), v);
            }
            open.back()->kids.push_back(std::move(n));
            if (!empty) open.push_back(&open.back()->kids.back());
        } else if (type == XmlNodeType_EndElement) {
            if (open.size() > 1) open.pop_back();
        } else if (type == XmlNodeType_Text || type == XmlNodeType_CDATA || type == XmlNodeType_Whitespace) {
            Node& n = *open.back();
            const wchar_t* v = L"";
            if (n.name == L"w:t" || n.name == L"m:t" || n.name == L"w:instrText") x->GetValue(&v, nullptr), n.text += v;
        }
    }
    if (hr != S_FALSE || root.kids.empty()) return {};
    Node top = std::move(root.kids[0]);
    return top;
}

// ---- The package ------------------------------------------------------------

struct Rel {
    std::wstring type, target;  // `target` is an outside address
    ComPtr<IOpcPartUri> part;
};
using Rels = std::map<std::wstring, Rel>;

std::wstring take(LPWSTR s) {
    std::wstring o = s ? s : L"";
    CoTaskMemFree(s);
    return o;
}
std::wstring take(BSTR s, int) {
    std::wstring o = s ? s : L"";
    SysFreeString(s);
    return o;
}

struct Package {
    ComPtr<IOpcPartSet> parts;
    Rels root;

    static Rels rels(IOpcRelationshipSet* set) {
        Rels out;
        ComPtr<IOpcRelationshipEnumerator> e;
        BOOL more = FALSE;
        if (!set || FAILED(set->GetEnumerator(&e))) return out;
        while (SUCCEEDED(e->MoveNext(&more)) && more) {
            ComPtr<IOpcRelationship> r;
            ComPtr<IUri> to;
            LPWSTR id = nullptr, type = nullptr;
            OPC_URI_TARGET_MODE mode{};
            if (FAILED(e->GetCurrent(&r)) || FAILED(r->GetId(&id))) continue;
            Rel& o = out[take(id)];
            if (SUCCEEDED(r->GetRelationshipType(&type))) o.type = take(type);
            if (FAILED(r->GetTargetUri(&to)) || FAILED(r->GetTargetMode(&mode))) continue;
            if (mode == OPC_URI_TARGET_MODE_EXTERNAL) {
                BSTR s = nullptr;
                if (SUCCEEDED(to->GetRawUri(&s))) o.target = take(s, 0);
            } else {
                ComPtr<IOpcUri> from;
                if (SUCCEEDED(r->GetSourceUri(&from))) from->CombinePartUri(to.Get(), &o.part);
            }
        }
        return out;
    }
    bool open(std::string_view bytes) {
        ComPtr<IStream> in;
        in.Attach(SHCreateMemStream((const BYTE*)bytes.data(), (UINT)bytes.size()));
        ComPtr<IOpcFactory> f;
        ComPtr<IOpcPackage> p;
        ComPtr<IOpcRelationshipSet> r;
        if (!in || FAILED(CoCreateInstance(__uuidof(OpcFactory), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
        if (FAILED(f->ReadPackageFromStream(in.Get(), OPC_CACHE_ON_ACCESS, &p)) || FAILED(p->GetPartSet(&parts)) || FAILED(p->GetRelationshipSet(&r))) return false;
        root = rels(r.Get());
        return true;
    }
    static const Rel* find(const Rels& r, std::wstring_view kind) {
        for (auto& [_, x] : r)
            if (x.part && x.type.ends_with(kind)) return &x;
        return nullptr;
    }
    std::optional<std::string> bytes(IOpcPartUri* uri, size_t limit) const {
        ComPtr<IOpcPart> p;
        ComPtr<IStream> s;
        if (!uri || FAILED(parts->GetPart(uri, &p)) || FAILED(p->GetContentStream(&s))) return {};
        std::string o;
        std::vector<char> buf(1 << 16);
        for (;;) {
            ULONG n = 0;
            if (FAILED(s->Read(buf.data(), (ULONG)buf.size(), &n))) return {};
            if (!n) return o;
            if (o.size() + n > limit) return {};
            o.append(buf.data(), n);
        }
    }
    std::optional<Node> xml(const Rel* r, Rels* own = nullptr) const {
        auto b = r ? bytes(r->part.Get(), MAX_XML) : std::nullopt;
        if (!b) return {};
        ComPtr<IOpcPart> p;
        ComPtr<IOpcRelationshipSet> set;
        if (own && SUCCEEDED(parts->GetPart(r->part.Get(), &p)) && SUCCEEDED(p->GetRelationshipSet(&set))) *own = rels(set.Get());
        return parseXml(*b);
    }
};

// ---- Styles and numbering ---------------------------------------------------

int toInt(const std::wstring& s, int otherwise) { return s.empty() ? otherwise : _wtoi(s.c_str()); }
// -1 not said, 0 off, 1 on
int toggle(const Node* pr, std::wstring_view n) {
    auto* k = pr ? pr->kid(n) : nullptr;
    if (!k) return -1;
    auto v = k->attr(L"w:val");
    return v != L"0" && v != L"false" && v != L"off" && v != L"none";
}
bool monospace(const Node* pr) {
    auto* f = pr ? pr->kid(L"w:rFonts") : nullptr;
    if (!f) return false;
    auto n = lower(f->attr(L"w:ascii"));
    for (auto x : {L"consolas", L"courier", L"courier new", L"lucida console", L"cascadia code", L"cascadia mono", L"source code pro", L"dejavu sans mono", L"menlo", L"monaco"})
        if (n == x) return true;
    return false;
}

struct Style {
    std::wstring name, based, numId;
    int outline = -1, level = -1, bold = -1, italic = -1;
    bool mono = false;
};
struct Level {
    std::wstring format = L"decimal", text;
    int start = 1;
};
struct List {
    std::wstring abstract;
    std::map<int, int> starts;
    bool used = false;
};

std::wstring numeral(int n, const std::wstring& format) {
    if (n > 0 && n < 4000 && format.ends_with(L"Roman")) {
        const std::pair<int, const wchar_t*> r[] = {{1000, L"m"}, {900, L"cm"}, {500, L"d"}, {400, L"cd"}, {100, L"c"}, {90, L"xc"}, {50, L"l"}, {40, L"xl"}, {10, L"x"}, {9, L"ix"}, {5, L"v"}, {4, L"iv"}, {1, L"i"}};
        std::wstring o;
        for (auto& [v, s] : r)
            for (; n >= v; n -= v) o += s;
        if (format[0] == L'u') std::transform(o.begin(), o.end(), o.begin(), [](wchar_t c) { return (wchar_t)towupper(c); });
        return o;
    }
    // After z come aa, bb and so on.
    if (n > 0 && n < 1000 && format.ends_with(L"Letter")) return std::wstring((n - 1) / 26 + 1, wchar_t((format[0] == L'u' ? L'A' : L'a') + (n - 1) % 26));
    return (format == L"decimalZero" && n < 10 ? L"0" : L"") + std::to_wstring(n);
}

// ---- Text of a paragraph ----------------------------------------------------

enum : unsigned { BOLD = 1, ITALIC = 2, STRIKE = 4, MARK = 8, UNDER = 16, SUP = 32, SUB = 64, CODE = 128, LINK = 256 };
struct Ch {
    wchar_t c;
    unsigned f = 0;
    size_t link = 0, obj = 0;  // one more than the index; 0 for none
};
using Text = std::vector<Ch>;
enum class Place { Para, Heading, Cell };

bool space(const Ch& c) { return !c.obj && iswspace(c.c); }
bool wordChar(const Ch& c) { return !c.obj && !iswspace(c.c) && !iswpunct(c.c); }

void trim(Text& s) {
    while (!s.empty() && space(s.back())) s.pop_back();
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [](const Ch& c) { return !space(c); }));
}

// Moves the ends of formatted stretches to where Markdown accepts its marks.
void settle(Text& s) {
    const size_t n = s.size();
    for (size_t i = 0; i < n; i++)
        if (s[i].obj || s[i].c == L'\n') s[i].f &= ~CODE;
    // Code is written in one piece, so it has one look.
    for (size_t i = 0, j; i < n; i = j) {
        j = i + 1;
        if (!(s[i].f & CODE)) continue;
        unsigned all = s[i].f;
        for (; j < n && s[j].f & CODE && s[j].link == s[i].link; j++) all &= s[j].f;
        size_t a = i, b = j;
        while (a < b && space(s[a])) s[a++].f &= ~CODE;
        while (b > a && space(s[b - 1])) s[--b].f &= ~CODE;
        for (; a < b; a++) s[a].f = all;
    }
    for (size_t i = 0, j; i < n; i = j) {
        j = i + 1;
        if (!s[i].link) continue;
        while (j < n && s[j].link == s[i].link) j++;
        for (size_t a = i; a < j && space(s[a]); a++) s[a].link = 0;
        for (size_t b = j; b > i && space(s[b - 1]); b--) s[b - 1].link = 0;
    }
    for (unsigned bit : {BOLD, ITALIC, STRIKE, MARK, UNDER, SUP, SUB})
        for (size_t i = 0, j; i < n; i = j) {
            j = i + 1;
            if (!(s[i].f & bit)) continue;
            while (j < n && s[j].f & bit) j++;
            size_t a = i, b = j;
            const bool strict = bit <= MARK;
            auto front = [&] { return space(s[a]) || (strict && a && !s[a].obj && iswpunct(s[a].c) && wordChar(s[a - 1])); };
            auto back = [&] { return space(s[b - 1]) || (strict && b < n && !s[b - 1].obj && iswpunct(s[b - 1].c) && wordChar(s[b])); };
            while (a < b && front()) s[a++].f &= ~bit;
            while (b > a && back()) s[--b].f &= ~bit;
        }
}

struct Block {
    enum Kind { Other, Item, Quote, Code } kind;
    std::wstring text;
};
std::wstring join(const std::vector<Block>& v) {
    std::wstring o;
    for (size_t i = 0; i < v.size(); i++) {
        if (i) o += v[i].kind != v[i - 1].kind ? L"\n\n" : v[i].kind == Block::Item ? L"\n" : v[i].kind == Block::Quote ? L"\n>\n" : L"\n\n";
        if (v[i].kind == Block::Code) {
            std::wstring fence = L"```";
            while (v[i].text.find(fence) != v[i].text.npos) fence += L'`';
            o += fence + L"\n" + v[i].text + L"\n" + fence;
        } else o += v[i].text;
    }
    return o;
}
std::wstring indented(std::wstring s, size_t by) {
    for (size_t p = 0; (p = s.find(L'\n', p)) != s.npos; p++)
        if (p + 1 < s.size() && s[p + 1] != L'\n') s.insert(p + 1, by, L' ');
    return s;
}

struct Converter {
    const Package& pack;
    const std::wstring& stem;
    Result& result;
    const Rels* rels = nullptr;
    std::map<std::wstring, Style> styles;
    std::wstring normal;  // the default paragraph style
    std::map<std::wstring, List> lists;
    std::map<std::wstring, std::array<Level, 9>> levels;
    std::map<std::wstring, std::array<int, 9>> counts;

    std::vector<Block> out;
    Text line;
    std::vector<std::wstring> objects, links;
    std::vector<const Node*> boxes;  // text boxes met in the paragraph
    struct Field {
        std::wstring code;
        bool shown = false;
        size_t link = 0;
    };
    std::vector<Field> fields;
    std::map<std::wstring, std::wstring> saved;  // part name to picture address
    size_t pictureBytes = 0;
    std::vector<std::wstring> notes;             // "f3" or "e1", in order of use
    std::set<std::wstring> targets;              // bookmarks that are in headings
    std::map<std::wstring, size_t> places;       // and which heading that is
    std::vector<std::wstring> anchors;
    size_t headings = 0;
    bool toc = false;
    // Lists being written: widths of the open levels, and what is in them.
    std::vector<size_t> widths;
    struct Numbered {
        std::wstring id;
        int last = 0;
        wchar_t mark = L'.';
    };
    std::map<size_t, Numbered> numbered;

    // ---- Preparation ----

    void loadStyles(const Node& root) {
        for (auto& s : root.kids) {
            if (s.name != L"w:style") continue;
            Style o;
            auto id = s.attr(L"w:styleId"), def = s.attr(L"w:default");
            o.name = lower(s.val(L"w:name"));
            o.based = s.val(L"w:basedOn");
            if (auto* p = s.kid(L"w:pPr")) {
                o.outline = toInt(p->val(L"w:outlineLvl"), -1);
                if (auto* n = p->kid(L"w:numPr")) o.numId = n->val(L"w:numId"), o.level = toInt(n->val(L"w:ilvl"), -1);
            }
            auto* r = s.kid(L"w:rPr");
            o.bold = toggle(r, L"w:b"), o.italic = toggle(r, L"w:i"), o.mono = monospace(r);
            if (s.attr(L"w:type") == L"paragraph" && (def == L"1" || def == L"true")) normal = id;
            styles[id] = std::move(o);
        }
        // Take over what each style leaves to the one it is based on.
        for (auto& [_, s] : styles) {
            std::wstring up = s.based;
            for (int i = 0; i < 20 && !up.empty(); i++) {
                auto it = styles.find(up);
                if (it == styles.end()) break;
                const Style& b = it->second;
                if (s.outline < 0) s.outline = b.outline;
                if (s.numId.empty()) s.numId = b.numId;
                if (s.level < 0) s.level = b.level;
                if (s.bold < 0) s.bold = b.bold;
                if (s.italic < 0) s.italic = b.italic;
                s.mono |= b.mono;
                up = b.based;
            }
        }
    }
    void loadNumbering(const Node& root) {
        std::map<std::wstring, std::wstring> linked;
        for (auto& a : root.kids) {
            auto id = a.attr(L"w:abstractNumId");
            if (a.name == L"w:abstractNum") {
                if (auto s = a.val(L"w:numStyleLink"); !s.empty()) linked[id] = s;
                for (auto& l : a.kids) {
                    int n = toInt(l.attr(L"w:ilvl"), -1);
                    if (l.name != L"w:lvl" || n < 0 || n > 8) continue;
                    Level& o = levels[id][n];
                    if (auto f = l.val(L"w:numFmt"); !f.empty()) o.format = f;
                    o.text = l.val(L"w:lvlText");
                    o.start = toInt(l.val(L"w:start"), 1);
                }
            } else if (a.name == L"w:num") {
                List& o = lists[a.attr(L"w:numId")];
                o.abstract = a.val(L"w:abstractNumId");
                for (auto& v : a.kids)
                    if (auto s = v.val(L"w:startOverride"); v.name == L"w:lvlOverride" && !s.empty()) o.starts[toInt(v.attr(L"w:ilvl"), 0)] = toInt(s, 1);
            }
        }
        for (auto& [_, l] : lists)
            if (auto it = linked.find(l.abstract); it != linked.end())
                if (auto s = styles.find(it->second); s != styles.end())
                    if (auto t = lists.find(s->second.numId); t != lists.end()) l.abstract = t->second.abstract;
    }

    struct Look {
        const Style* style = nullptr;
        int heading = 0;
        std::wstring numId;
        int level = 0;  // in its list
        int depth = 0;  // as it looks
    };
    Look look(const Node& p) const {
        static const Style none;
        Look o;
        auto* pr = p.kid(L"w:pPr");
        auto id = pr ? pr->val(L"w:pStyle") : L"";
        auto it = styles.find(id.empty() ? normal : id);
        o.style = it == styles.end() ? &none : &it->second;
        const Style& s = *o.style;
        int outline = pr ? toInt(pr->val(L"w:outlineLvl"), s.outline) : s.outline;
        if (outline < 0 && s.name.starts_with(L"heading ")) outline = toInt(s.name.substr(8), 10) - 1;
        if (outline < 0 && s.name == L"title") outline = 0;
        if (outline >= 0 && outline < 9) o.heading = std::min(outline + 1, 6);
        o.numId = s.numId, o.level = std::max(s.level, 0);
        if (auto* n = pr ? pr->kid(L"w:numPr") : nullptr) {
            if (auto v = n->val(L"w:numId"); !v.empty()) o.numId = v;
            if (auto v = n->val(L"w:ilvl"); !v.empty() && v != L"0") o.level = toInt(v, 0);
        }
        o.depth = o.level = std::clamp(o.level, 0, 8);
        // "List Bullet 2" is a list of its own, but it looks nested.
        if (s.name.starts_with(L"list ") && s.name[s.name.size() - 2] == L' ' && iswdigit(s.name.back()) && !o.level) o.depth = std::max(s.name.back() - L'1', 0);
        if (!lists.contains(o.numId)) o.numId.clear();
        return o;
    }
    void findTargets(const Node& n) {
        for (auto& k : n.kids) {
            if (k.name == L"w:tbl") continue;
            if (k.name == L"w:p") {
                if (look(k).heading) bookmarks(k, [&](const std::wstring& b) { targets.insert(b); });
            } else findTargets(k);
        }
    }
    template <class F>
    static void bookmarks(const Node& n, F f) {
        for (auto& k : n.kids) {
            if (k.name == L"w:bookmarkStart") f(k.attr(L"w:name"));
            bookmarks(k, f);
        }
    }

    // Counts one paragraph of a numbered list.
    struct Number {
        int value;
        bool bullet;
        std::wstring label;  // as Word shows it
    };
    Number next(const std::wstring& id, int level) {
        List& l = lists[id];
        auto& lv = levels[l.abstract];
        auto [it, fresh] = counts.try_emplace(l.abstract);
        auto& c = it->second;
        if (fresh) c.fill(-1);
        if (!l.used) {
            l.used = true;
            for (auto [n, start] : l.starts)
                if (n >= 0 && n < 9) c[n] = start - 1;
        }
        c[level] = c[level] < 0 ? lv[level].start : c[level] + 1;
        for (int i = level + 1; i < 9; i++) c[i] = -1;
        const Level& me = lv[level];
        Number o{std::max(c[level], 0), me.format == L"bullet" || me.format == L"none", L""};
        if (o.bullet) return o;
        for (size_t i = 0; i < me.text.size(); i++) {
            if (me.text[i] != L'%' || i + 1 >= me.text.size() || me.text[i + 1] < L'1' || me.text[i + 1] > L'9') {
                o.label += me.text[i];
                continue;
            }
            int k = me.text[++i] - L'1';
            o.label += numeral(c[k] < 0 ? lv[k].start : c[k], lv[k].format);
        }
        return o;
    }

    // ---- Reading runs ----

    size_t object(std::wstring s) {
        objects.push_back(std::move(s));
        return objects.size();
    }
    void add(wchar_t c, unsigned f, size_t link, size_t obj = 0) {
        for (auto& x : fields) {
            if (!x.shown) return;
            if (!link) link = x.link;
        }
        if (c == ANCHOR || c == ANCHOR_END) c = 0xFFFD;
        if (link) f &= ~UNDER;  // links look underlined anyway
        line.push_back({c, f, link, obj});
    }
    size_t link(const std::wstring& url) {
        std::wstring o;
        for (wchar_t c : url) {
            const wchar_t* swap = c == L' ' ? L"%20" : c == L'(' ? L"%28" : c == L')' ? L"%29" : c == L'<' ? L"%3C" : c == L'>' ? L"%3E" : c == L'\\' ? L"%5C" : c == L'|' ? L"%7C" : c == L'"' ? L"%22" : nullptr;
            if (swap) o += swap;
            else if (c > 32 && c != ANCHOR && c != ANCHOR_END) o += c;
        }
        if (o.empty()) return 0;
        links.push_back(o);
        return links.size();
    }
    size_t anchor(const std::wstring& name) {
        if (!targets.contains(name)) return 0;
        anchors.push_back(name);
        links.push_back(ANCHOR + std::to_wstring(anchors.size() - 1) + ANCHOR_END);
        return links.size();
    }

    static wchar_t symbol(const Node& n) {
        auto font = lower(n.attr(L"w:font"));
        auto c = (wchar_t)wcstoul(n.attr(L"w:char").c_str(), nullptr, 16);
        if (c < 0xF000 || c > 0xF0FF) return c ? c : 0xFFFD;
        c &= 0xFF;
        static const std::map<int, int> greek{{0x44, 0x394}, {0x46, 0x3A6}, {0x53, 0x3A3}, {0x57, 0x3A9}, {0x61, 0x3B1}, {0x62, 0x3B2}, {0x64, 0x3B4}, {0x66, 0x3C6}, {0x67, 0x3B3},
            {0x68, 0x3B7}, {0x6C, 0x3BB}, {0x6D, 0x3BC}, {0x70, 0x3C0}, {0x71, 0x3B8}, {0x72, 0x3C1}, {0x73, 0x3C3}, {0x74, 0x3C4}, {0x77, 0x3C9}, {0xA3, 0x2264}, {0xA5, 0x221E},
            {0xAE, 0x2192}, {0xB0, 0xB0}, {0xB1, 0xB1}, {0xB3, 0x2265}, {0xB4, 0xD7}, {0xB7, 0x2022}, {0xB8, 0xF7}, {0xB9, 0x2260}, {0xBB, 0x2248}, {0xD6, 0x221A}, {0xE5, 0x2211}};
        static const std::map<int, int> dings{{0x6F, 0x2610}, {0xA8, 0x2610}, {0xFB, 0x2717}, {0xFC, 0x2713}, {0xFD, 0x2612}, {0xFE, 0x2611}, {0xE0, 0x2192}, {0xA7, 0x25AA}};
        auto& m = font == L"symbol" ? greek : dings;
        auto it = m.find(c);
        return font != L"symbol" && !font.starts_with(L"wingdings") ? 0xFFFD : it == m.end() ? 0xFFFD : (wchar_t)it->second;
    }

    unsigned format(const Node& run, unsigned base) const {
        auto* pr = run.kid(L"w:rPr");
        if (!pr) return base;
        const Style* s = nullptr;
        if (auto it = styles.find(pr->val(L"w:rStyle")); it != styles.end()) s = &it->second;
        auto on = [&](const wchar_t* n, int style) {
            int v = toggle(pr, n);
            return v < 0 ? style == 1 : v == 1;
        };
        unsigned f = base;
        if (on(L"w:b", s ? s->bold : -1)) f |= BOLD;
        if (on(L"w:i", s ? s->italic : -1)) f |= ITALIC;
        if (on(L"w:strike", -1) || on(L"w:dstrike", -1)) f |= STRIKE;
        if (on(L"w:u", -1)) f |= UNDER;
        if (on(L"w:highlight", -1)) f |= MARK;
        auto v = pr->val(L"w:vertAlign");
        if (v == L"superscript") f |= SUP;
        if (v == L"subscript") f |= SUB;
        if (monospace(pr) || (s && (s->mono || s->name == L"html code" || s->name == L"verbatim char" || s->name == L"code"))) f |= CODE;
        return f;
    }

    void read(const Node& n, unsigned f, size_t to) {
        const auto& t = n.name;
        if (t == L"w:pPr" || t == L"w:rPr" || t == L"w:del" || t == L"w:moveFrom" || t == L"w:sdtPr") return;
        if (t == L"w:t") {
            for (wchar_t c : n.text) add(c == L'\n' || c == L'\r' ? L' ' : c, f, to);
        } else if (t == L"w:tab") add(L'\t', f, to);
        else if (t == L"w:br" || t == L"w:cr") {
            auto kind = n.attr(L"w:type");
            if (kind != L"page" && kind != L"column") add(L'\n', f, to);
        } else if (t == L"w:noBreakHyphen") add(L'-', f, to);
        else if (t == L"w:sym") add(symbol(n), f, to);
        else if (t == L"w:instrText") {
            if (!fields.empty() && !fields.back().shown) fields.back().code += n.text;
        } else if (t == L"w:fldChar") field(n.attr(L"w:fldCharType"));
        else if (t == L"w:footnoteReference" || t == L"w:endnoteReference") {
            auto id = (t[2] == L'f' ? L"f" : L"e") + n.attr(L"w:id");
            size_t i = std::find(notes.begin(), notes.end(), id) - notes.begin();
            if (i == notes.size()) notes.push_back(id);
            add(L' ', 0, 0, object(L"[^" + std::to_wstring(i + 1) + L"]"));
        } else if (t == L"m:oMath") {
            auto s = math(n);
            std::erase(s, L'$');
            s.erase(0, std::min(s.find_first_not_of(L' '), s.size()));
            while (s.ends_with(L" ")) s.pop_back();
            if (!s.empty()) add(L' ', 0, 0, object(L"$" + s + L"$"));
        } else if (t == L"w:drawing" || t == L"w:pict" || t == L"w:object") {
            size_t before = line.size() + boxes.size();
            auto* in = n.kid(L"wp:inline");
            if (!in) in = n.kid(L"wp:anchor");
            auto* about = in ? in->kid(L"wp:docPr") : nullptr;
            drawing(n, about ? about->attr(L"descr") : L"", to);
            if (before == line.size() + boxes.size() && special(n)) add(L' ', 0, 0, object(L"*(chart or diagram not converted)*"));
        } else if (t == L"mc:AlternateContent") {
            size_t before = line.size() + boxes.size();
            if (auto* c = n.kid(L"mc:Choice")) all(*c, f, to);
            if (auto* c = n.kid(L"mc:Fallback"); c && before == line.size() + boxes.size()) all(*c, f, to);
        } else if (t == L"w:hyperlink") {
            size_t l = 0;
            if (auto it = rels->find(n.attr(L"r:id")); it != rels->end() && !it->second.target.empty()) {
                auto a = n.attr(L"w:anchor");
                l = link(it->second.target + (a.empty() ? L"" : L"#" + a));
            } else l = anchor(n.attr(L"w:anchor"));
            all(n, f, l ? l : to);
        } else if (t == L"w:r") {
            auto* pr = n.kid(L"w:rPr");
            if (toggle(pr, L"w:vanish") != 1) all(n, format(n, f), to);
        } else all(n, f, to);
    }
    void all(const Node& n, unsigned f, size_t to) {
        for (auto& k : n.kids) read(k, f, to);
    }

    void field(const std::wstring& kind) {
        if (kind == L"begin") fields.emplace_back();
        else if (fields.empty()) return;
        else if (kind == L"end") fields.pop_back();
        else if (kind == L"separate") {
            Field& x = fields.back();
            x.shown = true;
            size_t p = x.code.find(L"HYPERLINK"), a = x.code.find(L'"'), b = a == x.code.npos ? a : x.code.find(L'"', a + 1);
            if (p == x.code.npos || b == x.code.npos) return;
            auto s = x.code.substr(a + 1, b - a - 1);
            size_t local = x.code.find(L"\\l");
            x.link = local != x.code.npos && local < a ? anchor(s) : link(s);
        }
    }

    static bool special(const Node& n) {
        if (n.name == L"?:chart" || n.name == L"?:relIds") return true;
        return std::any_of(n.kids.begin(), n.kids.end(), special);
    }
    void drawing(const Node& n, const std::wstring& about, size_t to) {
        if (n.name == L"w:txbxContent") return boxes.push_back(&n);
        if (n.name == L"a:blip") return picture(n.attr(L"r:embed").empty() ? n.attr(L"r:link") : n.attr(L"r:embed"), about, to);
        if (n.name == L"v:imagedata") return picture(n.attr(L"r:id"), about, to);
        if (n.name == L"mc:AlternateContent") {
            size_t before = line.size() + boxes.size();
            if (auto* c = n.kid(L"mc:Choice")) drawing(*c, about, to);
            if (auto* c = n.kid(L"mc:Fallback"); c && before == line.size() + boxes.size()) drawing(*c, about, to);
            return;
        }
        for (auto& k : n.kids) drawing(k, about, to);
    }
    void picture(const std::wstring& id, const std::wstring& about, size_t to) {
        auto it = rels->find(id);
        if (it == rels->end()) return;
        const Rel& r = it->second;
        std::wstring url;
        if (!r.part) {
            // Only addresses on the web: a file share could learn who is reading.
            auto l = lower(r.target);
            if (!l.starts_with(L"http://") && !l.starts_with(L"https://")) return;
            if (size_t k = link(r.target)) url = links[k - 1];
        } else {
            BSTR s = nullptr;
            std::wstring key = SUCCEEDED(r.part->GetRawUri(&s)) ? take(s, 0) : L"";
            auto [at, fresh] = saved.try_emplace(key);
            if (fresh) {
                auto b = pack.bytes(r.part.Get(), MAX_PICTURE);
                size_t dot = key.rfind(L'.');
                std::wstring ext = dot == key.npos ? L"" : lower(key.substr(dot));
                if (b && pictureBytes + b->size() <= MAX_PICTURES && ext.size() > 1 && ext.size() < 6 && std::all_of(ext.begin() + 1, ext.end(), iswalnum)) {
                    pictureBytes += b->size();
                    bool meta = ext == L".emf" || ext == L".wmf";
                    std::wstring name = stem + L"-" + std::to_wstring(result.pictures.size() + 1) + (meta ? L".png" : ext);
                    at->second = pathToLink(L"images/" + name);
                    result.pictures.push_back({name, std::move(*b), meta});
                }
            }
            url = at->second;
        }
        std::wstring alt;
        for (wchar_t c : about) alt += wcschr(L"[]\\`<>*_|\r\n\t", c) || c == ANCHOR || c == ANCHOR_END ? L' ' : c;
        if (alt.find_first_not_of(L' ') == alt.npos) alt = L"Picture";
        add(L' ', 0, to, object(url.empty() ? L"*(picture not converted)*" : L"![" + alt + L"](" + url + L")"));
    }

    // Formulas as LaTeX, for the common shapes; anything else as its text.
    static std::wstring math(const Node& n) {
        const auto& t = n.name;
        if (t == L"m:t") return n.text;
        if (t.ends_with(L"Pr")) return {};
        auto part = [&](const wchar_t* k) {
            auto* p = n.kid(k);
            return p ? math(*p) : std::wstring();
        };
        auto property = [&](const wchar_t* pr, const wchar_t* k, const wchar_t* otherwise) {
            auto* p = n.kid(pr);
            auto* v = p ? p->kid(k) : nullptr;
            return v ? v->attr(L"m:val") : std::wstring(otherwise);
        };
        auto sub = [&] { return L"_{" + part(L"m:sub") + L"}"; };
        auto sup = [&] { return L"^{" + part(L"m:sup") + L"}"; };
        if (t == L"m:f") return L"\\frac{" + part(L"m:num") + L"}{" + part(L"m:den") + L"}";
        if (t == L"m:sSup") return part(L"m:e") + sup();
        if (t == L"m:sSub") return part(L"m:e") + sub();
        if (t == L"m:sSubSup") return part(L"m:e") + sub() + sup();
        if (t == L"m:rad") {
            auto deg = part(L"m:deg");
            return L"\\sqrt" + (deg.empty() ? L"" : L"[" + deg + L"]") + L"{" + part(L"m:e") + L"}";
        }
        if (t == L"m:nary") {
            auto c = property(L"m:naryPr", L"m:chr", L"\x222B");
            auto a = part(L"m:sub"), b = part(L"m:sup");
            return (c == L"\x2211" ? L"\\sum" : c == L"\x220F" ? L"\\prod" : c == L"\x222B" ? L"\\int" : c) + (a.empty() ? L"" : L"_{" + a + L"}") + (b.empty() ? L"" : L"^{" + b + L"}") + L" " + part(L"m:e");
        }
        if (t == L"m:d") {
            std::wstring in;
            for (auto& k : n.kids)
                if (k.name == L"m:e") in += (in.empty() ? L"" : L", ") + math(k);
            return property(L"m:dPr", L"m:begChr", L"(") + in + property(L"m:dPr", L"m:endChr", L")");
        }
        std::wstring o;
        for (auto& k : n.kids) o += math(k);
        return o;
    }

    // ---- Writing text ----

    // `escape` 1 marks everything that could be syntax, except in web addresses,
    // and 2 there too, which stops them being links. With `check` the text is
    // written for reading back, without pictures, notes and addresses.
    std::wstring write(const Text& s, Place where, int escape, bool check) const {
        std::wstring o;
        const size_t n = s.size();
        std::vector<std::pair<unsigned, size_t>> open;  // kind and link number
        auto has = [&](size_t i, const std::pair<unsigned, size_t>& k) { return i < n && (k.first == LINK ? s[i].link == k.second : (s[i].f & k.first) != 0); };
        auto mark = [&](const std::pair<unsigned, size_t>& k, bool end) -> std::wstring {
            switch (k.first) {
                case BOLD: return L"**";
                case ITALIC: return L"*";
                case STRIKE: return L"~~";
                case MARK: return L"==";
                case UNDER: return end ? L"</u>" : L"<u>";
                case SUP: return end ? L"</sup>" : L"<sup>";
                case SUB: return end ? L"</sub>" : L"<sub>";
                default: return end ? L"](" + (check ? L"u" : links[k.second - 1]) + L")" : L"[";
            }
        };
        size_t address = 0;  // end of the web address we are in
        for (size_t i = 0; i <= n;) {
            size_t keep = 0;
            while (keep < open.size() && has(i, open[keep])) keep++;
            while (open.size() > keep) o += mark(open.back(), true), open.pop_back();
            if (i == n) break;
            std::vector<std::pair<size_t, std::pair<unsigned, size_t>>> fresh;
            auto want = [&](std::pair<unsigned, size_t> k) {
                if (std::find(open.begin(), open.end(), k) != open.end()) return;
                size_t e = i;
                while (has(e, k)) e++;
                fresh.push_back({e, k});
            };
            if (s[i].link) want({LINK, s[i].link});
            for (unsigned b : {BOLD, ITALIC, STRIKE, MARK, UNDER, SUP, SUB})
                if (s[i].f & b) want({b, 0});
            // What lasts longest goes outside.
            std::stable_sort(fresh.begin(), fresh.end(), [](auto& a, auto& b) { return a.first > b.first; });
            for (auto& [_, k] : fresh) o += mark(k, false), open.push_back(k);

            if (s[i].obj) {
                if (!check) o += objects[s[i].obj - 1];
                i++;
                continue;
            }
            if (s[i].f & CODE) {
                std::wstring in;
                size_t ticks = 0, most = 0;
                for (size_t l = s[i].link; i < n && s[i].f & CODE && s[i].link == l; i++) {
                    in += s[i].c == L'\t' ? L' ' : s[i].c;
                    ticks = s[i].c == L'`' ? ticks + 1 : 0;
                    most = std::max(most, ticks);
                }
                std::wstring fence(most + 1, L'`'), pad = in.front() == L'`' || in.back() == L'`' ? L" " : L"";
                o += fence + pad + in + pad + fence;
                continue;
            }
            const wchar_t c = s[i].c;
            const bool first = !i || s[i - 1].c == L'\n';
            if (i >= address && escape < 2) {
                std::wstring head;
                for (size_t k = i; k < n && k < i + 8 && !s[k].obj; k++) head += s[k].c;
                if (head.starts_with(L"http://") || head.starts_with(L"https://") || head.starts_with(L"www."))
                    for (address = i; address < n && !space(s[address]) && !s[address].obj;) address++;
            }
            if (c == L'\n') o += where == Place::Para ? L"\\\n" : where == Place::Cell ? L"<br>" : L" ";
            else if (c == L'\t') o += L' ';
            else {
                bool must = c == L'[' && i + 1 < n && s[i + 1].c == L'^';
                if (escape && i >= address) {
                    must |= wcschr(L"\\`*_[]<>&~=^$", c) != nullptr || (c == L'|' && where != Place::Cell) || (first && wcschr(L"#+-:", c));
                    if (escape == 2) must |= (c == L':' && i + 1 < n && s[i + 1].c == L'/') || (c == L'.' && i && s[i - 1].c == L'w');
                    if (c == L'.' || c == L')') {
                        size_t k = i;
                        while (k && iswdigit(s[k - 1].c)) k--;
                        must |= k < i && (!k || s[k - 1].c == L'\n');
                    }
                }
                if (must) o += L'\\';
                o += c;
            }
            i++;
        }
        return o;
    }

    // Writes text with as few escapes as still read back as the same text.
    std::wstring write(Text s, Place where) const {
        trim(s);
        if (where == Place::Heading)
            for (auto& c : s) c.f &= ~BOLD;
        std::wstring want, best;
        for (auto& c : s)
            if (!space(c) && !c.obj) want += c.c;
        const std::pair<int, unsigned> attempts[] = {{0, ~0u}, {1, ~0u}, {2, ~0u}, {1, ~ITALIC}, {2, ~ITALIC}, {2, CODE}, {2, 0}};
        for (auto [escape, looks] : attempts) {
            Text x = s;
            for (auto& c : x) c.f &= looks;
            settle(x);
            auto got = md::plain(md::parse((where == Place::Heading ? L"# " : L"") + write(x, where, escape, true)));
            std::erase_if(got, [](wchar_t c) { return iswspace(c); });
            best = write(x, where, escape, false);
            if (got == want) break;
        }
        if (where == Place::Cell)
            for (size_t p = 0; (p = best.find(L'|', p)) != best.npos; p += 2) best.insert(p, L"\\");
        return best;
    }

    // ---- Blocks ----

    void put(Block::Kind k, std::wstring s) {
        if (k != Block::Item) widths.clear(), numbered.clear();
        if (k == Block::Code && !out.empty() && out.back().kind == k) out.back().text += L"\n" + s;
        else out.push_back({k, std::move(s)});
    }

    void collect(const Node& p, const Look& k) {
        line.clear();
        all(p, k.style->mono && !k.heading ? int(CODE) : 0, 0);
        // A field's own text does not run on; do not let a broken one hide the rest.
        while (!fields.empty() && !fields.back().shown) fields.pop_back();
    }

    void para(const Node& p) {
        const Look k = look(p);
        const auto& style = k.style->name;
        collect(p, k);
        auto text = std::move(line);
        auto after = std::move(boxes);
        line.clear(), boxes.clear();
        if (style.starts_with(L"toc ") && iswdigit(style[4])) {
            if (!toc) put(Block::Other, L"[TOC]");
            toc = true;
            return;
        }
        std::optional<Number> num;
        if (!k.numId.empty()) num = next(k.numId, k.level);
        const bool pictures = std::any_of(text.begin(), text.end(), [](const Ch& c) { return c.obj; });
        const bool empty = std::all_of(text.begin(), text.end(), space);
        const bool named = style == L"html preformatted" || style == L"source code" || style == L"code" || style == L"macro text";
        const bool code = !pictures && !k.heading && !num && (named || (!empty && std::all_of(text.begin(), text.end(), [](const Ch& c) { return space(c) || c.f & CODE; })));
        if (code) {
            std::wstring s;
            for (auto& c : text) s += c.c == L'\t' ? std::wstring(L"    ") : std::wstring(1, c.c);
            if (!empty || (!out.empty() && out.back().kind == Block::Code)) put(Block::Code, s);
        } else if (empty) {
        } else if (k.heading) {
            bookmarks(p, [&](const std::wstring& b) { places.emplace(b, headings); });
            headings++;
            if (num && !num->bullet && !num->label.empty()) {
                Text label;
                for (wchar_t c : num->label + L" ") label.push_back({c});
                text.insert(text.begin(), label.begin(), label.end());
            }
            put(Block::Other, std::wstring(k.heading, L'#') + L" " + write(text, Place::Heading));
        } else if (wchar_t box = tick(text); num || box) {
            item(text, k, num.value_or(Number{0, true, L""}), box);
        } else {
            auto s = write(text, Place::Para);
            if (style == L"quote" || style == L"intense quote" || style == L"block text") {
                for (size_t q = 0; (q = s.find(L'\n', q)) != s.npos; q += 3) s.insert(q + 1, L"> ");
                put(Block::Quote, L"> " + s);
            } else put(Block::Other, s);
        }
        for (auto* b : after) walk(*b);
    }

    // Takes a leading check box off the text.
    static wchar_t tick(Text& s) {
        size_t i = std::find_if(s.begin(), s.end(), [](const Ch& c) { return !space(c); }) - s.begin();
        if (i == s.size() || s[i].obj || s[i].c < 0x2610 || s[i].c > 0x2612) return 0;
        if (std::all_of(s.begin() + i + 1, s.end(), space)) return 0;
        wchar_t c = s[i].c;
        s.erase(s.begin(), s.begin() + i + 1);
        return c;
    }

    void item(const Text& text, const Look& k, const Number& num, wchar_t box) {
        size_t depth = std::min((size_t)k.depth, widths.size());
        widths.resize(depth);
        std::erase_if(numbered, [&](auto& x) { return x.first > depth; });
        std::wstring m = L"- ";
        if (!num.bullet) {
            // Another list straight after one needs another mark, or the two
            // would be numbered as one.
            auto [it, fresh] = numbered.try_emplace(depth);
            Numbered& was = it->second;
            if (!fresh && was.id != k.numId && num.value != was.last + 1) was.mark = was.mark == L'.' ? L')' : L'.';
            was.id = k.numId, was.last = num.value;
            m = std::to_wstring(num.value) + was.mark + L" ";
        } else numbered.erase(depth);
        size_t left = 0;
        for (size_t w : widths) left += w;
        widths.push_back(m.size());
        std::wstring s = (box ? box == 0x2610 ? L"[ ] " : L"[x] " : L"") + write(text, Place::Para);
        put(Block::Item, std::wstring(left, L' ') + m + indented(s, left + m.size()));
    }

    void cell(const Node& n, std::wstring& o, std::vector<const Node*>& after) {
        for (auto& k : n.kids) {
            if (k.name == L"w:p") {
                const Look l = look(k);
                collect(k, l);
                after.insert(after.end(), boxes.begin(), boxes.end());
                boxes.clear();
                std::wstring lead;
                if (!l.numId.empty()) {
                    auto num = next(l.numId, l.level);
                    lead = num.bullet ? L"\x2022 " : num.label.empty() ? L"" : num.label + L" ";
                }
                auto s = write(std::move(line), Place::Cell);
                line.clear();
                if (!s.empty()) o += (o.empty() ? L"" : L"<br>") + lead + s;
            } else if (k.name != L"w:del" && k.name != L"w:moveFrom") cell(k, o, after);
        }
    }
    static void find(const Node& n, std::wstring_view name, std::vector<const Node*>& found) {
        for (auto& k : n.kids) {
            if (k.name == name) found.push_back(&k);
            else if (k.name != L"w:tbl" && k.name != L"w:p") find(k, name, found);
        }
    }
    void table(const Node& t) {
        std::vector<const Node*> rows, after;
        find(t, L"w:tr", rows);
        std::erase_if(rows, [](const Node* r) { auto* p = r->kid(L"w:trPr"); return p && p->kid(L"w:del"); });
        std::vector<std::vector<const Node*>> grid;
        size_t width = 0;
        for (auto* r : rows) {
            std::vector<const Node*> cells, row;
            find(*r, L"w:tc", cells);
            auto* rp = r->kid(L"w:trPr");
            row.assign(std::clamp(rp ? toInt(rp->val(L"w:gridBefore"), 0) : 0, 0, 100), nullptr);
            for (auto* c : cells) {
                auto* p = c->kid(L"w:tcPr");
                row.push_back(c);
                row.insert(row.end(), std::clamp(p ? toInt(p->val(L"w:gridSpan"), 1) : 1, 1, 100) - 1, nullptr);
            }
            width = std::max(width, row.size());
            grid.push_back(std::move(row));
        }
        if (!width) return;
        // A single cell is a frame around ordinary text.
        if (grid.size() == 1 && grid[0].size() == 1) return walk(*grid[0][0]);
        std::wstring o;
        for (size_t r = 0; r < grid.size(); r++) {
            o += r ? L"\n|" : L"|";
            for (size_t c = 0; c < width; c++) {
                std::wstring s;
                if (c < grid[r].size() && grid[r][c]) cell(*grid[r][c], s, after);
                // Headings are bold already.
                if (!r && s.size() > 4 && s.starts_with(L"**") && s.find(L"**", 2) == s.size() - 2 && s[s.size() - 3] != L'*' && s[2] != L'*') s = s.substr(2, s.size() - 4);
                o += (s.empty() ? L" " : L" " + s) + L" |";
            }
            if (!r) {
                o += L"\n|";
                for (size_t c = 0; c < width; c++) o += L" --- |";
            }
        }
        put(Block::Other, o);
        for (auto* b : after) walk(*b);
    }

    void walk(const Node& n) {
        for (auto& k : n.kids) {
            if (k.name == L"w:p") para(k);
            else if (k.name == L"w:tbl") table(k);
            else if (k.name == L"mc:AlternateContent") {
                if (auto* c = k.kid(L"mc:Choice")) walk(*c);
            } else if (k.name != L"w:del" && k.name != L"w:moveFrom") walk(k);
        }
    }

    // Puts the real names of headings into the links to them.
    std::wstring resolve(const std::wstring& s) const {
        if (anchors.empty()) return s;
        auto heads = md::outline(md::parse(s));
        std::wstring o;
        for (size_t i = 0; i < s.size(); i++) {
            if (s[i] != ANCHOR) {
                o += s[i];
                continue;
            }
            size_t e = s.find(ANCHOR_END, i), k = (size_t)_wtoi(s.c_str() + i + 1);
            auto it = places.find(anchors[k]);
            o += L"#";
            if (it != places.end() && heads.size() == headings) o += heads[it->second].slug;
            i = e;
        }
        return o;
    }
};
}  // namespace

Result read(std::string_view bytes, const std::wstring& stem) {
    Result r;
    if (bytes.starts_with("\xD0\xCF\x11\xE0")) return r.error = L"It is protected by a password, or in the old Word format. Open it in Word and save it as an ordinary .docx file.", r;
    const std::wstring bad = L"It is damaged, or not a Word document.";
    Package p;
    if (bytes.size() > UINT_MAX || !p.open(bytes)) return r.error = bad, r;
    Rels own, noteRels[2];
    auto doc = p.xml(Package::find(p.root, L"/officeDocument"), &own);
    auto* body = doc && doc->name == L"w:document" ? doc->kid(L"w:body") : nullptr;
    if (!body) return r.error = bad, r;

    Converter c{p, stem, r};
    if (auto x = p.xml(Package::find(own, L"/styles"))) c.loadStyles(*x);
    if (auto x = p.xml(Package::find(own, L"/numbering"))) c.loadNumbering(*x);
    c.rels = &own;
    c.findTargets(*body);
    c.walk(*body);
    r.text = join(c.out);

    std::optional<Node> notes[2] = {p.xml(Package::find(own, L"/footnotes"), &noteRels[0]), p.xml(Package::find(own, L"/endnotes"), &noteRels[1])};
    for (size_t i = 0; i < c.notes.size(); i++) {  // a note can refer to more notes
        const std::wstring id = c.notes[i];
        const int which = id[0] == L'e';
        c.out.clear(), c.widths.clear(), c.numbered.clear(), c.fields.clear();
        c.rels = &noteRels[which];
        if (notes[which])
            for (auto& n : notes[which]->kids)
                if (n.attr(L"w:id") == id.substr(1)) c.walk(n);
        r.text += (i ? L"\n[^" : L"\n\n[^") + std::to_wstring(i + 1) + L"]: " + indented(join(c.out), 4);
    }
    r.text = c.resolve(r.text);
    if (!r.text.empty()) r.text += L'\n';
    return r;
}

}  // namespace docx
