#include "config.h"

#include <algorithm>
#include <cwctype>
#include <functional>

#include "text.h"

static std::wstring trim(std::wstring_view s) {
    while (!s.empty() && iswspace(s.front())) s.remove_prefix(1);
    while (!s.empty() && iswspace(s.back())) s.remove_suffix(1);
    return std::wstring(s);
}

static std::vector<std::pair<std::wstring, std::wstring>> pairs(std::wstring_view text) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    while (!text.empty()) {
        size_t n = text.find(L'\n');
        std::wstring_view line = text.substr(0, n);
        text.remove_prefix(n == text.npos ? text.size() : n + 1);
        if (size_t e = line.find(L'='); e != line.npos) out.emplace_back(trim(line.substr(0, e)), trim(line.substr(e + 1)));
    }
    return out;
}

static std::optional<int> number(const std::wstring& s, int lo, int hi) {
    wchar_t* end = nullptr;
    long v = wcstol(s.c_str(), &end, 10);
    if (s.empty() || *end) return {};
    return (int)std::clamp<long>(v, lo, hi);
}
static std::vector<int> numbers(const std::wstring& s) {
    std::vector<int> out;
    for (size_t i = 0; i <= s.size();) {
        size_t n = std::min(s.find(L',', i), s.size());
        if (auto v = number(trim(s.substr(i, n - i)), -100000, 100000)) out.push_back(*v);
        i = n + 1;
    }
    return out;
}

static const wchar_t* const BUILT_IN[] = {L"Light", L"Dark", L"GitHub", L"Minimal", L"Academic", L"Modern"};

Theme Theme::builtIn(std::wstring_view n) {
    Theme t;
    if (n == L"Dark") {
        t.dark = true;
        t.background = 0x1E1F22, t.text = 0xD6D8DC, t.heading = 0xFFFFFF, t.link = 0x6CB6FF, t.codeText = 0xF0A7B8;
        t.codeBackground = 0x2B2D31, t.quote = 0xA7ADB7, t.faded = 0x6B7079, t.highlight = 0x6B5B12;
    } else if (n == L"GitHub") {
        t.text = 0x24292F, t.heading = 0x1F2328, t.link = 0x0969DA, t.codeBackground = 0xF6F8FA, t.quote = 0x57606A;
    } else if (n == L"Minimal") {
        t.text = t.link = t.codeText = 0x333333, t.headings = {160, 140, 125, 112, 105, 100}, t.spacing = 40;
    } else if (n == L"Academic") {
        t.font = L"Cambria", t.background = 0xFDFCF8, t.size = 13, t.spacing = 120, t.headings = {180, 150, 130, 115, 105, 100};
    } else if (n == L"Modern") {
        t.font = L"Segoe UI Variable Text", t.heading = 0x3B2F8F, t.link = 0x6D4AFF, t.spacing = 140;
    } else return t;
    t.name = n;
    return t;
}

Theme Theme::parse(std::wstring_view name, std::wstring_view text) {
    auto kv = pairs(text);
    std::wstring base;
    for (auto& [k, v] : kv)
        if (k == L"base") base = v;
    Theme t = builtIn(base);
    t.name = name;
    const std::pair<const wchar_t*, uint32_t*> colours[] = {
        {L"background", &t.background}, {L"text", &t.text}, {L"heading", &t.heading}, {L"link", &t.link}, {L"code_text", &t.codeText},
        {L"code_background", &t.codeBackground}, {L"quote", &t.quote}, {L"faded", &t.faded}, {L"highlight", &t.highlight}};
    for (auto& [k, v] : kv) {
        for (auto& [name2, dst] : colours) {
            if (k != name2) continue;
            std::wstring h = v.starts_with(L"#") ? v.substr(1) : v;
            if (h.size() == 6 && std::all_of(h.begin(), h.end(), iswxdigit)) *dst = wcstoul(h.c_str(), nullptr, 16);
        }
        if (k == L"dark") t.dark = v == L"true";
        if (k == L"font" && !v.empty() && v.size() < 32) t.font = v;
        if (k == L"code_font" && !v.empty() && v.size() < 32) t.codeFont = v;
        if (k == L"size") t.size = number(v, 6, 48).value_or(t.size);
        if (k == L"spacing") t.spacing = number(v, 0, 600).value_or(t.spacing);
        if (k == L"headings")
            if (auto n = numbers(v); n.size() == 6)
                for (int i = 0; i < 6; i++) t.headings[i] = std::clamp(n[i], 50, 400);
    }
    return t;
}

std::vector<std::wstring> Theme::list(const fs::path& dir) {
    std::vector<std::wstring> out(std::begin(BUILT_IN), std::end(BUILT_IN)), own;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == L".theme")
            if (auto n = it->path().stem().wstring(); std::find(out.begin(), out.end(), n) == out.end()) own.push_back(n);
    std::sort(own.begin(), own.end());
    out.insert(out.end(), own.begin(), own.end());
    return out;
}

Theme Theme::load(const fs::path& dir, const std::wstring& name) {
    if (auto b = readFile(dir / (name + L".theme"))) return parse(name, decode(*b).text);
    return builtIn(name);
}

struct Flag {
    const wchar_t* key;
    bool Settings::*field;
};
static const Flag FLAGS[] = {{L"sidebar", &Settings::sidebar}, {L"sidebar_files", &Settings::sidebarFiles}, {L"visual", &Settings::visual}, {L"split", &Settings::split},
                             {L"status_bar", &Settings::statusBar}, {L"source_mode", &Settings::sourceMode}, {L"focus", &Settings::focus},
                             {L"always_on_top", &Settings::onTop}, {L"maximized", &Settings::maximized}};

std::wstring Settings::toIni() const {
    std::wstring s = L"theme=" + theme + L"\nzoom=" + std::to_wstring(zoom) + L"\nsplit_percent=" + std::to_wstring(splitPercent) + L"\n";
    for (auto& f : FLAGS) s += std::wstring(f.key) + (this->*f.field ? L"=true\n" : L"=false\n");
    if (window) {
        auto& w = *window;
        s += L"window=" + std::to_wstring(w[0]) + L"," + std::to_wstring(w[1]) + L"," + std::to_wstring(w[2]) + L"," + std::to_wstring(w[3]) + L"\n";
    }
    if (!folder.empty()) s += L"folder=" + folder + L"\n";
    for (auto& p : recentFiles) s += L"recent_file=" + p.wstring() + L"\n";
    return s;
}

Settings Settings::fromIni(std::wstring_view text) {
    Settings s;
    for (auto& [k, v] : pairs(text)) {
        for (auto& f : FLAGS)
            if (k == f.key && (v == L"true" || v == L"false")) s.*f.field = v == L"true";
        if (k == L"theme" && !v.empty()) s.theme = v;
        if (k == L"zoom") s.zoom = number(v, 30, 500).value_or(s.zoom);
        if (k == L"split_percent") s.splitPercent = number(v, 15, 85).value_or(s.splitPercent);
        if (k == L"folder") s.folder = v;
        if (k == L"window")
            if (auto n = numbers(v); n.size() == 4 && n[2] >= 300 && n[3] >= 200) s.window = {n[0], n[1], n[2], n[3]};
        if (k == L"recent_file" && !v.empty() && s.recentFiles.size() < 10) s.recentFiles.push_back(v);
    }
    return s;
}

Settings Settings::load(const fs::path& p) {
    auto b = readFile(p);
    return b ? fromIni(decode(*b).text) : Settings{};
}
bool Settings::save(const fs::path& p) const {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    return writeFile(p, toUtf8(toIni())) == 0;
}

static std::wstring env(const wchar_t* name) {
    wchar_t* v = nullptr;
    size_t n = 0;
    _wdupenv_s(&v, &n, name);
    std::wstring s = v ? v : L"";
    free(v);
    return s;
}
fs::path configDir() {
    if (auto v = env(L"CPPMARK_CONFIG_DIR"); !v.empty()) return v;
    if (auto v = env(L"APPDATA"); !v.empty()) return fs::path(v) / L"CppMark";
    return L".";
}

void remember(std::vector<fs::path>& list, const fs::path& p) {
    std::erase_if(list, [&](const fs::path& q) { return lower(q.wstring()) == lower(p.wstring()); });
    list.insert(list.begin(), p);
    if (list.size() > 10) list.resize(10);
}

bool isWord(const fs::path& p) { return lower(p.extension().wstring()) == L".docx"; }

bool isDocument(const fs::path& p) {
    // Word keeps a "~$name.docx" beside each document that it has open.
    if (isWord(p)) return !p.filename().wstring().starts_with(L"~$");
    std::wstring e = lower(p.extension().wstring());
    return e == L".md" || e == L".markdown" || e == L".mdown" || e == L".mkd" || e == L".txt";
}

std::vector<fs::path> documents(const fs::path& root, size_t limit) {
    std::vector<fs::path> out, queue{root};
    while (!queue.empty() && out.size() < limit) {
        fs::path dir = queue.back();
        queue.pop_back();
        std::error_code ec;
        for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && out.size() < limit; it.increment(ec)) {
            std::wstring n = it->path().filename().wstring();
            std::error_code e2;
            if (n.starts_with(L".") || n == L"node_modules" || n == L"target") continue;
            // Links and junctions are not followed, so loops are impossible.
            auto st = it->symlink_status(e2);
            if (st.type() == fs::file_type::directory) queue.push_back(it->path());
            else if (st.type() == fs::file_type::regular && isDocument(it->path())) out.push_back(it->path());
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::optional<int> fuzzy(std::wstring_view query, std::wstring_view name) {
    std::wstring q = lower(query), n = lower(name);
    int score = 0;
    size_t i = 0, last = std::wstring::npos;
    for (wchar_t c : q) {
        if (iswspace(c)) continue;
        size_t p = n.find(c, i);
        if (p == n.npos) return {};
        score += 1;
        if (last != n.npos && last + 1 == p) score += 5;
        if (p == 0 || !iswalnum(n[p - 1])) score += 3;
        last = p;
        i = p + 1;
    }
    return score * 100 - (int)n.size();
}
