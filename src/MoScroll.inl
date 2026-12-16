// The document owns its scroll range and paints inside the page back buffer.
// Thumb geometry is shared with the glass menus and the filtered language list.
namespace Mo {
struct ScrollSpan {
    float length, size, start, travel;

    ScrollSpan(float length, double page, double range, double offset, float dpi = 1.f) : length(length) {
        double limit = std::max(0., range - page);
        float minimum = std::min(28.f * dpi, length * .55f);
        size = std::clamp((float)(length * page / std::max(1., range)), minimum, length);
        travel = length - size;
        start = limit > 0 ? (float)(travel * std::clamp(offset / limit, 0., 1.)) : 0;
    }
    float grip(float point) const {
        float d = point - start;
        return d >= 0 && d <= size ? d : size * .5f;
    }
    double fraction(float point, float grab) const {
        return travel > 0 ? std::clamp((double)(point - grab) / travel, 0., 1.) : 0.;
    }
};

struct ScrollInk {
    Spring hover{0,0,0,120}, press{0,0,0,85};
    bool running() const { return hover.running() || press.running(); }
    bool aim(bool over, bool held) {
        if (hover.to == float(over || held) && press.to == float(held)) return false;
        hover.move(over || held ? 1.f : 0.f);
        press.move(held ? 1.f : 0.f);
        return true;
    }
    void draw(G& g, const ScrollSpan& span, float center, float origin, float unit = 1.f,
              bool vertical = true, bool compact = false) const {
        if (span.length <= 0 || span.travel <= 0) return;
        float t = hover.val(), p = press.val();
        auto pill = [&](float start, float len, float width, int alpha) {
            width = std::min(width * unit, len);
            float edge = center - width * .5f;
            float x = vertical ? edge : origin + start;
            float y = vertical ? origin + start : edge;
            box(g, x, y, vertical ? width : len, vertical ? len : width, width * .5f, violet(alpha));
        };
        pill(0, span.length, (compact ? 2.f : 2.5f) + 2.f * t, px(21 + 16*t));
        pill(span.start, span.size, (compact ? 3.5f : 4.5f) + 2.f*t + p, px(155 + 67*t + 33*p));
    }
};

enum class ScrollOwner { Document, Outline, List, Edit, Combo };
constexpr UINT_PTR scrollPulse = 0x4d79;

// The display model is authoritative even while the system bars are hidden.
// Keep the page-key overlap independent of the true thumb proportions.
SCROLLINFO documentScrollInfo(MainWindow* win, int axis) {
    SCROLLINFO info{sizeof(info), SIF_ALL};
    auto dm = win ? win->AsFixed() : nullptr;
    if (!dm) return info;
    auto view = dm->GetViewPort();
    auto size = dm->GetCanvasSize();
    if (axis == SB_HORZ) {
        info.nPos = view.x;
        info.nPage = std::max(1, view.dx);
        info.nMax = size.dx - 1;
    } else if (gGlobalPrefs->scrollbarInSinglePage && dm->GetDisplayMode() == DisplayMode::SinglePage) {
        info.nPos = dm->CurrentPageNo() - 1;
        info.nPage = 1;
        info.nMax = dm->PageCount() - 1;
    } else {
        info.nPos = view.y;
        info.nPage = std::max(1, view.dy);
        info.nMax = size.dy - 1;
    }
    info.nTrackPos = info.nPos;
    return info;
}

static RECT documentGutter(MainWindow* win, int axis) {
    auto dm = win ? win->AsFixed() : nullptr;
    if (!dm || gGlobalPrefs->fixedPageUI.hideScrollbars) return {};
    auto view = dm->GetViewPort();
    if (view.dx <= 0 || view.dy <= 0) return {};
    if (axis == SB_VERT && dm->IsVScrollbarVisible())
        return {view.dx, 0, win->canvasRc.dx, view.dy};
    if (axis == SB_HORZ && dm->IsHScrollbarVisible())
        return {0, view.dy, view.dx, win->canvasRc.dy};
    return {};
}

// Keep the tree's scroll model, but reserve its rail inside our back buffer.
// Native SetScrollPos can otherwise draw an unthemed thumb between WM_PAINTs.
static RECT outlineGutter(HWND h) {
    if (!(GetWindowLongW(h, GWL_STYLE) & WS_VSCROLL)) return {};
    RECT rc{};
    GetClientRect(h, &rc);
    rc.left = std::max(0L, rc.right - GetSystemMetrics(SM_CXVSCROLL));
    return rc;
}

struct ScrollRange {
    RECT rc{};
    int min = 0, max = 0, current = 0;
    float pad = 0, dpi = 1;
    ScrollSpan span{0,0,0,0};

    bool read(HWND h, int axis, float scaleFactor, MainWindow* doc, bool outline = false) {
        SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
        if (doc) {
            rc = documentGutter(doc, axis);
            info = documentScrollInfo(doc, axis);
        } else if (outline) {
            rc = outlineGutter(h);
            if (axis != SB_VERT || IsRectEmpty(&rc) || !GetScrollInfo(h, SB_VERT, &info)) return false;
        } else {
            SCROLLBARINFO bar{sizeof(bar)};
            if (!GetScrollInfo(h, axis, &info) ||
                !GetScrollBarInfo(h, axis == SB_VERT ? OBJID_VSCROLL : OBJID_HSCROLL, &bar)) return false;
            rc = bar.rcScrollBar;
        }
        current = info.nPos;
        if (IsRectEmpty(&rc)) return false;
        int width = rc.right - rc.left, height = rc.bottom - rc.top;
        int length = axis == SB_VERT ? height : width;
        int thickness = axis == SB_VERT ? width : height;
        dpi = std::min(scaleFactor, thickness / 9.f);
        pad = std::min(length * .1f, 5.f * dpi);
        min = info.nMin;
        int page = std::max(1, (int)info.nPage);
        double total = (double)info.nMax - min + 1;
        max = min + (int)std::max(0., total - page);
        span = ScrollSpan(length - 2*pad, page, total, (double)info.nPos - min, dpi);
        return true;
    }
    float along(POINT pt, int axis) const {
        return (axis == SB_VERT ? pt.y - rc.top : pt.x - rc.left) - pad;
    }
};

struct WindowScroll {
    HWND h = nullptr;
    ScrollOwner kind;
    ScrollInk ink[2];
    // Reuse the bar raster across document frames. For a long PDF many wheel
    // updates move the page several pixels without moving its thumb even 1/4 px.
    struct Strip {
        Surface buffer;
        int scheme = -1;
        float start = -1, size = -1, dpi = 0, hover = -1, press = -1;

        bool render(int w, int h, bool vertical, ScrollRange& a, ScrollInk& ink, C bg) {
            bool resize = !buffer.dc || buffer.w != w || buffer.h != h;
            if (resize && !buffer.init(w, h)) return false;
            float pos = roundf(a.span.start * 4.f) * .25f;
            float hot = ink.hover.val(), held = ink.press.val();
            if (!resize && scheme == schemeIndex() && start == pos && size == a.span.size &&
                dpi == a.dpi && hover == hot && press == held) return true;
            scheme = schemeIndex();
            start = pos;
            size = a.span.size;
            dpi = a.dpi;
            hover = hot;
            press = held;
            G g(buffer.dc);
            prep(g, 1.f);
            g.Clear(bg);
            if (a.max > a.min) ink.draw(g, a.span, (vertical ? w : h)*.5f, a.pad, a.dpi, vertical);
            return true;
        }
    } strip[2];
    float grab = 0, heldStart = -1;
    int drag = -1, track = 0;
    bool painting = false;
    C background() const {
        if (kind == ScrollOwner::Document) return Mo::ink(colors().canvas);
        if (kind == ScrollOwner::Outline) return Mo::ink(blend(colors().tile, colors().panel, 132));
        return tile();
    }

    bool inputRange(ScrollRange& range, int axis) const {
        auto doc = kind == ScrollOwner::Document ? FindMainWindowByHwnd(h) : nullptr;
        bool outline = kind == ScrollOwner::Outline;
        if (!range.read(h, axis, scale(h), doc, outline)) return false;
        if (doc || outline) MapWindowPoints(h, HWND_DESKTOP, (POINT*)&range.rc, 2);
        return true;
    }
    void paint(HDC target = nullptr, MainWindow* doc = nullptr) {
        if (painting || (!target && !IsWindowVisible(h))) return;
        if (kind == ScrollOwner::Outline) {
            RECT rc = outlineGutter(h);
            if (!IsRectEmpty(&rc)) InvalidateRect(h, &rc, FALSE);
            return;
        }
        // Hover and press ticks only invalidate the client gutter. The canvas
        // paints it in WM_PAINT, even when an animation tick and wheel coincide.
        if (kind == ScrollOwner::Document && !doc) {
            auto win = FindMainWindowByHwnd(h);
            for (int axis : {SB_VERT, SB_HORZ}) {
                RECT rc = documentGutter(win, axis);
                if (!IsRectEmpty(&rc)) InvalidateRect(h, &rc, FALSE);
            }
            return;
        }
        DWORD style = doc ? 0 : GetWindowLongW(h, GWL_STYLE);
        if (!doc && !(style & (WS_VSCROLL | WS_HSCROLL))) return;
        painting = true;
        RECT window{};
        if (!doc) GetWindowRect(h, &window);
        HDC out = target ? target : GetWindowDC(h);
        if (out) {
            int saved = SaveDC(out);
            if (GetLayout(out) & LAYOUT_RTL) SetLayout(out, 0);
            C bg = background();
            float dpi = scale(h);
            ScrollRange range[2];
            for (int i : {SB_VERT, SB_HORZ}) {
                bool vertical = i == SB_VERT;
                if (!doc && !(style & (vertical ? WS_VSCROLL : WS_HSCROLL))) continue;
                auto& a = range[i];
                if (!a.read(h, i, dpi, doc)) continue;
                int w = a.rc.right - a.rc.left, height = a.rc.bottom - a.rc.top;
                if (!strip[i].render(w, height, vertical, a, ink[i], bg)) continue;
                BitBlt(out, a.rc.left-window.left, a.rc.top-window.top, w, height, strip[i].buffer.dc, 0, 0, SRCCOPY);
            }
            if (!IsRectEmpty(&range[0].rc) && !IsRectEmpty(&range[1].rc)) {
                RECT corner{range[1].rc.left, range[0].rc.top, range[1].rc.right, range[0].rc.bottom};
                OffsetRect(&corner, -window.left, -window.top);
                SetDCBrushColor(out, bg.ToCOLORREF());
                FillRect(out, &corner, GetStockBrush(DC_BRUSH));
            }
            RestoreDC(out, saved);
            if (!target) ReleaseDC(h, out);
        }
        painting = false;
    }
    void point(int axis) {
        bool changed = false;
        for (int i : {SB_VERT, SB_HORZ}) changed |= ink[i].aim(axis == i, drag == i);
        if (!changed) return;
        if (ink[0].running() || ink[1].running()) animate(h, scrollPulse);
        else paint();
    }
    void move(POINT pt) {
        ScrollRange a;
        if (drag == -1 || !inputRange(a, drag) || a.max <= a.min) return;
        double fraction = a.span.fraction(a.along(pt, drag), grab);
        if (kind == ScrollOwner::Outline) {
            // The thumb follows the pointer even between whole bookmark rows.
            float offset = (float)(fraction * a.span.travel);
            if (offset != heldStart) {
                heldStart = offset;
                paint();
            }
        }
        int pos = a.min + (int)round((a.max - a.min) * fraction);
        if (track == pos) return;
        track = pos;
        if (drag == SB_VERT && kind == ScrollOwner::Outline) {
            // The Windows tree reads its private tracking position instead of
            // the supplied thumb message. Scroll the visible rows directly,
            // leaving the selected bookmark (and the document page) intact.
            int delta = pos - GetScrollPos(h, SB_VERT);
            auto row = TreeView_GetFirstVisible(h);
            for (int i = 0; row && i < abs(delta); ++i) {
                auto next = delta < 0 ? TreeView_GetPrevVisible(h, row) : TreeView_GetNextVisible(h, row);
                if (!next) break;
                row = next;
            }
            if (row && delta) TreeView_SelectSetFirstVisible(h, row);
        } else if (drag == SB_VERT && kind == ScrollOwner::List) {
            SendMessageW(h, LB_SETTOPINDEX, pos, 0);
        } else if (drag == SB_VERT && kind == ScrollOwner::Edit) {
            int top = (int)SendMessageW(h, EM_GETFIRSTVISIBLELINE, 0, 0);
            SendMessageW(h, EM_LINESCROLL, 0, pos - top);
        } else {
            SendMessageW(h, drag == SB_VERT ? WM_VSCROLL : WM_HSCROLL, MAKEWPARAM(SB_THUMBTRACK, pos), 0);
        }
    }
    void finish() {
        if (drag < 0) return;
        int axis = drag;
        drag = -1;
        heldStart = -1;
        POINT pt{};
        GetCursorPos(&pt);
        ScrollRange a;
        point(inputRange(a, axis) && PtInRect(&a.rc,pt) ? axis : -1);
        if (GetCapture() == h) ReleaseCapture();
        SendMessageW(h, axis == SB_VERT ? WM_VSCROLL : WM_HSCROLL, SB_ENDSCROLL, 0);
    }
};
static LRESULT CALLBACK scrollProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto a = (WindowScroll*)data;
    if (m == WM_NCDESTROY) {
        RemoveWindowSubclass(h, scrollProc, id);
        stop(h, scrollPulse);
        delete a;
        return DefSubclassProc(h, m, w, l);
    }
    if (m == WM_TIMER && w == scrollPulse) {
        a->paint();
        if (!a->ink[0].running() && !a->ink[1].running()) stop(h, scrollPulse);
        return 0;
    }
    if (a->drag >= 0) {
        if (m == WM_MOUSEMOVE || m == WM_LBUTTONUP) {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(h, &pt);
            a->move(pt);
            if (m == WM_LBUTTONUP && IsWindow(h)) a->finish();
            return 0;
        }
        if (m == WM_CANCELMODE || m == WM_CAPTURECHANGED || (m == WM_KEYDOWN && w == VK_ESCAPE)) {
            a->finish();
            return 0;
        }
    }
    if (m == WM_NCCALCSIZE && a->kind == ScrollOwner::Outline) {
        // The borderless tree uses the full window as its client area.
        return 0;
    }
    if (m == WM_NCHITTEST && a->kind == ScrollOwner::Outline) {
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &pt);
        RECT rc = outlineGutter(h);
        if (PtInRect(&rc, pt)) return HTVSCROLL;
    }
    if (m == WM_NCHITTEST && a->kind == ScrollOwner::Document) {
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &pt);
        auto win = FindMainWindowByHwnd(h);
        for (int axis : {SB_VERT, SB_HORZ}) {
            RECT rc = documentGutter(win, axis);
            if (PtInRect(&rc, pt)) return axis == SB_VERT ? HTVSCROLL : HTHSCROLL;
        }
    }
    if (m == WM_NCMOUSELEAVE) a->point(-1);
    if ((m == WM_NCMOUSEMOVE || m == WM_NCLBUTTONDOWN || m == WM_NCLBUTTONDBLCLK) &&
        (w == HTVSCROLL || w == HTHSCROLL) && a->kind != ScrollOwner::Combo) {
        int axis = w == HTVSCROLL ? SB_VERT : SB_HORZ;
        TRACKMOUSEEVENT watch{sizeof(watch), TME_NONCLIENT | TME_LEAVE, h, 0};
        TrackMouseEvent(&watch);
        if (m != WM_NCMOUSEMOVE) {
            ScrollRange range;
            if (!a->inputRange(range, axis) || range.max <= range.min) return 0;
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            float at = range.along(pt, axis);
            a->grab = range.span.grip(at);
            a->track = range.current;
            a->drag = axis;
            SetCapture(h);
            // Begin tracking even if the thumb itself was pressed at rest.
            // This also cancels any unfinished wheel motion on a document.
            if (a->kind == ScrollOwner::Document)
                SendMessageW(h, axis == SB_VERT ? WM_VSCROLL : WM_HSCROLL, MAKEWPARAM(SB_THUMBTRACK,a->track), 0);
            a->move(pt);
        }
        a->point(axis);
        return 0;
    }
    if (m == WM_NCMOUSEMOVE) a->point(-1);
    if (m == WM_SETCURSOR && (LOWORD(l) == HTVSCROLL || LOWORD(l) == HTHSCROLL)) {
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
    }
    if (a->kind == ScrollOwner::Document) return DefSubclassProc(h, m, w, l);
    if (a->kind == ScrollOwner::Outline) {
        if (m == WM_NCPAINT) return 0;
        return DefSubclassProc(h, m, w, l);
    }
    bool print = m == WM_PRINT && (l & PRF_NONCLIENT);
    bool repaint = print || m == WM_PAINT || m == WM_NCPAINT || m == WM_THEMECHANGED ||
                   m == WM_VSCROLL || m == WM_HSCROLL || m == WM_MOUSEWHEEL || m == WM_MOUSEHWHEEL ||
                   m == WM_KEYDOWN || m == WM_NCMOUSELEAVE || m == LB_SETTOPINDEX ||
                   m == EM_LINESCROLL || m == WM_NCMOUSEMOVE;
    auto result = DefSubclassProc(h, m, w, l);
    if (repaint && IsWindow(h)) a->paint(print ? (HDC)w : nullptr);
    return result;
}

static void drawOutlineRail(HWND h, G& g, float dpi) {
    DWORD_PTR data = 0;
    ScrollRange range;
    if (!GetWindowSubclass(h, scrollProc, scrollPulse, &data) ||
        !range.read(h, SB_VERT, dpi, nullptr, true)) return;
    auto a = (WindowScroll*)data;
    if (a->drag == SB_VERT && a->heldStart >= 0)
        range.span.start = std::min(a->heldStart, range.span.travel);
    g.ResetTransform();
    a->ink[SB_VERT].draw(g, range.span, (range.rc.left + range.rc.right)*.5f, range.pad, range.dpi);
}

static void mountScroll(HWND h, ScrollOwner kind) {
    DWORD_PTR prev = 0;
    if (!h || GetWindowSubclass(h, scrollProc, scrollPulse, &prev)) return;
    auto a = new WindowScroll;
    a->h = h;
    a->kind = kind;
    if (!SetWindowSubclass(h, scrollProc, scrollPulse, (DWORD_PTR)a)) delete a;
}
void mountDocumentScroll(HWND h) { mountScroll(h, ScrollOwner::Document); }
void paintDocumentScroll(MainWindow* win, HDC dc) {
    DWORD_PTR data = 0;
    if (GetWindowSubclass(win->hwndCanvas, scrollProc, scrollPulse, &data))
        ((WindowScroll*)data)->paint(dc, win);
}
int scrollTrackPos(HWND h, int axis, int nativePosition) {
    // WM_[VH]SCROLL carries only 16 bits. Keep the full position for long PDFs.
    DWORD_PTR data = 0;
    if (GetWindowSubclass(h, scrollProc, scrollPulse, &data)) {
        auto a = (WindowScroll*)data;
        if (a->drag == axis) return a->track;
    }
    return nativePosition;
}
}
