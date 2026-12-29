// Editing commands as text changes, independent of any control.
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace edit {

struct Sel {
    size_t a = 0, b = 0;
    bool operator==(const Sel&) const = default;
};
struct Change {
    size_t a, b;        // replaced range
    std::wstring text;
    Sel sel;            // selection afterwards
};
enum class Prefix { None, Bullet, Ordered, Task, Quote };

std::wstring apply(std::wstring_view doc, const Change& c);
Sel lineRange(std::wstring_view doc, Sel s);
Change toggleWrap(std::wstring_view doc, Sel s, std::wstring_view open, std::wstring_view close);
Change setHeading(std::wstring_view doc, Sel s, int level);
Change toggleList(std::wstring_view doc, Sel s, Prefix kind);
Change indent(std::wstring_view doc, Sel s, bool out);
bool inList(std::wstring_view doc, Sel s);
std::optional<Change> moveLines(std::wstring_view doc, Sel s, bool up);
// Puts `block` on its own lines; the caret goes `caret` units into it.
Change insertBlock(std::wstring_view doc, Sel s, std::wstring_view block, size_t caret);
Change codeBlock(std::wstring_view doc, Sel s);
// What Enter does inside a list or quote; nothing for an ordinary line.
std::optional<Change> enter(std::wstring_view doc, Sel s);
std::optional<Change> toggleTask(std::wstring_view doc, size_t boxOffset);
std::wstring newTable(int rows, int cols);

struct Find {
    std::wstring what;
    bool matchCase = false, wholeWord = false;
};
std::optional<Sel> find(std::wstring_view doc, const Find& f, Sel from, bool down);
std::wstring replaceAll(std::wstring_view doc, const Find& f, std::wstring_view with, size_t& count);

}  // namespace edit
