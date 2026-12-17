// MoPDF file associations. The installer and interactive picker use the same registry code.
#pragma once
#include <cstdint>
#include <string_view>

namespace Mo::Assoc {
enum Group { Document, Book, Comic, Image, Photo, Text, Groups };
struct Format {
    int icon;
    Group group;
    const wchar_t* ext;
};
inline constexpr Format types[] = {
#define MO_FORMAT(id, group, ext, color, path) {id, group, ext},
#include "MoFileTypes.inc"
#undef MO_FORMAT
};
using Selection = std::uint64_t;
inline constexpr int count = sizeof(types) / sizeof(types[0]);
static_assert(count < 64);
constexpr Selection bit(int index) { return Selection(1) << index; }
constexpr Selection all = bit(count) - 1;
// The installer adds only these document types. Keep this independent of table order.
inline constexpr Selection primary = [] {
    Selection mask = 0;
    for (int i = 0; i < count; ++i) {
        const std::wstring_view ext(types[i].ext);
        if (ext == L".pdf" || ext == L".xps" || ext == L".oxps" || ext == L".djvu" ||
            ext == L".djv" || ext == L".chm" || ext == L".epub") mask |= bit(i);
    }
    return mask;
}();

struct State {
    Selection registered = 0; // Offered by this copy of MoPDF
    Selection defaults = 0;   // Current handlers reported by the shell
};
Selection available(bool postscript);
State readState();
// Only the short-lived registration process requests elevation.
DWORD request(HWND owner, Selection selected);
bool isMaintenance(const char* args);
DWORD maintain(const char* args);
bool openDefaults();
} // namespace Mo::Assoc
