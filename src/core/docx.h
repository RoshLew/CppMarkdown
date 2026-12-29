// Word documents, converted to Markdown. Windows reads the package and its XML,
// so COM must be ready on the calling thread.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace docx {

struct Picture {
    std::wstring name;      // file name, as used in "images/name"
    std::string bytes;
    bool metafile = false;  // EMF or WMF, to be converted: `name` says PNG
};
struct Result {
    std::wstring error;     // why nothing could be read, or empty
    std::wstring text;      // Markdown with '\n' line breaks
    std::vector<Picture> pictures;
};
// Picture names start with `stem`.
Result read(std::string_view bytes, const std::wstring& stem);

}  // namespace docx
