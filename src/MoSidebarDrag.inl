// Live resize of the bookmark pane. The actual child windows stay put until
// release, so neither the native tree scrollbar nor the PDF layout runs at
// mouse polling frequency. The splitter keeps capture throughout.
namespace Mo {
static constexpr UINT_PTR sidebarDragId = 0x4d5344;
struct SidebarDrag {
    HWND layer = nullptr;
    Surface frame;
    int width = 0;
    WindowScroll::Strip rails[2]; // outline and favorites
    float dpi = 1;
    DisplayModel* doc = nullptr;

    static LRESULT CALLBACK paint(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        auto a = (SidebarDrag*)data;
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        if (msg == WM_ERASEBKGND) return TRUE;
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(h, &ps);
            BitBlt(dc, 0, 0, a->frame.w, a->frame.h, a->frame.dc, 0, 0, SRCCOPY);
            EndPaint(h, &ps);
            return 0;
        }
        if (msg == WM_NCDESTROY) {
            a->layer = nullptr;
            RemoveWindowSubclass(h, paint, id);
        }
        return DefSubclassProc(h, msg, wp, lp);
    }

    ~SidebarDrag() {
        if (layer) DestroyWindow(layer);
    }
    static LRESULT CALLBACK capture(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data) {
        if (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE || msg == WM_NCDESTROY) {
            RemoveWindowSubclass(h, capture, id);
            delete (SidebarDrag*)data;
        }
        return DefSubclassProc(h, msg, wp, lp);
    }
    bool begin(MainWindow* win) {
        doc = win->AsFixed();
        auto canvas = ChildPosWithinParent(win->hwndCanvas);
        dpi = scale(win->hwndFrame);
        if (!frame.init(ClientRect(win->hwndFrame).dx, canvas.dy)) return false;
        layer = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY, WC_STATIC, L"",
            WS_CHILD | WS_CLIPSIBLINGS, 0, canvas.y, frame.w, frame.h, win->hwndFrame, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        return layer && SetWindowSubclass(layer, paint, sidebarDragId, (DWORD_PTR)this);
    }

    // Render the header, labels and vertical rail into adjoining parts of
    // one bitmap. The rail uses the original tree's fixed range and height.
    bool panel(HWND h) {
        DWORD_PTR ptr = 0;
        if (!GetWindowSubclass(h, outlineProc, 42, &ptr)) return false;
        auto outline = (Outline*)ptr;
        auto pos = WindowRect(h);
        auto origin = WindowRect(layer);
        int y = pos.y - origin.y;
        RECT gutter = outline->header ? RECT{} : outlineGutter(h);
        int rail = gutter.right - gutter.left;
        int w = width - rail;
        if (y < 0 || pos.dy <= 0 || y + pos.dy > frame.h || w <= 0 || rail < 0) return false;
        gp::Bitmap bitmap(w, pos.dy, frame.w * 4, PixelFormat32bppPARGB, (BYTE*)(frame.bits + y * frame.w));
        if (bitmap.GetLastStatus() != gp::Ok) return false;
        {
            G g(&bitmap);
            prep(g, dpi);
            RECT dirty{0, 0, w, pos.dy};
            outline->draw(h, g, w/dpi, pos.dy/dpi, dpi, dirty, frame.w/(2*dpi));
        }
        if (rail) {
            // A horizontal drag cannot change row count, scroll position or
            // rail height. Pin a single raster to the exact integer boundary.
            auto& strip = rails[outline->toc ? 0 : 1];
            if (!strip.buffer.dc) {
                ScrollRange range;
                ScrollInk rest;
                C bg = ink(blend(colors().tile, colors().panel, 132));
                if (!range.read(h, SB_VERT, dpi, nullptr, true) ||
                    !strip.render(rail, pos.dy, true, range, rest, bg)) return false;
            }
            if (strip.buffer.w != rail || strip.buffer.h != pos.dy) return false;
            BitBlt(frame.dc, w, y, rail, pos.dy, strip.buffer.dc, 0, 0, SRCCOPY);
        }
        return true;
    }

    bool compose(MainWindow* win, int target) {
        if (!layer || doc != win->AsFixed() || frame.h != win->canvasRc.dy ||
            frame.w != ClientRect(win->hwndFrame).dx || target + kSplitterDx >= frame.w) return false;
        if (target == width) return true;
        width = target;
        auto view = doc->GetViewPort();
        int rail = win->canvasRc.dx - view.dx;
        int x = width + kSplitterDx, w = frame.w - x - rail;
        if (view.dx <= 0 || view.dy <= 0 || w <= 0 || rail < 0) return false;
        HDC src = win->buffer->hdcBuffer, dst = frame.dc;
        auto fill = [&](RECT area, COLORREF color) {
            SetDCBrushColor(dst, color);
            FillRect(dst, &area, GetStockBrush(DC_BRUSH));
        };
        fill({0, 0, x, frame.h}, ThemeControlBackgroundColor());
        // Use the reader's existing page, never a screen capture. Preserve
        // native pixel size at fixed zoom and anchor the document rail.
        int dw = view.dx, dh = view.dy;
        float zoom = doc->GetZoomVirtual();
        if (zoom == kZoomFitWidth || zoom == kZoomFitContent) {
            dw = w;
            dh = std::max(1, MulDiv(view.dy, w, view.dx));
        }
        int left = x + (w - dw)/2;
        if (w > dw || dh < view.dy)
            fill({x, 0, x+w, view.dy}, ThemeMainWindowBackgroundColor());
        if (dw == view.dx) {
            BitBlt(dst, std::max(left, x), 0, std::min(w, dw), view.dy, src, std::max(0, x-left), 0, SRCCOPY);
        } else {
            SetStretchBltMode(dst, COLORONCOLOR);
            StretchBlt(dst, x, 0, w, dh, src, 0, 0, view.dx, view.dy, SRCCOPY);
        }
        if (rail) BitBlt(dst, x+w, 0, rail, frame.h, src, view.dx, 0, SRCCOPY);
        if (frame.h > view.dy)
            StretchBlt(dst, x, view.dy, w, frame.h-view.dy, src, 0, view.dy, view.dx, frame.h-view.dy, SRCCOPY);
        GdiFlush();
        if (win->tocVisible && (!panel(win->tocLabelWithClose->hwnd) || !panel(win->tocTreeView->hwnd))) return false;
        if (IsWindowVisible(win->hwndFavBox) &&
            (!panel(win->favLabelWithClose->hwnd) || !panel(win->favTreeView->hwnd))) return false;
        if (!IsWindowVisible(layer))
            SetWindowPos(layer, HWND_TOP, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        RedrawWindow(layer, nullptr, nullptr, RDW_NOERASE | RDW_INVALIDATE | RDW_UPDATENOW);
        return true;
    }
};

static bool previewSidebar(MainWindow* win, int width) {
    HWND splitter = win->sidebarSplitter->hwnd;
    DWORD_PTR ptr = 0;
    bool active = GetWindowSubclass(splitter, SidebarDrag::capture, sidebarDragId, &ptr) != FALSE;
    auto drag = (SidebarDrag*)ptr;
    bool available = win->AsFixed() && win->buffer && win->buffer->hdcBuffer && !IsUIRtl() &&
                     GetCapture() == splitter && !win->presentation;
    if (!active) {
        if (!available) return false;
        if (width == ClientRect(win->tocVisible ? win->hwndTocBox : win->hwndFavBox).dx) return true;
        drag = new SidebarDrag;
        if (!drag->begin(win) || !SetWindowSubclass(splitter, SidebarDrag::capture, sidebarDragId, (DWORD_PTR)drag)) {
            delete drag;
            return false;
        }
    }
    if (available && drag->compose(win, width)) return true;
    RemoveWindowSubclass(splitter, SidebarDrag::capture, sidebarDragId);
    delete drag;
    return false;
}
}
