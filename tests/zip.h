// Makes small Word documents for the tests: a zip file without compression.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

inline std::string makeZip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string o, dir;
    auto num = [](std::string& s, uint32_t v, int n) { for (; n--; v >>= 8) s += char(v & 255); };
    for (auto& [name, data] : files) {
        uint32_t crc = ~0u;
        for (unsigned char c : data) {
            crc ^= c;
            for (int i = 0; i < 8; i++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0);
        }
        std::string h;  // what both headers share
        num(h, 20, 2), num(h, 0, 2), num(h, 0, 2), num(h, 0x5A210000, 4), num(h, ~crc, 4);
        num(h, (uint32_t)data.size(), 4), num(h, (uint32_t)data.size(), 4), num(h, (uint32_t)name.size(), 2), num(h, 0, 2);
        num(dir, 0x02014B50, 4), num(dir, 20, 2);
        dir += h;
        num(dir, 0, 2), num(dir, 0, 2), num(dir, 0, 2), num(dir, 0, 4), num(dir, (uint32_t)o.size(), 4);
        dir += name;
        num(o, 0x04034B50, 4);
        o += h + name + data;
    }
    const auto at = (uint32_t)o.size(), n = (uint32_t)files.size();
    o += dir;
    num(o, 0x06054B50, 4), num(o, 0, 2), num(o, 0, 2), num(o, n, 2), num(o, n, 2), num(o, (uint32_t)dir.size(), 4), num(o, at, 4), num(o, 0, 2);
    return o;
}

// `extra` holds further parts, `rels` relationships of the document.
inline std::string makeDocx(const std::string& body, const std::string& rels = {}, std::vector<std::pair<std::string, std::string>> extra = {}) {
    const std::string x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>", pack = "http://schemas.openxmlformats.org/package/2006/";
    const std::string office = "http://schemas.openxmlformats.org/officeDocument/2006/";
    std::vector<std::pair<std::string, std::string>> v{
        {"[Content_Types].xml", x + "<Types xmlns=\"" + pack + "content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                                "<Default Extension=\"xml\" ContentType=\"application/xml\"/><Default Extension=\"png\" ContentType=\"image/png\"/></Types>"},
        {"_rels/.rels", x + "<Relationships xmlns=\"" + pack + "relationships\"><Relationship Id=\"r1\" Type=\"" + office + "relationships/officeDocument\" Target=\"word/document.xml\"/></Relationships>"},
        {"word/_rels/document.xml.rels", x + "<Relationships xmlns=\"" + pack + "relationships\">" + rels + "</Relationships>"},
        {"word/document.xml", x + "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\" xmlns:r=\"" + office + "relationships\" "
                              "xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" xmlns:m=\"" + office + "math\"><w:body>" + body + "</w:body></w:document>"}};
    v.insert(v.end(), extra.begin(), extra.end());
    return makeZip(v);
}
// One relationship of the document.
inline std::string makeRel(const std::string& id, const std::string& kind, const std::string& target, bool outside = false) {
    return "<Relationship Id=\"" + id + "\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/" + kind + "\" Target=\"" + target + "\"" + (outside ? " TargetMode=\"External\"" : "") + "/>";
}
