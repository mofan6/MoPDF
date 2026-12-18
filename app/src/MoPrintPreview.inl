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

struct PreviewRender {
    PrintedPage page;
    EngineBase* engine;
    RenderCancellation cancel;
    std::unique_ptr<RenderedBitmap> image;
    HANDLE thread = nullptr;
    float factor;

    PreviewRender(PrintData& pd, const PrintSheet& paper, int number, int pixels)
        : page(pd, paper, number), engine(pd.engine) {
        factor = (float)std::clamp(pixels, 960, 2600) / std::max(paper.paper.dx, paper.paper.dy);
    }
    ~PreviewRender() {
        if (thread) {
            cancel.Abort();
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
    }
    static void render(PreviewRender* self) {
        auto& page = self->page;
        auto area = page.sheet.printable;
        auto px = [&](int n) { return (int)roundf(n * self->factor); };
        Size size(std::max(1, px(page.sheet.paper.dx)), std::max(1, px(page.sheet.paper.dy)));
        auto bmp = std::make_unique<RenderedBitmap>(CreateMemoryBitmap(size), size);
        AutoDeleteDC dc{CreateCompatibleDC(nullptr)};
        if (!dc || !bmp->IsValid()) return;
        HGDIOBJ old = SelectObject(dc, bmp->GetBitmap());
        PatBlt(dc, 0, 0, size.dx, size.dy, WHITENESS);
        IntersectClipRect(dc, px(area.x), px(area.y), px(area.x + area.dx), px(area.y + area.dy));
        bool ok = page.draw(*self->engine, dc, &self->cancel, self->factor);
        SelectObject(dc, old);
        GdiFlush();
        if (ok) self->image = std::move(bmp);
    }
};

struct PrintPreview {
    enum { Devices = 26300, Paper, Orientation, Pages, PageList, Scaling, Parity, Copies, Advanced,
           Prev, Next, Zoom, RenderTimer, MaxRanges = 10 };
    enum { All, Current, Custom, SelectionOnly };

    HWND h = nullptr;
    HFONT font = nullptr;
    PrintData& data;
    PrintSheet sheet;
    PrintOrder order;
    int current, total, index = 0;
    bool ready = false, syncing = false, pending = false, enlarged = false;
    float s = 1, w = 0, height = 0, right = 0, row = 0;
    Point pan{}, held{};
    Rect viewport;
    std::unique_ptr<PreviewRender> job;
    std::unique_ptr<RenderedBitmap> image;
    float percent = 0;

    PrintPreview(PrintData& pd, int page) : data(pd), order(pd), current(page), total(pd.engine->PageCount()) {}
    ~PrintPreview() { if (font) DeleteObject(font); }

    HWND control(int id) const { return GetDlgItem(h, id); }
    int px(float n) const { return (int)roundf(n * s); }
    int selected(int id) { return (int)SendDlgItemMessageW(h, id, CB_GETCURSEL, 0, 0); }
    void choose(int id, int n) { SendDlgItemMessageW(h, id, CB_SETCURSEL, n, 0); }
    int add(int id, const WCHAR* name) { return (int)SendDlgItemMessageW(h, id, CB_ADDSTRING, 0, (LPARAM)name); }
    float y(int i) const { return 66 + row * i; }
    int copies() const { return GetDlgItemInt(h, Copies, nullptr, FALSE); }
    void refresh() {
        EnableWindow(control(Prev), index > 0);
        EnableWindow(control(Next), index + 1 < order.count);
        EnableWindow(control(Zoom), image != nullptr);
        EnableWindow(control(IDOK), ready && image && copies() > 0 && copies() <= 999);
        InvalidateRect(h, nullptr, FALSE);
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
        row = (height - 182) / 5;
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
            HWND item = field(id, L"ComboBox", CBS_DROPDOWNLIST | WS_VSCROLL, x, y(line) + 24, width, 250);
            SetPropW(item, L"Mo.PrintField", (HANDLE)title);
            SendMessageW(item, CB_SETITEMHEIGHT, (WPARAM)-1, px(25));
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
        field(PageList, L"Edit", ES_AUTOHSCROLL, right + 151, y(2) + 30, 135, 20);
        SendDlgItemMessageW(h, PageList, EM_SETLIMITTEXT, 240, 0);
        combo(Scaling, right, 3, 165, ui("Scaling", "页面缩放"));
        add(Scaling, ui("Actual size", "实际大小"));
        add(Scaling, ui("Shrink oversized pages", "仅缩小过大页面"));
        add(Scaling, ui("Fit printable area", "适合可打印区域"));
        choose(Scaling, (int)data.advData.scale);
        combo(Parity, right + 177, 3, 115, ui("Page subset", "单双页"));
        add(Parity, ui("All", "全部"));
        add(Parity, ui("Even", "仅偶数页"));
        add(Parity, ui("Odd", "仅奇数页"));
        choose(Parity, 0);
        field(Copies, L"Edit", ES_NUMBER | ES_CENTER, right + 6, y(4) + 30, 72, 20);
        SendDlgItemMessageW(h, Copies, EM_SETLIMITTEXT, 3, 0);
        SetDlgItemInt(h, Copies, 1, FALSE);
        button(Advanced, right + 97, y(4) + 21, 195, ui("System print settings…", "系统打印设置…"));
        float mid = right / 2;
        float foot = height - 55;
        button(Prev, mid - 162, foot, 65, ui("Prev", "上一页"));
        button(Next, mid + 8, foot, 65, ui("Next", "下一页"));
        button(Zoom, mid + 83, foot, 78, ui("Zoom in", "放大"));
        button(IDCANCEL, right, foot, 121, ui("Cancel", "取消"));
        button(IDOK, right + 132, foot, 160, ui("Print", "打印"));
        SetPropW(h, L"Mo.PrintPreview", (HANDLE)1);
        Mo::dress(h, false, owner, true);
        // Local and connected queues, including Print to PDF. Level 4 avoids
        // opening every remote printer while populating the dropdown.
        DWORD bytes = 0, count = 0;
        DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
        EnumPrintersW(flags, nullptr, 4, nullptr, 0, &bytes, &count);
        std::vector<BYTE> buffer(bytes);
        if (bytes && EnumPrintersW(flags, nullptr, 4, buffer.data(), bytes, &bytes, &count)) {
            auto list = (PRINTER_INFO_4W*)buffer.data();
            for (DWORD i = 0; i < count; i++) add(Devices, list[i].pPrinterName);
        }
        // Never open a queue from a settings file unless Windows still lists it.
        // This also avoids connecting to an obsolete network share on startup.
        auto saved = gGlobalPrefs->printerDefaults.printerName;
        if (!str::IsEmpty(saved))
            selectQueue((int)SendDlgItemMessageW(h, Devices, CB_FINDSTRINGEXACT, -1, (LPARAM)ToWStrTemp(saved)), true);
        if (!ready) selectPrinter(GetDefaultPrinterNameTemp());
        if (!data.printer && !count) choose(Devices, add(Devices, ui("No printer", "未找到打印机")));
        SetFocus(control(Devices));
    }

    void selectQueue(int n, bool restore = false) {
        if (n < 0) return;
        int len = (int)SendDlgItemMessageW(h, Devices, CB_GETLBTEXTLEN, n, 0);
        if (len <= 0) return;
        std::vector<WCHAR> text(len + 1);
        if (SendDlgItemMessageW(h, Devices, CB_GETLBTEXT, n, (LPARAM)text.data()) == CB_ERR) return;
        std::string name = ToUtf8Temp(text.data());
        selectPrinter(name.c_str(), restore);
        // Retry the current driver defaults before trying the system queue.
        if (restore && data.printer && !ready) selectPrinter(name.c_str());
    }

    void selectPrinter(const char* name, bool restore = false) {
        auto printer = NewPrinter(name);
        delete data.printer;
        data.printer = printer;
        if (printer) {
            auto dm = printer->devMode;
            if (dm->dmFields & DM_COPIES) dm->dmCopies = 1;
            if (restore) {
                const auto& saved = gGlobalPrefs->printerDefaults;
                int paper = FindPreviewPaper(*printer, saved);
                if (paper >= 0 && (dm->dmFields & DM_PAPERSIZE))
                    SetPreviewPaper(*dm, printer->papers[paper]);
                if ((dm->dmFields & DM_ORIENTATION) &&
                    (saved.orientation == DMORIENT_PORTRAIT || saved.orientation == DMORIENT_LANDSCAPE))
                    dm->dmOrientation = (short)saved.orientation;
            }
        }
        updateDevice(restore);
    }

    void updateDevice(bool restoring = false) {
        syncing = true;
        sheet = PrintSheet{};
        ready = false;
        auto printer = data.printer;
        SendDlgItemMessageW(h, Paper, CB_RESETCONTENT, 0, 0);
        if (printer) {
            auto name = ToWStrTemp(printer->name);
            int id = (int)SendDlgItemMessageW(h, Devices, CB_FINDSTRINGEXACT, -1, (LPARAM)name);
            choose(Devices, id == CB_ERR ? add(Devices, name) : id);
            if (!ValidatePrinterMode(*printer) && restoring) {
                syncing = false;
                return;
            }
            auto dm = printer->devMode;
            AutoDeleteDC info{CreateICW(nullptr, name, nullptr, dm)};
            ready = sheet.read(info, dm);
            for (int i = 0; i < printer->nPaperSizes; ++i) {
                add(Paper, ToWStrTemp(printer->paperNames[i]));
                if ((dm->dmFields & DM_PAPERSIZE) && printer->papers[i] == (WORD)dm->dmPaperSize) choose(Paper, i);
            }
            if (selected(Paper) < 0) choose(Paper, add(Paper, Mo::ui("Custom", "自定义")));
            SetDlgItemInt(h, Copies, (dm->dmFields & DM_COPIES) ? std::max(1, (int)dm->dmCopies) : 1, FALSE);
        } else {
            choose(Paper, add(Paper, L"A4"));
        }
        choose(Orientation, sheet.portrait ? 0 : 1);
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
        data.advData.scale = (PrintScaleAdv)selected(Scaling);
        data.advData.range = (PrintRangeAdv)selected(Parity);
        order = PrintOrder(data);
        syncing = false;
        request(reset ? 0 : index);
    }

    void request(int next) {
        if (job) job->cancel.Abort();
        image.reset();
        pan = {};
        index = std::clamp(next, 0, std::max(order.count - 1, 0));
        pending = order.count > 0;
        refresh();
        if (job || pending) {
            if (!SetTimer(h, RenderTimer, 15, nullptr)) {
                job.reset();
                tick(true);
            }
        }
    }

    // Coalesce rapid page changes. Only the active page has a bitmap, and
    // cancellation is joined before the document can be handed to the spooler.
    void tick(bool sync = false) {
        if (job && job->thread && WaitForSingleObject(job->thread, 0) == WAIT_TIMEOUT) return;
        if (job && job->cancel.IsAborted()) job.reset();
        if (!job && pending) {
            pending = false;
            job = std::make_unique<PreviewRender>(data, sheet, order.page(index), 2 * std::max(viewport.dx, viewport.dy));
            if (!sync && data.background)
                job->thread = StartThread(MkFunc0(PreviewRender::render, job.get()), "PrintPreview");
            if (job->thread) return;
            PreviewRender::render(job.get());
        }
        if (job) {
            image = std::move(job->image);
            percent = job->page.percent;
            job.reset();
        }
        KillTimer(h, RenderTimer);
        refresh();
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
        HPROPSHEETPAGE advancedSheet = CreatePrintAdvancedPropSheet(&options, dlgTemplate);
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
        std::unique_ptr<Printer> printer(NewPrinter(name));
        if (!printer) return problem();
        if (args.hDevMode) {
            auto mode = (DEVMODEW*)GlobalLock(args.hDevMode);
            auto copy = ValidPrinterMode(mode, GlobalSize(args.hDevMode))
                            ? (DEVMODEW*)memdup(mode, mode->dmSize + mode->dmDriverExtra) : nullptr;
            if (mode) GlobalUnlock(args.hDevMode);
            if (!copy) return problem();
            printer->SetDevMode(copy);
        }
        delete data.printer;
        data.printer = printer.release();
        syncing = true;
        choose(Scaling, (int)options.scale);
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
        updateDevice();
    }

    Rect paperRect() {
        const auto& paper = sheet.paper;
        float ratio = std::min((viewport.dx - px(36.f)) / (float)paper.dx, (viewport.dy - px(36.f)) / (float)paper.dy);
        if (enlarged) ratio *= 2;
        int dx = (int)roundf(paper.dx * ratio), dy = (int)roundf(paper.dy * ratio);
        int mx = std::max(0, (dx - viewport.dx) / 2 + px(10));
        int my = std::max(0, (dy - viewport.dy) / 2 + px(10));
        pan.x = std::clamp(pan.x, -mx, mx);
        pan.y = std::clamp(pan.y, -my, my);
        return Rect(viewport.x + (viewport.dx - dx) / 2 + pan.x, viewport.y + (viewport.dy - dy) / 2 + pan.y, dx, dy);
    }

    void paint(HDC out) {
        using namespace Mo;
        DoubleBuffer buffer(h, ClientRect(h));
        HDC dc = buffer.GetDC();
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
            label(right, 3, caption(Scaling));
            label(right + 177, 3, caption(Parity));
            label(right, 4, ui("Copies", "份数"));
            WCHAR summary[140]{};
            swprintf_s(summary, L"%.1f × %.1f mm    ·    %.1f%%",
                       sheet.paper.dx * 25.4 / sheet.dpi(), sheet.paper.dy * 25.4 / sheet.dpi(), percent);
            const WCHAR* detail = !ready ? ui("No available printer · A4 preview", "暂无可用打印机 · A4 预览")
                                 : copies() < 1 || copies() > 999 ? ui("Enter 1–999 copies", "份数须在 1–999 之间")
                                 : image ? summary : L"";
            text(g, detail, right, height - 98, 292, 28, 13, ink(theme.accent), true);
            WCHAR counter[96]{};
            swprintf_s(counter, L"%d / %d", order.count ? index + 1 : 0, order.count);
            text(g, counter, right / 2 - 96, height - 55, 104, 37, 13, ink(theme.fg), true, true);
            if (order.count && (order.count != total || order.page(index) != index + 1)) {
                std::wstring currentLabel = ui("Source page", "文档页码");
                currentLabel += L"   " + std::to_wstring(order.page(index));
                text(g, currentLabel.c_str(), 198, 0, right - 204, 56, 13, ink(theme.low));
            }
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
        buffer.Flush(out);
    }

    bool command(int id, int code) {
        if (id == IDCANCEL) { EndDialog(h, IDCANCEL); return true; }
        if (syncing) return false;
        if (id == IDOK) {
            // Enter inside an edit box commits the edit; printing requires the
            // actual Print button. Escape always cancels without saving settings.
            if (GetFocus() == control(PageList) || GetFocus() == control(Copies)) {
                SetFocus(control(IDOK));
            } else if (ready && image && IsWindowEnabled(control(IDOK))) {
                applyCopies();
                EndDialog(h, IDOK);
            }
        } else if (id == Advanced) advanced();
        else if (id == Prev || id == Next) request(index + (id == Next ? 1 : -1));
        else if (id == Zoom) {
            enlarged = !enlarged;
            pan = {};
            SetDlgItemTextW(h, Zoom, enlarged ? Mo::ui("Fit", "整页") : Mo::ui("Zoom in", "放大"));
            InvalidateRect(h, nullptr, FALSE);
        } else if (id == Copies && code == EN_CHANGE) refresh();
        else if (id == PageList && code == EN_CHANGE) {
            choose(Pages, Custom);
            reload(true);
        } else if (code == CBN_SELCHANGE) {
            if (id == Devices) {
                selectQueue(selected(Devices));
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
                updateDevice();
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
            case WM_CLOSE: EndDialog(h, IDCANCEL); return TRUE;
            case WM_DESTROY:
                KillTimer(h, RenderTimer);
                for (int id : {Devices, Paper, Orientation, Pages, Scaling, Parity})
                    RemovePropW(self->control(id), L"Mo.PrintField");
                RemovePropW(h, L"Mo.PrintPreview");
                SetWindowLongPtrW(h, DWLP_USER, 0);
                return FALSE;
            case WM_TIMER:
                if (wp != RenderTimer) return FALSE;
                self->tick();
                return TRUE;
            case WM_COMMAND: return self->command(LOWORD(wp), HIWORD(wp));
            case WM_PRINTCLIENT:
                if (wp) self->paint((HDC)wp);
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
                if (next >= 0 && next < self->order.count) self->request(next);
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
