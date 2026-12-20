// The bookshelf shares the home canvas and owns one view per window.
// File history, open tabs and directory contents have separate lifetimes.
namespace Mo::Shelf {
using std::string;
using std::wstring;
constexpr int groupCmd = 30000;
enum Action { Back, Files, Folders, NewGroup, Group, GroupMenu, Sort, Prev, Next,
              GroupsPrev, GroupsNext, Open, More, Up, Refresh };
struct Entry {
    string path, group;
    wstring name;
    int format;
    bool folder() const { return format < 0; }
};
struct Location {
    string path;
    int page = 0;
};
struct GroupRail {
    struct Row {
        int id, link, more;
        Spring tint{0,0,0,145};
    };
    std::vector<Row> rows;
    BookmarkBar mark;
    Spring pill;
    float left=0, top=0, width=0, step=0, dpi=0;
    int page=-1, selected=-1;
    bool fading=false, moving=false;
};
struct Cover {
    string path;
    std::unique_ptr<gp::Bitmap> image;
    bool ready = false;
    int link = -1;
    Rect area;
    Spring fade{0,0,0,165};
};
struct View {
    GroupRail rail;
    string group;
    bool all = true;
    std::vector<Entry> rows;
    std::vector<Location> trail{{}};
    Assoc::FormatIcons icons;
    // Keep only the cards on screen. Retiring a slot cancels its queued work.
    std::vector<std::shared_ptr<Cover>> covers;
    bool decoding = false;
    int groupPage = 0, groupPages = 1, groupCapacity = 1;
    int pages = 1, wheel = 0, divider = 0;
    bool loading = false, failed = false;
    unsigned generation = 0;
    bool inFolder() const { return trail.size() > 1; }
    int& page() { return trail.back().page; }
    int sort() const {
        int mode = std::clamp(gGlobalPrefs->shelfSort, 0, 2);
        return inFolder() && !mode ? 1 : mode;
    }
    void order() {
        int mode = sort();
        if (!mode) return;
        std::stable_sort(rows.begin(), rows.end(), [mode](const Entry& a, const Entry& b) {
            if (a.folder() != b.folder()) return a.folder();
            if (mode == 2 && a.format != b.format) {
                return _wcsicmp(Assoc::types[a.format].ext, Assoc::types[b.format].ext) < 0;
            }
            return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        });
    }
    void rebuild() {
        if (!group.empty() && !hasGroup(gGlobalPrefs, group.c_str())) { all = true; group.clear(); }
        if (inFolder()) { order(); return; }
        ++generation;
        loading = failed = false;
        rows.clear();
        auto& links = *gGlobalPrefs->shelfLinks;
        for (int i = links.Size() - 1; i >= 0; --i) {
            auto p = links.At(i);
            if (!p || str::IsEmpty(p->path)) continue;
            auto label = p->groupName ? p->groupName : "";
            if (!all && !str::EqI(label, group.c_str())) continue;
            auto base = path::GetBaseNameTemp(p->path);
            int kind = p->isFolder ? -1 : formatIndex(p->path);
            if (!p->isFolder && kind < 0) continue;
            rows.push_back({p->path, label, ToWStrTemp(*base ? base : p->path), kind});
        }
        order();
    }
};

static bool allowed() {
    return !gPluginMode && HasPermission(Perm::DiskAccess | Perm::SavePreferences);
}

struct CoverBatch {
    struct Request {
        std::weak_ptr<Cover> slot;
        string path;
        std::unique_ptr<gp::Bitmap> image;
    };
    HWND frame;
    std::weak_ptr<View> view;
    int pixels;
    std::vector<Request> requests;
};
static void queueCovers(MainWindow* win);
static void coversReady(CoverBatch* batch) {
    std::unique_ptr<CoverBatch> owned(batch);
    auto view = batch->view.lock();
    auto win = FindMainWindowByHwnd(batch->frame);
    if (!view || !win || win->shelf != view) return;
    view->decoding = false;
    if (!allowed()) return;
    bool visible = win->IsCurrentTabShelf() && !win->liveResize;
    for (auto& request : batch->requests) {
        auto slot = request.slot.lock();
        if (!slot) continue;
        slot->ready = true;
        slot->image = std::move(request.image);
        // Start the fade on the first frame that can actually present it.
        // The home-to-shelf transition may still be showing a snapshot.
        if (visible && slot->image && motion() && animate(win->hwndCanvas,0x4d51)) continue;
        slot->fade.move(1,true);
        if (visible) {
            auto rect = ToRECT(slot->area);
            InvalidateRect(win->hwndCanvas, &rect, FALSE);
        }
    }
    if (visible) queueCovers(win);
}
static void decodeCovers(CoverBatch* batch) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    {
        ScopedOle ole;
        for (auto& request : batch->requests) {
            if (request.slot.expired()) continue;
            request.image.reset(LoadShelfCover(request.path.c_str(),batch->pixels));
            ResetTempAllocator();
        }
    }
    uitask::Post(MkFunc0<CoverBatch>(coversReady,batch),"MoPDF:shelf-covers");
    AtomicIntDec(&gDangerousThreadCount);
}
static void queueCovers(MainWindow* win) {
    auto& view = *win->shelf;
    if (view.decoding || win->liveResize || !allowed()) return;
    // One worker per shelf. Small batches let a new page preempt an old one.
    CoverBatch* batch = nullptr;
    for (auto& slot : view.covers) {
        if (!slot || slot->ready) continue;
        if (!batch) batch = new CoverBatch{win->hwndFrame,win->shelf,std::clamp(DpiScale(win->hwndCanvas,192),192,384)};
        batch->requests.push_back({slot,slot->path});
        if (batch->requests.size() == 4) break;
    }
    if (!batch) return;
    AtomicIntInc(&gDangerousThreadCount);
    HANDLE thread = StartThread(MkFunc0<CoverBatch>(decodeCovers,batch),"MoPDF:shelf-covers");
    if (thread) {
        view.decoding = true;
        CloseHandle(thread);
    } else {
        AtomicIntDec(&gDangerousThreadCount);
        delete batch;
    }
}
static void repaint(MainWindow* win, bool switchingPage = false) {
    if (!switchingPage && !win->IsCurrentTabShelf()) return;
    bool interrupted = win->homeSlide != nullptr;
    if (switchingPage) stageHomeSlide(win);
    else win->homeSlide.reset();
    win->ResetHomeLinks();
    InvalidateRect(win->hwndCanvas, nullptr, FALSE);
    if (interrupted || win->homeSlide) UpdateWindow(win->hwndCanvas);
}
static void notify(MainWindow* win, const char* message) {
    ShowTemporaryNotification(win->hwndCanvas, message, 2400);
}
static void changed(MainWindow* win, const char* message = nullptr) {
    RefreshBookShelves();
    if (!SaveSettings()) {
        ShowWarningNotification(win->hwndCanvas, local("Could not save the bookshelf", "未能保存书架，请检查设置目录的写入权限"), 5000);
    } else if (message) notify(win, message);
}

// Never enumerate on paint or on startup. A late result must not replace
// another directory, another window's shelf or a tab that was just closed.
struct Scan {
    HWND frame;
    std::weak_ptr<View> view;
    unsigned generation;
    string path;
    std::vector<Entry> rows;
    bool failed = false;
};
static void scanned(Scan* result) {
    std::unique_ptr<Scan> owned(result);
    auto v = result->view.lock();
    auto win = FindMainWindowByHwnd(result->frame);
    if (!v || !win || win->shelf != v || v->generation != result->generation) return;
    v->loading = false;
    v->failed = result->failed;
    v->rows = std::move(result->rows);
    v->order();
    repaint(win);
}
static void scan(Scan* job) {
    string prefix = job->path;
    if (!path::IsSep(prefix.back())) prefix += '\\';
    WIN32_FIND_DATAW item{};
    HANDLE find = FindFirstFileExW(ToWStrTemp((prefix + "*").c_str()), FindExInfoBasic,
                                   &item, FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) {
        job->failed = GetLastError() != ERROR_FILE_NOT_FOUND;
    } else {
        do {
            if (job->view.expired()) break;
            if ((item.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
                !wcscmp(item.cFileName, L".") || !wcscmp(item.cFileName, L"..")) continue;
            AutoFreeStr file = ToUtf8(item.cFileName);
            bool folder = (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            int kind = folder ? -1 : formatIndex(file);
            if (folder || kind >= 0) job->rows.push_back({prefix + file.Get(), {}, item.cFileName, kind});
        } while (FindNextFileW(find, &item));
        job->failed = GetLastError() != ERROR_NO_MORE_FILES;
        FindClose(find);
    }
    uitask::Post(MkFunc0<Scan>(scanned, job), "MoPDF:shelf-folder");
    AtomicIntDec(&gDangerousThreadCount);
}
static void browse(MainWindow* win) {
    auto& v = *win->shelf;
    v.covers.clear();
    if (!v.inFolder()) {
        v.rebuild();
    } else {
        v.rows.clear();
        v.loading = true;
        v.failed = false;
        auto job = new Scan{win->hwndFrame, win->shelf, ++v.generation, v.trail.back().path};
        AtomicIntInc(&gDangerousThreadCount);
        HANDLE thread = StartThread(MkFunc0<Scan>(scan, job), "MoPDF:shelf-folder");
        if (thread) CloseHandle(thread);
        else {
            AtomicIntDec(&gDangerousThreadCount);
            delete job;
            v.loading = false;
            v.failed = true;
        }
    }
    repaint(win);
}
static void chooseGroup(MainWindow* win, const string& name, bool all = false) {
    auto& v = *win->shelf;
    v.group = name;
    v.all = all;
    v.trail.resize(1);
    v.page() = 0;
    v.groupPage = (groupIndex(gGlobalPrefs, name.c_str()) + 1) / v.groupCapacity;
    v.rebuild();
    repaint(win);
}
static void importPaths(MainWindow* win, StrVec& paths, int type = -1) {
    if (!allowed() || paths.IsEmpty()) return;
    Vec<const char*> files, dirs;
    for (auto path : paths) {
        if (str::IsEmpty(path)) continue;
        // The picker already checked existence and type. Only mixed drops need a stat.
        bool folder = type == 1 || (type < 0 && path::IsDirectory(path));
        if (folder) dirs.Append(path);
        else if (supported(path)) files.Append(path);
    }
    // Adding a recent file on Home must not navigate the background shelf.
    auto v = win->IsCurrentTabShelf() ? win->shelf : nullptr;
    const char* group = v ? v->group.c_str() : "";
    int n = addLinks(gGlobalPrefs, files, false, group);
    n += addLinks(gGlobalPrefs, dirs, true, group);
    if (!n) {
        notify(win, files.IsEmpty() && dirs.IsEmpty() ?
               local("Choose a supported document or folder", "请添加支持的文档或文件夹") :
               local("Already on the bookshelf", "所选项目已在书架中"));
        return;
    }
    if (v) {
        v->trail.resize(1);
        v->page() = 0;
    }
    int skipped = paths.Size() - n;
    auto msg = skipped ? str::FormatTemp(local("Added %d, skipped %d duplicate or unsupported items", "已加入 %d 项，跳过 %d 个重复或不支持的项目"), n, skipped)
                       : str::FormatTemp(local("Added %d to the bookshelf", "已加入书架 · %d 项"), n);
    changed(win, msg);
}
static bool current(MainWindow* win, const std::shared_ptr<View>& view) {
    return IsMainWindowValid(win) && win->shelf == view && win->IsCurrentTabShelf() && allowed();
}
static int menu(MainWindow* win, HMENU m, int x, int y, const wchar_t* title, int mode = 0) {
    POINT anchor{x, y};
    ClientToScreen(win->hwndCanvas, &anchor);
    win->DeleteToolTip();
    int cmd = Mo::popup(win, m, anchor.x, anchor.y, mode, 0, title);
    DestroyMenu(m);
    return cmd;
}
static void editGroup(MainWindow* win, const string& original, const string& movePath = {});
static int indexFor(const string& path) {
    auto& links = *gGlobalPrefs->shelfLinks;
    for (int i = 0; i < links.Size(); ++i)
        if (str::Eq(links.At(i)->path, path.c_str())) return i;
    return -1;
}
static void editGroup(MainWindow* win, const string& original, const string& movePath) {
    auto v = win->shelf;
    AutoFreeStr input;
    if (!original.empty()) input.SetCopy(original.c_str());
    if (!Dialog_ShelfGroup(win->hwndFrame, input) || !current(win, v) || str::IsEmpty(input)) return;
    string name(input.Get());
    if (name == original) return;
    if (str::EqI(input, local("All items", "全部")) || str::EqI(input, local("Ungrouped", "未分组")) ||
        !(original.empty() ? addGroup(gGlobalPrefs, input) : renameGroup(gGlobalPrefs, original.c_str(), input))) {
        notify(win, local("Choose another group name", "分组名称重复或无效，请换一个名称"));
        return;
    }
    if (!original.empty()) {
        for (auto other : gWindows) {
            if (other->shelf && other->shelf->group == original) other->shelf->group = name;
        }
    }
    if (!movePath.empty()) moveLink(gGlobalPrefs, indexFor(movePath), input);
    chooseGroup(win, name);
    changed(win);
}
static void groupMenu(MainWindow* win, string name, int x, int y) {
    auto v = win->shelf;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, ui("Rename group", "重命名分组"));
    AppendMenuW(m, MF_STRING, 2, ui("Remove group", "删除分组"));
    int cmd = menu(win, m, x, y, ToWStrTemp(name.c_str()), shelfGroupMenu);
    if (!current(win, v) || !hasGroup(gGlobalPrefs, name.c_str())) return;
    if (cmd == 1) editGroup(win, name);
    if (cmd == 2 && MoConfirm(win->hwndFrame, local("Links in this group will move to Ungrouped. Your files will stay where they are.",
            "组内链接会移到“未分组”，原文件保留在原处。"), local("Remove group?", "删除这个分组？"), MB_YESNO,
            local("Remove", "删除"), _TRA("Cancel")) == IDYES && current(win, v) && removeGroup(gGlobalPrefs, name.c_str())) {
        if (v->group == name) chooseGroup(win, "");
        changed(win);
    }
}
static void open(MainWindow* win, const Entry& item) {
    if (!absolutePathTemp(item.path.c_str())) return;
    if (item.folder()) {
        win->shelf->trail.push_back({item.path});
        browse(win);
        return;
    }
    LoadArgs args(item.path.c_str(), win);
    args.activateExisting = !IsCtrlPressed();
    StartLoadDocument(&args);
}
static void itemMenu(MainWindow* win, Entry item, int x, int y) {
    auto v = win->shelf;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, ui("Open", "打开"));
    AppendMenuW(m, MF_STRING, 2, ui("Show in folder", "在资源管理器中显示"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    std::vector<string> names{""};
    if (v->inFolder()) {
        AppendMenuW(m, MF_STRING, 3, ui("Add to bookshelf", "加入书架"));
    } else {
        HMENU groups = CreatePopupMenu();
        AppendMenuW(groups, MF_STRING, 4, ui("New group", "新建分组"));
        AppendMenuW(groups, MF_SEPARATOR, 0, nullptr);
        for (auto label : *gGlobalPrefs->shelfGroups) if (!str::IsEmpty(label)) names.emplace_back(label);
        for (int i = 0; i < (int)names.size(); ++i) {
            wstring label = i ? ToWStrTemp(names[i].c_str()) : ui("Ungrouped", "未分组");
            for (size_t j = 0; j < label.size(); ++j) if (label[j] == '&') label.insert(j++, 1, L'&');
            AppendMenuW(groups, MF_STRING | (item.group == names[i] ? MF_CHECKED : 0), groupCmd + i, label.c_str());
        }
        AppendMenuW(m, MF_POPUP, (UINT_PTR)groups, ui("Move to group", "移到分组"));
        AppendMenuW(m, MF_STRING, 5, ui("Remove from bookshelf", "从书架移除"));
    }
    int cmd = menu(win, m, x, y, item.name.c_str(), shelfItemMenu);
    if (!cmd || !current(win, v)) return;
    if (cmd == 1) open(win, item);
    else if (cmd == 2) MoPDFOpenPathInDefaultFileManager(item.path.c_str());
    else if (cmd == 3) {
        StrVec paths; paths.Append(item.path.c_str());
        importPaths(win, paths, item.folder() ? 1 : 0);
    } else if (cmd == 4) editGroup(win, "", item.path);
    else if (cmd == 5) {
        if (MoConfirm(win->hwndFrame, local("Remove this link? The original file or folder will be kept.",
                "仅从书架移除此链接，保留原文件或文件夹。"), local("Remove from bookshelf", "从书架移除"),
                MB_YESNO, local("Remove", "移除"), _TRA("Cancel")) == IDYES && current(win, v) &&
                removeLink(gGlobalPrefs, indexFor(item.path))) changed(win);
    } else if (cmd >= groupCmd && cmd - groupCmd < (int)names.size()) {
        if (moveLink(gGlobalPrefs, indexFor(item.path), names[cmd-groupCmd].c_str())) changed(win);
    }
}
static const wchar_t* sortName(int mode) {
    return mode == 2 ? ui("File type", "文件类型") : mode == 1 ? ui("Name", "名称") : ui("Recently added", "最近添加");
}
static void sortMenu(MainWindow* win, int x, int y) {
    auto v = win->shelf;
    HMENU m = CreatePopupMenu();
    for (int i = v->inFolder() ? 1 : 0; i < 3; ++i)
        AppendMenuW(m, MF_STRING | (i == v->sort() ? MF_CHECKED : 0), i + 1, sortName(i));
    int cmd = menu(win, m, x, y, ui("Sort by", "排序方式"), shelfSortMenu);
    if (cmd >= 1 && cmd <= 3 && current(win, v)) {
        gGlobalPrefs->shelfSort = cmd - 1;
        v->page() = 0;
        changed(win);
    }
}

static void turnPage(MainWindow* win, int direction, bool groups = false) {
    auto& v = *win->shelf;
    int& page = groups ? v.groupPage : v.page();
    int next = std::clamp(page + direction, 0, (groups ? v.groupPages : v.pages) - 1);
    if (page == next) return;
    page = next;
    repaint(win);
}
static void home(MainWindow* win) {
    if (auto previous = win->PreviousTab()) {
        SelectTabInWindow(previous);
        return;
    }
    // No other tab remains. Return to the standalone home canvas without
    // closing this window, even if other reader windows are open.
    if (auto tab = win->CurrentTab()) {
        RemoveTab(tab);
        delete tab;
    }
    win->shelf.reset();
    repaint(win, true);
}
static void back(MainWindow* win) {
    if (win->shelf->inFolder()) {
        win->shelf->trail.pop_back();
        browse(win);
    } else home(win);
}
} // namespace Mo::Shelf

void RefreshBookShelves() {
    for (auto win : gWindows) {
        if (!win->shelf) continue;
        win->shelf->rebuild();
        Mo::Shelf::repaint(win);
    }
}

void ShowBookShelf(MainWindow* win) {
    using namespace Mo::Shelf;
    if (!win || !allowed() || win->IsCurrentTabShelf()) return;
    if (RemovePropW(win->hwndCanvas, L"Mo.HomeTick")) Mo::stop(win->hwndCanvas, 0x4d50);
    if (!win->shelf) {
        win->shelf = std::make_shared<View>();
        win->shelf->rebuild();
    }
    if (win->TabCount()) SelectShelfTab(win);
    else repaint(win, true);
    if (IsMainWindowValid(win)) win->Focus();
}
void AddToBookShelf(MainWindow* win, const char* path) {
    StrVec files;
    files.Append(path);
    Mo::Shelf::importPaths(win, files);
}
void BookShelfDrop(MainWindow* win, StrVec& paths) {
    Mo::Shelf::importPaths(win, paths);
}
bool BookShelfKey(MainWindow* win, WPARAM key) {
    if (!win->IsCurrentTabShelf()) return false;
    using namespace Mo::Shelf;
    switch (key) {
        case VK_ESCAPE: case VK_BACK: back(win); break;
        case VK_PRIOR: case VK_LEFT: turnPage(win, -1); break;
        case VK_NEXT: case VK_RIGHT: turnPage(win, 1); break;
        case VK_HOME: turnPage(win, -win->shelf->pages); break;
        case VK_END: turnPage(win, win->shelf->pages); break;
        default: return false;
    }
    return true;
}
bool BookShelfWheel(MainWindow* win, WPARAM wp, LPARAM lp) {
    if (!win->IsCurrentTabShelf()) return false;
    POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(win->hwndCanvas, &pt);
    int x = pt.x, y = pt.y;
    if (!Mo::homeHit(win, x, y)) return true;
    auto& v = *win->shelf;
    int delta = GET_WHEEL_DELTA_WPARAM(wp);
    if ((v.wheel > 0) != (delta > 0)) v.wheel = 0;
    v.wheel += delta;
    if (abs(v.wheel) >= WHEEL_DELTA) {
        Mo::Shelf::turnPage(win, v.wheel > 0 ? -1 : 1, x < v.divider);
        v.wheel %= WHEEL_DELTA;
    }
    return true;
}

bool BookShelfAction(MainWindow* win, const char* target, int x, int y, bool context) {
    using namespace Mo::Shelf;
    if (str::Eq(target, "<mo.shelf>")) {
        ShowBookShelf(win);
        return true;
    }
    if (!win->IsCurrentTabShelf()) return false;
    auto view = win->shelf;
    if (!target || !allowed()) return true;
    int id = 0, i = 0;
    if (sscanf_s(target, "<s.%d.%d>", &id, &i) != 2) return true;
    auto& v = *view;
    if (!context) {
        StaticLink* link = nullptr;
        GetStaticLinkAtTemp(win->staticLinks, x, y, &link);
        if (link) {
            x = link->rect.x + (id == Mo::Shelf::Sort ? link->rect.dx : 0);
            y = link->rect.y + link->rect.dy + DpiScale(win->hwndCanvas, 4);
        }
    } else if (id == Group) id = GroupMenu;
    else if (id == Open) id = More;
    else if (id != More && id != GroupMenu) return true;
    switch (id) {
        case Back: home(win); break;
        case Up: back(win); break;
        case Refresh: browse(win); break;
        case Files: case Folders: {
            StrVec paths;
            if (pick(win->hwndFrame, id == Folders, paths) && current(win, view))
                importPaths(win, paths, id == Folders);
            break;
        }
        case NewGroup: editGroup(win, ""); break;
        case Group: case GroupMenu: {
            auto& groups = *gGlobalPrefs->shelfGroups;
            if (i < -2 || i >= groups.Size()) break;
            auto name = i < 0 ? "" : groups.At(i);
            if (id == Group) chooseGroup(win, name, i == -2);
            else if (i >= 0) groupMenu(win, name, x, y);
            break;
        }
        case Mo::Shelf::Sort: sortMenu(win, x, y); break;
        case Prev: case Next: turnPage(win, id == Prev ? -1 : 1); break;
        case GroupsPrev: case GroupsNext: turnPage(win, id == GroupsPrev ? -1 : 1, true); break;
        case Open: case More:
            if (i >= 0 && i < (int)v.rows.size()) {
                if (id == Open) open(win, v.rows[i]);
                else itemMenu(win, v.rows[i], x, y);
            }
            break;
    }
    return true;
}
