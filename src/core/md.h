// Markdown: parsing, editor styling and export. All offsets are UTF-16 units
// into the source, the same units RichEdit uses. '\n' is the only line break.
#pragma once
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "config.h"

namespace md {

struct Slice {
    size_t a = 0, b = 0;
};

enum class IK { Text, Code, Math, Strong, Em, Strike, Mark, Sup, Sub, Under, Link, Image, FootRef, Html, Soft, Hard };

struct Inline {
    IK kind = IK::Text;
    size_t a = 0, b = 0;    // whole element, markers included
    size_t ca = 0, cb = 0;  // content only
    std::wstring text;      // literal text, code, footnote name or raw HTML
    std::wstring url, title;
    std::vector<Inline> kids;
};

enum class BK { Para, Heading, Code, Html, Quote, List, Item, Table, Math, Rule, Front, FootDef };

struct Block {
    BK kind = BK::Para;
    size_t a = 0, b = 0;
    int level = 0;           // heading level
    bool ordered = false, loose = false, fenced = false, setext = false;
    size_t number = 1;       // first number of an ordered list
    int task = -1;           // -1 no task, 0 open, 1 done
    Slice marker;            // list marker, heading hashes
    Slice taskMark;          // the "[ ]"
    std::wstring info;       // code language, alert kind or footnote name
    std::vector<Slice> text; // content lines
    std::vector<Inline> inl;
    std::vector<Block> kids;
    std::vector<int> align;  // table columns: 0 none, 1 left, 2 centre, 3 right
    std::vector<std::vector<Slice>> cellText;
    std::vector<std::vector<std::vector<Inline>>> cells;
};

struct Doc {
    std::wstring src;
    std::vector<Block> blocks;
};

Doc parse(std::wstring_view src);

struct Heading {
    int level;
    size_t offset;
    std::wstring text, slug;
};
std::vector<Heading> outline(const Doc& d);
// Whether a paragraph is "[TOC]", which stands for the table of contents.
bool isToc(const Doc& d, const Block& b);

// ---- Editor styling -------------------------------------------------------

enum class Style { Bold, Italic, Strike, Underline, Code, Highlight, Sup, Sub, Link, Math, Marker, Dim };
enum class LineKind { Paragraph, Heading, Code, Quote, List, Table, Math, Front, Rule };

struct Span {
    size_t a, b;  // relative to the line
    Style style;
    bool operator==(const Span&) const = default;
};
struct Line {
    size_t start = 0, len = 0;
    LineKind kind = LineKind::Paragraph;
    int level = 0;
    std::vector<Span> spans;
};
std::vector<Line> plainLines(std::wstring_view src);
std::vector<Line> style(const Doc& d);

// ---- Output ---------------------------------------------------------------

std::wstring escapeHtml(std::wstring_view s);
std::wstring html(const Doc& d);
std::wstring htmlPage(const std::wstring& title, const std::wstring& body, const std::wstring& extraHead = L"", const std::wstring& extraCss = L"");
std::wstring plain(const Doc& d);
size_t countWords(std::wstring_view s);
// Rewrites the address of every Markdown image.
void mapImages(Doc& d, const std::function<std::wstring(const std::wstring&)>& f);
// Address of the link or image at `offset`; empty if there is none.
std::wstring linkAt(const Doc& d, size_t offset);

struct Picture {
    std::string png;
    int width = 0, height = 0;  // twips
};
struct Hit {
    size_t a, b;      // range in the preview
    std::wstring url; // empty for a task box
    size_t task;      // source offset of the task box
};
struct Rendered {
    std::string rtf;
    size_t length = 0;                          // characters in the control
    std::vector<std::pair<size_t, size_t>> sync; // source offset -> preview offset
    std::vector<Hit> hits;
    // Each picture replaces the space written at its position.
    std::vector<std::pair<size_t, const Picture*>> pictures;
};
using PictureSource = std::function<const Picture*(const std::wstring& url, int maxWidthTwips)>;
// `width` is the usable width in twips.
Rendered rtf(const Doc& d, const Theme& t, int width, const PictureSource& pictures);

void rtfText(std::string& out, std::wstring_view s);

}  // namespace md
