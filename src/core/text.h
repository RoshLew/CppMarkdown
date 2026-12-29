// Encodings, line endings and safe file access.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

enum class Encoding { Utf8, Utf8Bom, Utf16Le, Utf16Be, Ansi };
enum class LineEnding { Crlf, Lf, Cr };

const wchar_t* label(Encoding e);
const wchar_t* label(LineEnding e);

std::wstring fromUtf8(std::string_view s);
std::string toUtf8(std::wstring_view s);
std::wstring lower(std::wstring_view s);

struct Decoded {
    std::wstring text;  // '\n' line breaks
    Encoding encoding = Encoding::Utf8;
    LineEnding ending = LineEnding::Crlf;
};
Decoded decode(std::string_view bytes);
// `lossy` is set when ANSI could not hold every character.
std::string encode(std::wstring_view text, Encoding e, LineEnding l, bool* lossy = nullptr);

std::optional<std::string> readFile(const std::filesystem::path& p);
// Writes beside the target and swaps it in, so a failed save keeps the old file.
// Returns a Windows error code, 0 for success.
unsigned long writeFile(const std::filesystem::path& p, std::string_view bytes);

std::wstring percentDecode(std::wstring_view s);
// Whether Windows would look for this path on another computer.
bool isNetworkPath(std::wstring_view path);
std::wstring pathToLink(std::wstring path);
std::wstring fileUrl(const std::filesystem::path& p);
