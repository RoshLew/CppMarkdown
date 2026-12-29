// Checks against the real window: CppMark.exe --selftest report.txt
// Settings and documents go to a temporary folder. The clipboard is not used.
// Pictures of the window are saved beside the report.
#include "app.h"
#include "../../tests/zip.h"

#include <algorithm>

namespace {
std::string report;
int passed, failed;
ULONGLONG began;

void check(bool ok, const char* what, const std::wstring& got = {}) {
    (ok ? passed : failed)++;
    if (ok) return;
    report += std::string("FAILED: ") + what + "\n";
    if (!got.empty()) report += "  got: " + toUtf8(got) + "\n";
}
void timing(const char* what) {
    report += std::string(what) + ": " + std::to_string(GetTickCount64() - began) + " ms\n";
}
void settle() {
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) TranslateMessage(&m), DispatchMessageW(&m);
    app.refresh();
    app.refreshSlow();
}
HWND ed() { return app.tab().edit; }
void set(const std::wstring& s) {
    setSel(ed(), 0, LONG_MAX);
    insertText(ed(), s);
    settle();
}
void key(WPARAM k) {
    SendMessageW(ed(), WM_KEYDOWN, k, 0);
    settle();
}
bool hidden(size_t p) { return formatAt(ed(), p).dwEffects & CFE_HIDDEN; }
bool bold(size_t p) { return formatAt(ed(), p).dwEffects & CFE_BOLD; }

const wchar_t* const SAMPLE = LR"(# CppMark

A **live preview** editor with *emphasis*, `code`, ~~struck~~, ==marked== and [links](https://example.org).

- [x] Task done
- [ ] Task open
  1. Nested one
  2. Nested two

> [!NOTE]
> Alerts and quotes work.

| Item | Qty | Price |
|:-----|:---:|------:|
| Bolt | 12  | 3.50  |
| **Nut** | 24 | 1.20 |

```cpp
int main() { return 0; }
```

![picture](images/box.png)

---

H~2~O and x^2^, $e^{i\pi} = -1$.
)";

void styling() {
    set(L"# Title\n\nsome **bold** text\n\nend");
    setSel(ed(), 30, 30);
    settle();
    check(hidden(0), "heading marker is hidden");
    check(!hidden(2) && bold(2), "heading text is bold");
    check(hidden(14) && bold(16) && !bold(11), "bold text");
    check(formatAt(ed(), 2).yHeight == 480, "heading size");
    setSel(ed(), 17, 17);
    settle();
    check(!hidden(14) && hidden(0), "markers show on the caret's line only");
    std::wstring s = getText(ed());
    check(s == L"# Title\n\nsome **bold** text\n\nend", "styling leaves the text alone", s);
    app.command(CMD_SOURCE);
    settle();
    check(!hidden(0) && !bold(2), "source mode is plain");
    app.command(CMD_SOURCE);
    app.command(CMD_FOCUS);
    settle();
    check(formatAt(ed(), 2).crTextColor == colour(app.theme.faded) && formatAt(ed(), 16).crTextColor != colour(app.theme.faded), "focus mode fades the rest");
    app.command(CMD_FOCUS);
    settle();
}

void editing() {
    set(L"one two");
    SendMessageW(ed(), EM_EMPTYUNDOBUFFER, 0, 0);
    setSel(ed(), 4, 7);
    app.command(CMD_BOLD);
    settle();
    check(getText(ed()) == L"one **two**", "bold command", getText(ed()));
    app.command(CMD_UNDO);
    settle();
    check(getText(ed()) == L"one two", "one undo takes back the command, not the styling", getText(ed()));
    app.command(CMD_REDO);
    settle();
    check(getText(ed()) == L"one **two**", "redo", getText(ed()));
    set(L"- [x] a");
    setSel(ed(), 7, 7);
    key(VK_RETURN);
    check(getText(ed()) == L"- [x] a\n- [ ] ", "Enter continues a list", getText(ed()));
    key(VK_RETURN);
    check(getText(ed()) == L"- [x] a\n", "Enter ends a list", getText(ed()));
    set(L"- a\n- b");
    setSel(ed(), 7, 7);
    key(VK_TAB);
    check(getText(ed()) == L"- a\n  - b", "Tab nests an item", getText(ed()));
    set(L"- a\n    - b");
    setSel(ed(), 11, 11);
    key(VK_TAB);
    check(getText(ed()) == L"- a\n    - b", "Tab on an item that is already deep", getText(ed()));
    set(L"a\nb");
    setSel(ed(), 0, LONG_MAX);
    key(VK_TAB);
    check(getText(ed()) == L"    a\n    b", "Tab after Select All", getText(ed()));
    set(L"x");
    app.command(CMD_H2);
    app.command(CMD_CODE_BLOCK);
    settle();
    check(getText(ed()).starts_with(L"## x\n\n```\n\n```"), "heading and code block", getText(ed()));
    set(L"{\\rtf1 not rtf}");
    check(getText(ed()) == L"{\\rtf1 not rtf}", "text that looks like RTF", getText(ed()));
    std::wstring odd = L"caf\xE9 \x4E2D\x6587 \xD83D\xDE00 {a\\b}\ttab **\xD83D\xDE00**";
    set(odd);
    check(getText(ed()) == odd, "Unicode", getText(ed()));
}

void files(const fs::path& dir) {
    fs::path a = dir / L"a b.md";
    writeFile(a, "one\ntwo caf\xC3\xA9\n");
    SendMessageW(ed(), EM_SETMODIFY, FALSE, 0);
    size_t n = app.docs.size();
    check(app.open(a) && app.docs.size() == n + 1, "open in a new tab");
    check(app.open(a) && app.docs.size() == n + 1, "an open file is not opened twice");
    check(app.tab().ending == LineEnding::Lf && getText(ed()) == L"one\ntwo caf\xE9\n", "file text", getText(ed()));
    setSel(ed(), 0, 0);
    insertText(ed(), L"zero\n");
    settle();
    check(app.save(app.current, false) && readFile(a) == "zero\none\ntwo caf\xC3\xA9\n", "save keeps LF and UTF-8");
    check(!SendMessageW(ed(), EM_GETMODIFY, 0, 0), "saved document is unmodified");
    // Another program writes the file.
    writeFile(a, "changed\n");
    fs::last_write_time(a, fs::last_write_time(a) + std::chrono::seconds(5));
    app.checkDisk();
    settle();
    check(getText(ed()) == L"changed\n", "outside changes are loaded", getText(ed()));
    insertText(ed(), L"mine ");
    writeFile(a, "theirs\n");
    fs::last_write_time(a, fs::last_write_time(a) + std::chrono::seconds(10));
    app.checkDisk();
    check(getText(ed()).find(L"mine ") != std::wstring::npos, "edits are not replaced");
    app.answer = IDNO;
    check(!app.save(app.current, false) && readFile(a) == "theirs\n", "outside changes are not overwritten without asking");
    app.answer = IDCANCEL;
    check(!app.closeTab(app.current), "closing can be cancelled");
    app.answer = IDNO;
    check(app.closeTab(app.current) && app.docs.size() == n, "close without saving");
    // Reverting to a file that is gone must not pass the edits off as saved.
    app.open(a);
    settle();
    insertText(ed(), L"precious ");
    fs::remove(a);
    app.answer = IDYES;
    app.command(CMD_REVERT);
    settle();
    check(SendMessageW(ed(), EM_GETMODIFY, 0, 0) && getText(ed()).starts_with(L"precious "), "a failed revert keeps the edits unsaved", getText(ed()));
    SendMessageW(ed(), EM_SETMODIFY, FALSE, 0);
    // A file that changes while another tab is in front.
    writeFile(a, "before\n");
    app.command(CMD_REVERT);
    settle();
    check(getText(ed()) == L"before\n", "revert", getText(ed()));
    size_t back = app.current;
    app.select(0);
    writeFile(a, "after\n");
    fs::last_write_time(a, fs::last_write_time(a) + std::chrono::seconds(15));
    app.select(back);
    settle();
    check(getText(ed()) == L"after\n", "changes are loaded on switching tabs", getText(ed()));
    app.answer = IDNO;
    app.closeTab(app.current);
    writeFile(dir / L"bin.md", std::string("a\0b", 3));
    check(!app.open(dir / L"bin.md") && !app.open(dir / L"missing.md") && app.docs.size() == n, "unsuitable files are refused");
}

void previewing(const fs::path& dir, const fs::path& shots) {
    fs::create_directories(dir / L"images");
    saveWindowPicture(app.hwnd, dir / L"images" / L"box.png");
    fs::path f = dir / L"sample.md";
    writeFile(f, toUtf8(SAMPLE));
    app.open(f);
    settle();
    std::wstring p = getText(app.preview, true);
    check(app.previewExact, "preview positions match the control", std::to_wstring(p.size()) + L" for " + std::to_wstring(app.rendered.length) + L"\n" + p);
    check(p.starts_with(L"CppMark\nA live preview editor with emphasis"), "preview hides the syntax", p.substr(0, 80));
    size_t link = p.find(L"links");
    bool found = false;
    size_t box = 0;
    for (auto& h : app.rendered.hits) {
        if (h.a == link && h.url == L"https://example.org") found = true;
        if (h.url.empty()) box = h.a;
    }
    check(found, "link position in the preview");
    check(box < p.size() && p[box] == 0x2610, "task box position in the preview");
    // Not by counting OLE objects: newer controls do not count pictures.
    size_t place = app.rendered.pictures.size() == 1 ? app.rendered.pictures[0].first : p.size();
    check(place < p.size() && p[place] == 0xFFFC, "the picture is drawn", place < p.size() ? std::to_wstring((int)p[place]) : L"not rendered");
    // A real click on the open task box.
    SendMessageW(app.preview, EM_HIDESELECTION, 0, 0);
    POINT at{};
    SendMessageW(app.preview, EM_POSFROMCHAR, (WPARAM)&at, box);
    LPARAM l = MAKELPARAM(at.x + 5, at.y + 8);
    SendMessageW(app.preview, WM_LBUTTONDOWN, MK_LBUTTON, l);
    SendMessageW(app.preview, WM_LBUTTONUP, 0, l);
    settle();
    check(getText(ed()).find(L"- [x] Task open") != std::wstring::npos, "clicking a task box ticks it in the source");
    app.command(CMD_UNDO);
    app.command(CMD_OUTLINE);
    settle();
    check(TreeView_GetCount(app.side) == 1, "outline");
    app.command(CMD_FILES);
    const auto listed = TreeView_GetCount(app.side);
    check(app.saveTo(app.tab(), dir / L"new.md") && TreeView_GetCount(app.side) == listed + 1, "a new file appears in the file list");
    app.saveTo(app.tab(), f);
    fs::remove(dir / L"new.md");
    app.command(CMD_FILES);
    check(TreeView_GetCount(app.side) == listed, "choosing Files reads the folder again");
    app.command(CMD_OUTLINE);
    settle();
    app.openLink(L"https://example.org/x");
    check(app.lastMessage == L"https://example.org/x", "web links go to the browser");

    for (auto [id, name] : {std::pair{L"Light", L"light.png"}, {L"Dark", L"dark.png"}}) {
        auto& n = app.themeNames;
        app.command(CMD_THEME + int(std::find(n.begin(), n.end(), id) - n.begin()));
        settle();
        RedrawWindow(app.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        check(saveWindowPicture(app.hwnd, shots / name), "picture of the window");
    }
    check(app.theme.dark && formatAt(app.preview, 20).crTextColor == colour(app.theme.text), "dark preview");
}

void exporting(const fs::path& dir) {
    fs::path other = dir / L"out";
    fs::create_directories(other);
    check(app.exportHtml(dir / L"same.html").empty(), "HTML export");
    std::string s = readFile(dir / L"same.html").value_or("");
    check(s.find("<img src=\"images/box.png\"") != s.npos && s.find("<strong>live preview</strong>") != s.npos, "exported HTML");
    app.exportHtml(other / L"x.html");
    s = readFile(other / L"x.html").value_or("");
    check(s.find("<img src=\"file:///") != s.npos, "pictures are found from another folder");
    std::string clip = clipboardHtml("<b>x</b>");
    size_t a = std::stoul(clip.substr(clip.find("StartFragment:") + 14)), b = std::stoul(clip.substr(clip.find("EndFragment:") + 12));
    check(clip.substr(a, b - a) == "<b>x</b>", "HTML clipboard offsets");
    began = GetTickCount64();
    std::wstring e = app.exportPdf(dir / L"x.pdf");
    timing("PDF export");
    s = readFile(dir / L"x.pdf").value_or("");
    check(e.empty() && s.starts_with("%PDF") && s.size() > 5000, "PDF export", e);
}

void word(const fs::path& dir) {
    fs::path in = dir / L"My report.docx", to = dir / L"converted";
    const std::string body = "<w:p><w:r><w:rPr><w:b/></w:rPr><w:t>Strong</w:t></w:r><w:r><w:t xml:space=\"preserve\"> words</w:t></w:r></w:p>"
                             "<w:p><w:r><w:drawing><a:blip r:embed=\"p\"/></w:drawing></w:r></w:p>";
    const std::string png = readFile(dir / L"images" / L"box.png").value_or("");
    const std::string bytes = makeDocx(body, makeRel("p", "image", "media/x.png"), {{"word/media/x.png", png}});
    writeFile(in, bytes);
    size_t n = app.docs.size();
    check(app.open(in) && app.docs.size() == n + 1, "open a Word document");
    settle();
    check(getText(ed()) == L"**Strong** words\n\n![Picture](images/My%20report-1.png)\n", "Word text as Markdown", getText(ed()));
    check(app.tab().path.empty() && !SendMessageW(ed(), EM_GETMODIFY, 0, 0), "it is a new, untouched document");
    check(app.rendered.pictures.size() == 1, "its picture is in the preview before saving");
    check(app.open(in) && app.docs.size() == n + 1, "an open Word document is not opened twice");
    const fs::path media = app.tab().media;
    check(!app.saveTo(app.tab(), in), "a Word document is never written over");
    // The name of the picture is taken by another.
    fs::create_directories(to / L"images");
    writeFile(to / L"images" / L"My report-1.png", "other");
    check(app.saveTo(app.tab(), to / L"My report.md"), "save it as Markdown");
    settle();
    check(readFile(to / L"images" / L"My report-1.png") == "other" && readFile(to / L"images" / L"My report-1-2.png") == png, "its picture is kept beside it");
    check(readFile(to / L"My report.md").value_or("").find("(images/My%20report-1-2.png)") != std::string::npos, "and the address follows");
    check(app.rendered.pictures.size() == 1 && !fs::exists(media), "the temporary pictures are gone");
    check(readFile(in) == bytes, "the Word document is as it was");
    app.closeTab(app.current);
    app.open(in);
    const fs::path again = app.tab().media;
    check(fs::exists(again), "pictures are unpacked again");
    app.closeTab(app.current);
    check(!fs::exists(again) && app.docs.size() == n, "closing removes them");
    writeFile(dir / L"bad.docx", "not a zip file");
    check(!app.open(dir / L"bad.docx") && app.docs.size() == n, "a damaged Word document is refused");
}

void longDocument() {
    std::wstring s;
    for (int i = 0; s.size() < 116'000; i++) s += L"## Part " + std::to_wstring(i) + L"\n\nSome **bold** text with `code` and a [link](x.md) in it.\n\n- item *one*\n- item two\n\n| a | b |\n|---|---|\n| 1 | 2 |\n\n";
    app.newTab();
    began = GetTickCount64();
    setSel(ed(), 0, LONG_MAX);
    insertText(ed(), s);
    app.refresh();
    timing("Styling 116,000 characters");
    check(getText(ed()) == s, "bulk styling leaves the text alone");
    check(hidden(0) && bold(4), "bulk styling");
    began = GetTickCount64();
    app.refreshSlow();
    timing("Rendering its preview");
    check(app.previewExact, "long preview positions");
    began = GetTickCount64();
    for (int i = 0; i < 20; i++) {
        setSel(ed(), s.size() / 2, s.size() / 2);
        insertText(ed(), L"x");
        app.refresh();
    }
    timing("20 keystrokes in it");
    began = GetTickCount64();
    for (int i = 0; i < 20; i++) getText(ed());
    timing(" of which reading");
    began = GetTickCount64();
    for (int i = 0; i < 20; i++) md::parse(s);
    timing(" of which parsing");
    began = GetTickCount64();
    for (int i = 0; i < 20; i++) md::style(app.tab().doc);
    timing(" of which styling");
    // The block at the caret must be on screen in both panes.
    app.refreshSlow();
    app.go(s.size() / 2);
    settle();
    auto caret = getSel(ed()).b;
    auto it = std::upper_bound(app.rendered.sync.begin(), app.rendered.sync.end(), caret, [](size_t v, auto& x) { return v < x.first; }) - 1;
    POINT p{}, q{};
    SendMessageW(ed(), EM_POSFROMCHAR, (WPARAM)&p, it->first);
    SendMessageW(app.preview, EM_POSFROMCHAR, (WPARAM)&q, it->second);
    check(std::abs(p.y - q.y) <= 40, "the preview follows the source", std::to_wstring(p.y) + L" and " + std::to_wstring(q.y));
    SendMessageW(ed(), EM_SETMODIFY, FALSE, 0);
    app.closeTab(app.current);
}
}  // namespace

int selfTest(const fs::path& to) {
    std::error_code ec;
    fs::path target = fs::absolute(to, ec), dir = fs::temp_directory_path(ec) / (L"cppmark-selftest-" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(dir, ec);
    SetEnvironmentVariableW(L"CPPMARK_CONFIG_DIR", (dir / L"config").c_str());
    _wputenv_s(L"CPPMARK_CONFIG_DIR", (dir / L"config").c_str());
    app.testing = true;
    app.answer = IDNO;
    if (!app.create(SW_SHOWNOACTIVATE)) return 1;
    app.command(CMD_THEME);  // Light, whatever the system uses
    settle();
    styling();
    editing();
    files(dir);
    previewing(dir, target.parent_path());
    exporting(dir);
    word(dir);
    longDocument();
    for (auto& t : app.docs) SendMessageW(t->edit, EM_SETMODIFY, FALSE, 0);
    SendMessageW(app.hwnd, WM_CLOSE, 0, 0);
    check(fs::exists(dir / L"config" / L"settings.ini", ec), "settings are saved");
    fs::remove_all(dir, ec);
    report += std::to_string(passed) + " passed, " + std::to_string(failed) + " failed\n";
    writeFile(target, report);
    return failed ? 1 : 0;
}
