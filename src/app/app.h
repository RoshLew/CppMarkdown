#pragma once
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <ole2.h>
#include <richedit.h>
#include <shellapi.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../../res/resource.h"
#include "../core/config.h"
#include "../core/docx.h"
#include "../core/edit.h"
#include "../core/md.h"
#include "../core/text.h"

// ---- Commands (menu.cpp) ----------------------------------------------------

enum Cmd : int {
    CMD_NEW = 100, CMD_NEW_WINDOW, CMD_OPEN, CMD_OPEN_FOLDER, CMD_QUICK, CMD_CLEAR_RECENT, CMD_CLOSE, CMD_SAVE, CMD_SAVE_AS, CMD_SAVE_ALL, CMD_REVERT,
    CMD_EXPORT_PDF, CMD_EXPORT_HTML, CMD_EXPORT_TEXT, CMD_PRINT, CMD_PREFERENCES, CMD_EXIT,
    CMD_UNDO, CMD_REDO, CMD_CUT, CMD_COPY, CMD_COPY_HTML, CMD_COPY_PLAIN, CMD_PASTE, CMD_DELETE, CMD_SELECT_ALL,
    CMD_FIND, CMD_FIND_NEXT, CMD_FIND_PREV, CMD_REPLACE, CMD_GOTO, CMD_LINE_UP, CMD_LINE_DOWN,
    CMD_H0, CMD_H1, CMD_H2, CMD_H3, CMD_H4, CMD_H5, CMD_H6, CMD_TABLE, CMD_CODE_BLOCK, CMD_MATH_BLOCK, CMD_QUOTE, CMD_LIST_ORDERED, CMD_LIST_BULLET,
    CMD_LIST_TASK, CMD_INDENT, CMD_OUTDENT, CMD_RULE, CMD_TOC, CMD_ALERT_NOTE, CMD_ALERT_TIP, CMD_ALERT_IMPORTANT, CMD_ALERT_WARNING, CMD_ALERT_CAUTION,
    CMD_BOLD, CMD_ITALIC, CMD_UNDERLINE, CMD_STRIKE, CMD_CODE, CMD_HIGHLIGHT, CMD_SUP, CMD_SUB, CMD_LINK, CMD_IMAGE,
    CMD_SOURCE, CMD_SPLIT, CMD_FOCUS, CMD_SIDEBAR, CMD_FILES, CMD_OUTLINE, CMD_STATUS, CMD_ZOOM_IN, CMD_ZOOM_OUT, CMD_ZOOM_RESET, CMD_FULL_SCREEN,
    CMD_ON_TOP, CMD_THEME_SYSTEM, CMD_THEMES_FOLDER, CMD_THEMES_RELOAD, CMD_TAB_NEXT, CMD_TAB_PREV, CMD_ESCAPE, CMD_ABOUT,
    CMD_RECENT = 1000, CMD_THEME = 1200, CMD_THEME_LAST = 1399,
};
HMENU buildMenu(const std::vector<fs::path>& recent, const std::vector<std::wstring>& themes);
HACCEL buildAccelerators();

// ---- RichEdit helpers and live styling (editor.cpp) -------------------------

COLORREF colour(uint32_t rgb);
edit::Sel getSel(HWND h);
void setSel(HWND h, size_t a, size_t b);
// '\n' line breaks. `raw` keeps the marks around table rows.
std::wstring getText(HWND h, bool raw = false);
void insertText(HWND h, std::wstring_view s);
void streamRtf(HWND h, const std::string& rtf, bool selectionOnly);
CHARFORMAT2W formatAt(HWND h, size_t pos);
void insertPictures(HWND h, const md::Rendered& r);

struct LiveView {
    const Theme& theme;
    bool source, focus;
};
// Restyles the lines that differ from what `cache` says is on screen.
// Markers are shown on line `reveal` and hidden elsewhere.
void restyle(HWND h, const LiveView& v, const md::Doc& doc, size_t reveal, std::vector<size_t>& cache);
// Larger documents are shown unstyled, so that typing stays quick.
constexpr size_t LIVE_LIMIT = 600'000;

// ---- Windows services (system.cpp) ------------------------------------------

bool systemDark();
std::wstring errorText(DWORD code);
bool setClipboard(HWND owner, const std::wstring& text, const std::string& html = {});
std::string clipboardHtml(const std::string& fragment);
std::wstring clipboardText(HWND owner);
std::vector<fs::path> clipboardFiles(HWND owner);
bool saveClipboardPicture(HWND owner, const fs::path& png);
bool saveWindowPicture(HWND window, const fs::path& png);
bool isPicture(const fs::path& p);
// Loads and scales a picture for the preview. `pixelsPerTwip` is the screen's.
const md::Picture* loadPicture(const fs::path& file, int maxTwips, double pixelsPerTwip, uint32_t background);
void forgetPictures();
// Draws an EMF or WMF picture into a PNG file.
bool convertMetafile(const std::string& bytes, const fs::path& png);
// Lays the page out with Microsoft Edge. Returns an error message or nothing.
std::wstring htmlToPdf(const std::wstring& page, const fs::path& target);
// Prints what `render` makes; it is given the page width in twips.
std::wstring printRtf(HWND owner, const std::wstring& title, const std::function<md::Rendered(int)>& render);

// ---- The application (app.cpp) ----------------------------------------------

struct Tab {
    HWND edit = nullptr;
    fs::path path;               // empty until it is saved
    fs::path source;             // the Word document it was made from, until then
    fs::path media;              // and a temporary folder that holds its pictures
    std::wstring name = L"Untitled";
    Encoding encoding = Encoding::Utf8;
    LineEnding ending = LineEnding::Crlf;
    fs::file_time_type stamp{};
    md::Doc doc;                 // the text as last parsed
    std::vector<size_t> cache;   // what each line looks like now
    bool dirty = true;           // text changed since it was parsed
    bool composing = false;      // an input method is active
    wchar_t swallow = 0;         // character already handled on key down

    Tab() = default;
    Tab(const Tab&) = delete;
    ~Tab() { dropMedia(); }
    void dropMedia();
    std::wstring stem() const { return !path.empty() ? path.stem().wstring() : !source.empty() ? source.stem().wstring() : L"Untitled"; }
};

struct App {
    HWND hwnd = nullptr, tabs = nullptr, preview = nullptr, side = nullptr, status = nullptr, findDialog = nullptr;
    HFONT font = nullptr;
    Settings settings;
    Theme theme;
    std::vector<std::wstring> themeNames;
    std::vector<std::unique_ptr<Tab>> docs;
    size_t current = 0;
    md::Rendered rendered;
    bool previewExact = false;   // the control agrees with `rendered`
    bool testing = false;        // no prompts; `answer` is used instead
    int answer = IDNO;
    std::wstring lastMessage;    // shown, or kept when testing

    bool create(int show);
    int loop();
    void command(int id);

    Tab& tab() { return *docs[current]; }
    // Files
    void newTab();
    bool open(const fs::path& p);
    bool save(size_t i, bool as);
    bool saveTo(Tab& t, const fs::path& p);
    bool keepPictures(Tab& t, const fs::path& dir);
    bool closeTab(size_t i);
    bool confirmClose(size_t i);
    bool checkDisk();            // false if the file could not be taken over
    void select(size_t i);
    // View
    void refresh();              // parses and restyles now
    void refreshSlow();          // preview, outline and word count now
    void applyTheme();
    void layout();
    void setZoom(int z);
    // Editing
    void apply(const edit::Change& c);
    void go(size_t offset);
    void openLink(const std::wstring& url);
    void paste();
    void insertPicture(const fs::path& p);
    std::wstring exportHtml(const fs::path& target);
    std::wstring exportPdf(const fs::path& target);

    LRESULT onMessage(UINT m, WPARAM w, LPARAM l);
    LRESULT onEdit(Tab& t, UINT m, WPARAM w, LPARAM l);
    LRESULT onPreview(UINT m, WPARAM w, LPARAM l);

private:
    UINT dpi = 96;
    HACCEL accel = nullptr;
    HMENU menu = nullptr;
    bool full = false, updating = false, closing = false, dragging = false, filling = false;
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    size_t words = 0;
    RECT splitter{};
    std::vector<md::Heading> heads;
    std::vector<fs::path> nodes;
    std::wstring treeFolder;
    int treeMode = -1;
    FINDREPLACEW find{};
    wchar_t findWhat[256] = L"", findWith[256] = L"";
    edit::Find lastFind;
    POINT syncedAt{-1, -1};

    int px(int v) const { return MulDiv(v, dpi, 96); }
    fs::path themesDir() const { return configDir() / L"themes"; }
    int message(const std::wstring& text, UINT flags = MB_OK | MB_ICONINFORMATION);
    std::wstring ask(const std::wstring& title, const std::wstring& label, const std::wstring& value);
    std::vector<fs::path> pickOpen(bool pictures);
    fs::path pickSave(const std::wstring& name, const wchar_t* filter, const wchar_t* ext);
    void pickFolder();
    void quickOpen();
    HWND makeEdit(bool readOnly);
    void rebuildMenu();
    void checkMenu();
    void fonts();
    void tabTitle(size_t i);
    void titles();
    void statusText();
    void fillSide();
    void fillFolder(HTREEITEM parent, const fs::path& dir);
    void renderPreview();
    void syncPreview(bool force);
    md::Doc exportDoc(const fs::path& target);
    void showFind(bool replace);
    void onFind();
    bool findNext(bool down);
    void later();
    void toggleFull();
    void saveSettings();
    fs::path resolve(const std::wstring& url) const;
};
extern App app;

int selfTest(const fs::path& report);
