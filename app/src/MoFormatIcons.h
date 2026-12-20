#pragma once
#include "MoAssociations.h"

// Per-surface cache shared by the file picker and bookshelf. Decode the
// embedded PNG frames without asking Explorer to open the original files.
namespace Mo::Assoc {
struct FormatIcons {
    std::unique_ptr<Gdiplus::Bitmap> images[count];
    int pixels = 0;
    Gdiplus::Bitmap* get(int index, int size) {
        if (index < 0 || index >= count) return nullptr;
        if (size != pixels) {
            for (auto& image : images) image.reset();
            pixels = size;
        }
        auto& image = images[index];
        if (image) return image.get();
        HMODULE module = GetModuleHandleW(nullptr);
        HRSRC dir = FindResourceW(module, MAKEINTRESOURCEW(types[index].icon), RT_GROUP_ICON);
        auto data = dir ? (BYTE*)LockResource(LoadResource(module, dir)) : nullptr;
        if (!data) return nullptr;
        int id = LookupIconIdFromDirectoryEx(data, TRUE, size, size, LR_DEFAULTCOLOR);
        HRSRC frame = FindResourceW(module, MAKEINTRESOURCEW(id), RT_ICON);
        auto bytes = frame ? (u8*)LockResource(LoadResource(module, frame)) : nullptr;
        if (bytes) image.reset(BitmapFromDataWin({bytes, SizeofResource(module, frame)}));
        return image.get();
    }
};
}
