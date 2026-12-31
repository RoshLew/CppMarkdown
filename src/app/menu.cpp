// Menus and keyboard shortcuts.
#include "app.h"

namespace {
struct Item {
    int id;  // 0 separator, -1 submenu, -2 greyed
    const wchar_t* text = nullptr;
    std::vector<Item> kids{};
};
void append(HMENU m, const std::vector<Item>& items) {
    for (auto& i : items) {
        if (!i.id) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        else if (i.id == -1) {
            HMENU s = CreatePopupMenu();
            append(s, i.kids);
            AppendMenuW(m, MF_POPUP, (UINT_PTR)s, i.text);
        } else AppendMenuW(m, i.id == -2 ? MF_GRAYED : MF_STRING, i.id > 0 ? i.id : 0, i.text);
    }
}
std::wstring label(std::wstring s) {
    for (size_t p = 0; (p = s.find(L'&', p)) != s.npos; p += 2) s.insert(p, L"&");
    return s;
}
}  // namespace

HMENU buildMenu(const std::vector<fs::path>& recent, const std::vector<std::wstring>& themes) {
    const Item sep{0};
    std::vector<std::wstring> names, themeLabels;
    for (auto& p : recent) names.push_back(label(p.wstring()));
    for (auto& t : themes) themeLabels.push_back(label(t));
    std::vector<Item> recentItems, themeItems{{CMD_THEME_SYSTEM, L"&System Default"}, sep};
    for (size_t i = 0; i < names.size(); i++) recentItems.push_back({CMD_RECENT + (int)i, names[i].c_str()});
    if (names.empty()) recentItems.push_back({-2, L"(none)"});
    recentItems.push_back(sep);
    recentItems.push_back({CMD_CLEAR_RECENT, L"&Clear Recent"});
    for (size_t i = 0; i < themeLabels.size() && CMD_THEME + (int)i <= CMD_THEME_LAST; i++) themeItems.push_back({CMD_THEME + (int)i, themeLabels[i].c_str()});
    themeItems.insert(themeItems.end(), {sep, {CMD_THEMES_FOLDER, L"&Open Themes Folder"}, {CMD_THEMES_RELOAD, L"&Reload Themes"}});

    std::vector<Item> bar{
        {-1, L"&File", {
            {CMD_NEW, L"&New\tCtrl+N"}, {CMD_NEW_WINDOW, L"New &Window\tCtrl+Shift+N"}, {CMD_OPEN, L"&Open...\tCtrl+O"}, {CMD_OPEN_FOLDER, L"Open Fol&der..."},
            {CMD_QUICK, L"Open &Quickly...\tCtrl+P"}, {-1, L"Open R&ecent", recentItems}, {CMD_CLOSE, L"&Close\tCtrl+W"}, sep,
            {CMD_SAVE, L"&Save\tCtrl+S"}, {CMD_SAVE_AS, L"Save &As...\tCtrl+Shift+S"}, {CMD_SAVE_ALL, L"Save A&ll"}, {CMD_REVERT, L"Re&vert to Saved"}, sep,
            {-1, L"E&xport", {{CMD_EXPORT_PDF, L"&PDF..."}, {CMD_EXPORT_HTML, L"&HTML..."}, {CMD_EXPORT_TEXT, L"Plain &Text..."}}},
            {CMD_PRINT, L"&Print...\tAlt+Shift+P"}, {CMD_PREFERENCES, L"Pre&ferences..."}, sep, {CMD_EXIT, L"E&xit"}}},
        {-1, L"&Edit", {
            {CMD_UNDO, L"&Undo\tCtrl+Z"}, {CMD_REDO, L"&Redo\tCtrl+Y"}, sep, {CMD_CUT, L"Cu&t\tCtrl+X"}, {CMD_COPY, L"&Copy\tCtrl+C"}, {CMD_COPY_HTML, L"Copy as &HTML"},
            {CMD_COPY_PLAIN, L"Copy as P&lain Text"}, {CMD_PASTE, L"&Paste\tCtrl+V"}, {CMD_DELETE, L"&Delete"}, sep, {CMD_SELECT_ALL, L"Select &All\tCtrl+A"}, sep,
            {CMD_FIND, L"&Find...\tCtrl+F"}, {CMD_FIND_NEXT, L"Find &Next\tF3"}, {CMD_FIND_PREV, L"Find Pre&vious\tShift+F3"}, {CMD_REPLACE, L"R&eplace...\tCtrl+H"},
            {CMD_GOTO, L"&Go to Line...\tCtrl+G"}, sep, {CMD_LINE_UP, L"Move Line U&p\tAlt+Up"}, {CMD_LINE_DOWN, L"Move Line Do&wn\tAlt+Down"}}},
        {-1, L"&Paragraph", {
            {CMD_H0, L"&Paragraph\tCtrl+0"}, sep, {CMD_H1, L"Heading &1\tCtrl+1"}, {CMD_H2, L"Heading &2\tCtrl+2"}, {CMD_H3, L"Heading &3\tCtrl+3"},
            {CMD_H4, L"Heading &4\tCtrl+4"}, {CMD_H5, L"Heading &5\tCtrl+5"}, {CMD_H6, L"Heading &6\tCtrl+6"}, sep,
            {CMD_LIST_BULLET, L"&Unordered List"}, {CMD_LIST_ORDERED, L"&Ordered List"}, {CMD_LIST_TASK, L"&Task List"}, {CMD_INDENT, L"&Indent\tTab"}, {CMD_OUTDENT, L"Out&dent\tShift+Tab"}, sep,
            {CMD_QUOTE, L"&Quote"}, {CMD_CODE_BLOCK, L"&Code Block"}, {CMD_MATH_BLOCK, L"&Math Block"}, {CMD_TABLE, L"T&able..."},
            {-1, L"Table &Rows and Columns", {{CMD_ROW_BELOW, L"Insert &Row Below"}, {CMD_COLUMN_RIGHT, L"Insert &Column to the Right"}, sep, {CMD_DELETE_ROW, L"&Delete Row"}, {CMD_DELETE_COLUMN, L"Delete C&olumn"}}},
            {CMD_RULE, L"&Horizontal Rule"}, {CMD_TOC, L"Table of Co&ntents"},
            {-1, L"A&lert", {{CMD_ALERT_NOTE, L"&Note"}, {CMD_ALERT_TIP, L"&Tip"}, {CMD_ALERT_IMPORTANT, L"&Important"}, {CMD_ALERT_WARNING, L"&Warning"}, {CMD_ALERT_CAUTION, L"&Caution"}}}}},
        {-1, L"F&ormat", {
            {CMD_BOLD, L"&Strong\tCtrl+B"}, {CMD_ITALIC, L"&Emphasis\tCtrl+I"}, {CMD_UNDERLINE, L"&Underline\tCtrl+U"}, {CMD_STRIKE, L"Stri&kethrough\tAlt+Shift+5"},
            {CMD_CODE, L"Inline &Code\tCtrl+Shift+`"}, {CMD_HIGHLIGHT, L"&Highlight"}, {CMD_SUP, L"Su&perscript"}, {CMD_SUB, L"Su&bscript"}, sep,
            {CMD_LINK, L"Hyper&link...\tCtrl+K"}, {CMD_IMAGE, L"I&mage..."}}},
        {-1, L"&View", {
            {CMD_VISUAL, L"&WYSIWYG\tCtrl+E"}, {CMD_SOURCE, L"&Source Code Mode\tCtrl+/"}, {CMD_SPLIT, L"Side-b&y-Side Preview\tCtrl+Shift+/"}, {CMD_FOCUS, L"&Focus Mode\tF8"}, sep,
            {CMD_SIDEBAR, L"Side&bar\tCtrl+Shift+L"}, {CMD_FILES, L"F&iles"}, {CMD_OUTLINE, L"&Outline"}, {CMD_STATUS, L"Status B&ar"}, sep,
            {CMD_ZOOM_IN, L"Zoom I&n\tCtrl+Plus"}, {CMD_ZOOM_OUT, L"Zoom O&ut\tCtrl+Minus"}, {CMD_ZOOM_RESET, L"Reset Zoo&m\tCtrl+Shift+9"}, sep,
            {CMD_FULL_SCREEN, L"Full S&creen\tF11"}, {CMD_ON_TOP, L"Always on &Top"}}},
        {-1, L"&Themes", themeItems},
        {-1, L"&Help", {{CMD_ABOUT, L"&About CppMark"}}}};
    HMENU m = CreateMenu();
    append(m, bar);
    return m;
}

HACCEL buildAccelerators() {
    constexpr BYTE C = FCONTROL, S = FSHIFT, A = FALT, V = FVIRTKEY;
    ACCEL k[] = {
        {C, 'N', CMD_NEW}, {C | S, 'N', CMD_NEW_WINDOW}, {C, 'O', CMD_OPEN}, {C, 'P', CMD_QUICK}, {C, 'W', CMD_CLOSE}, {C, VK_F4, CMD_CLOSE}, {C, 'S', CMD_SAVE}, {C | S, 'S', CMD_SAVE_AS},
        {A | S, 'P', CMD_PRINT}, {C, 'Z', CMD_UNDO}, {C, 'Y', CMD_REDO}, {C | S, 'Z', CMD_REDO}, {C, 'X', CMD_CUT}, {S, VK_DELETE, CMD_CUT}, {C, 'C', CMD_COPY}, {C, VK_INSERT, CMD_COPY},
        {C, 'V', CMD_PASTE}, {C | S, 'V', CMD_PASTE}, {S, VK_INSERT, CMD_PASTE}, {C, 'A', CMD_SELECT_ALL}, {C, 'F', CMD_FIND}, {0, VK_F3, CMD_FIND_NEXT}, {S, VK_F3, CMD_FIND_PREV},
        {C, 'H', CMD_REPLACE}, {C, 'G', CMD_GOTO}, {A, VK_UP, CMD_LINE_UP}, {A, VK_DOWN, CMD_LINE_DOWN}, {C, '0', CMD_H0}, {C, '1', CMD_H1}, {C, '2', CMD_H2}, {C, '3', CMD_H3},
        {C, '4', CMD_H4}, {C, '5', CMD_H5}, {C, '6', CMD_H6}, {C, 'B', CMD_BOLD}, {C, 'I', CMD_ITALIC}, {C, 'U', CMD_UNDERLINE}, {A | S, '5', CMD_STRIKE}, {C | S, VK_OEM_3, CMD_CODE},
        {C, 'K', CMD_LINK}, {C, 'E', CMD_VISUAL}, {C, VK_OEM_2, CMD_SOURCE}, {C | S, VK_OEM_2, CMD_SPLIT}, {0, VK_F8, CMD_FOCUS}, {C | S, 'L', CMD_SIDEBAR}, {C, VK_OEM_PLUS, CMD_ZOOM_IN}, {C | S, VK_OEM_PLUS, CMD_ZOOM_IN},
        {C, VK_ADD, CMD_ZOOM_IN}, {C, VK_OEM_MINUS, CMD_ZOOM_OUT}, {C, VK_SUBTRACT, CMD_ZOOM_OUT}, {C | S, '9', CMD_ZOOM_RESET}, {0, VK_F11, CMD_FULL_SCREEN}, {0, VK_ESCAPE, CMD_ESCAPE},
        {C, VK_TAB, CMD_TAB_NEXT}, {C | S, VK_TAB, CMD_TAB_PREV}};
    for (ACCEL& a : k) a.fVirt |= V;
    return CreateAcceleratorTableW(k, (int)std::size(k));
}
