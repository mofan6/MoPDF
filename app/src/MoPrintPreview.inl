// MoPDF print preview. No spooler jobs are started from this dialog.
// The driver is queried with CreateIC. Only IDOK transfers the prepared PrintData.
static PrintScaleAdv PreviewScale(const char* value) {
    if (str::EqI(value, "fit")) return PrintScaleAdv::Fit;
    if (str::EqI(value, "none")) return PrintScaleAdv::None;
    return PrintScaleAdv::Shrink;
}

static void SetPreviewPaper(DEVMODEW& mode, WORD paper) {
    mode.dmFields &= ~(DM_PAPERWIDTH | DM_PAPERLENGTH | DM_FORMNAME);
    mode.dmFields |= DM_PAPERSIZE;
    mode.dmPaperSize = (short)paper;
}

// Driver-defined form IDs can change after a driver update. Check the physical
// dimensions (in tenths of a millimeter), and remap only an unambiguous match.
static int FindPreviewPaper(const Printer& printer, const PrinterDefaults& saved) {
    if (saved.paperSize <= 0 || saved.paperSize > USHRT_MAX || saved.paperWidth <= 0 || saved.paperHeight <= 0)
        return -1;
    int match = -1;
    for (int i = 0; i < printer.nPaperSizes; ++i) {
        POINT size = printer.paperSizes[i];
        if (size.x != saved.paperWidth || size.y != saved.paperHeight) continue;
        if (printer.papers[i] == saved.paperSize) return i;
        match = match == -1 ? i : -2;
    }
    return match >= 0 ? match : -1;
}

static void RememberPrintPreferences(const PrintData& pd) {
    if (!HasPermission(Perm::SavePreferences) || gDontSaveSettings) return;
    auto& saved = gGlobalPrefs->printerDefaults;
    auto& printer = *pd.printer;
    auto dm = printer.devMode;
    int paper = 0, orientation = 0;
    POINT size{};
    if (dm->dmFields & DM_PAPERSIZE) {
        for (int i = 0; i < printer.nPaperSizes; ++i) {
            if (printer.papers[i] != (WORD)dm->dmPaperSize) continue;
            paper = printer.papers[i];
            size = printer.paperSizes[i];
            break;
        }
    }
    if ((dm->dmFields & DM_ORIENTATION) &&
        (dm->dmOrientation == DMORIENT_PORTRAIT || dm->dmOrientation == DMORIENT_LANDSCAPE))
        orientation = dm->dmOrientation;
    const char* scale = pd.advData.scale == PrintScaleAdv::Fit ? "fit"
                        : pd.advData.scale == PrintScaleAdv::None ? "none" : "shrink";
    if (str::Eq(saved.printerName, printer.name) && str::Eq(saved.printScale, scale) &&
        saved.orientation == orientation && saved.paperSize == paper &&
        saved.paperWidth == size.x && saved.paperHeight == size.y) return;
    str::ReplaceWithCopy(&saved.printerName, printer.name);
    str::ReplaceWithCopy(&saved.printScale, scale);
    saved.orientation = orientation;
    saved.paperSize = paper;
    saved.paperWidth = size.x;
    saved.paperHeight = size.y;
    SaveSettings();
}

// Workers own their inputs and return through the UI dispatcher. A closing
// dialog never waits for a slow driver, file open, or page render.
struct PreviewDevice {
    HWND dialog;
    bool initial = false, ready = false, keepPapers = false;
    PrinterDefaults saved{};
    std::string name;
    std::vector<std::wstring> queues;
    std::unique_ptr<Printer> printer;
    ScopedMem<DEVMODEW> mode;
    PrintSheet sheet;

    bool probe(bool validate) {
        if (!printer || (validate && !ValidatePrinterMode(*printer))) return false;
        AutoDeleteDC info{CreateICW(nullptr, ToWStrTemp(printer->name), nullptr, printer->devMode)};
        return sheet.read(info, printer->devMode);
    }

    void run() {
        if (initial) {
            DWORD bytes = 0, count = 0;
            DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
            EnumPrintersW(flags, nullptr, 4, nullptr, 0, &bytes, &count);
            std::vector<BYTE> buffer(bytes);
            if (bytes && EnumPrintersW(flags, nullptr, 4, buffer.data(), bytes, &bytes, &count)) {
                auto list = (PRINTER_INFO_4W*)buffer.data();
                for (DWORD i = 0; i < count; ++i) queues.emplace_back(list[i].pPrinterName);
            }
            // Never open an old network queue just because it was in settings.
            for (auto& queue : queues) {
                if (name.empty() || lstrcmpiW(queue.c_str(), ToWStrTemp(name.c_str()))) continue;
                printer.reset(LoadPrinter(name.c_str(), false));
                if (!printer) break;
                auto dm = printer->devMode;
                if (dm->dmFields & DM_COPIES) dm->dmCopies = 1;
                int paper = FindPreviewPaper(*printer, saved);
                if (paper >= 0 && (dm->dmFields & DM_PAPERSIZE)) SetPreviewPaper(*dm, printer->papers[paper]);
                if ((dm->dmFields & DM_ORIENTATION) &&
                    (saved.orientation == DMORIENT_PORTRAIT || saved.orientation == DMORIENT_LANDSCAPE))
                    dm->dmOrientation = (short)saved.orientation;
                if ((ready = probe(true))) return;
                // Retry with driver defaults before falling back to the system queue.
                printer.reset(LoadPrinter(name.c_str(), false));
                if (printer && (printer->devMode->dmFields & DM_COPIES)) printer->devMode->dmCopies = 1;
                if ((ready = probe(false))) return;
                break;
            }
            auto current = GetDefaultPrinterNameTemp();
            name = current ? current : "";
        }
        bool validate = keepPapers || mode.Get();
        if (!keepPapers) {
            printer.reset(LoadPrinter(name.c_str(), false));
            if (!printer) return;
            if (mode) printer->SetDevMode(mode.StealData());
            else if (printer->devMode->dmFields & DM_COPIES) printer->devMode->dmCopies = 1;
        }
        ready = probe(validate);
    }
};

struct PreviewRender {
    HWND dialog;
    PrintedSheet page;
    EngineBase* engine;
    EngineBase* clone = nullptr;
    bool cloneFirst, hideAnnotations;
    Vec<SelectionOnPage> selection;
    RenderCancellation cancel;
    std::unique_ptr<RenderedBitmap> image;
    float factor;

    PreviewRender(const PrintData& pd, const PrintSheet& paper, const PrintOrder& order, int index, float scale)
        : page(pd, paper, order, index), engine(pd.engine), cloneFirst(pd.deferClone),
          hideAnnotations(pd.engine->hideAnnotations), factor(scale) {
        engine->AddRef();
        // The dialog can be gone before a cancelled render unwinds. Copy only
        // selected fragments on this side, never the whole document selection.
        if (page.selection) {
            for (int number : page.numbers) {
                auto part = std::lower_bound(pd.sel.begin(), pd.sel.end(), number,
                                             [](const SelectionOnPage& item, int n) { return item.pageNo < n; });
                while (part != pd.sel.end() && part->pageNo == number) selection.Append(*part++);
            }
            page.selection = &selection;
        }
    }

    ~PreviewRender() {
        cancel.Reset();
        SafeEngineRelease(&clone);
        SafeEngineRelease(&engine);
    }

    void run() {
        if (cloneFirst) {
            clone = engine->Clone();
            // The file may have been replaced while the dialog was opening.
            // Never apply the live document's ranges to an incompatible copy.
            if (clone && (clone->PageCount() != engine->PageCount() || !clone->AllowsPrinting()))
                SafeEngineRelease(&clone);
            if (clone) clone->hideAnnotations = hideAnnotations;
        }
        if (cancel.IsAborted()) return;
        auto area = page.sheet.printable;
        auto px = [&](int n) { return (int)roundf(n * factor); };
        Size size(std::max(1, px(page.sheet.paper.dx)), std::max(1, px(page.sheet.paper.dy)));
        auto bmp = std::make_unique<RenderedBitmap>(CreateMemoryBitmap(size), size);
        AutoDeleteDC dc{CreateCompatibleDC(nullptr)};
        if (!dc || !bmp->IsValid()) return;
        HGDIOBJ old = SelectObject(dc, bmp->GetBitmap());
        PatBlt(dc, 0, 0, size.dx, size.dy, WHITENESS);
        IntersectClipRect(dc, px(area.x), px(area.y), px(area.Right()), px(area.Bottom()));
        bool ok = page.draw(*(clone ? clone : engine), dc, &cancel, factor);
        SelectObject(dc, old);
        GdiFlush();
        if (ok && !cancel.IsAborted()) image = std::move(bmp);
    }

    void releaseWorker() {
        EngineMupdfReleaseThreadContext(engine);
        if (clone) EngineMupdfReleaseThreadContext(clone);
    }
};

struct PrintPreview {
    enum { Devices = 26300, Paper, Orientation, Pages, PageList, Scaling, Parity, Copies, Advanced,
           Prev, Next, Zoom, RenderTimer, Layout, MaxRanges = 10 };
    enum { All, Current, Custom, SelectionOnly };

    HWND h = nullptr;
    HFONT font = nullptr;
    PrintData& data;
    PrintSheet sheet;
    PrintOrder order;
    int current, total, index = 0;
    bool ready = false, syncing = false, pending = false, enlarged = false, rotateCells = false;
    float s = 1, w = 0, height = 0, right = 0, row = 0;
    Point pan{}, held{};
    Rect viewport;
    std::wstring sourcePages;
    PreviewDevice* device = nullptr;
    PreviewRender* job = nullptr;
    bool closing = false;
    std::unique_ptr<DoubleBuffer> frame;
    bool frameValid = false;
    std::unique_ptr<RenderedBitmap> image, previous;
    int displayed = -1, previousIndex = -1;
    float percent = 0, previousPercent = 0;

    PrintPreview(PrintData& pd, int page) : data(pd), order(pd), current(page), total(pd.engine->PageCount()) {}
    ~PrintPreview() { if (font) DeleteObject(font); }

    HWND control(int id) const { return GetDlgItem(h, id); }
    int px(float n) const { return (int)roundf(n * s); }
    int selected(int id) { return (int)SendDlgItemMessageW(h, id, CB_GETCURSEL, 0, 0); }
    void choose(int id, int n) { SendDlgItemMessageW(h, id, CB_SETCURSEL, n, 0); }
    int add(int id, const WCHAR* name) { return (int)SendDlgItemMessageW(h, id, CB_ADDSTRING, 0, (LPARAM)name); }
    bool compact() const { return height < 530; }
    float y(int i) const { return (compact() ? 61 : 66) + row * i; }
    float fieldTop(int i) const { return y(i) + (compact() ? 19 : 24); }
    float fieldHeight() const { return std::clamp(row - 23, 25.f, 32.f); }
    int copies() const { return GetDlgItemInt(h, Copies, nullptr, FALSE); }
    int sides() const { return data.layout.sides(order.count); }
    void refresh() {
        EnableWindow(control(Prev), index > 0);
        EnableWindow(control(Next), index + 1 < sides());
        EnableWindow(control(Zoom), image != nullptr);
        EnableWindow(control(IDOK), ready && image && !job && !pending && copies() > 0 && copies() <= 999);
        InvalidateRect(h, nullptr, FALSE);
    }

    void scalingOptions() {
        using Mo::ui;
        bool multi = data.layout.multiple();
        SendDlgItemMessageW(h, Scaling, CB_RESETCONTENT, 0, 0);
        if (multi) {
            add(Scaling, ui("Fit to cell", "等比缩放"));
            add(Scaling, ui("Rotate to fit", "自动旋转并缩放"));
            choose(Scaling, rotateCells ? 1 : 0);
        } else {
            add(Scaling, ui("Actual size", "实际大小"));
            add(Scaling, ui("Shrink oversized pages", "仅缩小过大页面"));
            add(Scaling, ui("Fit printable area", "适合可打印区域"));
            choose(Scaling, (int)data.advData.scale);
        }
        SetDlgItemTextW(h, Prev, multi ? ui("Prev", "上一面") : ui("Prev", "上一页"));
        SetDlgItemTextW(h, Next, multi ? ui("Next", "下一面") : ui("Next", "下一页"));
        InvalidateRect(control(Scaling), nullptr, FALSE);
    }

    void init(HWND owner) {
        using Mo::ui;
        s = DpiGet(owner) / 96.f;
        auto pos = WindowRect(owner);
        auto work = GetWorkAreaRect(pos, owner);
        int cx = std::min(work.dx - 12, px(962)), cy = std::min(work.dy - 12, px(674));
        auto frame = ShiftRectToWorkArea(Rect(pos.x + (pos.dx - cx) / 2, pos.y + (pos.dy - cy) / 2, cx, cy), owner, true);
        SetWindowPos(h, nullptr, frame.x, frame.y, cx, cy, SWP_NOACTIVATE | SWP_NOZORDER);
        SetWindowTextW(h, ui("Print preview", "打印预览"));
        w = ClientRect(h).dx / s;
        height = ClientRect(h).dy / s;
        // On a short work area the paper summary shares the title bar.
        row = (height - (compact() ? 126 : 166)) / 6;
        right = w - 314;
        viewport = Rect(px(22), px(72), px(right - 48), px(height - 148));
        font = CreateFontW(-px(14), 0, 0, 0, FW_MEDIUM, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                           CLEARTYPE_QUALITY, 0, Mo::uiFace);
        auto field = [&](int id, LPCWSTR cls, DWORD style, float x, float top, float width, float size,
                         LPCWSTR caption = L"") {
            HWND item = CreateWindowExW(0, cls, caption, style | WS_CHILD | WS_VISIBLE | WS_TABSTOP, px(x), px(top),
                                        px(width), px(size), h, (HMENU)(INT_PTR)id, GetModuleHandle(nullptr), nullptr);
            SendMessageW(item, WM_SETFONT, (WPARAM)font, FALSE);
            return item;
        };
        auto combo = [&](int id, float x, int line, float width, LPCWSTR title) {
            HWND item = field(id, L"ComboBox", CBS_DROPDOWNLIST | WS_VSCROLL, x, fieldTop(line), width, 250);
            SetPropW(item, L"Mo.PrintField", (HANDLE)title);
            SendMessageW(item, CB_SETITEMHEIGHT, (WPARAM)-1, px(fieldHeight() - 7));
        };
        auto button = [&](int id, float x, float top, float width, LPCWSTR text) {
            field(id, L"Button", BS_PUSHBUTTON, x, top, width, 37, text);
        };
        syncing = true;
        combo(Devices, right, 0, 292, ui("Printer", "打印机"));
        combo(Paper, right, 1, 165, ui("Paper size", "纸张大小"));
        combo(Orientation, right + 177, 1, 115, ui("Orientation", "纸张方向"));
        add(Orientation, ui("Portrait", "纵向"));
        add(Orientation, ui("Landscape", "横向"));
        combo(Pages, right, 2, 134, ui("Pages", "打印范围"));
        add(Pages, ui("All pages", "全部页面"));
        add(Pages, ui("Current page", "当前页"));
        add(Pages, ui("Custom", "指定页码"));
        if (data.sel.size()) add(Pages, ui("Selection", "选中区域"));
        choose(Pages, All);
        field(PageList, L"Edit", ES_AUTOHSCROLL, right + 151, fieldTop(2) + fieldHeight() / 2 - 10, 135, 20);
        SendDlgItemMessageW(h, PageList, EM_SETLIMITTEXT, 240, 0);
        combo(Layout, right, 3, 165, ui("Layout (cols × rows)", "多页合并（列 × 行）"));
        for (const auto& grid : printLayouts) {
            WCHAR label[48]{};
            swprintf_s(label, L"%d × %d    ·    %d %s", grid.columns, grid.rows, grid.capacity(),
                       grid.multiple() ? ui("pages", "页") : ui("page", "页"));
            add(Layout, label);
        }
        choose(Layout, 0);
        combo(Scaling, right, 4, 165, ui("Scaling", "页面缩放"));
        combo(Parity, right + 177, 4, 115, ui("Page subset", "单双页"));
        add(Parity, ui("All", "全部"));
        add(Parity, ui("Even", "仅偶数页"));
        add(Parity, ui("Odd", "仅奇数页"));
        choose(Parity, 0);
        field(Copies, L"Edit", ES_NUMBER | ES_CENTER, right + 6, fieldTop(5) + fieldHeight() / 2 - 10, 72, 20);
        SendDlgItemMessageW(h, Copies, EM_SETLIMITTEXT, 3, 0);
        SetDlgItemInt(h, Copies, 1, FALSE);
        button(Advanced, right + 97, fieldTop(5) + fieldHeight() / 2 - 18.5f, 195, ui("System print settings…", "系统打印设置…"));
        float mid = right / 2;
        float foot = height - 55;
        button(Prev, mid - 162, foot, 65, L"");
        button(Next, mid + 8, foot, 65, L"");
        scalingOptions();
        button(Zoom, mid + 83, foot, 78, ui("Zoom in", "放大"));
        button(IDCANCEL, right, foot, 121, ui("Cancel", "取消"));
        button(IDOK, right + 132, foot, 160, ui("Print", "打印"));
        if (!SetPropW(h, L"Mo.PrintPreview", (HANDLE)this)) {
            EndDialog(h, IDCANCEL);
            return;
        }
        auto query = new PreviewDevice;
        query->initial = true;
        query->saved = gGlobalPrefs->printerDefaults;
        if (query->saved.printerName) query->name = query->saved.printerName;
        query->saved.printerName = query->saved.printScale = nullptr;
        choose(Devices, add(Devices, ui("Finding printers…", "正在获取打印机…")));
        choose(Paper, add(Paper, L"A4"));
        choose(Orientation, 0);
        syncing = false;
        startDevice(query);
        Mo::dress(h, false, owner, true);
        SetFocus(control(Layout));
    }

    // A task is owned by the dispatcher until delivery, including after a
    // cancel. The receiving dialog checks identity in case Windows reused h.
    template<class Task> static void deliver(Task* task) {
        std::unique_ptr<Task> owner(task);
        auto preview = (PrintPreview*)GetPropW(task->dialog, L"Mo.PrintPreview");
        if (preview && !preview->closing) preview->complete(task);
    }

    template<class Task> static void deliveredAsync(Task* task) {
        // The result still owns an engine until it has been consumed or dropped.
        deliver(task);
        AtomicIntDec(&gDangerousThreadCount);
    }

    template<class Task> static void worker(Task* task) {
        {
            ScopedCom com;
            task->run();
            if constexpr (std::is_same_v<Task, PreviewRender>) task->releaseWorker();
        }
        uitask::Post(MkFunc0<Task>(deliveredAsync<Task>, task), nullptr);
    }

    template<class Task> void launch(Task* task, const char* name, bool background = true) {
        task->dialog = h;
        if (background) {
            AtomicIntInc(&gDangerousThreadCount);
            HANDLE thread = StartThread(MkFunc0<Task>(worker<Task>, task), name);
            if (thread) {
                CloseHandle(thread);
                return;
            }
            AtomicIntDec(&gDangerousThreadCount);
        }
        task->run();
        deliver(task);
    }

    void selectQueue(int n) {
        if (n < 0) return;
        int len = (int)SendDlgItemMessageW(h, Devices, CB_GETLBTEXTLEN, n, 0);
        if (len <= 0) return;
        std::vector<WCHAR> text(len + 1);
        if (SendDlgItemMessageW(h, Devices, CB_GETLBTEXT, n, (LPARAM)text.data()) == CB_ERR) return;
        auto query = new PreviewDevice;
        query->name = ToUtf8Temp(text.data());
        startDevice(query);
    }

    void startDevice(PreviewDevice* query) {
        device = query;
        ready = false;
        if (job) job->cancel.Abort();
        pending = false;
        KillTimer(h, RenderTimer);
        for (int id : {Devices, Paper, Orientation, Copies, Advanced}) EnableWindow(control(id), FALSE);
        if (query->initial) reload();
        else refresh();
        launch(query, "PrintDevice");
    }

    void complete(PreviewDevice* query) {
        if (device != query) return;
        device = nullptr;
        syncing = true;
        if (query->initial) {
            SendDlgItemMessageW(h, Devices, CB_RESETCONTENT, 0, 0);
            for (auto& name : query->queues) add(Devices, name.c_str());
            if (!query->printer && query->queues.empty())
                choose(Devices, add(Devices, Mo::ui("No printer", "未找到打印机")));
        }
        delete data.printer;
        data.printer = query->printer.release();
        ready = query->ready;
        sheet = ready ? query->sheet : PrintSheet{};
        auto printer = data.printer;
        if (!query->keepPapers) SendDlgItemMessageW(h, Paper, CB_RESETCONTENT, 0, 0);
        if (printer) {
            auto name = ToWStrTemp(printer->name);
            int id = (int)SendDlgItemMessageW(h, Devices, CB_FINDSTRINGEXACT, -1, (LPARAM)name);
            choose(Devices, id == CB_ERR ? add(Devices, name) : id);
            auto dm = printer->devMode;
            int paper = -1;
            for (int i = 0; i < printer->nPaperSizes; ++i) {
                if (!query->keepPapers) add(Paper, ToWStrTemp(printer->paperNames[i]));
                if ((dm->dmFields & DM_PAPERSIZE) && printer->papers[i] == (WORD)dm->dmPaperSize) paper = i;
            }
            if (paper == -1) {
                paper = printer->nPaperSizes;
                if (SendDlgItemMessageW(h, Paper, CB_GETCOUNT, 0, 0) <= paper)
                    add(Paper, Mo::ui("Custom", "自定义"));
            }
            choose(Paper, paper);
            SetDlgItemInt(h, Copies, (dm->dmFields & DM_COPIES) ? std::max(1, (int)dm->dmCopies) : 1, FALSE);
        } else {
            choose(Paper, add(Paper, L"A4"));
        }
        choose(Orientation, sheet.portrait ? 0 : 1);
        EnableWindow(control(Devices), TRUE);
        EnableWindow(control(Advanced), TRUE);
        EnableWindow(control(Paper), ready);
        EnableWindow(control(Orientation), ready);
        EnableWindow(control(Copies), ready && (printer->devMode->dmFields & DM_COPIES));
        syncing = false;
        reload();
    }

    bool parseRanges() {
        WCHAR text[256]{};
        GetDlgItemTextW(h, PageList, text, dimof(text));
        WCHAR* next = text;
        auto space = [&] { while (iswspace(*next)) ++next; };
        auto number = [&]() -> DWORD {
            space();
            if (*next < '0' || *next > '9') return 0;
            DWORD n = wcstoul(next, &next, 10);
            space();
            return n <= (DWORD)total ? n : 0;
        };
        while (data.ranges.size() < MaxRanges) {
            DWORD from = number(), to = from;
            if (*next == L'-' || *next == L'–') {
                ++next;
                to = number();
            }
            if (!from || !to) return false;
            data.ranges.Append(PRINTPAGERANGE{from, to});
            if (!*next) return true;
            if (*next != L',' && *next != L'，') return false;
            ++next;
        }
        return false;
    }

    std::wstring rangeText() {
        std::wstring result;
        for (const auto& r : data.ranges) {
            if (!result.empty()) result += L", ";
            result += std::to_wstring(r.nFromPage);
            if (r.nToPage != r.nFromPage) result += L"-" + std::to_wstring(r.nToPage);
        }
        return result;
    }

    void reload(bool reset = false) {
        syncing = true;
        int which = selected(Pages);
        data.ranges.Clear();
        data.printSelection = which == SelectionOnly;
        if (which == Custom) {
            if (!parseRanges()) data.ranges.Clear();
        } else if (which == Current) data.ranges.Append(PRINTPAGERANGE{(DWORD)current, (DWORD)current});
        else if (which == All) data.ranges.Append(PRINTPAGERANGE{1, (DWORD)total});
        if (which != Custom) SetDlgItemTextW(h, PageList, rangeText().c_str());
        EnableWindow(control(PageList), which != SelectionOnly);
        EnableWindow(control(Parity), which != SelectionOnly);
        // The fit used for a grid never replaces the saved single-page scale.
        if (data.layout.multiple()) rotateCells = selected(Scaling) == 1;
        else data.advData.scale = (PrintScaleAdv)selected(Scaling);
        data.advData.autoRotate = !data.layout.multiple() || rotateCells;
        data.advData.range = (PrintRangeAdv)selected(Parity);
        order = PrintOrder(data);
        syncing = false;
        request(reset ? 0 : index, true);
    }

    std::wstring sourceLabel() const {
        auto grid = data.layout;
        int count = grid.filled(order.count, index);
        if (!count || (!grid.multiple() && order.count == total && order.page(index) == index + 1)) return {};
        int start = index * grid.capacity();
        std::wstring result = Mo::ui("Source pages", "文档页码");
        result += L"   ";
        for (int i = 0; i < count;) {
            if (i) result += L", ";
            int first = order.page(start + i++);
            result += std::to_wstring(first);
            if (i == count) break;
            int step = order.page(start + i) - first;
            if (abs(step) != 1) continue;
            int last = first;
            while (i < count && order.page(start + i) - last == step) last = order.page(start + i++);
            result += L"–" + std::to_wstring(last);
        }
        return result;
    }

    void request(int next, bool optionsChanged = false) {
        KillTimer(h, RenderTimer);
        if (job) job->cancel.Abort();
        pan = {};
        if (optionsChanged) {
            previous.reset();
            displayed = previousIndex = -1;
        }
        index = std::clamp(next, 0, std::max(sides() - 1, 0));
        sourcePages = sourceLabel();
        // Retain a single neighbouring side so flipping back or reversing a
        // wheel gesture never requires re-rendering the same PDF pages.
        if (index == previousIndex) {
            std::swap(image, previous);
            std::swap(displayed, previousIndex);
            std::swap(percent, previousPercent);
        }
        pending = order.count > 0 && index != displayed;
        if (!order.count) image.reset();
        // Keep the last complete sheet on screen until its replacement is
        // ready. An old bitmap must never authorize printing changed options.
        refresh();
        if (!pending || job) return;
        // A slow driver should not prevent an offline A4 preview.
        if (device && SetTimer(h, RenderTimer, 95, nullptr)) return;
        if (GetFocus() == control(PageList) && SetTimer(h, RenderTimer, 65, nullptr)) return;
        render();
    }

    float fitScale(Size paper) const {
        return std::min((viewport.dx - px(36.f)) / (float)paper.dx,
                        (viewport.dy - px(36.f)) / (float)paper.dy);
    }

    void render() {
        KillTimer(h, RenderTimer);
        if (!pending || job || closing) return;
        pending = false;
        float scale = std::min(fitScale(sheet.paper) * (enlarged ? 2.f : 1.f),
                               2600.f / std::max(sheet.paper.dx, sheet.paper.dy));
        job = new PreviewRender(data, sheet, order, index, scale);
        launch(job, "PrintPreview", data.background || IsOfKind(data.engine, kindEngineMupdf));
    }

    void complete(PreviewRender* finished) {
        if (job != finished) return;
        job = nullptr;
        if (finished->cloneFirst) {
            data.deferClone = false;
            if (finished->clone) {
                std::swap(data.engine, finished->clone);
                data.background = true;
            }
        }
        if (!finished->cancel.IsAborted()) {
            if (displayed >= 0 && image) {
                previous = std::move(image);
                previousIndex = displayed;
                previousPercent = percent;
            }
            image = std::move(finished->image);
            displayed = image ? index : -1;
            percent = finished->page.percent;
        }
        if (pending) render();
        else refresh();
    }

    void stopWork() {
        closing = true;
        KillTimer(h, RenderTimer);
        if (job) job->cancel.Abort();
        job = nullptr;
        device = nullptr;
    }

    void close(int result) {
        if (closing) return;
        stopWork();
        Mo::dismissGlass(h);
        EndDialog(h, result);
    }

    void applyCopies() {
        if (!data.printer || !IsWindowEnabled(control(Copies))) return;
        auto mode = data.printer->devMode;
        mode->dmCopies = (short)std::clamp(copies(), 1, 999);
        mode->dmFields |= DM_COPIES;
    }

    // Keep the native property sheets, network printer picker and vendor options.
    // Both Print and Apply only return settings here. We still need confirmation
    // on the updated preview, so no output is possible from a nested dialog.
    void advanced() {
        applyCopies();
        PRINTDLGEXW args{};
        args.lStructSize = sizeof(args);
        args.hwndOwner = h;
        args.Flags = PD_USEDEVMODECOPIESANDCOLLATE | PD_COLLATE;
        if (!data.sel.size()) args.Flags |= PD_NOSELECTION;
        int which = selected(Pages);
        if (which == Current) args.Flags |= PD_CURRENTPAGE;
        if (which == SelectionOnly) args.Flags |= PD_SELECTION;
        if (which == Custom && data.ranges.size()) args.Flags |= PD_PAGENUMS;
        PRINTPAGERANGE ranges[MaxRanges]{};
        args.nMaxPageRanges = MaxRanges;
        args.nPageRanges = (DWORD)data.ranges.size();
        for (DWORD i = 0; i < args.nPageRanges; i++) ranges[i] = data.ranges[i];
        args.lpPageRanges = ranges;
        args.nMinPage = 1;
        args.nMaxPage = total;
        args.nCopies = 1;
        args.nStartPage = START_PAGE_GENERAL;
        auto options = data.advData;
        ScopedMem<DLGTEMPLATE> dlgTemplate;
        // Our extra tab exposes single-page scaling. A grid has its own fit
        // options in the preview. Keep all native printer tabs available.
        HPROPSHEETPAGE advancedSheet = data.layout.multiple() ? nullptr : CreatePrintAdvancedPropSheet(&options, dlgTemplate);
        args.lphPropertyPages = &advancedSheet;
        args.nPropertyPages = advancedSheet ? 1 : 0;
        if (data.printer) {
            auto mode = data.printer->devMode;
            args.hDevMode = GlobalMemDup(mode, mode->dmSize + mode->dmDriverExtra);
            auto name = ToWStrTemp(data.printer->name);
            size_t length = wcslen(name) + 1;
            std::vector<WCHAR> storage(sizeof(DEVNAMES) / sizeof(WCHAR) + length + 1);
            auto names = (DEVNAMES*)storage.data();
            names->wDeviceOffset = sizeof(DEVNAMES) / sizeof(WCHAR);
            names->wDriverOffset = names->wOutputOffset = (WORD)(names->wDeviceOffset + length);
            memcpy(storage.data() + names->wDeviceOffset, name, length * sizeof(WCHAR));
            args.hDevNames = GlobalMemDup(storage.data(), storage.size() * sizeof(WCHAR));
        }
        defer {
            GlobalFree(args.hDevNames);
            GlobalFree(args.hDevMode);
        };
        HRESULT result = PrintDlgExW(&args);
        if (!IsWindow(h)) return;
        auto problem = [&] { MessageBoxWarning(h, _TRA("Couldn't initialize printer"), _TRA("Printing problem.")); };
        if (result != S_OK) return problem();
        if (args.dwResultAction != PD_RESULT_PRINT && args.dwResultAction != PD_RESULT_APPLY) return;
        size_t chars = GlobalSize(args.hDevNames) / sizeof(WCHAR);
        auto names = (DEVNAMES*)GlobalLock(args.hDevNames);
        if (!names) return problem();
        const char* name = nullptr;
        if (chars >= sizeof(DEVNAMES) / sizeof(WCHAR) && names->wDeviceOffset < chars) {
            auto text = (WCHAR*)names + names->wDeviceOffset;
            size_t limit = chars - names->wDeviceOffset;
            size_t length = wcsnlen(text, limit);
            if (length < limit) name = ToUtf8Temp(text, length);
        }
        GlobalUnlock(args.hDevNames);
        if (str::IsEmpty(name)) return problem();
        auto query = std::make_unique<PreviewDevice>();
        query->name = name;
        if (args.hDevMode) {
            auto mode = (DEVMODEW*)GlobalLock(args.hDevMode);
            if (ValidPrinterMode(mode, GlobalSize(args.hDevMode)))
                query->mode.Set((DEVMODEW*)memdup(mode, mode->dmSize + mode->dmDriverExtra));
            if (mode) GlobalUnlock(args.hDevMode);
            if (!query->mode) return problem();
        }
        syncing = true;
        if (!data.layout.multiple()) choose(Scaling, (int)options.scale);
        choose(Parity, (int)options.range);
        if (args.Flags & PD_SELECTION) choose(Pages, SelectionOnly);
        else if (args.nPageRanges && ((args.Flags & PD_PAGENUMS) ||
                 ((args.Flags & PD_CURRENTPAGE) && args.nPageRanges == 1 && ranges[0].nFromPage == ranges[0].nToPage))) {
            data.ranges.Clear();
            for (DWORD i = 0; i < args.nPageRanges && i < MaxRanges; i++) data.ranges.Append(ranges[i]);
            choose(Pages, Custom);
            SetDlgItemTextW(h, PageList, rangeText().c_str());
        } else choose(Pages, (args.Flags & PD_CURRENTPAGE) ? Current : All);
        index = 0;
        syncing = false;
        startDevice(query.release());
    }

    Rect paperRect() {
        // During an orientation change the visible bitmap still has its
        // original aspect ratio until the new paper is fully rendered.
        Size paper = image ? image->GetSize() : sheet.paper;
        float ratio = fitScale(paper);
        if (enlarged) ratio *= 2;
        int dx = (int)roundf(paper.dx * ratio), dy = (int)roundf(paper.dy * ratio);
        int mx = std::max(0, (dx - viewport.dx) / 2 + px(10));
        int my = std::max(0, (dy - viewport.dy) / 2 + px(10));
        pan.x = std::clamp(pan.x, -mx, mx);
        pan.y = std::clamp(pan.y, -my, my);
        return Rect(viewport.x + (viewport.dx - dx) / 2 + pan.x, viewport.y + (viewport.dy - dy) / 2 + pan.y, dx, dy);
    }

    void paint(HDC out, bool snapshot = false) {
        using namespace Mo;
        // Glass flyouts and the departure layer ask for WM_PRINTCLIENT. Give
        // them the displayed frame, including the last completed preview.
        if (snapshot && frameValid) {
            frame->Flush(out);
            return;
        }
        if (!frame) frame = std::make_unique<DoubleBuffer>(h, ClientRect(h), true);
        HDC dc = frame->GetDC();
        glassBackground(h, dc);
        auto& theme = colors();
        auto paper = paperRect();
        {
            G g(dc);
            g.ScaleTransform(s, s);
            g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            auto label = [&](float x, int i, const WCHAR* caption) {
                text(g, caption, x, y(i), 170, 19, 13, ink(theme.low));
            };
            auto caption = [&](int id) { return (LPCWSTR)GetPropW(control(id), L"Mo.PrintField"); };
            label(right, 0, caption(Devices));
            label(right, 1, caption(Paper));
            label(right + 177, 1, caption(Orientation));
            label(right, 2, caption(Pages));
            label(right + 145, 2, ui("Page numbers", "页码"));
            label(right, 3, caption(Layout));
            label(right, 4, caption(Scaling));
            label(right + 177, 4, caption(Parity));
            label(right, 5, ui("Copies", "份数"));
            auto grid = data.layout;
            int filled = grid.filled(order.count, index);
            float top = fieldTop(3), badge = fieldHeight();
            box(g, right + 177, top, 115, badge, 9, ink(theme.accent, 15));
            float dx = (sheet.portrait ? .6f : .78f) * badge / grid.columns;
            float dy = (sheet.portrait ? .78f : .6f) * badge / grid.rows;
            for (int slot = 0; slot < grid.capacity(); ++slot) {
                float x = right + 199 + (slot % grid.columns - grid.columns * .5f) * dx;
                float y0 = top + badge / 2 + (slot / grid.columns - grid.rows * .5f) * dy;
                box(g, x + .8f, y0 + .8f, dx - 1.6f, dy - 1.6f, 1.4f, ink(theme.accent, slot < filled ? 188 : 39));
            }
            std::wstring sideCount = std::to_wstring(sides()) + L" " + (sides() == 1 ? ui("side", "面") : ui("sides", "面"));
            text(g, sideCount.c_str(), right + 215, top, 73, badge, 13, ink(theme.accent), true, true);
            WCHAR summary[140]{};
            if (grid.multiple()) {
                swprintf_s(summary, L"%.1f × %.1f mm    ·    %d %s", sheet.paper.dx * 25.4 / sheet.dpi(),
                           sheet.paper.dy * 25.4 / sheet.dpi(), order.count, order.count == 1 ? ui("page", "页") : ui("pages", "页"));
            } else {
                swprintf_s(summary, L"%.1f × %.1f mm    ·    %.1f%%",
                           sheet.paper.dx * 25.4 / sheet.dpi(), sheet.paper.dy * 25.4 / sheet.dpi(), percent);
            }
            const WCHAR* detail = device ? ui("Reading printer settings", "正在读取打印机设置")
                                 : !ready ? ui("No available printer · A4 preview", "暂无可用打印机 · A4 预览")
                                 : copies() < 1 || copies() > 999 ? ui("Enter 1–999 copies", "份数须在 1–999 之间")
                                 : pending || job ? ui("Updating preview", "正在更新预览")
                                 : image ? summary : L"";
            text(g, detail, right, compact() ? 14 : height - 98, compact() ? 246 : 292, 28, 13, ink(theme.accent), true);
            WCHAR counter[96]{};
            swprintf_s(counter, L"%d / %d", order.count ? index + 1 : 0, sides());
            text(g, counter, right / 2 - 96, height - 55, 104, 37, 13, ink(theme.fg), true, true);
            text(g, sourcePages.c_str(), 198, 0, right - 204, 56, 13, ink(theme.low));
            box(g, 18, 68, right - 40, height - 140, 13, ink(theme.canvas, 218), ink(theme.fg, 18));
            g.SetClip(gp::RectF(viewport.x / s, viewport.y / s, viewport.dx / s, viewport.dy / s));
            if (image) {
                for (int i = 5; i > 0; --i)
                    box(g, paper.x / s - i, paper.y / s + 2 - i, paper.dx / s + 2 * i, paper.dy / s + 2 * i, 3,
                        ink(0, 6));
            } else {
                LPCWSTR status = !order.count ? ui("Check page numbers and odd/even settings (e.g. 1, 3-5)",
                                                    "请检查页码和单双页设置，例如 1, 3-5")
                                 : pending || job ? ui("Preparing preview…", "正在准备预览…")
                                                  : ui("Could not render this page", "该页预览生成失败");
                text(g, status, 24, 68, right - 52, height - 140, 14, ink(theme.low), false, true);
            }
        }
        if (image) {
            int old = SaveDC(dc);
            IntersectClipRect(dc, viewport.x, viewport.y, viewport.Right(), viewport.Bottom());
            image->Blit(dc, paper);
            RestoreDC(dc, old);
        }
        frameValid = frame->hdcBuffer != nullptr;
        frame->Flush(out);
    }

    bool command(int id, int code) {
        if (id == IDCANCEL) { close(IDCANCEL); return true; }
        if (syncing || closing) return false;
        if (device && (id == Devices || id == Paper || id == Orientation || id == Advanced)) return true;
        if (id == IDOK) {
            // Enter inside an edit box commits the edit; printing requires the
            // actual Print button. Escape always cancels without saving settings.
            if (GetFocus() == control(PageList) || GetFocus() == control(Copies)) {
                SetFocus(control(IDOK));
            } else if (ready && image && !pending && !job && IsWindowEnabled(control(IDOK))) {
                applyCopies();
                close(IDOK);
            }
        } else if (id == Advanced) advanced();
        else if (id == Prev || id == Next) request(index + (id == Next ? 1 : -1));
        else if (id == Zoom) {
            enlarged = !enlarged;
            SetDlgItemTextW(h, Zoom, enlarged ? Mo::ui("Fit", "整页") : Mo::ui("Zoom in", "放大"));
            request(index, true);
        } else if (id == Copies && code == EN_CHANGE) refresh();
        else if (id == PageList && code == EN_CHANGE) {
            choose(Pages, Custom);
            reload(true);
        } else if (code == CBN_SELCHANGE) {
            if (id == Devices) {
                selectQueue(selected(Devices));
            } else if (id == Layout) {
                int n = selected(Layout);
                if (n < 0 || n >= dimof(printLayouts)) return true;
                int first = index * data.layout.capacity();
                bool wasMulti = data.layout.multiple();
                data.layout = printLayouts[n];
                index = first / data.layout.capacity();
                if (wasMulti != data.layout.multiple()) scalingOptions();
                reload();
            } else if (data.printer && (id == Paper || id == Orientation)) {
                applyCopies();
                auto mode = data.printer->devMode;
                if (id == Paper) {
                    int n = selected(Paper);
                    if (n < 0 || n >= data.printer->nPaperSizes) return true;
                    SetPreviewPaper(*mode, data.printer->papers[n]);
                } else {
                    mode->dmFields |= DM_ORIENTATION;
                    mode->dmOrientation = selected(Orientation) == 0 ? DMORIENT_PORTRAIT : DMORIENT_LANDSCAPE;
                }
                auto query = new PreviewDevice;
                query->keepPapers = true;
                query->printer.reset(data.printer);
                data.printer = nullptr;
                startDevice(query);
            } else {
                reload(id != Scaling);
                if (id == Pages && selected(Pages) == Custom) {
                    SetFocus(control(PageList));
                    SendDlgItemMessageW(h, PageList, EM_SETSEL, 0, -1);
                }
            }
        } else return false;
        return true;
    }

    static INT_PTR CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto self = (PrintPreview*)GetWindowLongPtrW(h, DWLP_USER);
        if (msg == WM_INITDIALOG) {
            self = (PrintPreview*)lp;
            self->h = h;
            SetWindowLongPtrW(h, DWLP_USER, lp);
            self->init(GetWindow(h, GW_OWNER));
            return FALSE;
        }
        if (!self) return FALSE;
        switch (msg) {
            case WM_CLOSE: self->close(IDCANCEL); return TRUE;
            case WM_DESTROY:
                self->stopWork();
                self->frame.reset();
                self->frameValid = false;
                for (int id : {Devices, Paper, Orientation, Pages, Layout, Scaling, Parity})
                    RemovePropW(self->control(id), L"Mo.PrintField");
                RemovePropW(h, L"Mo.PrintPreview");
                SetWindowLongPtrW(h, DWLP_USER, 0);
                return FALSE;
            case WM_TIMER:
                if (wp != RenderTimer) return FALSE;
                self->render();
                return TRUE;
            case WM_COMMAND: return self->command(LOWORD(wp), HIWORD(wp));
            case WM_PRINTCLIENT:
                if (wp) self->paint((HDC)wp, true);
                return TRUE;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                self->paint(BeginPaint(h, &ps));
                EndPaint(h, &ps);
                return TRUE;
            }
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORLISTBOX:
            case WM_CTLCOLOREDIT: {
                auto dc = (HDC)wp;
                auto& theme = Mo::colors();
                COLORREF fill = Mo::ink(theme.tile).ToCOLORREF();
                SetBkColor(dc, fill);
                SetTextColor(dc, Mo::ink(IsWindowEnabled((HWND)lp) ? theme.fg : theme.low).ToCOLORREF());
                SetDCBrushColor(dc, fill);
                return (INT_PTR)GetStockObject(DC_BRUSH);
            }
            case WM_MOUSEWHEEL: {
                POINT pos{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(h, &pos);
                if (!self->viewport.Contains(pos.x, pos.y)) return FALSE;
                int direction = GET_WHEEL_DELTA_WPARAM(wp) < 0 ? 1 : -1;
                int next = self->index + direction;
                if (next >= 0 && next < self->sides()) self->request(next);
                return TRUE;
            }
            case WM_LBUTTONDOWN:
                if (self->enlarged && self->viewport.Contains(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
                    self->held = Point(GET_X_LPARAM(lp) - self->pan.x, GET_Y_LPARAM(lp) - self->pan.y);
                    SetCapture(h);
                    return TRUE;
                }
                return FALSE;
            case WM_MOUSEMOVE:
                if (GetCapture() == h && self->enlarged) {
                    self->pan = Point(GET_X_LPARAM(lp) - self->held.x, GET_Y_LPARAM(lp) - self->held.y);
                    InvalidateRect(h, nullptr, FALSE);
                    return TRUE;
                }
                return FALSE;
            case WM_LBUTTONUP:
                if (GetCapture() == h) ReleaseCapture();
                return FALSE;
        }
        return FALSE;
    }

    bool show(HWND owner) {
        struct alignas(DWORD) {
            DLGTEMPLATE dialog;
            WORD menu, windowClass, title;
        } memory{};
        memory.dialog.style = WS_POPUP | WS_CLIPCHILDREN;
        memory.dialog.dwExtendedStyle = WS_EX_TOOLWINDOW;
        memory.dialog.cx = 300;
        memory.dialog.cy = 220;
        return DialogBoxIndirectParamW(GetModuleHandle(nullptr), &memory.dialog, owner, proc, (LPARAM)this) == IDOK;
    }
};
