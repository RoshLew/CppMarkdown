// Settings, themes and file search.
#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

struct Theme {
    std::wstring name = L"Light";
    bool dark = false;
    // 0xRRGGBB
    uint32_t background = 0xFFFFFF, text = 0x222222, heading = 0x111111, link = 0x0B63CE, codeText = 0x8B1E3F,
             codeBackground = 0xF3F4F6, quote = 0x555F6B, faded = 0x9AA0A6, highlight = 0xFFF1A8;
    std::wstring font = L"Segoe UI", codeFont = L"Consolas";
    int size = 12;                                            // points
    std::array<int, 6> headings{200, 165, 140, 120, 108, 100}; // percent of the body size
    int spacing = 80;                                         // twips after a paragraph

    static Theme builtIn(std::wstring_view name);
    // `key=value` lines on top of a `base` built-in theme.
    static Theme parse(std::wstring_view name, std::wstring_view text);
    static std::vector<std::wstring> list(const fs::path& dir);
    static Theme load(const fs::path& dir, const std::wstring& name);
};

struct Settings {
    std::wstring theme = L"System";
    int zoom = 100;
    bool sidebar = false, sidebarFiles = false, visual = true, split = true, statusBar = true, sourceMode = false, focus = false, onTop = false, maximized = false;
    int splitPercent = 50;
    std::optional<std::array<int, 4>> window;  // x, y, width, height
    std::vector<fs::path> recentFiles;
    std::wstring folder;

    std::wstring toIni() const;
    static Settings fromIni(std::wstring_view text);
    static Settings load(const fs::path& p);
    bool save(const fs::path& p) const;
};

// %APPDATA%\CppMark, or %CPPMARK_CONFIG_DIR% (used by the self-test).
fs::path configDir();
void remember(std::vector<fs::path>& list, const fs::path& p);
bool isDocument(const fs::path& p);  // something that can be opened
bool isWord(const fs::path& p);
std::vector<fs::path> documents(const fs::path& root, size_t limit);
// Higher is better; nothing when the letters do not appear in order.
std::optional<int> fuzzy(std::wstring_view query, std::wstring_view name);
