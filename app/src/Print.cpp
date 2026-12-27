/* Copyright 2025 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "utils/BaseUtil.h"
#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include "utils/Dpi.h"
#include "utils/ScopedWin.h"
#include "utils/FileUtil.h"
#include "utils/UITask.h"
#include "utils/ThreadUtil.h"
#include "utils/WinUtil.h"

#include "wingui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "GlobalPrefs.h"
#include "AppSettings.h"
#include "ChmModel.h"
#include "DisplayModel.h"
#include "TextSelection.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "Notifications.h"
#include "MoPDF.h"
#include "MainWindow.h"
#include "WindowTab.h"
#include "Print.h"
#include "Selection.h"
#include "MoPDFDialogs.h"
#include "MoPDFProperties.h"
#include "Translations.h"

#include "utils/Log.h"
#include "MoSurface.h"
#include "MoDraw.inl"

#include "MoPrintLayout.h"

struct PrintData : PrintPlan {
    Printer* printer = nullptr;
    EngineBase* engine = nullptr;
    ProgressUpdateCb progressCb;
    RenderCancellation* cancellation = nullptr;
    bool background = false, deferClone = false;

    // A synchronous command-line job already owns a freshly opened document.
    PrintData(EngineBase* source, Printer* device) : printer(device), engine(source) { source->AddRef(); }

    PrintData(EngineBase* source, int rotation, const Vec<SelectionOnPage>* selection) {
        this->rotation = rotation;
        // A path-based clone cannot see pending edits. In this case retain
        // the in-memory document for both the preview and the confirmed job.
        // Reopening a large PDF can take longer than the entrance animation.
        // Let the first preview worker do it. Edited pages must stay in memory.
        if (IsOfKind(source, kindEngineMupdf)) deferClone = !EngineMupdfHasUnsavedAnnotations(source);
        else engine = source->Clone();
        if (engine) {
            engine->hideAnnotations = source->hideAnnotations;
            background = true;
        } else {
            source->AddRef();
            engine = source;
        }
        if (selection && sel.Append(*selection)) {
            auto before = [](const SelectionOnPage& a, const SelectionOnPage& b) { return a.pageNo < b.pageNo; };
            if (!std::is_sorted(sel.begin(), sel.end(), before))
                sel.SortTyped([](const SelectionOnPage* a, const SelectionOnPage* b) { return a->pageNo - b->pageNo; });
        }
    }

    PrintData(const PrintData&) = delete;
    PrintData& operator=(const PrintData&) = delete;

    ~PrintData() {
        delete printer;
        SafeEngineRelease(&engine);
    }
};

void Printer::SetDevMode(DEVMODEW* dm) {
    free((void*)devMode);
    devMode = dm;
}

Printer::~Printer() {
    str::Free(name);
    str::Free(output);
    free((void*)devMode);
    free((void*)papers);
    free((void*)paperSizes);
    free((void*)bins);
}

// Driver data may have a private tail. Validate both lengths before retaining
// a mode or copying it back into the system dialog's global-memory handle.
static bool ValidPrinterMode(const DEVMODEW* mode, size_t bytes) {
    constexpr size_t required = offsetof(DEVMODEW, dmFormName);
    return mode && bytes >= required && mode->dmSize >= required &&
           (size_t)mode->dmSize + mode->dmDriverExtra <= bytes;
}

static bool ReadPrinterMode(Printer& printer, HANDLE device, WCHAR* name) {
    LONG bytes = DocumentPropertiesW(nullptr, device, name, nullptr, nullptr, 0);
    if (bytes < (LONG)sizeof(DEVMODEW)) return false;
    ScopedMem<DEVMODEW> mode((DEVMODEW*)Allocator::AllocZero(nullptr, bytes));
    DWORD flags = DM_OUT_BUFFER | (printer.devMode ? DM_IN_BUFFER : 0);
    if (!mode || DocumentPropertiesW(nullptr, device, name, mode.Get(), printer.devMode, flags) != IDOK ||
        !ValidPrinterMode(mode.Get(), bytes)) return false;
    printer.SetDevMode(mode.StealData());
    return true;
}

// get all the important info about a printer
static Printer* LoadPrinter(const char* printerName, bool trays) {
    if (str::IsEmpty(printerName)) return nullptr;
    HANDLE hPrinter = nullptr;
    auto name = ToWStrTemp(printerName);
    if (!OpenPrinterW(name, &hPrinter, nullptr)) return nullptr;
    defer { ClosePrinter(hPrinter); };

    auto printer = std::make_unique<Printer>();
    printer->name = str::Dup(printerName);
    if (!ReadPrinterMode(*printer, hPrinter, name)) return nullptr;

    auto query = [&](WORD cap, void* data = nullptr) {
        return DeviceCapabilitiesW(name, nullptr, cap, (WCHAR*)data, nullptr);
    };
    // Driver names occupy fixed length fields and are not always terminated.
    auto readNames = [&](WORD cap, int count, int width, StrVec& names) {
        ScopedMem<WCHAR> buffer(AllocArray<WCHAR>((size_t)width * count));
        if (!buffer.Get() || query(cap, buffer.Get()) != count) return false;
        for (int i = 0; i < count; ++i) {
            auto field = buffer.Get() + (size_t)i * width;
            names.Append(ToUtf8Temp(field, wcsnlen(field, width)));
        }
        return true;
    };

    int n = query(DC_PAPERS);
    if (n <= 0 || n != query(DC_PAPERNAMES) || n != query(DC_PAPERSIZE)) return nullptr;
    printer->nPaperSizes = n;
    printer->papers = AllocArray<WORD>(n);
    printer->paperSizes = AllocArray<POINT>(n);
    if (!printer->papers || !printer->paperSizes || query(DC_PAPERS, printer->papers) != n ||
        query(DC_PAPERSIZE, printer->paperSizes) != n ||
        !readNames(DC_PAPERNAMES, n, 64, printer->paperNames)) return nullptr;

    // The interactive preview needs only paper sizes. Tray lookup is a
    // command-line option and can require several network round trips.
    if (!trays) return printer.release();
    // A printer with no selectable tray can still use its default source.
    n = query(DC_BINS);
    if (n > 0 && n == query(DC_BINNAMES)) {
        printer->bins = AllocArray<WORD>(n);
        if (printer->bins && query(DC_BINS, printer->bins) == n &&
            readNames(DC_BINNAMES, n, 24, printer->binNames)) printer->nBins = n;
    }
    return printer.release();
}

Printer* NewPrinter(const char* name) {
    return LoadPrinter(name, true);
}

// Make sure dy > dx i.e. it's tall not wide
static Size NormalizePaperSize(Size s) {
    if (s.dy > s.dx) {
        return Size(s.dx, s.dy);
    }
    return Size(s.dy, s.dx);
}

static void MessageBoxWarningCond(bool show, const char* msg, const char* title) {
    logf("%s: %s\n", title, msg);
    if (!show) {
        return;
    }
    MessageBoxWarning(nullptr, msg, title);
}

bool PrintSheet::read(HDC dc, const DEVMODEW* mode) {
    if (!dc) return false;
    Size size(GetDeviceCaps(dc, PHYSICALWIDTH), GetDeviceCaps(dc, PHYSICALHEIGHT));
    Rect area(GetDeviceCaps(dc, PHYSICALOFFSETX), GetDeviceCaps(dc, PHYSICALOFFSETY),
              GetDeviceCaps(dc, HORZRES), GetDeviceCaps(dc, VERTRES));
    int x = GetDeviceCaps(dc, LOGPIXELSX), y = GetDeviceCaps(dc, LOGPIXELSY);
    if (size.dx <= 0 || size.dy <= 0 || area.IsEmpty() || x <= 0 || y <= 0) return false;
    dpiX = x;
    dpiY = y;
    // Work in square units even on printers with different X and Y dpi.
    // Restore device pixels only when copying to the physical printer DC.
    paper = Size(MulDiv(size.dx, dpi(), x), MulDiv(size.dy, dpi(), y));
    printable = Rect(MulDiv(area.x, dpi(), x), MulDiv(area.y, dpi(), y),
                     MulDiv(area.dx, dpi(), x), MulDiv(area.dy, dpi(), y));
    portrait = mode && (mode->dmFields & DM_ORIENTATION) ? mode->dmOrientation == DMORIENT_PORTRAIT
                                                          : size.dx / (float)x < size.dy / (float)y;
    return true;
}

// A fresh output buffer is required when the driver changed or needs more
// private bytes than the DEVMODE returned by a previous dialog.
static bool ValidatePrinterMode(Printer& printer) {
    auto name = ToWStrTemp(printer.name);
    HANDLE device = nullptr;
    if (!OpenPrinterW(name, &device, nullptr)) return false;
    defer { ClosePrinter(device); };
    return ReadPrinterMode(printer, device, name);
}

Rect PrintLayout::cell(Rect area, int slot, int dpi) const {
    if (!multiple()) return area;
    // Divide the printable extent, with a 2 mm gutter but no extra outer
    // margins. Round shared boundaries, not individual widths.
    int gap = std::min(MulDiv(dpi, 20, 254), std::min(area.dx / columns, area.dy / rows) / 8);
    int col = slot % columns, row = slot / columns;
    auto x = [&](int n) { return area.x + MulDiv(area.dx + gap, n, columns); };
    auto y = [&](int n) { return area.y + MulDiv(area.dy + gap, n, rows); };
    return Rect::FromXY(x(col), y(row), x(col + 1) - gap, y(row + 1) - gap);
}

PrintedSheet::PrintedSheet(const PrintPlan& plan, const PrintSheet& paper, const PrintOrder& order, int index)
    : sheet(paper), layout(plan.layout), options(plan.advData), rotation(plan.rotation),
      selection(plan.printSelection ? &plan.sel : nullptr) {
    int count = layout.filled(order.count, index);
    if (!count) return;
    if (layout.multiple()) options.scale = PrintScaleAdv::Fit;
    int start = index * layout.capacity();
    for (int i = 0; i < count; ++i) numbers.Append(order.page(start + i));
}

bool PrintedSheet::draw(EngineBase& engine, HDC dc, RenderCancellation* cancel, float previewScale) {
    for (int slot = 0; slot < numbers.size(); ++slot) {
        if (cancel && cancel->IsAborted()) return false;
        Rect area = layout.cell(sheet.printable, slot, sheet.dpi());
        if (area.IsEmpty()) return false;
        if (!layout.multiple()) return drawPage(engine, dc, cancel, previewScale, numbers[slot], area);

        // A fallback low-resolution render can round past the edge. Clip in
        // destination pixels, using the same origin as the bitmap transfer.
        auto x = [&](int n) { return previewScale ? (int)roundf(n * previewScale)
                                                 : MulDiv(n - sheet.printable.x, sheet.dpiX, sheet.dpi()); };
        auto y = [&](int n) { return previewScale ? (int)roundf(n * previewScale)
                                                 : MulDiv(n - sheet.printable.y, sheet.dpiY, sheet.dpi()); };
        int saved = SaveDC(dc);
        if (!saved) return false;
        int clip = IntersectClipRect(dc, x(area.x), y(area.y), x(area.Right()), y(area.Bottom()));
        bool ok = clip > NULLREGION && drawPage(engine, dc, cancel, previewScale, numbers[slot], area);
        if (!RestoreDC(dc, saved) || !ok) return false;
    }
    return numbers.size() != 0;
}

// Coordinates inside a cell are square printer units. The preview includes
// the hardware margins, whereas the printer DC starts at the printable origin.
bool PrintedSheet::drawPage(EngineBase& engine, HDC dc, RenderCancellation* cancel, float previewScale,
                            int number, Rect area) {
    const auto& paper = sheet.paper;
    bool portrait = layout.multiple() ? area.dy >= area.dx : sheet.portrait;
    int rotation = this->rotation;
    float dpi = sheet.dpi() / engine.GetFileDPI();
    float zoom = dpi;
    auto blit = [&](Point offset, RectF* region) {
        if (!(zoom > 0 && zoom < FLT_MAX)) return false;
        percent = 100 * zoom / dpi;
        float scale = 1;
        if (previewScale > 0) {
            scale = previewScale;
            offset.x = (int)roundf((area.x + offset.x) * scale);
            offset.y = (int)roundf((area.y + offset.y) * scale);
        } else {
            offset.x += area.x - sheet.printable.x;
            offset.y += area.y - sheet.printable.y;
        }
        for (int shrink = 1; shrink < 32; shrink *= 2) {
            if (cancel && cancel->IsAborted()) break;
            RenderPageArgs args(number, zoom * scale / shrink, rotation, region, RenderTarget::Print, cancel);
            std::unique_ptr<RenderedBitmap> bmp(engine.RenderPage(args));
            if (!bmp || !bmp->IsValid()) continue;
            auto size = bmp->GetSize();
            Rect target(offset.x, offset.y, size.dx * shrink, size.dy * shrink);
            if (!previewScale && sheet.dpiX != sheet.dpiY) {
                target.x = MulDiv(target.x, sheet.dpiX, sheet.dpi());
                target.y = MulDiv(target.y, sheet.dpiY, sheet.dpi());
                target.dx = MulDiv(target.dx, sheet.dpiX, sheet.dpi());
                target.dy = MulDiv(target.dy, sheet.dpiY, sheet.dpi());
            }
            if (bmp->Blit(dc, target)) return true;
        }
        return false;
    };
    auto orientedBounds = [&](RectF region) {
        RectF bounds = engine.Transform(region, number, 1, rotation);
        if (layout.multiple() && options.autoRotate && !bounds.IsEmpty() &&
            (bounds.dy >= bounds.dx) != portrait) {
            rotation = (rotation + 90) % 360;
            bounds = engine.Transform(region, number, 1, rotation);
        }
        return bounds;
    };
    if (selection) {
        auto first = std::lower_bound(selection->begin(), selection->end(), number,
                                      [](const SelectionOnPage& part, int n) { return part.pageNo < n; });
        auto last = first;
        while (last != selection->end() && last->pageNo == number) ++last;
        RectF selected;
        for (auto part = first; part != last; ++part)
            if (!part->rect.IsEmpty()) selected = selected.Union(part->rect);
        if (selected.IsEmpty()) return false;
        RectF bounds = orientedBounds(selected);
        if (bounds.IsEmpty()) return false;
        if (options.scale != PrintScaleAdv::None) {
            zoom = std::min(area.dx / bounds.dx, area.dy / bounds.dy);
            if (options.scale == PrintScaleAdv::Shrink) zoom = std::min(zoom, dpi);
        }
        for (auto part = first; part != last; ++part) {
            RectF region = part->rect;
            if (region.IsEmpty()) continue;
            RectF pos = engine.Transform(region, number, 1, rotation);
            Point offset((int)((pos.x - bounds.x) * zoom), (int)((pos.y - bounds.y) * zoom));
            if (options.scale != PrintScaleAdv::None) {
                offset.x += (int)(area.dx - bounds.dx * zoom) / 2;
                offset.y += (int)(area.dy - bounds.dy * zoom) / 2;
            }
            if (!blit(offset, &region)) return false;
        }
        return true;
    }
    auto media = engine.PageMediabox(number);
    SizeF size = media.Size();
    if (media.IsEmpty()) return false;
    if (layout.multiple()) {
        // Start with the reader's orientation. Fit the whole media box without
        // having to compute an expensive content box for every page.
        size = orientedBounds(media).Size();
        if (size.IsEmpty()) return false;
        zoom = std::min(area.dx / size.dx, area.dy / size.dy);
        Point center((int)(area.dx - size.dx * zoom) / 2, (int)(area.dy - size.dy * zoom) / 2);
        return blit(center, nullptr);
    }
    rotation = 0;
    if (options.autoRotate && size.dx > size.dy) {
        rotation = 270;
        std::swap(size.dx, size.dy);
    }
    if (options.rotation == PrintRotationAdv::Landscape ||
        (options.rotation == PrintRotationAdv::Auto && !sheet.portrait)) {
        rotation = (rotation + 90) % 360;
        std::swap(size.dx, size.dy);
    }
    // For forms and labels at actual size the origin is the physical
    // top-left corner. GDI's origin is the first printable pixel.
    Point offset(-area.x, -area.y);
    if (options.scale != PrintScaleAdv::None) {
        // With no hardware margins the media box already bounds the fit.
        bool borderless = !area.x && !area.y && area.Size() == paper;
        RectF content = borderless ? media : engine.PageContentBox(number, RenderTarget::Print);
        if (content.IsEmpty()) content = media;
        auto box = engine.Transform(content, number, 1, rotation);
        zoom = std::min(std::min(area.dx / box.dx, area.dy / box.dy),
                        std::min(paper.dx / size.dx, paper.dy / size.dy));
        if (options.scale == PrintScaleAdv::Shrink) zoom = std::min(zoom, dpi);
        offset.x += (int)(paper.dx - size.dx * zoom) / 2;
        offset.y += (int)(paper.dy - size.dy * zoom) / 2;
        // Keep page content inside hardware margins even if asymmetric.
        auto adjust = [zoom](int pos, int limit, float start, float extent) {
            float lo = pos + start * zoom, hi = lo + extent * zoom;
            return lo < 0 ? pos + (int)-lo : hi > limit ? pos - (int)(hi - limit) : pos;
        };
        offset.x = adjust(offset.x, area.dx, box.x, box.dx);
        offset.y = adjust(offset.y, area.dy, box.y, box.dy);
    }
    // A poster printed at actual size can be many orders of magnitude
    // larger than the sheet. Render only the part visible on paper.
    if (options.scale == PrintScaleAdv::None && (size.dx * zoom > paper.dx || size.dy * zoom > paper.dy)) {
        RectF visible(0, 0, (float)paper.dx, (float)paper.dy);
        auto clipped = engine.Transform(visible, number, zoom, rotation, true).Intersect(media);
        return !clipped.IsEmpty() && blit(offset, &clipped);
    }
    return blit(offset, nullptr);
}

static bool PrintToDevice(const PrintData& pd) {
    ReportIf(!pd.engine);
    if (!pd.engine) {
        logf("PrintToDevice: !pd.engine\n");
        return false;
    }
    ReportIf(!pd.printer);
    if (!pd.printer) {
        logf("PrintToDevice: !pd.printer\n");
        return false;
    }

    logf("PrintToDevice: printer: '%s', file: '%s'\n", pd.printer->name, pd.engine->FilePath());
    auto progressCb = pd.progressCb;
    int res;

    EngineBase& engine = *pd.engine;

    DOCINFOW di{};
    di.cbSize = sizeof(DOCINFO);
    if (gPluginMode) {
        TempStr fileName = url::GetFileNameTemp(gPluginURL);
        // fall back to a generic "filename" instead of the more confusing temporary filename
        if (!fileName) {
            fileName = (TempStr) "filename";
        }
        di.lpszDocName = ToWStrTemp(fileName);
    } else {
        di.lpszDocName = ToWStrTemp(engine.FilePath());
    }
    if (pd.printer->output) {
        di.lpszOutput = ToWStrTemp(pd.printer->output);
    }

    PrintOrder order(pd);
    int sides = pd.layout.sides(order.count);
    if (!sides) return false;
    UpdateProgress(progressCb, 1, sides);
    ValidatePrinterMode(*pd.printer);
    auto devMode = pd.printer->devMode;
    auto printerName = ToWStrTemp(pd.printer->name);
    AutoDeleteDC hdc{CreateDCW(nullptr, printerName, nullptr, devMode)};
    if (!hdc) {
        logf("PrintToDevice: CreateDCW('%s') failed\n", pd.printer->name);
        return false;
    }

    // for PDF Printer, this shows a file dialog to pick file name for destination PDF
    res = StartDoc(hdc, &di);
    if (res <= 0) {
        logf("PrintToDevice: StartDoc() failed with %d\n", res);
        return false;
    }

    // MM_TEXT: Each logical unit is mapped to one device pixel.
    // Positive x is to the right; positive y is down.
    SetMapMode(hdc, MM_TEXT);

    PrintSheet sheet;
    if (!sheet.read(hdc, devMode)) {
        AbortDoc(hdc);
        return false;
    }
    for (int i = 0; i < sides; ++i) {
        UpdateProgress(progressCb, i + 1, sides);
        PrintedSheet page(pd, sheet, order, i);
        if (WasCanceled(progressCb) || StartPage(hdc) <= 0 || !page.draw(engine, hdc, pd.cancellation) ||
            WasCanceled(progressCb) || EndPage(hdc) <= 0) {
            logf("PrintToDevice: failed or canceled at side %d\n", i + 1);
            AbortDoc(hdc);
            return false;
        }
    }
    if (EndDoc(hdc) <= 0) return false;
    logf("PrintToDevice: finished ok\n");
    return true;
}

class PrintThreadData;
struct UpdatePrintProgressData {
    PrintThreadData* job;
    int current;
    int total;
};

static void UpdatePrintProgress(UpdatePrintProgressData*);
void RemovePrintNotif(PrintThreadData* self, NotificationWnd*);

class PrintThreadData {
  public:
    NotificationWnd* wnd = nullptr;
    RenderCancellation cancellation;
    MainWindow* win = nullptr;

    PrintData* data = nullptr;
    HANDLE thread = nullptr; // close the print thread handle after execution

    // called when printing has been canceled
    void RemovePrintNotification() {
        cancellation.Abort();
        auto notification = this->wnd;
        this->wnd = nullptr;
        if (notification) RemoveNotification(notification);
    }

    PrintThreadData(MainWindow* win, PrintData* data) {
        this->win = win;
        this->data = data;
        NotificationCreateArgs args;
        args.hwndParent = win->hwndCanvas;
        args.timeoutMs = 0;
        auto fn = MkFunc1(RemovePrintNotif, this);
        args.onRemoved = fn;
        // don't use a groupId for this notification so that
        // multiple printing notifications could coexist between tabs
        args.groupId = nullptr;
        this->wnd = ShowNotification(args);
    }
    PrintThreadData(PrintThreadData const&) = delete;
    PrintThreadData& operator=(PrintThreadData const&) = delete;

    ~PrintThreadData() {
        if (thread) CloseHandle(thread);
        delete data;
        RemovePrintNotification();
    }

    void UpdateProgress(int current, int total) {
        auto data = new UpdatePrintProgressData;
        data->job = this;
        data->current = current;
        data->total = total;
        auto fn = MkFunc0<UpdatePrintProgressData>(UpdatePrintProgress, data);
        uitask::Post(fn, nullptr);
    }

    bool WasCanceled() { return cancellation.IsAborted(); }
};

// This and DeletePrinterThread are posted in order from the same worker.
// Only the UI thread touches the notification, which may already be closed.
static void UpdatePrintProgress(UpdatePrintProgressData* d) {
    if (d->job->wnd && !d->job->WasCanceled()) {
        int perc = CalcPerc(d->current, d->total);
        TempStr msg = str::FormatTemp(_TRA("Printing page %d of %d..."), d->current, d->total);
        UpdateNotificationProgress(d->job->wnd, msg, perc);
    }
    delete d;
}

void RemovePrintNotif(PrintThreadData* self, NotificationWnd*) {
    self->RemovePrintNotification();
}

static void DeletePrinterThread(PrintThreadData* d) {
    auto win = d->win;
    if (IsMainWindowValid(win) && win->printCancellation == &d->cancellation) {
        win->printThread = nullptr;
        win->printCancellation = nullptr;
    }
    delete d;
}

static void UpdatePrintProgress(PrintThreadData* ftd, ProgressUpdateData* data) {
    if (data->wasCancelled) {
        bool wasCancelled = ftd->WasCanceled();
        *data->wasCancelled = wasCancelled;
        return;
    }
    ftd->UpdateProgress(data->current, data->total);
}

static void PrintThread(PrintThreadData* ptd) {
    PrintData* pd = ptd->data;
    pd->progressCb = MkFunc1<PrintThreadData, ProgressUpdateData*>(UpdatePrintProgress, ptd);
    pd->cancellation = &ptd->cancellation;
    PrintToDevice(*pd);

    auto fn = MkFunc0<PrintThreadData>(DeletePrinterThread, ptd);
    uitask::Post(fn, "PrintDeleteThread");
}

static void PrintToDeviceOnThread(MainWindow* win, PrintData* data) {
    AbortPrinting(win);
    PrintThreadData* threadData = new PrintThreadData(win, data);
    auto fn = MkFunc0(PrintThread, threadData);
    win->printCancellation = &threadData->cancellation;
    win->printThread = threadData->thread = StartThread(fn, "PrintThread");
    if (!threadData->thread) DeletePrinterThread(threadData);
}

void AbortPrinting(MainWindow* win) {
    if (win->printThread) {
        if (win->printCancellation) win->printCancellation->Abort();
        WaitForSingleObject(win->printThread, INFINITE);
    }
}

static HGLOBAL GlobalMemDup(const void* data, size_t len) {
    HGLOBAL hGlobal = GlobalAlloc(GMEM_MOVEABLE, len);
    if (!hGlobal) {
        return nullptr;
    }

    void* globalData = GlobalLock(hGlobal);
    if (!globalData) {
        GlobalFree(hGlobal);
        return nullptr;
    }

    memcpy(globalData, data, len);
    GlobalUnlock(hGlobal);
    return hGlobal;
}

#include "MoPrintPreview.inl"

void PrintCurrentFile(MainWindow* win, bool waitForCompletion) {
    if (!HasPermission(Perm::PrinterAccess)) {
        return;
    }
    if (!win->IsDocLoaded()) {
        return;
    }

    if (win->AsChm()) {
        win->AsChm()->PrintCurrentPage(true);
        return;
    }
    DisplayModel* dm = win->AsFixed();
    ReportIf(!dm);
    if (!dm) {
        return;
    }
    auto engine = dm->GetEngine();
    ReportIf(!engine);
    if (!engine) {
        return;
    }
    int rotation = dm->GetRotation();
    int nPages = dm->PageCount();

#ifndef DISABLE_DOCUMENT_RESTRICTIONS
    if (!engine->AllowsPrinting()) {
        return;
    }
#endif

    auto tab = win->CurrentTab();
    auto stillCurrent = [&]() {
        return IsMainWindowValid(win) && !win->isBeingClosed && win->CurrentTab() == tab &&
               win->AsFixed() == dm && dm->GetEngine() == engine;
    };
    engine->AddRef();
    defer { SafeEngineRelease(&engine); };

    if (win->printThread && WaitForSingleObject(win->printThread, 0) == WAIT_TIMEOUT) {
        uint type = MB_ICONEXCLAMATION | MB_YESNO | MbRtlReadingMaybe();
        const char* title = _TRA("Printing in progress.");
        const char* msg = _TRA("Printing is still in progress. Abort and start over?");
        int res = MoConfirm(win->hwndFrame, msg, title, type);
        if (res != IDYES || !stillCurrent()) {
            return;
        }
    }
    AbortPrinting(win);

    if (!stillCurrent() || nPages <= 0) return;
    auto pd = std::make_unique<PrintData>(engine, rotation, tab->selectionOnPage);
    pd->advData.scale = PreviewScale(gGlobalPrefs->printerDefaults.printScale);
    {
        PrintPreview preview(*pd, dm->CurrentPageNo());
        if (!preview.show(win->hwndFrame) || !stillCurrent()) return;
    }
    RememberPrintPreferences(*pd);
    if (!waitForCompletion && pd->background) {
        PrintToDeviceOnThread(win, pd.release());
    } else {
        PrintToDevice(*pd);
    }
}

struct PaperSizeDesc {
    float minDx, maxDx;
    float minDy, maxDy;
    PaperFormat paperFormat;
};

// clang-format off
static PaperSizeDesc gPaperSizes[] = {
    // common ISO 216 formats (metric)
    {
        16.53f, 16.55f,
        23.38f, 23.40f,
        PaperFormat::A2,
    },
    {
        11.68f, 11.70f,
        16.53f, 16.55f,
        PaperFormat::A3,
    },
    {
        8.26f, 8.28f,
        11.68f, 11.70f,
        PaperFormat::A4,
    },
    {
        5.82f, 5.85f,
        8.26f, 8.28f,
        PaperFormat::A5,
    },
    {
        4.08f, 4.10f,
        5.82f, 5.85f,
        PaperFormat::A6,
    },
    // common US/ANSI formats (imperial)
    {
        8.49f, 8.51f,
        10.99f, 11.01f,
        PaperFormat::Letter,
    },
    {
        8.49f, 8.51f,
        13.99f, 14.01f,
        PaperFormat::Legal,
    },
    {
        10.99f, 11.01f,
        16.99f, 17.01f,
        PaperFormat::Tabloid,
    },
    {
        5.49f, 5.51f,
        8.49f, 8.51f,
        PaperFormat::Statement,
    }
};
// clang-format on

static bool fInRange(float x, float min, float max) {
    return x >= min && x <= max;
}

PaperFormat GetPaperFormatFromSizeApprox(SizeF size) {
    float dx = size.dx;
    float dy = size.dy;
    if (dx > dy) {
        std::swap(dx, dy);
    }
    for (const PaperSizeDesc& desc : gPaperSizes) {
        bool ok = fInRange(dx, desc.minDx, desc.maxDx) && fInRange(dy, desc.minDy, desc.maxDy);
        if (ok) {
            return desc.paperFormat;
        }
    }
    return PaperFormat::Other;
}

static short GetPaperSize(EngineBase* engine) {
    RectF mediabox = engine->PageMediabox(1);
    SizeF size = engine->Transform(mediabox, 1, 1.0f / engine->GetFileDPI(), 0).Size();

    switch (GetPaperFormatFromSizeApprox(size)) {
        case PaperFormat::A2:
            return DMPAPER_A2;
        case PaperFormat::A3:
            return DMPAPER_A3;
        case PaperFormat::A4:
            return DMPAPER_A4;
        case PaperFormat::A5:
            return DMPAPER_A5;
        case PaperFormat::A6:
            return DMPAPER_A6;
        case PaperFormat::Letter:
            return DMPAPER_LETTER;
        case PaperFormat::Legal:
            return DMPAPER_LEGAL;
        case PaperFormat::Tabloid:
            return DMPAPER_TABLOID;
        case PaperFormat::Statement:
            return DMPAPER_STATEMENT;
        default:
            return 0;
    }
}

#if 0
static short GetPaperByName(const WCHAR* papername) {
    if (str::EqI(papername, L"letter")) {
        return DMPAPER_LETTER;
    }
    if (str::EqI(papername, L"legal")) {
        return DMPAPER_LEGAL;
    }
    if (str::EqI(papername, L"tabloid")) {
        return DMPAPER_TABLOID;
    }
    if (str::EqI(papername, L"statement")) {
        return DMPAPER_STATEMENT;
    }
    if (str::EqI(papername, L"A2")) {
        return DMPAPER_A2;
    }
    if (str::EqI(papername, L"A3")) {
        return DMPAPER_A3;
    }
    if (str::EqI(papername, L"A4")) {
        return DMPAPER_A4;
    }
    if (str::EqI(papername, L"A5")) {
        return DMPAPER_A5;
    }
    if (str::EqI(papername, L"A6")) {
        return DMPAPER_A6;
    }
    return 0;
}
#endif

// wantedName can be a paper name, like "A6" or number for DMPAPER_* contstants like DMPAPER_LETTER
static short GetPaperByName(Printer* printer, const char* wantedName) {
    auto devMode = printer->devMode;
    // TODO: seen in crash report with cmd-line:
    //  -print-to KM-202MD -print-settings "paper=76mm x 130mm" foo.pdf
    // Note that: 76mm x 130mm is not valid
    // Note: not sure what this was meant to check
    // ReportIf(!(devMode->dmFields & DM_PAPERSIZE));
    if (!(devMode->dmFields & DM_PAPERSIZE)) {
        return devMode->dmPaperSize;
    }

    int n = printer->nPaperSizes;
    for (int i = 0; i < n; i++) {
        char* paperName = printer->paperNames[i];
        if (str::EqIS(wantedName, paperName)) {
            return printer->papers[i];
        }
    }

    // alternatively allow indicating the paper directly by number
    DWORD paperId = 0;
    if (str::Parse(wantedName, "%u%$", &paperId)) {
        return (short)paperId;
    }
    return devMode->dmPaperSize;
}

static short GetPaperKind(const char* kindName) {
    DWORD kind;
    if (str::Parse(kindName, "%u%$", &kind)) {
        return (short)kind;
    }
    return DMPAPER_USER;
}

static short GetPaperSourceByName(Printer* printer, const char* binName) {
    auto devMode = printer->devMode;
    ReportIf(!(devMode->dmFields & DM_DEFAULTSOURCE));
    if (!(devMode->dmFields & DM_DEFAULTSOURCE)) {
        return devMode->dmDefaultSource;
    }
    int n = printer->nBins;
    if (n == 0) {
        return devMode->dmDefaultSource;
    }
    for (int i = 0; i < n; i++) {
        char* currName = printer->binNames[i];
        if (str::EqIS(currName, binName)) {
            return printer->bins[i];
        }
    }
    DWORD count = 0;
    // alternatively allow indicating the paper bin directly by number
    if (str::Parse(binName, "%u%$", &count)) {
        return (short)count;
    }
    return devMode->dmDefaultSource;
}

static void ApplyPrintSettings(Printer* printer, const char* settings, int pageCount, Vec<PRINTPAGERANGE>& ranges,
                               Print_Advanced_Data& advanced) {
    auto devMode = printer->devMode;

    StrVec rangeList;
    if (settings) {
        Split(&rangeList, settings, ",", true);
    }

    for (char* s : rangeList) {
        // Only compact the options. Paths and driver names may contain spaces.
        if (auto equal = str::FindChar(s, '=')) {
            *equal = 0;
            str::TrimWSInPlace(s, str::TrimOpt::Both);
            char* value = equal + 1;
            str::TrimWSInPlace(value, str::TrimOpt::Both);
            if (str::EqI(s, "bin")) {
                devMode->dmDefaultSource = GetPaperSourceByName(printer, value);
                devMode->dmFields |= DM_DEFAULTSOURCE;
            } else if (str::EqI(s, "paper")) {
                devMode->dmPaperSize = GetPaperByName(printer, value);
                devMode->dmFields |= DM_PAPERSIZE;
            } else if (str::EqI(s, "paperkind")) {
                devMode->dmPaperSize = GetPaperKind(value);
                devMode->dmFields |= DM_PAPERSIZE;
            } else if (str::EqI(s, "output") && *value) {
                str::ReplaceWithCopy(&printer->output, value);
            }
            continue;
        }
        str::RemoveCharsInPlace(s, " ");
        int val;
        PRINTPAGERANGE pr{};
        if (str::Parse(s, "%d-%d%$", &pr.nFromPage, &pr.nToPage)) {
            pr.nFromPage = limitValue(pr.nFromPage, (DWORD)1, (DWORD)pageCount);
            pr.nToPage = limitValue(pr.nToPage, (DWORD)1, (DWORD)pageCount);
            ranges.Append(pr);
        } else if (str::Parse(s, "%d%$", &pr.nFromPage)) {
            pr.nFromPage = pr.nToPage = limitValue(pr.nFromPage, (DWORD)1, (DWORD)pageCount);
            ranges.Append(pr);
        } else if (str::EqI(s, "even")) {
            advanced.range = PrintRangeAdv::Even;
        } else if (str::EqI(s, "odd")) {
            advanced.range = PrintRangeAdv::Odd;
        } else if (str::EqI(s, "noscale")) {
            advanced.scale = PrintScaleAdv::None;
        } else if (str::EqI(s, "shrink")) {
            advanced.scale = PrintScaleAdv::Shrink;
        } else if (str::EqI(s, "fit")) {
            advanced.scale = PrintScaleAdv::Fit;
        } else if (str::EqI(s, "portrait")) {
            advanced.rotation = PrintRotationAdv::Portrait;
        } else if (str::EqI(s, "landscape")) {
            advanced.rotation = PrintRotationAdv::Landscape;
        } else if (str::EqI(s, "disable-auto-rotation")) {
            advanced.autoRotate = false;
        } else if (str::Parse(s, "%dx%$", &val) && 0 < val && val < 1000) {
            devMode->dmCopies = (short)val;
            devMode->dmFields |= DM_COPIES;
        } else if (str::EqI(s, "simplex")) {
            devMode->dmDuplex = DMDUP_SIMPLEX;
            devMode->dmFields |= DM_DUPLEX;
        } else if (str::EqI(s, "duplex") || str::EqI(s, "duplexlong")) {
            devMode->dmDuplex = DMDUP_VERTICAL;
            devMode->dmFields |= DM_DUPLEX;
        } else if (str::EqI(s, "duplexshort")) {
            devMode->dmDuplex = DMDUP_HORIZONTAL;
            devMode->dmFields |= DM_DUPLEX;
        } else if (str::EqI(s, "color")) {
            devMode->dmColor = DMCOLOR_COLOR;
            devMode->dmFields |= DM_COLOR;
        } else if (str::EqI(s, "monochrome")) {
            devMode->dmColor = DMCOLOR_MONOCHROME;
            devMode->dmFields |= DM_COLOR;
        }
    }

    if (ranges.size() == 0) {
        PRINTPAGERANGE pr = {1, (DWORD)pageCount};
        ranges.Append(pr);
    }
}

static void SelectPaperForPage(EngineBase* engine, Printer* printer) {
    // DEVMODE stores both dimensions in tenths of a millimeter as signed shorts.
    RectF box = engine->PageMediabox(1);
    SizeF size = engine->Transform(box, 1, 254.f / engine->GetFileDPI(), 0).Size();
    if (!(size.dx >= 1 && size.dx <= SHRT_MAX && size.dy >= 1 && size.dy <= SHRT_MAX)) return;
    Size paper((int)roundf(size.dx), (int)roundf(size.dy));
    Size portrait = NormalizePaperSize(paper);
    auto dm = printer->devMode;
    for (int i = 0; i < printer->nPaperSizes; i++) {
        POINT sz = printer->paperSizes[i];
        Size known = NormalizePaperSize(Size(sz.x, sz.y));
        if (abs(portrait.dx - known.dx) <= 10 && abs(portrait.dy - known.dy) <= 10) {
            dm->dmPaperSize = printer->papers[i];
            dm->dmFields |= DM_PAPERSIZE;
            return;
        }
    }
    dm->dmPaperSize = 0;
    dm->dmPaperWidth = (short)paper.dx;
    dm->dmPaperLength = (short)paper.dy;
    dm->dmFields |= DM_PAPERSIZE | DM_PAPERWIDTH | DM_PAPERLENGTH;
}

bool PrintFile2(EngineBase* engine, char* printerName, bool displayErrors, const char* settings) {
    bool ok = false;
    Printer* printer = nullptr;

    if (!HasPermission(Perm::PrinterAccess)) {
        return false;
    }

#ifndef DISABLE_DOCUMENT_RESTRICTIONS
    if (engine && !engine->AllowsPrinting()) {
        engine = nullptr;
    }
#endif

    if (!engine) {
        MessageBoxWarningCond(displayErrors, _TRA("Cannot print this file"), _TRA("Printing problem."));
        logf("PrintFile2: engine is null\n");
        return false;
    }

    logf("PrintFile2: file: '%s', printer: '%s'\n", engine->FilePath(), printerName);

    if (printerName) {
        printer = NewPrinter(printerName);
    } else {
        char* defName = GetDefaultPrinterNameTemp();
        if (!defName) {
            logf("PrintFile: GetDefaultPrinterName() failed\n");
            return false;
        }
        printer = NewPrinter(defName);
    }

    if (!printer) {
        MessageBoxWarningCond(displayErrors, _TRA("Printer with given name doesn't exist"), _TRA("Printing problem."));
        return false;
    }

    // set paper size to match the size of the document's first page
    // (will be overridden by any paper= value in -print-settings)
    auto devMode = printer->devMode;
    devMode->dmPaperSize = GetPaperSize(engine);
    {
        PrintData pd(engine, printer);
        ApplyPrintSettings(printer, settings, engine->PageCount(), pd.ranges, pd.advData);
        if (printer->output && path::IsSame(printer->output, engine->FilePath())) {
            logf("PrintFile2: output would overwrite the source document\n");
            return false;
        }

        if (pd.advData.rotation == PrintRotationAdv::Auto && devMode->dmPaperSize == 0) {
            SelectPaperForPage(engine, printer);
        }

        ok = PrintToDevice(pd);
        if (!ok) {
            logfa("PrintToDevice: failed\n");
            MessageBoxWarningCond(displayErrors, _TRA("Couldn't initialize printer"), _TRA("Printing problem."));
        }
    }
    logf("PrintFile2: finished ok\n");
    return ok;
}

bool PrintFile(const char* fileName, char* printerName, bool displayErrors, const char* settings) {
    logf("PrintFile: file: '%s', printer: '%s'\n", fileName, printerName);
    fileName = path::NormalizeTemp(fileName);
    EngineBase* engine = CreateEngineFromFile(fileName, nullptr, true);
    if (!engine) {
        TempStr msg = str::FormatTemp("Couldn't open file '%s' for printing", fileName);
        MessageBoxWarningCond(displayErrors, msg, "Error");
        return false;
    }
    bool ok = PrintFile2(engine, printerName, displayErrors, settings);
    SafeEngineRelease(&engine);
    logfa("PrintFile: finished ok\n");
    return ok;
}
