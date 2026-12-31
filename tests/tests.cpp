// Unit tests for the core. Exit code 1 if anything fails.
#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <thread>

#include "../src/core/docx.h"
#include "../src/core/edit.h"
#include "../src/core/md.h"
#include "../src/core/text.h"
#include "../src/core/visual.h"
#include "zip.h"

static std::atomic<int> passed, failed;

// What each group is working on, so that a hang can be reported.
struct Watch {
    std::mutex lock;
    std::wstring input;
    ULONGLONG since = 0;
};
static Watch watches[10];
static thread_local Watch* watch = watches;
static void working(const std::wstring& s) {
    std::lock_guard g(watch->lock);
    watch->input = s.substr(0, 400);
    watch->since = GetTickCount64();
}
static std::string show(const std::wstring& s) { return toUtf8(s); }
static std::string show(size_t v) { return std::to_string(v); }
static std::string show(int v) { return std::to_string(v); }
static std::string show(bool v) { return v ? "true" : "false"; }

template <class A, class B>
static void eq(const A& got, const B& want, int line) {
    if (A(want) == got) {
        passed++;
        return;
    }
    failed++;
    printf("tests.cpp:%d\n  got:  %s\n  want: %s\n", line, show(got).c_str(), show(A(want)).c_str());
}
#define EQ(a, b) eq(a, b, __LINE__)
#define OK(a) eq(bool(a), true, __LINE__)

static std::wstring H(const wchar_t* s) {
    working(s);
    return md::html(md::parse(s));
}

static void htmlTests() {
    EQ(H(L"# Hi *you* #\n\ntext"), L"<h1 id=\"hi-you\">Hi <em>you</em></h1>\n<p>text</p>\n");
    EQ(H(L"A\n=\nB\n-"), L"<h1 id=\"a\">A</h1>\n<h2 id=\"b\">B</h2>\n");
    EQ(H(L"#no\n####### no"), L"<p>#no\n####### no</p>\n");
    EQ(H(L"***a** b* __c__ snake_case_x"), L"<p><em><strong>a</strong> b</em> <strong>c</strong> snake_case_x</p>\n");
    EQ(H(L"**a *b** c*"), L"<p><em><em>a <em>b</em></em> c</em></p>\n");
    EQ(H(L"a * b * c \\*d\\*"), L"<p>a * b * c *d*</p>\n");
    EQ(H(L"~~s~~ ==m== H~2~O x^2^ <u>u</u>"), L"<p><del>s</del> <mark>m</mark> H<sub>2</sub>O x<sup>2</sup> <u>u</u></p>\n");
    EQ(H(L"x^2 + y^2 and a == b, c == d"), L"<p>x^2 + y^2 and a == b, c == d</p>\n");
    EQ(H(L"`` a`b `` `x*y*` `open"), L"<p><code>a`b</code> <code>x*y*</code> `open</p>\n");
    EQ(H(L"[a **b**](u \"t\") ![p](i.png) [r] [q][r]\n\n[r]: <http://x y> 'T'"),
       L"<p><a href=\"u\" title=\"t\">a <strong>b</strong></a> <img src=\"i.png\" alt=\"p\" /> <a href=\"http://x y\" title=\"T\">r</a> <a href=\"http://x y\" title=\"T\">q</a></p>\n");
    EQ(H(L"[a](b(c)d) [no] (x)"), L"<p><a href=\"b(c)d\">a</a> [no] (x)</p>\n");
    EQ(H(L"see https://x.org/a_b_(c). <a@b.co>"), L"<p>see <a href=\"https://x.org/a_b_(c)\">https://x.org/a_b_(c)</a>. <a href=\"mailto:a@b.co\">a@b.co</a></p>\n");
    EQ(H(L"[https://a.b](https://c.d)"), L"<p><a href=\"https://c.d\">https://a.b</a></p>\n");
    EQ(H(L"a  \nb\\\nc\nd"), L"<p>a<br />\nb<br />\nc\nd</p>\n");
    EQ(H(L"&amp; &copy; &#65; & <b> 1 < 2"), L"<p>&amp; \xA9 A &amp; <b> 1 &lt; 2</p>\n");
    EQ(H(L"$x^2$ costs $5 and $6"), L"<p><span class=\"math\">x^2</span> costs $5 and $6</p>\n");
    EQ(H(L"[a](x?b=1&amp;c=2 \"R&amp;D\")"), L"<p><a href=\"x?b=1&amp;c=2\" title=\"R&amp;D\">a</a></p>\n");
    // Text that only looks like a link definition must not disappear.
    EQ(H(L"[a](u) and [b]: ok"), L"<p><a href=\"u\">a</a> and [b]: ok</p>\n");
    EQ(H(L"[ ]: ok"), L"<p>[ ]: ok</p>\n");
    EQ(H(L"[a\\]b]\n\n[a\\]b]: u"), L"<p><a href=\"u\">a]b</a></p>\n");
    EQ(H(L"[a](x?b=1&c=2)"), L"<p><a href=\"x?b=1&amp;c=2\">a</a></p>\n");
}

static void blockTests() {
    EQ(H(L"```rust x\nlet a = \"<b>\";\n\n```\nafter"), L"<pre><code class=\"language-rust\">let a = &quot;&lt;b&gt;&quot;;\n\n</code></pre>\n<p>after</p>\n");
    EQ(H(L"```\nopen"), L"<pre><code>open\n</code></pre>\n");
    EQ(H(L"    a\n\n      b\n\nc"), L"<pre><code>a\n\n  b\n</code></pre>\n<p>c</p>\n");
    EQ(H(L"> a\nlazy\n> > b\n\nc"), L"<blockquote>\n<p>a\nlazy</p>\n<blockquote>\n<p>b</p>\n</blockquote>\n</blockquote>\n<p>c</p>\n");
    EQ(H(L"> [!NOTE]\n> x"), L"<blockquote class=\"alert note\">\n<p class=\"alert-title\">Note</p>\n<p>x</p>\n</blockquote>\n");
    EQ(H(L"- a\n  - b\n- c"), L"<ul>\n<li>a\n<ul>\n<li>b\n</li>\n</ul>\n</li>\n<li>c\n</li>\n</ul>\n");
    EQ(H(L"3. a\n\n4. b"), L"<ol start=\"3\">\n<li><p>a</p>\n</li>\n<li><p>b</p>\n</li>\n</ol>\n");
    EQ(H(L"- a\n\n  p2\n\nout"), L"<ul>\n<li><p>a</p>\n<p>p2</p>\n</li>\n</ul>\n<p>out</p>\n");
    EQ(H(L"- a\n* b"), L"<ul>\n<li>a\n</li>\n</ul>\n<ul>\n<li>b\n</li>\n</ul>\n");
    EQ(H(L"- ```\n  x\n  ```\ny"), L"<ul>\n<li><pre><code>x\n</code></pre>\n</li>\n</ul>\n<p>y</p>\n");
    EQ(H(L"- [ ] t\n- [x] d"), L"<ul>\n<li class=\"task\"><input type=\"checkbox\" disabled /> t\n</li>\n<li class=\"task\"><input type=\"checkbox\" disabled checked /> d\n</li>\n</ul>\n");
    EQ(H(L"in 1986\n1986. x\n- y"), L"<p>in 1986\n1986. x</p>\n<ul>\n<li>y\n</li>\n</ul>\n");
    EQ(H(L"* * *\n- - -"), L"<hr />\n<hr />\n");
    EQ(H(L"| a | b |\n|:-:|--:|\n| `x\\|y` | |\n| 1 |\n\nz"),
       L"<table>\n<thead>\n<tr><th style=\"text-align:center\">a</th><th style=\"text-align:right\">b</th></tr>\n</thead>\n<tbody>\n"
       L"<tr><td style=\"text-align:center\"><code>x|y</code></td><td style=\"text-align:right\"></td></tr>\n"
       L"<tr><td style=\"text-align:center\">1</td><td style=\"text-align:right\"></td></tr>\n</tbody>\n</table>\n<p>z</p>\n");
    EQ(H(L"<div>\n*a*\n</div>\n\n*b*"), L"<div>\n*a*\n</div>\n<p><em>b</em></p>\n");
    EQ(H(L"---\ntitle: x\n---\n# T"), L"<h1 id=\"t\">T</h1>\n");
    EQ(H(L"a[^1]\n\n[^1]: note"), L"<p>a<sup><a href=\"#fn-1\">1</a></sup></p>\n<hr />\n<ol class=\"footnotes\">\n<li id=\"fn-1\"><p>note</p>\n</li>\n</ol>\n");
    EQ(H(L"$$\nx\n$$"), L"<p class=\"math\">x\n</p>\n");
    // A line that closes its own formula does not open a block.
    EQ(H(L"$$x$$ is\n\ntext\n\n$$y$$"), L"<p><span class=\"math\">x</span> is</p>\n<p>text</p>\n<p class=\"math\">y\n</p>\n");
    // Footnotes are written last, but their headings keep their own names.
    EQ(H(L"[^1]: # In\n\n# Out"), L"<h1 id=\"out\">Out</h1>\n<hr />\n<ol class=\"footnotes\">\n<li id=\"fn-1\"><h1 id=\"in\">In</h1>\n</li>\n</ol>\n");
    EQ(H(L"[TOC]\n\n# A\n## A"), L"<ul class=\"toc\">\n<li class=\"toc1\"><a href=\"#a\">A</a></li>\n<li class=\"toc2\"><a href=\"#a-1\">A</a></li>\n</ul>\n<h1 id=\"a\">A</h1>\n<h2 id=\"a-1\">A</h2>\n");
    EQ(H(L" [toc] \n\n# A"), L"<ul class=\"toc\">\n<li class=\"toc1\"><a href=\"#a\">A</a></li>\n</ul>\n<h1 id=\"a\">A</h1>\n");
    EQ(md::plain(md::parse(L"# T\n\n- **a**\n- [ ] [b](c)\n\n| x | y |\n|---|---|\n| 1 | 2 |")), L"T\n\n- a\n- [ ] b\n\nx\ty\n1\t2\n");
    EQ(md::countWords(L"don't stop - 3 well-known \x4E2D\x6587"), (size_t)6);
    EQ(md::linkAt(md::parse(L"- a [b](c)"), 5), L"c");
}

static std::wstring styled(const std::wstring& src, size_t line, md::Style s) {
    auto l = md::style(md::parse(src))[line];
    std::wstring o;
    for (auto& x : l.spans)
        if (x.style == s) o += (o.empty() ? L"" : L"|") + src.substr(l.start + x.a, x.b - x.a);
    return o;
}

static void styleTests() {
    using enum md::Style;
    std::wstring s = L"# H\xE9 \xD83D\xDE00\nsome **bold** and *it* `x*y*`";
    EQ(styled(s, 0, Marker), L"# ");
    EQ(styled(s, 1, Bold), L"bold");
    EQ(styled(s, 1, Italic), L"it");
    EQ(styled(s, 1, Code), L"x*y*");
    EQ(styled(s, 1, Marker), L"**|**|*|*|`|`");
    EQ(styled(L"==hi== <u>under</u> ~~gone~~ [a](b)", 0, Marker), L"==|==|<u>|</u>|~~|~~|[|](b)");
    EQ(styled(L"> **q**\n> r", 0, Marker), L"> |**|**");
    EQ(styled(L"> a\n> **b\n> c**", 1, Bold), L"b");
    EQ(styled(L"- [x] done", 0, Link), L"[x]");
    EQ(styled(L"```c\n**x**\n```", 1, Bold), L"");
    EQ(styled(L"```c\nx\n```", 2, Dim), L"```");
    EQ(styled(L"| **a** | b |\n|---|---|", 0, Bold), L"a");
    auto l = md::style(md::parse(L"```\na\n```\n\n| a |\n|---|\n\n> q\n\n- x\n\n---\n"));
    EQ((int)l[1].kind, (int)md::LineKind::Code);
    EQ((int)l[4].kind, (int)md::LineKind::Table);
    EQ((int)l[7].kind, (int)md::LineKind::Quote);
    EQ((int)l[9].kind, (int)md::LineKind::List);
    EQ((int)l[11].kind, (int)md::LineKind::Rule);
}

static std::wstring A(const std::wstring& d, const edit::Change& c) {
    std::wstring o = edit::apply(d, c);
    o.insert(c.sel.b, L"]");
    o.insert(c.sel.a, L"[");
    return o;
}
static void editTests() {
    using namespace edit;
    EQ(A(L"one two", toggleWrap(L"one two", {5, 5}, L"**", L"**")), L"one **[two]**");
    EQ(A(L"one **two**", toggleWrap(L"one **two**", {6, 9}, L"**", L"**")), L"one [two]");
    EQ(A(L"**a**", toggleWrap(L"**a**", {2, 3}, L"*", L"*")), L"***[a]***");
    EQ(A(L"***a***", toggleWrap(L"***a***", {3, 4}, L"*", L"*")), L"**[a]**");
    EQ(A(L" a ", toggleWrap(L" a ", {0, 3}, L"`", L"`")), L" `[a]` ");
    EQ(A(L"## x", setHeading(L"## x", {4, 4}, 1)), L"# x[]");
    EQ(A(L"# x", setHeading(L"# x", {3, 3}, 0)), L"x[]");
    EQ(A(L"a\n\nb", toggleList(L"a\n\nb", {0, 4}, Prefix::Ordered)), L"[1. a\n\n2. b]");
    EQ(A(L"- a\n- b", toggleList(L"- a\n- b", {0, 7}, Prefix::Bullet)), L"[a\nb]");
    EQ(A(L"- a", toggleList(L"- a", {3, 3}, Prefix::Task)), L"- [ ] a[]");
    EQ(A(L"1. a\n2. b", indent(L"1. a\n2. b", {9, 9}, false)), L"1. a\n   1. b[]");
    EQ(A(L"1. a\n   1. b", indent(L"1. a\n   1. b", {12, 12}, true)), L"1. a\n2. b[]");
    // Already deeper than the item above asks for.
    EQ(A(L"- a\n    - b", indent(L"- a\n    - b", {11, 11}, false)), L"- a\n    - b[]");
    EQ(A(L"a\nb\nc", *moveLines(L"a\nb\nc", {2, 2}, true)), L"[]b\na\nc");
    EQ(A(L"a\nb\nc", *moveLines(L"a\nb\nc", {2, 3}, false)), L"a\nc\n[b]");
    OK(!moveLines(L"a\nb", {0, 0}, true) && !moveLines(L"a\nb", {3, 3}, false));
    EQ(A(L"a\nb", insertBlock(L"a\nb", {1, 1}, L"X", 1)), L"a\n\nX[]\n\nb");
    EQ(A(L"", insertBlock(L"", {0, 0}, L"X", 0)), L"[]X\n");
    EQ(A(L"- [x] a", *enter(L"- [x] a", {7, 7})), L"- [x] a\n- [ ] []");
    EQ(A(L"  9. a", *enter(L"  9. a", {6, 6})), L"  9. a\n  10. []");
    EQ(A(L"- a\n- ", *enter(L"- a\n- ", {6, 6})), L"- a\n[]");
    OK(!enter(L"plain", {5, 5}));
    EQ(A(L"- [ ] a", *toggleTask(L"- [ ] a", 2)), L"- [[]x] a");
    size_t n;
    EQ(replaceAll(L"Cat cat concat", {L"cat", false, true}, L"dog", n), L"dog dog concat");
    EQ(n, (size_t)2);
    EQ(find(L"abcabc", {L"abc"}, {0, 3}, true)->a, (size_t)3);
    EQ(find(L"abcabc", {L"abc"}, {3, 6}, true)->a, (size_t)0);
    EQ(find(L"abcabc", {L"abc"}, {3, 6}, false)->a, (size_t)0);
    EQ(find(L"abcabc", {L"abc"}, {0, 3}, false)->a, (size_t)3);
}

static void fileTests() {
    for (auto e : {Encoding::Utf8, Encoding::Utf8Bom, Encoding::Utf16Le, Encoding::Utf16Be, Encoding::Ansi})
        for (auto l : {LineEnding::Crlf, LineEnding::Lf, LineEnding::Cr}) {
            std::wstring t = L"caf\xE9\n\x20AC two\n";
            auto d = decode(encode(t, e, l));
            EQ(d.text, t);
            OK(d.encoding == e && d.ending == l);
        }
    bool lossy;
    encode(L"\x4E2D", Encoding::Ansi, LineEnding::Lf, &lossy);
    OK(lossy);
    EQ(decode("").text, L"");
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    fs::path p = fs::path(tmp) / (L"cppmark-test-" + std::to_wstring(GetCurrentProcessId()) + L".md");
    EQ((size_t)writeFile(p, "one"), (size_t)0);
    EQ((size_t)writeFile(p, "two"), (size_t)0);
    OK(readFile(p) == "two");
    SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_READONLY);
    EQ((size_t)writeFile(p, "three"), (size_t)ERROR_ACCESS_DENIED);
    SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
    OK(readFile(p) == "two");
    fs::remove(p);
    EQ(percentDecode(L"a%20b%C3%A9%zz"), L"a b\xE9%zz");
    OK(isNetworkPath(L"//s/x") && isNetworkPath(L"\\\\s\\x") && isNetworkPath(L"/\\s/x") && isNetworkPath(L"\\/s/x"));
    OK(isNetworkPath(L"\\??\\UNC\\s\\x") && isNetworkPath(L"/??/UNC/s/x"));
    OK(!isNetworkPath(L"/x") && !isNetworkPath(L"C:\\x") && !isNetworkPath(L"images/x.png") && !isNetworkPath(L""));
    EQ(fileUrl(L"C:\\a b\\c#1.md"), L"file:///C:/a%20b/c%231.md");
}

static void configTests() {
    Settings s;
    s.theme = L"Dark", s.zoom = 150, s.sidebar = true, s.split = false, s.window = {{1, 2, 900, 700}};
    remember(s.recentFiles, L"C:\\a.md");
    remember(s.recentFiles, L"C:\\b.md");
    remember(s.recentFiles, L"c:\\A.md");
    EQ(s.recentFiles.size(), (size_t)2);
    EQ(Settings::fromIni(s.toIni()).toIni(), s.toIni());
    EQ(Settings::fromIni(L"zoom=abc\nwindow=1\n").toIni(), Settings{}.toIni());
    Theme t = Theme::parse(L"Mine", L"base=Dark\nbackground=#000000\nsize=999\ntext=zz");
    OK(t.background == 0 && t.size == 48 && t.dark && t.text == Theme::builtIn(L"Dark").text);
    OK(fuzzy(L"rdm", L"readme.md") && !fuzzy(L"xyz", L"readme.md") && fuzzy(L"read", L"readme.md") > fuzzy(L"read", L"r-e-a-d.md"));
}

// Word paragraphs and runs, as short as they can be written.
static std::string P(const std::string& runs, const std::string& pr = {}) { return "<w:p>" + (pr.empty() ? pr : "<w:pPr>" + pr + "</w:pPr>") + runs + "</w:p>"; }
static std::string R(const std::string& s, const std::string& pr = {}) { return "<w:r>" + (pr.empty() ? pr : "<w:rPr>" + pr + "</w:rPr>") + "<w:t xml:space=\"preserve\">" + s + "</w:t></w:r>"; }
static std::string item(const std::string& s, int list, int level = 0) {
    return P(R(s), "<w:numPr><w:ilvl w:val=\"" + std::to_string(level) + "\"/><w:numId w:val=\"" + std::to_string(list) + "\"/></w:numPr>");
}
static std::wstring W(const std::string& body, const std::string& rels = {}, std::vector<std::pair<std::string, std::string>> extra = {}) {
    const std::string ns = "<?xml version=\"1.0\"?><w:X xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">";
    auto level = [](int n, const char* format, const char* text) {
        return "<w:lvl w:ilvl=\"" + std::to_string(n) + "\"><w:start w:val=\"1\"/><w:numFmt w:val=\"" + format + "\"/><w:lvlText w:val=\"" + text + "\"/></w:lvl>";
    };
    auto style = [](const char* id, const char* name, const char* rest) {
        return std::string("<w:style w:type=\"paragraph\" w:styleId=\"") + id + "\"><w:name w:val=\"" + name + "\"/>" + rest + "</w:style>";
    };
    extra.push_back({"word/styles.xml", ns + style("H1", "heading 1", "<w:pPr><w:outlineLvl w:val=\"0\"/></w:pPr>") + style("H2", "heading 2", "<w:basedOn w:val=\"H1\"/><w:pPr><w:outlineLvl w:val=\"1\"/></w:pPr>") +
                                            style("Q", "Quote", "") + style("B2", "List Bullet 2", "<w:pPr><w:numPr><w:numId w:val=\"5\"/></w:numPr></w:pPr>") + style("T1", "toc 1", "") + "</w:X>"});
    extra.push_back({"word/numbering.xml", ns + "<w:abstractNum w:abstractNumId=\"0\">" + level(0, "bullet", "o") + level(1, "bullet", "o") + "</w:abstractNum><w:abstractNum w:abstractNumId=\"1\">" +
                                               level(0, "decimal", "%1.") + level(1, "lowerLetter", "%1.%2") + "</w:abstractNum><w:abstractNum w:abstractNumId=\"2\">" + level(0, "upperRoman", "%1.") + level(1, "decimal", "%2)") + "</w:abstractNum><w:abstractNum w:abstractNumId=\"3\">" + level(0, "bullet", "o") +
                                               "</w:abstractNum><w:num w:numId=\"1\"><w:abstractNumId w:val=\"0\"/></w:num><w:num w:numId=\"2\"><w:abstractNumId w:val=\"1\"/></w:num>"
                                               "<w:num w:numId=\"3\"><w:abstractNumId w:val=\"1\"/><w:lvlOverride w:ilvl=\"0\"><w:startOverride w:val=\"1\"/></w:lvlOverride></w:num>"
                                               "<w:num w:numId=\"4\"><w:abstractNumId w:val=\"2\"/></w:num><w:num w:numId=\"5\"><w:abstractNumId w:val=\"3\"/></w:num></w:X>"});
    working(fromUtf8(body));
    auto r = docx::read(makeDocx(body, rels + makeRel("s", "styles", "styles.xml") + makeRel("n", "numbering", "numbering.xml"), extra), L"doc");
    return r.error + r.text;
}
static void wordTests() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return OK(false);
    const std::string b = "<w:b/>", i = "<w:i/>", mono = "<w:rFonts w:ascii=\"Consolas\"/>";
    EQ(W(P(R("Title", b), "<w:pStyle w:val=\"H1\"/>") + P(R("Sub"), "<w:pStyle w:val=\"H2\"/>") + P(R("text"))), L"# Title\n\n## Sub\n\ntext\n");
    EQ(W(P(R("a ") + R("bo", b) + R("ld ", b) + R("both", b + i) + R(" c", "<w:b w:val=\"0\"/>"))), L"a **bold *both*** c\n");
    // Marks go where Markdown accepts them.
    EQ(W(P(R("Note:", b) + R("text"))), L"**Note**:text\n");
    EQ(W(P(R("H") + R("2", "<w:vertAlign w:val=\"subscript\"/>") + R("O ") + R("u", "<w:u w:val=\"single\"/>") + R(" ") + R("s", "<w:strike/>") + R(" ") + R("m", "<w:highlight w:val=\"yellow\"/>"))),
       L"H<sub>2</sub>O <u>u</u> ~~s~~ ==m==\n");
    // Text that looks like Markdown is escaped, and only then.
    EQ(W(P(R("snake_case [TBC] 5 &lt; 6, C:\\dir"))), L"snake_case [TBC] 5 < 6, C:\\dir\n");
    EQ(W(P(R("a *b* &lt;tag&gt;")) + P(R("# no")) + P(R("\\\\server"))), L"a \\*b\\* \\<tag\\>\n\n\\# no\n\n\\\\\\\\server\n");
    EQ(W(P(R("one") + "<w:r><w:br/></w:r>" + R("two") + "<w:r><w:br w:type=\"page\"/></w:r>")), L"one\\\ntwo\n");
    EQ(W(P(R("x = 1;", mono)) + P(R("  y", mono)) + P(R("use ") + R("a`b", mono))), L"```\nx = 1;\n  y\n```\n\nuse ``a`b``\n");
    EQ(W(item("a", 1) + item("b", 1, 1) + item("c", 1) + P(R("p"))), L"- a\n  - b\n- c\n\np\n");
    EQ(W(item("a", 1) + P(R("b"), "<w:pStyle w:val=\"B2\"/>")), L"- a\n  - b\n");
    EQ(W(item("a", 2) + item("b", 2, 1) + item("c", 2) + P(R("p")) + item("d", 2)), L"1. a\n   1. b\n2. c\n\np\n\n3. d\n");
    EQ(W(item("a", 2) + item("b", 2) + item("c", 3)), L"1. a\n2. b\n1) c\n");  // a new list, not number 3
    EQ(W(P(R("Scope"), "<w:pStyle w:val=\"H1\"/><w:numPr><w:numId w:val=\"4\"/></w:numPr>")), L"# I. Scope\n");
    EQ(W(P(R("\xE2\x98\x90 open")) + P(R("\xE2\x98\x92 done"))), L"- [ ] open\n- [x] done\n");
    EQ(W(P(R("a"), "<w:pStyle w:val=\"Q\"/>") + P(R("b"), "<w:pStyle w:val=\"Q\"/>")), L"> a\n>\n> b\n");
    auto cell = [](const std::string& in, const char* pr = "") { return std::string("<w:tc><w:tcPr>") + pr + "</w:tcPr>" + in + "</w:tc>"; };
    EQ(W("<w:tbl><w:tr>" + cell(P(R("A", b))) + cell(P(R("B|C"))) + "</w:tr><w:tr>" + cell(P(R("1")) + P(R("2"))) + cell(P("")) + "</w:tr><w:tr>" + cell(P(R("wide")), "<w:gridSpan w:val=\"2\"/>") + "</w:tr></w:tbl>"),
       L"| A | B\\|C |\n| --- | --- |\n| 1<br>2 |  |\n| wide |  |\n");
    EQ(W("<w:tbl><w:tr>" + cell(P(R("boxed"))) + "</w:tr></w:tbl>"), L"boxed\n");
    // Accepted insertions stay and deletions go.
    EQ(W(P("<w:ins>" + R("new") + "</w:ins><w:del>" + R("old") + "</w:del>" + R("hid", "<w:vanish/>"))), L"new\n");
    EQ(W(P("<w:hyperlink r:id=\"l\">" + R("site") + "</w:hyperlink> " + "<w:hyperlink w:anchor=\"_T\">" + R("see") + "</w:hyperlink>") + P("<w:bookmarkStart w:name=\"_T\"/>" + R("My Part"), "<w:pStyle w:val=\"H1\"/>"),
         makeRel("l", "hyperlink", "https://x.org/a(b)", true)),
       L"[site](https://x.org/a%28b%29)[see](#my-part)\n\n# My Part\n");
    auto field = [](const char* k) { return std::string("<w:r><w:fldChar w:fldCharType=\"") + k + "\"/></w:r>"; };
    EQ(W(P(field("begin") + "<w:r><w:instrText> HYPERLINK \"http://a.b\" </w:instrText></w:r>" + field("separate") + R("go") + field("end") + R("!"))), L"[go](http://a.b)!\n");
    EQ(W(P(field("begin")) + P(R("still here"))), L"still here\n");  // a broken field
    EQ(W(P(R("Scope 1"), "<w:pStyle w:val=\"T1\"/>") + P(R("Work 2"), "<w:pStyle w:val=\"T1\"/>")), L"[TOC]\n");
    EQ(W(P("<m:oMath><m:f><m:num><m:r><m:t>a</m:t></m:r></m:num><m:den><m:sSup><m:e><m:r><m:t>b</m:t></m:r></m:e><m:sup><m:r><m:t>2</m:t></m:r></m:sup></m:sSup></m:den></m:f></m:oMath>")), L"$\\frac{a}{b^{2}}$\n");
    const std::string ns = "<?xml version=\"1.0\"?><w:footnotes xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:footnote w:id=\"7\">";
    EQ(W(P(R("a") + "<w:r><w:footnoteReference w:id=\"7\"/></w:r>"), makeRel("f", "footnotes", "footnotes.xml"), {{"word/footnotes.xml", ns + P(R("note")) + P(R("more")) + "</w:footnote></w:footnotes>"}}),
       L"a[^1]\n\n[^1]: note\n\n    more\n");
    const std::string pic = P("<w:r><w:drawing><a:blip r:embed=\"p\"/></w:drawing></w:r>");
    auto r = docx::read(makeDocx(pic + pic, makeRel("p", "image", "media/x.png"), {{"word/media/x.png", "PNGDATA"}}), L"My doc");
    EQ(r.text, L"![Picture](images/My%20doc-1.png)\n\n![Picture](images/My%20doc-1.png)\n");
    OK(r.pictures.size() == 1 && r.pictures[0].name == L"My doc-1.png" && r.pictures[0].bytes == "PNGDATA");
    // A linked picture on a file share must not be asked for.
    EQ(W(P(R("x") + "<w:r><w:drawing><a:blip r:link=\"p\"/></w:drawing></w:r>"), makeRel("p", "image", "file://server/x.png", true)), L"x\n");
    for (std::string bad : {std::string(), std::string("text"), std::string("PK\x03\x04"), std::string("\xD0\xCF\x11\xE0"), makeZip({{"a", "b"}}), makeDocx("<w:p>"), makeDocx(P("")).substr(0, 700)}) OK(!docx::read(bad, L"x").error.empty());
    std::string deep;
    for (int k = 0; k < 5000; k++) deep += "<w:sdt>";
    OK(!docx::read(makeDocx(deep), L"x").error.empty());
    OK(isDocument(L"C:\\a.docx") && !isDocument(L"C:\\~$a.docx"));
    // Any text must come out as it went in.
    const char* bits[] = {"*", "**", "_", "`", "#", " ", " ", "a", "word", "[", "]", "(", ")", "!", "|", "&lt;", "&gt;", "&amp;", "&amp;amp;", "$", "=", "==", "~", "~~", "^", "\\", "-", "+", "1.", ":", "http://a.b", "[^1]", "\xC3\xA9"};
    unsigned x = 7;
    auto next = [&](size_t n) { return (x = x * 1103515245 + 12345) / 65536 % n; };
    for (int file = 0; file < 30; file++) {
        std::string body;
        std::vector<std::wstring> want;
        for (int k = 0; k < 100; k++) {
            std::string runs, plain;
            for (int j = 0; j < 8; j++) {
                std::string t = bits[next(std::size(bits))];
                plain += t;
                runs += R(t, std::string(next(3) ? "" : b) + (next(3) ? "" : i));
            }
            for (auto [from, to] : {std::pair{"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}})
                for (size_t p = 0; (p = plain.find(from, p)) != plain.npos; p++) plain.replace(p, strlen(from), to);
            std::erase(plain, ' ');
            if (plain.empty()) continue;
            body += P(runs);
            want.push_back(fromUtf8(plain));
        }
        auto text = W(body);
        size_t at = 0;
        for (auto& w : want) {
            size_t e = std::min(text.find(L"\n\n", at), text.size());
            auto got = md::plain(md::parse(text.substr(at, e - at)));
            std::erase(got, L' '), std::erase(got, L'\n');
            EQ(got, w);
            at = std::min(e + 2, text.size());
        }
        EQ(at, text.size());
    }
    CoUninitialize();
}

// ---- Editing on the page ----------------------------------------------------

// Sources are written with "\xA6" at the caret, or at both ends of a selection.
static visual::State S(std::wstring s) {
    size_t a = s.find(L'\xA6');
    s.erase(a, 1);
    size_t b = s.find(L'\xA6');
    if (b != s.npos) s.erase(b, 1);
    else b = a;
    return {s, {a, b}, {}};
}
static std::wstring show(const visual::State& s) {
    std::wstring o = s.text;
    if (s.sel.a != s.sel.b) o.insert(s.sel.b, L"\xA6");
    return o.insert(s.sel.a, L"\xA6");
}
struct Page {
    md::Doc doc;
    md::Rendered view;
    Page(const visual::State& s) : doc(md::parse(s.text)), view(md::rtf(doc, {}, 9000, {}, s.sel.b)) {}
    operator visual::Page() const { return {doc, view}; }
};
template <class F>
static visual::State edited(const visual::State& s, F f) {
    working(s.text);
    return f(visual::Page(Page(s)), s);
}
// Keys: \n Enter, \b Backspace, \x7F Delete, \t Tab, \x01 Shift+Tab, \x02 bold,
// \x03 italic, \x04 Ctrl+Enter, \x05 Shift+Enter; anything else is typed.
static visual::State press(visual::State s, std::wstring_view keys) {
    for (wchar_t k : keys) {
        Page g(s);
        working(s.text);
        switch (k) {
            case L'\n': s = visual::enter(g, s, false); break;
            case L'\b': s = visual::backspace(g, s, false); break;
            case L'\x7F': s = visual::del(g, s, false); break;
            case L'\t': s = visual::tab(g, s, false); break;
            case 1: s = visual::tab(g, s, true); break;
            case 2: s = visual::style(g, s, md::IK::Strong).value_or(s); break;
            case 3: s = visual::style(g, s, md::IK::Em).value_or(s); break;
            case 4: s = visual::leave(g, s); break;
            case 5: s = visual::enter(g, s, true); break;
            default: s = visual::type(g, s, std::wstring(1, k));
        }
    }
    return s;
}
static std::wstring K(const wchar_t* s, std::wstring_view keys) { return show(press(S(s), keys)); }

static void visualTests() {
    // Paragraphs
    EQ(K(L"\xA6", L"ab c"), L"ab c\xA6");
    EQ(K(L"a\xA6", L"\nb"), L"a\n\nb\xA6");
    EQ(K(L"a\xA6\n", L"\nb"), L"a\n\nb\xA6\n");
    EQ(K(L"a\xA6\n\nz", L"\nb"), L"a\n\nb\xA6\n\nz");
    EQ(K(L"a\xA6\n# z", L"\nb"), L"a\n\nb\xA6\n\n# z");
    EQ(K(L"a\xA6", L"\n\nb"), L"a\n\n\n\nb\xA6");
    EQ(K(L"a\xA6", L"\n\b"), L"a\xA6");
    EQ(K(L"a\xA6", L"\n\n\b\b"), L"a\xA6");
    EQ(K(L"ab \xA6 cd", L"\n"), L"ab\n\n\xA6" L"cd");
    EQ(K(L"a\n\n\xA6z", L"\n"), L"a\n\n\n\n\xA6z");
    EQ(K(L"a\n\n\xA6z", L"\b"), L"a\xA6z");
    EQ(K(L"a\xA6\n\nz", L"\x7F"), L"a\xA6z");
    EQ(K(L"a\xA6\n\n## z", L"\x7F"), L"a\xA6z");
    EQ(K(L"a\xA6\nb", L"\x7F"), L"a\xA6" L"b");
    EQ(K(L"a\xA6 1. b", L"\n"), L"a\n\n\xA6" L"1\\. b");
    EQ(K(L"a\xA6# b", L"\n"), L"a\n\n\xA6\\# b");
    EQ(K(L"a\n\n[r]: u\n\n\xA6z", L"\b"), L"a\xA6z\n\n[r]: u\n");  // the hidden definition stays
    // Styles
    EQ(K(L"a **b\xA6**", L"c"), L"a **bc\xA6**");
    EQ(K(L"a **b\xA6** d", L" c"), L"a **b c\xA6** d");
    EQ(K(L"a **b\xA6**", L" "), L"a **b** \xA6");
    EQ(K(L"***b\xA6***", L" c"), L"***b c\xA6***");
    EQ(K(L"**b\xA6**", L"\b"), L"\xA6");
    EQ(K(L"**b c\xA6**", L"\b"), L"**b** \xA6");
    EQ(K(L"**b c\xA6**", L"\bd"), L"**b d\xA6**");
    EQ(K(L"**b\xA6" L"c**", L"\n"), L"**b**\n\n**\xA6" L"c**");
    EQ(K(L"**bc\xA6**", L"\nd"), L"**bc**\n\nd\xA6");
    EQ(K(L"**a\xA6" L"b** c *d\xA6" L"e*", L"\b"), L"**a\xA6***e*");
    EQ(K(L"**a\xA6" L"b** c **d\xA6" L"e**", L"\b"), L"**a\xA6" L"e**");
    EQ(K(L"**\xA6" L"a\xA6 b**", L"\b"), L"\xA6 **b**");
    EQ(K(L"a \xA6two\xA6 c", L"\x02"), L"a **\xA6two\xA6** c");
    EQ(K(L"a **\xA6two\xA6** c", L"\x02"), L"a \xA6two\xA6 c");
    EQ(K(L"**one \xA6two\xA6 three**", L"\x02"), L"**one** \xA6two\xA6 **three**");
    EQ(K(L"\xA6" L"a **b\xA6** c", L"\x02"), L"**\xA6" L"a b\xA6** c");
    EQ(K(L"a **\xA6two\xA6** c", L"\x03"), L"a ***\xA6two\xA6*** c");
    EQ(K(L"\xA6one\n\ntwo\xA6", L"\x02"), L"**\xA6one**\n\n**two\xA6**");
    EQ(K(L"a **\xA6two\xA6** c", L"x y"), L"a **x y\xA6** c");
    EQ(K(L"on\xA6" L"e two", L"\x02"), L"**on\xA6" L"e** two");
    EQ(K(L"a \xA6", L"\x02xy\x02z"), L"a **xy**z\xA6");
    EQ(K(L"a \xA6", L"\x02x y"), L"a **x y\xA6**");
    EQ(K(L"[a\xA6](u)", L"b"), L"[a](u)b\xA6");
    EQ(K(L"[ab\xA6](u)", L"\bc"), L"[a](u)c\xA6");
    // Typed Markdown works too
    EQ(K(L"\xA6", L"# T\nx"), L"# T\n\nx\xA6");
    EQ(K(L"\xA6", L"- a\nb"), L"- a\n- b\xA6");
    EQ(K(L"\xA6", L"**b** c"), L"**b** c\xA6");
    EQ(K(L"\xA6\n\nz", L"```x\ny"), L"```\nx\ny\xA6\n```\n\nz");
    // Headings
    EQ(K(L"# T\xA6", L"\n"), L"# T\n\n\xA6");
    EQ(K(L"# \xA6T", L"\b"), L"\xA6T");
    EQ(K(L"# a\xA6" L"b ##", L"\n"), L"# a\n\n\xA6" L"b");
    EQ(K(L"T\xA6\n===", L"\nx"), L"# T\n\nx\xA6");
    // Lists
    EQ(K(L"- a\xA6\n- c", L"\nb"), L"- a\n- b\xA6\n- c");
    EQ(K(L"9. a\xA6", L"\nb"), L"9. a\n10. b\xA6");
    EQ(K(L"- [x] a\xA6", L"\nb"), L"- [x] a\n- [ ] b\xA6");
    EQ(K(L"- a\xA6", L"\n\nb"), L"- a\n\nb\xA6");
    EQ(K(L"- a\n  - b\xA6", L"\n\nc"), L"- a\n  - b\n- c\xA6");
    EQ(K(L"- a\n- b\xA6", L"\t"), L"- a\n  - b\xA6");
    EQ(K(L"- a\xA6", L"\t"), L"- a\xA6");
    EQ(K(L"- a\n  - b\xA6", L"\x01"), L"- a\n- b\xA6");
    EQ(K(L"- a\n- \xA6" L"b\n- c", L"\b"), L"- a\n\n\xA6" L"b\n\n- c");
    EQ(K(L"- a\n- b\xA6", L"\b\bc"), L"- a\n\nc\xA6");
    EQ(K(L"a\n\n- \xA6" L"b", L"\b\b"), L"a\xA6" L"b");
    // Quotes
    EQ(K(L"> a\xA6", L"\nb"), L"> a\n>\n> b\xA6");
    EQ(K(L"> a\xA6", L"\n\nb"), L"> a\n\nb\xA6");
    EQ(K(L"> \xA6" L"a", L"\b"), L"\xA6" L"a");
    EQ(K(L"> [!NOTE]\n> \xA6", L"x"), L"> [!NOTE]\n> x\xA6");
    EQ(K(L"> - a\xA6", L"\nb"), L"> - a\n> - b\xA6");
    // Code
    EQ(K(L"```\na\xA6\n```", L"\n b"), L"```\na\n b\xA6\n```");
    EQ(K(L"- ```\n  a\xA6\n  ```", L"\nb"), L"- ```\n  a\n  b\xA6\n  ```");
    EQ(K(L"```\na\xA6\n```\n", L"\x04z"), L"```\na\n```\n\nz\xA6\n");
    EQ(K(L"```\na\n```\xA6", L""), L"```\na\n```\xA6");
    // Tables
    EQ(K(L"| a\xA6 | b |\n|---|---|\n| 1 | 2 |", L"|x"), L"| a\\|x\xA6 | b |\n|---|---|\n| 1 | 2 |");
    EQ(K(L"| a\xA6 | b |\n|---|---|\n| 1 | 2 |", L" c"), L"| a c\xA6 | b |\n|---|---|\n| 1 | 2 |");
    EQ(K(L"| a\xA6 | b |\n|---|---|\n| 1 | 2 |", L"\nx"), L"| a | b |\n|---|---|\n| 1x\xA6 | 2 |");
    EQ(K(L"| a | b |\n|---|---|\n| 1 | 2\xA6 |", L"\tx"), L"| a | b |\n|---|---|\n| 1 | 2 |\n| x\xA6 |  |");
    EQ(K(L"| a | b |\n|---|---|\n| 1\xA6 |", L"\tx"), L"| a | b |\n|---|---|\n| 1 | x\xA6 |");
    EQ(K(L"| a | b |\n|---|---|\n| \xA6" L"1 | 2\xA6 |", L"\b"), L"| a | b |\n|---|---|\n| \xA6 |  |");
    auto T = [](const wchar_t* s, visual::Table t) { return show(edited(S(s), [&](auto g, auto& x) { return visual::table(g, x, t); })); };
    EQ(T(L"| a\xA6 | b |\n|---|---|\n| 1 | 2 |", visual::Table::RowBelow), L"| a | b |\n|---|---|\n| \xA6 |  |\n| 1 | 2 |");
    EQ(T(L"| a | b |\n|---|---|\n| 1\xA6 | 2 |", visual::Table::DeleteRow), L"| a\xA6 | b |\n|---|---|");
    EQ(T(L"| a\xA6 | b |\n|---|---|\n| 1 | 2 |", visual::Table::DeleteColumn), L"|\xA6 b |\n|---|\n| 2 |");
    OK(md::parse(edited(S(L"| a\xA6 | b |\n|---|---|\n| 1 | 2 |"), [](auto g, auto& x) { return visual::table(g, x, visual::Table::ColumnRight); }).text).blocks[0].cells[1].size() == 3);
    // Selections over several blocks
    EQ(K(L"a\xA6" L"b\n\n| x |\n|---|\n\nc\xA6" L"d", L"\b"), L"a\xA6" L"d");
    EQ(K(L"# a\xA6" L"b\n\n- c\n- d\xA6" L"e", L"\b"), L"# a\xA6" L"e");
    EQ(K(L"\xA6" L"a\n\n# \xA6" L"b", L"\b"), L"# \xA6" L"b");
    // Commands
    auto C = [](const wchar_t* s, auto f) { return show(edited(S(s), f)); };
    using edit::Prefix;
    EQ(C(L"a\nb\xA6", [](auto g, auto& s) { return visual::heading(g, s, 2); }), L"## a b\xA6");
    EQ(C(L"- a\xA6", [](auto g, auto& s) { return visual::heading(g, s, 1); }), L"- # a\xA6");
    EQ(C(L"### a\xA6", [](auto g, auto& s) { return visual::heading(g, s, 0); }), L"a\xA6");
    EQ(C(L"a\n\n\xA6", [](auto g, auto& s) { return visual::heading(g, s, 1); }), L"a\n\n# \xA6");
    EQ(C(L"\xA6" L"a\n\nb\n\nc\xA6", [](auto g, auto& s) { return visual::list(g, s, Prefix::Ordered); }), L"1. \xA6" L"a\n2. b\n3. c\xA6");
    EQ(C(L"- \xA6" L"a\n- b\xA6", [](auto g, auto& s) { return visual::list(g, s, Prefix::Bullet); }), L"\xA6" L"a\n\nb\xA6");
    EQ(C(L"- a\xA6", [](auto g, auto& s) { return visual::list(g, s, Prefix::Task); }), L"- [ ] a\xA6");
    EQ(C(L"a\n\nb\xA6", [](auto g, auto& s) { return visual::quote(g, s); }), L"a\n\n> b\xA6");
    EQ(C(L"> a\n>\n> b\xA6", [](auto g, auto& s) { return visual::quote(g, s); }), L"a\n\nb\xA6");
    EQ(C(L"a\n\nb\xA6", [](auto g, auto& s) { return visual::move(g, s, true); }), L"b\xA6\n\na");
    EQ(C(L"- a\xA6\n- b", [](auto g, auto& s) { return visual::move(g, s, false); }), L"- b\n- a\xA6");
    EQ(C(L"see \xA6this\xA6", [](auto g, auto& s) { return visual::link(g, s, L"u"); }), L"see [this](u)\xA6");
    EQ(C(L"\xA6\n\nz", [](auto g, auto& s) { return visual::paste(g, s, L"# T\n\n- a\n"); }), L"# T\n\n- a\xA6\n\nz");
    EQ(C(L"- a\xA6", [](auto g, auto& s) { return visual::paste(g, s, L"b c"); }), L"- ab c\xA6");
    auto Y = [](const wchar_t* s) { auto x = S(s); return visual::copy(Page(x), x.sel); };
    EQ(Y(L"a **b\xA6" L"c** d\xA6" L"e"), L"**c** d");
    EQ(Y(L"a **\xA6" L"bc\xA6** d"), L"**bc**");
}

// Editing anywhere on a page changes what was edited and nothing else.
static void visualEverywhere() {
    const std::wstring src =
        L"# Ti *tle*\n\nSome **bold *both* x** and `co de` ~~s~~ [li **n**k](u) a\\*b &amp; H~2~O.\nsecond line  \nthird\\\nfourth\n\n- one\n- [x] two **b**\n  - deep\n  - \n\n"
        L"1. n\n\n2. m\n\n> quo *te*\n> more\n>\n> last\n\n> [!TIP]\n> tip\n\n| a | **b** |\n|---|:-:|\n| `x\\|y` | |\n| 1 |\n\n```c\nint x;\n\n  y\n```\n\nSet\n===\n\n---\n\n<div>\nh\n</div>\n\n$$\nq\n$$\n\nf[^1] \xD83D\xDE00 end\n\n[^1]: note\n";
    visual::State base{src, {0, 0}, {}};
    Page g(base);
    auto& r = g.view;
    EQ(r.text.size(), r.length);
    for (auto& s : r.map) OK(s.view + s.vlen <= r.length && s.src + s.slen <= src.size());
    for (size_t i = 1; i < r.map.size(); i++) OK(r.map[i].src >= r.map[i - 1].src && r.map[i].view >= r.map[i - 1].view + r.map[i - 1].vlen);
    for (size_t v = 0; v <= r.length; v++) {
        if (!visual::onText(r, v)) continue;
        if (v < r.length && r.text[v] >= 0xDC00 && r.text[v] < 0xE000) continue;
        // Nowhere to stop inside something that goes as a whole.
        if (std::any_of(r.map.begin(), r.map.end(), [&](const md::Seg& q) { return q.vlen != q.slen && q.view < v && v < q.view + q.vlen; })) continue;
        size_t p = visual::toSource(r, v, true);
        const size_t shown = visual::toView(r, p);
        if (shown != v) printf("position %zu came back as %zu\n", v, shown);
        OK(shown == v);
        visual::State s{src, {p, p}, {}};
        auto leaf = std::upper_bound(r.map.begin(), r.map.end(), p, [](size_t x, const md::Seg& q) { return x < q.src; })[-1].leaf;
        const bool solid = r.leaves[leaf].kind == md::LeafKind::Solid;
        const auto where = L"at " + std::to_wstring(v) + L": ";
        auto want = [&](const std::wstring& got, const std::wstring& expected) {
            if (got == expected) return OK(true);
            size_t d = 0;
            while (d < got.size() && d < expected.size() && got[d] == expected[d]) d++;
            size_t k = d > 15 ? d - 15 : 0;
            EQ(where + got.substr(k, 40), where + expected.substr(k, 40));
        };
        // Raw HTML is only that while its line starts with the tag.
        const bool tag = src.substr(p, 5) == L"<div>";
        if (!solid && !tag && r.leaves[leaf].kind != md::LeafKind::Blank) {
            working(where);
            auto t = visual::type(g, s, L"x");
            want(Page(t).view.text, r.text.substr(0, v) + L"x" + r.text.substr(v));
            EQ(visual::toView(Page(t).view, t.sel.b), v + 1);
            // Back to exactly where it was.
            auto u = visual::backspace(Page(t), t, false);
            want(Page(u).view.text, r.text);
        }
        // Text is never lost by Enter, wherever it is pressed.
        auto letters = [](const std::wstring& x) {
            std::wstring o;
            for (wchar_t c : x)
                if (iswalpha(c) || (c >= 0xD800 && c < 0xE000)) o += c;
            return o;
        };
        auto e = visual::enter(g, s, false);
        want(letters(Page(e).view.text), letters(r.text));
        // A selection from here on, deleted. Bullets and titles are not text.
        auto own = [](const md::Rendered& page, size_t a, size_t b) {
            std::wstring o;
            for (auto& q : page.map)
                for (size_t i = q.view; i < q.view + q.vlen; i++)
                    if ((i < a || i >= b) && iswalpha(page.text[i])) o += page.text[i];
            return o;
        };
        for (size_t n : {1, 7, 40}) {
            edit::Sel w = visual::toSource(r, edit::Sel{v, std::min(v + n, r.length)}, src.size());
            if (w.a >= w.b) continue;
            visual::State q{src, w, {}};
            auto o = visual::backspace(g, q, false);
            OK(o.sel.b <= o.text.size());
            want(own(Page(o).view, 0, 0), own(r, v, v + n));
        }
    }
}
// No command may crash or lose its place, whatever the source and selection.
static void visualRandom(const std::wstring& s, unsigned& x) {
    auto next = [&](size_t n) { return (x = x * 1103515245 + 12345) / 65536 % n; };
    size_t a = next(s.size() + 1), b = next(3) ? a : next(s.size() + 1);
    visual::State t{s, {std::min(a, b), std::max(a, b)}, {}};
    for (int k = 0; k < 4; k++) {
        Page g(t);
        const auto before = t;
        const int op = (int)next(14);
        switch (op) {
            case 0: t = visual::type(g, t, L"x"); break;
            case 1: t = visual::type(g, t, L" "); break;
            case 2: t = visual::enter(g, t, false); break;
            case 3: t = visual::backspace(g, t, next(2)); break;
            case 4: t = visual::del(g, t, next(2)); break;
            case 5: t = visual::tab(g, t, next(2)); break;
            case 6: t = visual::style(g, t, next(2) ? md::IK::Strong : md::IK::Under).value_or(t); break;
            case 7: t = visual::heading(g, t, (int)next(4)); break;
            case 8: t = visual::list(g, t, edit::Prefix(1 + next(3))); break;
            case 9: t = visual::quote(g, t); break;
            case 10: t = visual::table(g, t, visual::Table(next(4))); break;
            case 11: t = visual::move(g, t, next(2)); break;
            case 12: visual::copy(g, t.sel), t = visual::paste(g, t, L"p\n\n- q"); break;
            case 13: t = visual::link(g, t, L"u"), t = visual::block(Page(t), t, L"---", 3); break;
        }
        if (t.sel.a > t.sel.b || t.sel.b > t.text.size()) {
            printf("selection %zu..%zu of %zu after step %d from:\n%s\n", t.sel.a, t.sel.b, t.text.size(), op, toUtf8(before.text).c_str());
            return OK(false);
        }
    }
}

// Every operation on one input; crashes and hangs are what is looked for.
static void everything(const std::wstring& s) {
    working(s);
    auto d = md::parse(s);
    md::html(d), md::plain(d), md::rtf(d, {}, 9000, {}), md::rtf(d, {}, 9000, {}, s.size() / 2);
    for (auto& l : md::style(d))
        for (auto& x : l.spans)
            if (x.a >= x.b || x.b > l.len) {
                OK(false);
                return;
            }
}
static void hostileTests() {
#ifdef _DEBUG
    const ULONGLONG limit = 12000;  // unoptimised, with checked iterators
#else
    const ULONGLONG limit = 3000;
#endif
    for (auto s : {L"", L"\n\n", L"#", L"# #", L"**", L"`", L"$$", L"$", L"==", L"<u>", L"</u><u>", L"> [!NOTE]", L"> [!NOTE]\n> x", L"|\n|-", L"|\n-", L"- \n  - ```\n",
                   L"\xD83D\xDE00**\xD83D\xDE00**", L"[", L"[]()", L"![](", L"[^]:", L"[^a]:", L"[a]:", L"---", L"---\n---", L"-", L"-\n\n  a", L"1.", L"\t- a\n\t\t- b", L"&#x;", L"<", L"\\"})
        everything(s);
    auto rep = [](const wchar_t* s, int n) {
        std::wstring o;
        while (n--) o += s;
        return o;
    };
    for (auto s : {L"> ", L"- ", L"[", L"![", L"*a ", L"*a **b ", L"a** ", L"_a_*b*", L"`a``b", L"<a", L"^a", L"$a", L"[a](", L"<u>", L"| a ", L"- a\n", L"> a\n", L"a\n", L"[^a]: b\n", L"\\", L"==a "}) {
        auto t0 = GetTickCount64();
        everything(rep(s, 5000) + L"x");
        auto ms = GetTickCount64() - t0;
        if (ms > 200) printf("slow: \"%s\" took %llu ms\n", toUtf8(s).c_str(), ms);
        OK(ms <= limit);
    }
}
// Random mixtures of syntax, always the same ones.
static void randomTests(unsigned x, int count) {
    unsigned y = x;
    const wchar_t* bits[] = {L"*", L"**", L"_", L"`", L"```\n", L"\n", L"\n\n", L"> ", L"- ", L"1. ", L"    ", L"\t", L"[", L"]", L"(", L")", L"!", L"<u>", L"</u>", L"|", L"|-|\n", L"#", L" ",
                             L"a", L"word ", L"$", L"$$", L"==", L"~~", L"~", L"^", L"[^a]", L"[^a]: ", L"[r]: x\n", L"---\n", L"\\", L"&amp;", L"http://a.b", L"[ ] ", L"<div>", L"\xD83D\xDE00"};
    for (int i = 0; i < count; i++) {
        std::wstring s;
        for (int k = 0; k < 24; k++) s += bits[(x = x * 1103515245 + 12345) / 65536 % std::size(bits)];
        everything(s);
        if (i % 4 == 0) visualRandom(s, y);
    }
    passed++;
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    if (argc > 1) {  // renders a file, for trying things out
        auto b = readFile(argv[1]);
        if (!b) return 1;
        if (isWord(argv[1])) {
            if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 1;
            auto r = docx::read(*b, L"doc");
            std::cout << toUtf8(r.error + r.text);
            return !r.error.empty();
        }
        std::cout << toUtf8(md::html(md::parse(decode(*b).text)));
        return 0;
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::atomic<int> left = 0;
    std::vector<std::thread> threads;
    auto start = [&](auto f) {
        Watch* w = &watches[threads.size()];
        left++;
        threads.emplace_back([&left, f, w] {
            watch = w;
            f();
            working(L"");
            w->since = 0;
            left--;
        });
    };
    start([] { htmlTests(), blockTests(), styleTests(); });
    start([] { editTests(), fileTests(), configTests(); });
    start(wordTests);
    start(visualTests);
    start(visualEverywhere);
    start(hostileTests);
    for (unsigned seed : {1u, 2u, 3u, 4u}) start([seed] { randomTests(seed, 5000); });
    while (left) {
        Sleep(20);
        for (Watch& w : watches) {
            std::lock_guard g(w.lock);
            if (!w.since || GetTickCount64() - w.since < 15000) continue;
            printf("Stuck on: %s\n", toUtf8(w.input).c_str());
            ExitProcess(2);
        }
    }
    for (auto& t : threads) t.join();
    printf("%d passed, %d failed\n", passed.load(), failed.load());
    return failed != 0;
}
