// Use the reader's format table for the shelf icons, drag-and-drop and file picker.
#include "MoAssociations.h"
#include "EngineAll.h"

namespace Mo::Shelf {

// Folder views call this for every entry. Do not probe the filesystem to determine its type.
static int formatIndex(const char* path) {
    if (!path || !*path) return -1;
    auto name = path::GetBaseNameTemp(path);
    const char* ext = strrchr(name, '.');
    if (!ext) return -1;
    // Generic containers are deliberately absent from the Windows association list.
    if (str::EndsWithI(name, ".fb2.zip")) ext = ".fb2z";
    else if (str::EndsWithI(name, ".ps.gz")) ext = ".ps";
    else if (str::EqI(name, "read.me")) ext = ".txt";
    wchar_t suffix[16]{};
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, ext, -1, suffix, dimof(suffix))) return -1;
    for (int i = 0; i < Assoc::count; ++i) {
        if (!_wcsicmp(suffix, Assoc::types[i].ext)) return i;
    }
    return -1;
}

static bool supported(const char* path) {
    return formatIndex(path) >= 0;
}

static bool pick(HWND owner, bool folders, StrVec& paths) {
    if (!CanAccessDisk() || !IsWindow(owner)) return false;
    const auto title = local("Bookshelf", "书架");
    auto failed = [&]() {
        if (IsWindow(owner)) {
            MoConfirm(owner, local("Could not read the selection. Try dragging it onto the shelf.",
                                   "无法读取所选项目，请尝试直接拖到书架。"), title, MB_OK);
        }
        return false;
    };
    ScopedComPtr<IFileOpenDialog> dialog;
    FILEOPENDIALOGOPTIONS options{};
    if (!dialog.Create(CLSID_FileOpenDialog) || FAILED(dialog->GetOptions(&options))) return failed();
    options |= FOS_ALLOWMULTISELECT | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT;
    options |= folders ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST;
    if (FAILED(dialog->SetOptions(options))) return failed();
    dialog->SetTitle(folders ? ui("Add folders to the bookshelf", "添加文件夹到书架")
                             : ui("Add files to the bookshelf", "添加文件到书架"));
    dialog->SetOkButtonLabel(ui("Add to bookshelf", "加入书架"));
    std::wstring patterns;
    if (!folders) {
        const bool postscript = IsEnginePsAvailable();
        const auto mask = Assoc::available(postscript);
        for (int i = 0; i < Assoc::count; ++i) {
            if (mask & Assoc::bit(i)) {
                patterns += L"*";
                patterns += Assoc::types[i].ext;
                patterns += L";";
            }
        }
        patterns += L"*.fb2.zip;read.me";
        if (postscript) patterns += L";*.ps.gz";
        COMDLG_FILTERSPEC filters[] = {
            {ui("All supported documents", "所有支持的文档"), patterns.c_str()},
            {ui("PDF documents", "PDF 文档"), L"*.pdf"},
        };
        if (FAILED(dialog->SetFileTypes(dimof(filters), filters))) return failed();
    }
    HRESULT result = dialog->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED) || !IsWindow(owner)) return false;
    ScopedComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(result) || FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count))) return failed();
    for (DWORD i = 0; i < count; ++i) {
        ScopedComPtr<IShellItem> item;
        PWSTR file = nullptr;
        if (FAILED(items->GetItemAt(i, &item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &file))) {
            paths.Reset();
            return failed();
        }
        AutoFreeStr utf8 = ToUtf8(file);
        CoTaskMemFree(file);
        paths.Append(utf8);
    }
    return count != 0;
}

} // namespace Mo::Shelf
