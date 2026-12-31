// Editing on the rendered page. Every function takes the source and a source
// selection and returns the new source: the page itself is never the truth.
#pragma once
#include "edit.h"
#include "md.h"

namespace visual {

// The source as last parsed, and the page made from it with a caret.
struct Page {
    const md::Doc& doc;
    const md::Rendered& view;
};

// Formatting that waits for the next character.
struct Ink {
    std::vector<md::IK> add;  // chosen with nothing selected
    std::wstring resume;      // closing marks that a space has just left behind
    bool empty() const { return add.empty() && resume.empty(); }
    bool operator==(const Ink&) const = default;
};
struct State {
    std::wstring text;
    edit::Sel sel;
    Ink ink{};
};

// ---- Positions --------------------------------------------------------------

size_t toView(const md::Rendered& r, size_t src);
// At a boundary, `back` takes the end of what is before rather than the start
// of what follows.
size_t toSource(const md::Rendered& r, size_t view, bool back);
edit::Sel toSource(const md::Rendered& r, edit::Sel view, size_t length);
bool onText(const md::Rendered& r, size_t view);
// The nearest place for a caret; `dir` -1 or 1 to go on in that direction, and
// -2 to go back even from the bullet in front of a text.
size_t snap(const md::Rendered& r, size_t view, int dir);

// ---- Editing ----------------------------------------------------------------

State type(const Page& p, const State& s, std::wstring_view chars);
State paste(const Page& p, const State& s, std::wstring text);
State backspace(const Page& p, const State& s, bool word);
State del(const Page& p, const State& s, bool word);
State enter(const Page& p, const State& s, bool lineBreak);
State leave(const Page& p, const State& s);  // a new paragraph after the block
State tab(const Page& p, const State& s, bool back);
std::wstring copy(const Page& p, edit::Sel s);  // Markdown with its marks complete

// Nothing if Markdown cannot show it.
std::optional<State> style(const Page& p, const State& s, md::IK kind);
State heading(const Page& p, const State& s, int level);
State list(const Page& p, const State& s, edit::Prefix kind);
State quote(const Page& p, const State& s);
State block(const Page& p, const State& s, std::wstring_view text, size_t caret);
State link(const Page& p, const State& s, const std::wstring& url);
std::wstring linkUrl(const Page& p, size_t src);  // of the link the caret is in
State move(const Page& p, const State& s, bool up);

enum class Table { RowBelow, ColumnRight, DeleteRow, DeleteColumn };
bool inTable(const Page& p, size_t src);
State table(const Page& p, const State& s, Table what);

}  // namespace visual
