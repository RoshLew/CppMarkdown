// Markdown: parsing, editor styling and export. All offsets are UTF-16 units
// into the source, the same units RichEdit uses. '\n' is the only line break.
#pragma once
#include <functional>
#include <map>
#include <optional>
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
// How the rendered page corresponds to the source, for editing on the page.
// Marks such as "**" have no place on it. Everything is in document order.
enum class LeafKind { Text, Blank, Cell, Code, Solid };  // Solid: a rule or table of contents
struct Leaf {                 // one stretch of text that is edited on its own
    LeafKind kind;
    size_t a;                 // a source offset inside its block
    size_t row = 0, col = 0;  // of a table cell
    int missing = 0;          // cells to add to a short row to reach this one
    bool hollow = false;      // text needs a new line first
};
struct Seg {
    size_t view, vlen, src, slen;  // of equal length, or to be taken as a whole
    size_t leaf;
};
struct Chunk {                // a top-level block with the empty paragraphs before it
    size_t rtf, view;
    std::string pictures;     // what the RTF does not say about them
};
struct Rendered {
    std::string rtf;
    size_t length = 0;                          // characters in the control
    std::vector<std::pair<size_t, size_t>> sync; // source offset -> preview offset
    std::vector<Hit> hits;
    // Each picture replaces the space written at its position.
    std::vector<std::pair<size_t, const Picture*>> pictures;
    // Only for editing:
    std::wstring text;                          // the characters in the control
    size_t head = 0;                            // length of the RTF before the first chunk
    std::vector<Chunk> chunks;
    std::vector<Leaf> leaves;
    std::vector<Seg> map;
};
using PictureSource = std::function<const Picture*(const std::wstring& url, int maxWidthTwips)>;
// `width` is the usable width in twips.
// With `caret`, a source offset, the page is made for editing: empty paragraphs
// and trailing spaces show, and the map is filled in.
Rendered rtf(const Doc& d, const Theme& t, int width, const PictureSource& pictures, std::optional<size_t> caret = {});

// Matches rendered text to the source it came from, src[a..b).
struct Piece {
    size_t vlen, src, slen;
};
std::vector<Piece> pieces(std::wstring_view src, size_t a, size_t b, std::wstring_view text, bool code);

void rtfText(std::string& out, std::wstring_view s);

}  // namespace md
