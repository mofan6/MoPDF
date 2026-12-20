#pragma once

// Include after Settings.h. The settings serializer owns every string and
// ShelfLink independently, including links which share the same group.
#include <set>

namespace Mo::Shelf {

inline int groupIndex(GlobalPrefs* prefs, const char* name) {
    if (!prefs || !prefs->shelfGroups || str::IsEmpty(name)) return -1;
    for (int i = 0; i < prefs->shelfGroups->Size(); ++i) {
        if (str::EqI(prefs->shelfGroups->At(i), name)) return i;
    }
    return -1;
}

inline bool hasGroup(GlobalPrefs* prefs, const char* name) {
    return groupIndex(prefs, name) >= 0;
}

inline bool validGroupName(const char* name) {
    if (str::IsEmpty(name) || str::IsWs(*name) || str::IsWs(name[str::Len(name) - 1])) return false;
    for (auto p = name; *p; ++p) {
        if ((unsigned char)*p < 32) return false;
    }
    return true;
}

inline bool addGroup(GlobalPrefs* prefs, const char* name) {
    if (!prefs || !prefs->shelfGroups || !validGroupName(name) || hasGroup(prefs, name)) return false;
    AutoFree copy(str::Dup(name));
    if (!copy.Get() || !prefs->shelfGroups->Append(copy.Get())) return false;
    copy.Release();
    return true;
}

inline bool renameGroup(GlobalPrefs* prefs, const char* oldName, const char* newName) {
    int i = groupIndex(prefs, oldName);
    if (i < 0 || !validGroupName(newName)) return false;
    auto& current = prefs->shelfGroups->At(i);
    int other = groupIndex(prefs, newName);
    if (str::Eq(current, newName) || (other >= 0 && other != i)) return false;
    AutoFree copy(str::Dup(newName));
    if (!copy.Get()) return false;
    for (auto link : *prefs->shelfLinks) {
        if (str::EqI(link->groupName, current)) str::ReplaceWithCopy(&link->groupName, copy.Get());
    }
    free(current);
    current = copy.Release();
    return true;
}

inline bool removeGroup(GlobalPrefs* prefs, const char* name) {
    int i = groupIndex(prefs, name);
    if (i < 0) return false;
    AutoFree current(prefs->shelfGroups->PopAt(i));
    for (auto link : *prefs->shelfLinks) {
        if (str::EqI(link->groupName, current.Get())) str::ReplaceWithCopy(&link->groupName, "");
    }
    return true;
}

inline const char* resolveGroup(GlobalPrefs* prefs, const char* name) {
    if (str::IsEmpty(name)) return "";
    int i = groupIndex(prefs, name);
    return i >= 0 ? prefs->shelfGroups->At(i) : nullptr;
}

// Normalize only the path text. Never open existing links just to compare
// them, especially when an external drive or network share is offline.
inline TempWStr absolutePathTemp(const char* path) {
    if (str::IsEmpty(path)) return nullptr;
    auto slash = [](char ch) { return ch == '\\' || ch == '/'; };
    bool drive = ((*path >= 'a' && *path <= 'z') || (*path >= 'A' && *path <= 'Z')) &&
                 path[1] == ':' && slash(path[2]);
    bool unc = slash(path[0]) && slash(path[1]) && path[2] && path[2] != '.';
    if (!drive && !unc) return nullptr;
    auto input = ToWStrTemp(path);
    DWORD capacity = GetFullPathNameW(input, 0, nullptr, nullptr);
    if (!capacity) return nullptr;
    auto full = AllocArrayTemp<WCHAR>(capacity);
    DWORD n = GetFullPathNameW(input, capacity, full, nullptr);
    if (!n || n >= capacity) return nullptr;
    while (n > 3 && full[n - 1] == L'\\' && full[n - 2] != L':') full[--n] = 0;
    return full;
}

inline int addLinks(GlobalPrefs* prefs, const Vec<const char*>& paths, bool folder, const char* groupName) {
    if (!prefs || !prefs->shelfLinks || !paths.Size()) return 0;
    auto group = resolveGroup(prefs, groupName);
    if (!group) return 0;
    auto less = [](const WCHAR* a, const WCHAR* b) {
        return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_LESS_THAN;
    };
    std::set<const WCHAR*, decltype(less)> seen(less);
    for (auto link : *prefs->shelfLinks) {
        if (!str::IsEmpty(link->path)) seen.insert(ToWStrTemp(link->path));
    }
    int added = 0;
    for (auto path : paths) {
        auto full = absolutePathTemp(path);
        if (!full || !seen.insert(full).second) continue;
        ScopedMem<ShelfLink> link(AllocStruct<ShelfLink>());
        if (!link.Get()) break;
        AutoFree filePath(str::Dup(ToUtf8Temp(full)));
        AutoFree label(str::Dup(group));
        if (!filePath.Get() || !label.Get() || !prefs->shelfLinks->Append(link.Get())) break;
        *link.StealData() = {filePath.Release(), label.Release(), folder};
        ++added;
    }
    return added;
}

inline bool moveLink(GlobalPrefs* prefs, int index, const char* groupName) {
    if (!prefs || !prefs->shelfLinks || index < 0 || index >= prefs->shelfLinks->Size()) return false;
    auto group = resolveGroup(prefs, groupName);
    auto link = prefs->shelfLinks->At(index);
    if (!group || str::Eq(link->groupName, group)) return false;
    str::ReplaceWithCopy(&link->groupName, group);
    return true;
}

inline bool removeLink(GlobalPrefs* prefs, int index) {
    if (!prefs || !prefs->shelfLinks || index < 0 || index >= prefs->shelfLinks->Size()) return false;
    auto link = prefs->shelfLinks->PopAt(index);
    free(link->path);
    free(link->groupName);
    free(link);
    return true;
}

} // namespace Mo::Shelf
