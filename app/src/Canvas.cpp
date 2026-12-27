/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "utils/BaseUtil.h"
#include "MoSurface.h"
#include "utils/BitManip.h"
#include "utils/WinDynCalls.h"
#include "utils/Dpi.h"
#include "utils/FileUtil.h"
#include "utils/Timer.h"
#include "utils/UITask.h"
#include "utils/WinUtil.h"
#include "utils/ScopedWin.h"
#include <algorithm>

#include "wingui/UIModels.h"
#include "wingui/Layout.h"
#include "wingui/WinGui.h"

#include "wingui/FrameRateWnd.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "AppColors.h"
#include "Annotation.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"

#include "DisplayModel.h"
#include "Theme.h"
#include "GlobalPrefs.h"
#include "RenderCache.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "MoPDFConfig.h"
#include "WindowTab.h"
#include "MoPDF.h"
#include "EditAnnotations.h"
#include "Notifications.h"
#include "MainWindow.h"
#include "resource.h"
#include "Commands.h"
#include "Canvas.h"
#include "Caption.h"
#include "Menu.h"
#include "uia/Provider.h"
#include "SearchAndDDE.h"
#include "Selection.h"
#include "HomePage.h"
#include "Tabs.h"
#include "Toolbar.h"
#include "Translations.h"

#include "utils/Log.h"

// if set instead of trying to render pages we don't have, we simply do nothing
// this reduces the flickering when going quickly through pages but creates
// impression of lag
bool gNoFlickerRender = true;

Kind kNotifAnnotation = "notifAnnotation";

// Resize handle positions that used in resizing annotations
enum class ResizeHandle {
    None = 0,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left
};

namespace Mo {bool tickFan(MainWindow*);}

// Refreshed on WM_SETTINGCHANGE, together with the system wheel distance.
static bool gAnimateControls = true;
bool Mo::motion() { return gAnimateControls; }

static void MoStopWheel(MainWindow* win) {
    if (win->wheel.doc) {
        Mo::stop(win->hwndCanvas, kSmoothScrollTimerID);
        win->wheel = {};
    }
}

static int MoScrollLimit(DisplayModel* dm) {
    return std::max(0, dm->GetCanvasSize().dy - dm->GetViewPort().dy);
}

static void MoCommitScroll(MainWindow* win, DisplayModel* dm, int y) {
    if (y == dm->yOffset()) {
        return;
    }
    // The frame clock calls UpdateWindow after the tick. Invalidate here so the
    // new pixels are ready on that same tick, without queuing a second repaint.
    dm->ScrollYTo(y, false);
    InvalidateRect(win->hwndCanvas, nullptr, FALSE);
}

static void MoAimWheel(MainWindow* win, DisplayModel* dm, int destination, bool precise = false) {
    auto& w = win->wheel;
    int current = dm->yOffset();
    if (destination == current || !gGlobalPrefs->smoothScroll || !Mo::motion()) {
        MoStopWheel(win);
        MoCommitScroll(win, dm, destination);
        return;
    }
    if (w.doc != dm || w.y != current || w.precise != precise || (w.target > current) != (destination > current)) {
        if (!Mo::animate(win->hwndCanvas, kSmoothScrollTimerID)) {
            MoStopWheel(win);
            MoCommitScroll(win, dm, destination);
            return;
        }
        w.doc = dm;
        w.y = current;
        w.position = current;
        w.speed = (destination - current) * .015;
        w.tick = Mo::frameTime();
        w.precise = precise;
    }
    w.target = destination;
}

static void MoWheelBy(MainWindow* win, DisplayModel* dm, int distance, bool precise = false) {
    const auto& w = win->wheel;
    int base = dm->yOffset();
    // Accumulate repeated notches, but cancel the outstanding travel on reversal.
    if (w.doc == dm && w.y == base && (w.target > base) == (distance > 0)) {
        base = w.target;
    }
    int target = (int)std::clamp<i64>((i64)base + distance, 0, MoScrollLimit(dm));
    MoAimWheel(win, dm, target, precise);
}

static void MoWheelFrame(MainWindow* win) {
    auto& w = win->wheel;
    auto dm = win->AsFixed();
    if (!dm || w.doc != dm || w.y != dm->yOffset()) {
        MoStopWheel(win);
        return;
    }

    w.target = std::min(w.target, MoScrollLimit(dm));
    int next = w.target;
    // Precision devices already send a velocity curve. Commit their combined
    // deltas once per frame. For wheel notches solve a critically damped spring
    // in milliseconds, retaining subpixel position and velocity across ticks.
    if (!w.precise && w.target != w.y) {
        double now = Mo::frameTime();
        double dt = std::clamp(now - w.tick, 0., 48.);
        w.tick = now;
        constexpr double rate = .052;
        double distance = w.target - w.position;
        double c = w.speed - rate * distance;
        double decay = exp(-rate * dt);
        w.position = w.target - (distance - c * dt) * decay;
        w.speed = (w.speed - rate * c * dt) * decay;
        next = std::clamp((int)round(w.position), std::min(w.y, w.target), std::max(w.y, w.target));
    }
    w.y = next;
    if (next == w.target) {
        MoStopWheel(win);
    }
    MoCommitScroll(win, dm, next);
}

// these can be global, as the mouse wheel can't affect more than one window at once
static int gDeltaPerLine = 0;
// set when WM_MOUSEWHEEL has been passed on (to prevent recursion)
static bool gWheelMsgRedirect = false;

void UpdateDeltaPerLine() {
    BOOL animate = TRUE;
    HIGHCONTRASTW high{sizeof(high)};
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(high), &high, 0);
    gAnimateControls = animate && !(high.dwFlags & HCF_HIGHCONTRASTON);
    ULONG ulScrollLines;
    BOOL ok = SystemParametersInfo(SPI_GETWHEELSCROLLLINES, 0, &ulScrollLines, 0);
    if (!ok) {
        return;
    }
    // ulScrollLines usually equals 3 or 0 (for no scrolling) or -1 (for page scrolling)
    // WHEEL_DELTA equals 120, so gDeltaPerLine will be 40
    gDeltaPerLine = 0;
    if (ulScrollLines == (ULONG)-1) {
        gDeltaPerLine = -1;
    } else if (ulScrollLines != 0) {
        gDeltaPerLine = WHEEL_DELTA / ulScrollLines;
    }
    // logf("SPI_GETWHEELSCROLLLINES: ulScrollLines=%d, gDeltaPerLine=%d\n", (int)ulScrollLines, gDeltaPerLine);
}

///// methods needed for FixedPageUI canvases with document loaded /////

static void OnVScroll(MainWindow* win, WPARAM wp) {
    ReportIf(!win->AsFixed());

    auto si = Mo::documentScrollInfo(win, SB_VERT);
    if (LOWORD(wp) == SB_THUMBTRACK) {
        si.nTrackPos = Mo::scrollTrackPos(win->hwndCanvas, SB_VERT, si.nTrackPos);
    }

    int currPos = si.nPos;
    auto* ctrl = win->ctrl;
    bool isSinglePageMode = gGlobalPrefs->scrollbarInSinglePage && (ctrl->GetDisplayMode() == DisplayMode::SinglePage);

    if (isSinglePageMode) {
        // In SinglePage mode, scrollbar position directly corresponds to page number
        USHORT msg = LOWORD(wp);
        int targetPage = currPos + 1; // Convert 0-based position to 1-based page number

        switch (msg) {
            case SB_TOP:
                targetPage = 1;
                break;
            case SB_BOTTOM:
                targetPage = ctrl->PageCount();
                break;
            case SB_LINEUP:
                targetPage = std::max(1, targetPage - 1);
                break;
            case SB_LINEDOWN:
                targetPage = std::min(ctrl->PageCount(), targetPage + 1);
                break;
            case SB_HALF_PAGEUP:
                targetPage = std::max(1, targetPage - 1);
                break;
            case SB_HALF_PAGEDOWN:
                targetPage = std::min(ctrl->PageCount(), targetPage + 1);
                break;
            case SB_PAGEUP:
                targetPage = std::max(1, targetPage - 1);
                break;
            case SB_PAGEDOWN:
                targetPage = std::min(ctrl->PageCount(), targetPage + 1);
                break;
            case SB_THUMBTRACK:
                targetPage = si.nTrackPos + 1;
                break;
        }

        // Navigate to the target page
        if (targetPage != ctrl->CurrentPageNo()) {
            ctrl->GoToPage(targetPage, true);
        }
        return;
    }

    auto dm = win->AsFixed();
    int lineHeight = !IsContinuous(ctrl->GetDisplayMode()) && ctrl->GetZoomVirtual() == kZoomFitPage
                         ? 1 : DpiScale(win->hwndCanvas, 16);
    int page = (int)si.nPage;
    if (dm->GetZoomVirtual() != kZoomFitPage) page = std::max(1, page * 95 / 100);
    switch (LOWORD(wp)) {
        case SB_TOP: MoAimWheel(win, dm, 0); break;
        case SB_BOTTOM: MoAimWheel(win, dm, MoScrollLimit(dm)); break;
        case SB_LINEUP: MoWheelBy(win, dm, -lineHeight); break;
        case SB_LINEDOWN: MoWheelBy(win, dm, lineHeight); break;
        case SB_HALF_PAGEUP: MoWheelBy(win, dm, -page / 2); break;
        case SB_HALF_PAGEDOWN: MoWheelBy(win, dm, page / 2); break;
        case SB_PAGEUP: MoWheelBy(win, dm, -page); break;
        case SB_PAGEDOWN: MoWheelBy(win, dm, page); break;
        case SB_THUMBTRACK:
            MoStopWheel(win);
            MoCommitScroll(win, dm, std::clamp(si.nTrackPos, 0, MoScrollLimit(dm)));
            break;
    }
}

static void OnHScroll(MainWindow* win, WPARAM wp) {
    ReportIf(!win->AsFixed());

    auto si = Mo::documentScrollInfo(win, SB_HORZ);

    int currPos = si.nPos;
    USHORT msg = LOWORD(wp);
    switch (msg) {
        case SB_LEFT:
            si.nPos = si.nMin;
            break;
        case SB_RIGHT:
            si.nPos = si.nMax;
            break;
        case SB_LINELEFT:
            si.nPos -= DpiScale(win->hwndCanvas, 16);
            break;
        case SB_LINERIGHT:
            si.nPos += DpiScale(win->hwndCanvas, 16);
            break;
        case SB_PAGELEFT:
            si.nPos -= si.nPage;
            break;
        case SB_PAGERIGHT:
            si.nPos += si.nPage;
            break;
        case SB_THUMBTRACK:
            si.nPos = Mo::scrollTrackPos(win->hwndCanvas, SB_HORZ, si.nTrackPos);
            break;
    }

    auto dm = win->AsFixed();
    si.nPos = std::clamp(si.nPos, 0, std::max(0, dm->GetCanvasSize().dx - dm->GetViewPort().dx));
    if (si.nPos != currPos || msg == SB_THUMBTRACK) {
        win->AsFixed()->ScrollXTo(si.nPos);
    }
}

static void StartMouseDrag(MainWindow* win, int x, int y, bool right = false) {
    SetCapture(win->hwndCanvas);
    win->mouseAction = MouseAction::Dragging;
    win->dragRightClick = right;
    win->dragPrevPos = Point(x, y);
    if (GetCursor()) {
        SetCursor(gCursorDrag);
    }
}

// Keep the center of a thin line available for moving, even at low zoom.
static Rect AnnotationFrame(HWND canvas, Rect r) {
    int pad = DpiScale(canvas, 2), minimum = DpiScale(canvas, 18);
    int dx = std::max(pad, (minimum - r.dx + 1) / 2);
    int dy = std::max(pad, (minimum - r.dy + 1) / 2);
    return {r.x - dx, r.y - dy, r.dx + 2*dx, r.dy + 2*dy};
}

static ResizeHandle GetResizeHandleAt(MainWindow* win, Point pt, Annotation* annot) {
    if (!annot) {
        return ResizeHandle::None;
    }

    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return ResizeHandle::None;
    }

    int pageNo = annot->pageNo;
    if (!dm->PageVisible(pageNo)) {
        return ResizeHandle::None;
    }

    Rect rect = AnnotationFrame(win->hwndCanvas, dm->CvtToScreen(pageNo, GetRect(annot)));
    int hs = DpiScale(win->hwndCanvas, 6);

    bool nearLeft = pt.x >= rect.x - hs && pt.x <= rect.x + hs;
    bool nearRight = pt.x >= rect.x + rect.dx - hs && pt.x <= rect.x + rect.dx + hs;
    bool nearTop = pt.y >= rect.y - hs && pt.y <= rect.y + hs;
    bool nearBottom = pt.y >= rect.y + rect.dy - hs && pt.y <= rect.y + rect.dy + hs;
    int minimum = DpiScale(win->hwndCanvas, 25);
    bool betweenX = rect.dx >= minimum && abs(pt.x - rect.x - rect.dx / 2) <= hs;
    bool betweenY = rect.dy >= minimum && abs(pt.y - rect.y - rect.dy / 2) <= hs;

    // clang-format off
    // corners have priority over edges
    if (nearLeft  && nearTop)    return ResizeHandle::TopLeft;
    if (nearRight && nearTop)    return ResizeHandle::TopRight;
    if (nearRight && nearBottom) return ResizeHandle::BottomRight;
    if (nearLeft  && nearBottom) return ResizeHandle::BottomLeft;
    // edges
    if (betweenX  && nearTop)    return ResizeHandle::Top;
    if (nearRight && betweenY)   return ResizeHandle::Right;
    if (betweenX  && nearBottom) return ResizeHandle::Bottom;
    if (nearLeft  && betweenY)   return ResizeHandle::Left;
    // clang-format on

    return ResizeHandle::None;
}

// Get the appropriate cursor for a resize handle
static LPWSTR GetCursorForResizeHandle(ResizeHandle handle) {
    switch (handle) {
        case ResizeHandle::TopLeft:
        case ResizeHandle::BottomRight:
            return IDC_SIZENWSE;
        case ResizeHandle::TopRight:
        case ResizeHandle::BottomLeft:
            return IDC_SIZENESW;
        case ResizeHandle::Top:
        case ResizeHandle::Bottom:
            return IDC_SIZENS;
        case ResizeHandle::Left:
        case ResizeHandle::Right:
            return IDC_SIZEWE;
        default:
            return IDC_ARROW;
    }
}

// Move and resize in screen coordinates, including on rotated pages. The PDF
// changes once at release. A cancelled gesture never enters the history.
static Rect PreviewAnnotationBounds(MainWindow* win, int x, int y) {
    auto a = win->annotationBeingDragged;
    auto dm = win->AsFixed();
    auto page = dm->GetPageInfo(a->pageNo)->pageOnScreen;
    auto r = win->annotationOriginalRect;
    int dx = x-win->dragStart.x, dy = y-win->dragStart.y;
    auto handle = (ResizeHandle)win->resizeHandle;
    if (!win->annotationBeingResized) {
        r.x = std::clamp(r.x + dx, page.x, page.x + std::max(0, page.dx-r.dx));
        r.y = std::clamp(r.y + dy, page.y, page.y + std::max(0, page.dy-r.dy));
        return r;
    }
    int minimum = std::max(4, (int)(10*dm->GetZoomReal(a->pageNo)));
    int minX = std::min(r.dx,minimum), minY = std::min(r.dy,minimum);
    if (handle==ResizeHandle::TopLeft || handle==ResizeHandle::Left || handle==ResizeHandle::BottomLeft) {
        int shift = std::clamp(dx, std::min(0,page.x-r.x), r.dx-minX);
        r.x += shift;
        r.dx -= shift;
    }
    if (handle==ResizeHandle::TopRight || handle==ResizeHandle::Right || handle==ResizeHandle::BottomRight)
        r.dx = std::clamp(r.dx+dx,minX,std::max(minX,page.x+page.dx-r.x));
    if (handle==ResizeHandle::TopLeft || handle==ResizeHandle::Top || handle==ResizeHandle::TopRight) {
        int shift = std::clamp(dy, std::min(0,page.y-r.y), r.dy-minY);
        r.y += shift;
        r.dy -= shift;
    }
    if (handle==ResizeHandle::BottomLeft || handle==ResizeHandle::Bottom || handle==ResizeHandle::BottomRight)
        r.dy = std::clamp(r.dy+dy,minY,std::max(minY,page.y+page.dy-r.y));
    return r;
}

static void BeginAnnotationDrag(MainWindow* win, Annotation* annot, ResizeHandle handle) {
    win->annotationBeingDragged = annot;
    win->annotationBeingResized = handle != ResizeHandle::None;
    win->resizeHandle = (int)handle;
    win->annotationOriginalRect = win->AsFixed()->CvtToScreen(annot->pageNo, GetRect(annot));
    win->annotationPreviewRect = win->annotationOriginalRect;
}

static bool StopDraggingAnnotation(MainWindow* win, int x, int y, bool aborted) {
    auto annot = win->annotationBeingDragged;
    if (!annot) return false;
    auto r = aborted ? win->annotationOriginalRect : PreviewAnnotationBounds(win,x,y);
    auto origin = win->annotationOriginalRect;
    win->annotationPreview.reset();
    win->annotationBeingDragged = nullptr;
    win->annotationBeingResized = false;
    InvalidateRect(win->hwndCanvas,nullptr,FALSE);
    if (aborted || r==origin) return true;
    auto dm = win->AsFixed();
    // Apply just the mouse delta. Rounding the entire screen rectangle back
    // to PDF units would shift the opposite edge on each successive resize.
    auto current = dm->CvtFromScreen(r,annot->pageNo);
    auto previous = dm->CvtFromScreen(origin,annot->pageNo);
    auto bounds = GetRect(annot);
    bounds.x += current.x - previous.x;
    bounds.y += current.y - previous.y;
    bounds.dx += current.dx - previous.dx;
    bounds.dy += current.dy - previous.dy;
    SetRect(annot, bounds);
    auto tab = win->CurrentTab();
    if (tab->editAnnotsWindow) NotifyAnnotationsChanged(tab->editAnnotsWindow);
    else RefreshAnnotationPages(tab);
    return true;
}

static void StopMouseDrag(MainWindow* win, int x, int y, bool aborted) {
    if (GetCapture() != win->hwndCanvas) {
        return;
    }

    if (GetCursor()) {
        SetCursorCached(IDC_ARROW);
    }
    bool annotation = StopDraggingAnnotation(win, x, y, aborted);
    ReleaseCapture();
    if (annotation) {
        return;
    }

    if (aborted) {
        return;
    }

    if (x != win->dragPrevPos.x || y != win->dragPrevPos.y)
        win->MoveDocBy(win->dragPrevPos.x - x, win->dragPrevPos.y - y);
}

void CancelDrag(MainWindow* win) {
    auto pt = win->dragPrevPos;
    auto [x, y] = pt;
    StopMouseDrag(win, x, y, true);
    win->mouseAction = MouseAction::None;
    win->dragStartPending = false;
    win->linkOnLastButtonDown = nullptr;
    win->annotationBeingDragged = nullptr;
    win->annotationBeingResized = false;
    win->annotationPreview.reset();
    SetCursorCached(IDC_ARROW);
}

// The same canvas HWND serves every tab. Drop transient input before changing
// its controller, while the old tab still owns the capture and selection.
void CancelCanvasInteraction(MainWindow* win) {
    MoStopWheel(win);
    auto tab = win->CurrentTab();
    if (!tab || !win->hwndCanvas) return;
    Mo::stop(win->hwndCanvas, Mo::selectionPulse);
    tab->tools.quick = {};
    if (tab->tools.page || tab->tools.selecting) Mo::exitPen(win);
    if (win->mouseAction == MouseAction::Selecting || win->mouseAction == MouseAction::SelectingText)
        OnSelectionStop(win, 0, 0, true);
    if (win->mouseAction != MouseAction::None || win->annotationBeingDragged || GetCapture() == win->hwndCanvas)
        CancelDrag(win);
    KillTimer(win->hwndCanvas, SMOOTHSCROLL_TIMER_ID);
    win->xScrollSpeed = win->yScrollSpeed = 0;
}

bool IsDragDistance(int x1, int x2, int y1, int y2) {
    int dx = abs(x1 - x2);
    int dragDx = GetSystemMetrics(SM_CXDRAG);
    if (dx > dragDx) {
        return true;
    }

    int dy = abs(y1 - y2);
    int dragDy = GetSystemMetrics(SM_CYDRAG);
    return dy > dragDy;
}

static bool gShowAnnotationNotification = true;

// Forward declaration


static void OnMouseMove(MainWindow* win, int x, int y, WPARAM) {
    DisplayModel* dm = win->AsFixed();
    // ReportIf(!dm); // can happen if reload fails, we delete DisplayModel
    if (!dm) return;

    if (win->InPresentation()) {
        if (PM_BLACK_SCREEN == win->presentation || PM_WHITE_SCREEN == win->presentation) {
            // logf("OnMouseMove: hiding cursor because black screen or white screen\n");
            SetCursor((HCURSOR) nullptr);
            return;
        }

        bool showingCursor = (GetCursor() != nullptr);
        bool sameAsLastPos = win->dragPrevPos.Eq(x, y);
        // logf("OnMouseMove(): win->InPresentation() (%d, %d) showingCursor: %d, same as last pos: %d\n", x,
        // y,
        //     (int)showingCursor, (int)sameAsLastPos);
        if (!sameAsLastPos) {
            // shortly display the cursor if the mouse has moved and the cursor is hidden
            if (!showingCursor) {
                // logf("OnMouseMove: temporary showing cursor\n");
                if (win->mouseAction == MouseAction::None) {
                    SetCursorCached(IDC_ARROW);
                } else {
                    SendMessageW(win->hwndCanvas, WM_SETCURSOR, 0, 0);
                }
            }
            if (win->dragPrevPos.Eq(-2, -3)) {
                // hack: hide cursor immediately. see EnterFullScreen
                SetTimer(win->hwndCanvas, kHideCursorTimerID, 1, nullptr);
            } else {
                // logf("OnMouseMove: starting kHideCursorTimerID\n");
                SetTimer(win->hwndCanvas, kHideCursorTimerID, kHideCursorDelayInMs, nullptr);
            }
        }
    }

    Point pos{x, y};
    NotificationWnd* cursorPosNotif = GetNotificationForGroup(win->hwndCanvas, kNotifCursorPos);

    if (win->dragStartPending) {
        if (!IsDragDistance(x, win->dragStart.x, y, win->dragStart.y)) {
            return;
        }
        win->dragStartPending = false;
        win->linkOnLastButtonDown = nullptr;
        if (auto a = win->annotationBeingDragged) {
            win->annotationPreview.reset(MakeAnnotationPreview(a, dm->GetZoomReal(a->pageNo), dm->GetRotation()));
        }
    }


    switch (win->mouseAction) {
        case MouseAction::None: {
            if (Mo::handToolActive(win)) break;
            Annotation* annot = dm->GetAnnotationAtPos(pos, nullptr);
            Annotation* prev = win->annotationUnderCursor;
            if (annot != prev) {
#if 0
                TempStr name = annot ? AnnotationReadableNameTemp(annot->type) : (TempStr) "none";
                TempStr prevName = prev ? AnnotationReadableNameTemp(prev->type) : (TempStr) "none";
                logf("different annot under cursor. prev: %s, new: %s\n", prevName, name);
#endif
                if (gShowAnnotationNotification) {
                    if (annot) {
                        // auto r = annot->bounds;
                        // logf("new pos: %d-%d, size: %d-%d\n", (int)r.x, (int)r.y, (int)r.dx, (int)r.dy);
                        RemoveNotificationsForGroup(win->hwndCanvas, kNotifAnnotation);
                        NotificationCreateArgs args;
                        args.hwndParent = win->hwndCanvas;
                        args.groupId = kNotifAnnotation;
                        args.timeoutMs = 3000;
                        args.delayInMs = 1000;
                        args.noClose = true;
                        TempStr name = annot ? AnnotationReadableNameTemp(annot->type) : (TempStr) "none";
                        const char* fmt = _TRA("%s annotation. Ctrl+click to edit.");
                        args.msg = str::FormatTemp(fmt, name);
                        ShowNotification(args);
                    }
                }
            }
            if (!annot) {
                RemoveNotificationsForGroup(win->hwndCanvas, kNotifAnnotation);
            }
            win->annotationUnderCursor = annot;
            break;
        }

        case MouseAction::Scrolling: {
            win->annotationUnderCursor = nullptr;
            win->yScrollSpeed = (y - win->dragStart.y) / SMOOTHSCROLL_SLOW_DOWN_FACTOR;
            win->xScrollSpeed = (x - win->dragStart.x) / SMOOTHSCROLL_SLOW_DOWN_FACTOR;
            break;
        }
        case MouseAction::SelectingText:
            if (GetCursor()) {
                SetCursorCached(IDC_IBEAM);
            }
            [[fallthrough]];
        case MouseAction::Selecting: {
            win->annotationUnderCursor = nullptr;
            win->selectionRect.dx = x - win->selectionRect.x;
            win->selectionRect.dy = y - win->selectionRect.y;
            win->selectionMeasure = dm->CvtFromScreen(win->selectionRect).Size();
            OnSelectionEdgeAutoscroll(win, x, y);
            ScheduleRepaint(win, 0);
            break;
        }
        case MouseAction::Dragging: {
            Annotation* annot = win->annotationBeingDragged;
            if (annot) {
                if (win->annotationBeingResized)
                    SetCursorCached(GetCursorForResizeHandle((ResizeHandle)win->resizeHandle));
                auto before = win->annotationPreviewRect;
                auto after = PreviewAnnotationBounds(win, x, y);
                win->annotationPreviewRect = after;
                int pad = DpiScale(win->hwndCanvas, 15);
                RECT area{std::min(before.x,after.x)-pad,std::min(before.y,after.y)-pad,
                          std::max(before.x+before.dx,after.x+after.dx)+pad,
                          std::max(before.y+before.dy,after.y+after.dy)+pad};
                InvalidateRect(win->hwndCanvas,&area,FALSE);
            } else {
                win->MoveDocBy(win->dragPrevPos.x - x, win->dragPrevPos.y - y);
            }
            break;
        }
    }
    win->dragPrevPos = pos;

    if (cursorPosNotif) {
        UpdateCursorPositionHelper(win, pos, cursorPosNotif);
    }
}

static void BeginHandDrag(MainWindow* win, Point pt, bool doubleClick) {
    auto tab = win->CurrentTab();
    auto dm = win->AsFixed();
    MoStopWheel(win);
    win->linkOnLastButtonDown = nullptr;
    win->annotationUnderCursor = nullptr;
    auto selected = tab->selectedAnnotation;
    Annotation* target = nullptr;
    ResizeHandle grip = ResizeHandle::None;
    // Grips extend outside the PDF bounds. Only test grips that were visible
    // before this click, so a double-click on an endpoint starts a move.
    if (selected && dm->PageVisible(selected->pageNo) && CanEditAnnotation(selected)) {
        if (AnnotationCanBeResized(selected->type)) grip = GetResizeHandleAt(win, pt, selected);
        auto frame = AnnotationFrame(win->hwndCanvas, dm->CvtToScreen(selected->pageNo, GetRect(selected)));
        if (grip != ResizeHandle::None || (AnnotationCanBeMoved(selected->type) && frame.Contains(pt)))
            target = selected;
    }
    if (doubleClick && !target && !tab->hideAnnotations) {
        int page = dm->GetPageNoByPoint(pt);
        if (dm->ValidPageNo(page)) {
            float radius = DpiScale(win->hwndCanvas, 5) / std::max(.01f, dm->GetZoomReal(page));
            target = FindMovableAnnotation(dm->GetEngine(), page, dm->CvtFromScreen(pt, page), radius);
        }
    }
    if (target != selected) {
        SetSelectedAnnotation(tab, target, false, EditAnnotFocus::Preserve);
        tab->didScrollToSelectedAnnotation = true;
    }
    if (target && target == tab->selectedAnnotation) BeginAnnotationDrag(win, target, grip);
    win->dragStartPending = true;
    win->dragStart = pt;
    StartMouseDrag(win, pt.x, pt.y);
    if (grip != ResizeHandle::None) SetCursorCached(GetCursorForResizeHandle(grip));
}

static void OnMouseLeftButtonDown(MainWindow* win, int x, int y, WPARAM key, bool doubleClick = false) {
    // lf("Left button clicked on %d %d", x, y);
    if (IsRightDragging(win)) {
        return;
    }

    if (MouseAction::Scrolling == win->mouseAction) {
        win->mouseAction = MouseAction::None;
        return;
    }

    if (win->mouseAction != MouseAction::None) {
        // this can be MouseAction::SelectingText (4)
        // can't reproduce it so far
        logf("OnMouseLeftButtonDown: win->mouseAction=%d\n", (int)win->mouseAction);
        // ReportIf(win->mouseAction != MouseAction::Idle);
        win->mouseAction = MouseAction::None;
        return;
    }

    HwndSetFocus(win->hwndFrame);
    DisplayModel* dm = win->AsFixed();
    ReportIf(!dm);
    Point pt{x, y};

    WindowTab* tab = win->CurrentTab();
    if (Mo::handToolActive(win)) {
        BeginHandDrag(win, pt, doubleClick);
        return;
    }
    Annotation* annot = dm->GetAnnotationAtPos(pt, tab->selectedAnnotation);
    bool isMoveableAnnot = annot && AnnotationCanBeMoved(annot->type) && CanEditAnnotation(annot);
    if (isMoveableAnnot) {
        if (annot == tab->selectedAnnotation) {
            // dragging the selected annotation. do nothing here, just start dragging in mouse move
        } else if (tab->editAnnotsWindow || tab->selectedAnnotation) {
            // clicking on a different annotation while edit annotations window is open. or
            // other annotation is selected, select the clicked annotation and start dragging yet
            SetSelectedAnnotation(tab, annot);
        } else {
            isMoveableAnnot = false;
        }
    }

    // Check if we're clicking on a resize handle of the selected annotation
    // must check selectedAnnotation directly (not annot) because resize handles
    // extend beyond annotation bounds and GetAnnotationAtPos() won't find them
    ResizeHandle resizeHandle = ResizeHandle::None;
    if (tab->selectedAnnotation && AnnotationCanBeResized(tab->selectedAnnotation->type) && CanEditAnnotation(tab->selectedAnnotation)) {
        resizeHandle = GetResizeHandleAt(win, pt, tab->selectedAnnotation);
    }

    if (resizeHandle != ResizeHandle::None) {
        BeginAnnotationDrag(win, tab->selectedAnnotation, resizeHandle);
    } else if (isMoveableAnnot) {
        BeginAnnotationDrag(win, annot, ResizeHandle::None);
    } else {
        ReportIf(win->linkOnLastButtonDown);
        IPageElement* pageEl = dm->GetElementAtPos(pt, nullptr);
        if (pageEl) {
            if (pageEl->Is(kindPageElementDest)) {
                win->linkOnLastButtonDown = pageEl;
            }
        }
    }

    win->dragStartPending = true;
    win->dragStart = pt;

    // - without modifiers, clicking on text starts a text selection
    //   and clicking somewhere else starts a drag
    // - pressing Shift forces dragging
    // - pressing Ctrl forces a rectangular selection
    // - pressing Ctrl+Shift forces text selection
    // - not having CopySelection permission forces dragging
    bool isShift = IsShiftPressed();
    bool isCtrl = IsCtrlPressed();
    bool canCopy = HasPermission(Perm::CopySelection);
    bool isOverText = win->AsFixed()->IsOverText(pt);
    if (resizeHandle != ResizeHandle::None || isMoveableAnnot || !canCopy || (isShift || !isOverText) && !isCtrl) {
        StartMouseDrag(win, x, y);
    } else {
        OnSelectionStart(win, x, y, key);
    }
}

static void OnMouseLeftButtonUp(MainWindow* win, int x, int y, WPARAM key) {
    DisplayModel* dm = win->AsFixed();
    ReportIf(!dm);
    auto ma = win->mouseAction;
    if (MouseAction::None == ma || IsRightDragging(win)) {
        return;
    }

    if (MouseAction::Scrolling == ma) {
        win->mouseAction = MouseAction::None;
        // TODO: I'm seeing this in crash reports. Can we get button up without button down?
        // maybe when down happens on a different hwnd? How can I add more logging.
        // logfa("OnMouseLeftButtonUp: unexpected MouseAction::Scrolling (%d)\n", ma);
        // ReportIf(true);
        return;
    }

    // TODO: should IsDrag() ever be true here? We should get mouse move first
    bool didDragMouse = !win->dragStartPending || IsDragDistance(x, win->dragStart.x, y, win->dragStart.y);
    if (MouseAction::Dragging == ma) {
        StopMouseDrag(win, x, y, !didDragMouse);
    } else {
        OnSelectionStop(win, x, y, !didDragMouse);
        if (MouseAction::Selecting == ma && win->showSelection) {
            win->selectionMeasure = dm->CvtFromScreen(win->selectionRect).Size();
        }
    }

    win->mouseAction = MouseAction::None;

    if (ma == MouseAction::Dragging && Mo::handToolActive(win)) {
        win->dragStartPending = false;
        SetCursor(Mo::handCursor(win->hwndCanvas));
        return;
    }
    Point pt(x, y);
    int pageNo = dm->GetPageNoByPoint(pt);
    PointF ptPage = dm->CvtFromScreen(pt, pageNo);

    // TODO: win->linkHandler->GotoLink might spin the event loop
    IPageElement* link = win->linkOnLastButtonDown;
    win->linkOnLastButtonDown = nullptr;

    WindowTab* tab = win->CurrentTab();
    if (didDragMouse) {
        if (ma == MouseAction::SelectingText) Mo::showSelectionTools(win);
        return;
    }

    if (PM_BLACK_SCREEN == win->presentation || PM_WHITE_SCREEN == win->presentation) {
        /* return from white/black screens in presentation mode */
        win->ChangePresentationMode(PM_ENABLED);
        return;
    }

    if (IsCtrlPressed() && win->annotationUnderCursor) {
        ShowEditAnnotationsWindow(tab, win->annotationUnderCursor);
        return;
    }

    if (win->annotationUnderCursor && (tab->selectedAnnotation || tab->editAnnotsWindow)) {
        SetSelectedAnnotation(tab, win->annotationUnderCursor);
        return;
    }

    if (link && link->GetRect().Contains(ptPage)) {
        /* follow an active link */
        IPageDestination* dest = link->AsLink();
        // highlight the clicked link (as a reminder of the last action once the user returns)
        Kind kind = nullptr;
        if (dest) {
            kind = dest->GetKind();
        }
        if ((kindDestinationLaunchURL == kind || kindDestinationLaunchFile == kind)) {
            DeleteOldSelectionInfo(win, true);
            tab->selectionOnPage = SelectionOnPage::FromRectangle(dm, dm->CvtToScreen(pageNo, link->GetRect()));
            win->showSelection = tab->selectionOnPage != nullptr;
            ScheduleRepaint(win, 0);
        }
        SetCursorCached(IDC_ARROW);
        win->ctrl->HandleLink(dest, win->linkHandler);
        // win->linkHandler->GotoLink(dest);
        return;
    }

    if (win->showSelection) {
        /* if we had a selection and this was just a click, hide the selection */
        ClearSearchResult(win);
        return;
    }

    if (win->fwdSearchMark.show && gGlobalPrefs->forwardSearch.highlightPermanent) {
        /* if there's a permanent forward search mark, hide it */
        win->fwdSearchMark.show = false;
        ScheduleRepaint(win, 0);
        return;
    }

    if (PM_ENABLED == win->presentation) {
        /* in presentation mode, change pages on left/right-clicks */
        if ((key & MK_SHIFT)) {
            tab->ctrl->GoToPrevPage();
        } else {
            tab->ctrl->GoToNextPage();
        }
        return;
    }
}

bool gDisableInteractiveInverseSearch = false;

static void OnMouseLeftButtonDblClk(MainWindow* win, int x, int y, WPARAM key) {
    if (Mo::handToolActive(win)) {
        OnMouseLeftButtonDown(win, x, y, key, true);
        return;
    }
    // lf("Left button clicked on %d %d", x, y);
    auto isLeft = bit::IsMaskSet(key, (WPARAM)MK_LBUTTON);
    if (gGlobalPrefs->enableTeXEnhancements && !gDisableInteractiveInverseSearch && isLeft) {
        bool dontSelect = OnInverseSearch(win, x, y);
        if (dontSelect) {
            return;
        }
    }

    DisplayModel* dm = win->AsFixed();
    // note: before 3.5 double-click used to turn 2 pages
    // OnMouseLeftButtonDown(win, x, y, key);
    Point mousePos = Point(x, y);
    bool isOverText = dm->IsOverText(mousePos);

    if (isLeft && (win->presentation || win->isFullScreen)) {
        // in fullscreen we allow to exit by tapping in upper right corner
        constexpr int kCornerSize = 64;
        Rect r = ClientRect(win->hwndCanvas);
        if (!isOverText && (x >= (r.dx - kCornerSize)) && (y < kCornerSize)) {
            ExitFullScreen(win);
            return;
        }
    }

    int elementPageNo = -1;
    IPageElement* pageEl = dm->GetElementAtPos(mousePos, &elementPageNo);
    if (isOverText) {
        int pageNo = dm->GetPageNoByPoint(mousePos);
        if (win->ctrl->ValidPageNo(pageNo)) {
            PointF pt = dm->CvtFromScreen(mousePos, pageNo);
            dm->textSelection->SelectWordAt(pageNo, pt.x, pt.y);
            UpdateTextSelection(win, false);
            Mo::showSelectionTools(win);
            ScheduleRepaint(win, 0);
        }
        return;
    }

    if (!pageEl) {
        return;
    }
    if (pageEl->Is(kindPageElementDest)) {
        // speed up navigation in a file where navigation links are in a fixed position
        OnMouseLeftButtonDown(win, x, y, key);
    } else if (pageEl->Is(kindPageElementImage)) {
        // select an image that could be copied to the clipboard
        Rect rc = dm->CvtToScreen(elementPageNo, pageEl->GetRect());

        DeleteOldSelectionInfo(win, true);
        win->CurrentTab()->selectionOnPage = SelectionOnPage::FromRectangle(dm, rc);
        win->showSelection = win->CurrentTab()->selectionOnPage != nullptr;
        ScheduleRepaint(win, 0);
    }
}

static void OnMouseMiddleButtonDown(MainWindow* win, int x, int y, WPARAM) {
    // Handle message by recording placement then moving document as mouse moves.

    switch (win->mouseAction) {
        case MouseAction::None:
            win->mouseAction = MouseAction::Scrolling;

            win->dragStartPending = true;
            // record current mouse position, the farther the mouse is moved
            // from this position, the faster we scroll the document
            win->dragStart = Point(x, y);
            SetCursorCached(IDC_SIZEALL);
            break;

        case MouseAction::Scrolling:
            win->mouseAction = MouseAction::None;
            break;
    }
}

static void OnMouseMiddleButtonUp(MainWindow* win, int x, int y, WPARAM) {
    switch (win->mouseAction) {
        case MouseAction::Scrolling:
            if (!win->dragStartPending) {
                win->mouseAction = MouseAction::None;
                SetCursorCached(IDC_ARROW);
                break;
            }
    }
}

static void OnMouseRightButtonDown(MainWindow* win, int x, int y) {
    // lf("Right button clicked on %d %d", x, y);
    if (MouseAction::Scrolling == win->mouseAction) {
        win->mouseAction = MouseAction::None;
    } else if (win->mouseAction != MouseAction::None) {
        return;
    }
    ReportIf(!win->AsFixed());

    HwndSetFocus(win->hwndFrame);

    win->dragStartPending = true;
    win->dragStart = Point(x, y);

    StartMouseDrag(win, x, y, true);
}

static void OnMouseRightButtonUp(MainWindow* win, int x, int y, WPARAM key) {
    ReportIf(!win->AsFixed());
    if (!IsRightDragging(win)) {
        return;
    }

    int isDragXOrY = IsDragDistance(x, win->dragStart.x, y, win->dragStart.y);
    bool didDragMouse = !win->dragStartPending || isDragXOrY;
    StopMouseDrag(win, x, y, !didDragMouse);

    win->mouseAction = MouseAction::None;

    if (didDragMouse) {
        /* pass */;
    } else if (PM_ENABLED == win->presentation) {
        if ((key & MK_CONTROL)) {
            OnWindowContextMenu(win, x, y);
        } else if ((key & MK_SHIFT)) {
            win->ctrl->GoToNextPage();
        } else {
            win->ctrl->GoToPrevPage();
        }
    }
    /* return from white/black screens in presentation mode */
    else if (PM_BLACK_SCREEN == win->presentation || PM_WHITE_SCREEN == win->presentation) {
        win->ChangePresentationMode(PM_ENABLED);
    } else {
        OnWindowContextMenu(win, x, y);
    }
}

static void OnMouseRightButtonDblClick(MainWindow* win, int x, int y, WPARAM key) {
    if (win->presentation && !(key & ~MK_RBUTTON)) {
        // in presentation mode, right clicks turn the page,
        // make two quick right clicks (AKA one double-click) turn two pages
        OnMouseRightButtonDown(win, x, y);
        return;
    }
}

#ifdef DRAW_PAGE_SHADOWS
#define BORDER_SIZE 1
#define SHADOW_OFFSET 4
static void PaintPageFrameAndShadow(HDC hdc, Rect& bounds, Rect& pageRect, bool presentation) {
    // Frame info
    Rect frame = bounds;
    frame.Inflate(BORDER_SIZE, BORDER_SIZE);

    // Shadow info
    Rect shadow = frame;
    shadow.Offset(SHADOW_OFFSET, SHADOW_OFFSET);
    if (frame.x < 0) {
        // the left of the page isn't visible, so start the shadow at the left
        int diff = std::min(-pageRect.x, SHADOW_OFFSET);
        shadow.x -= diff;
        shadow.dx += diff;
    }
    if (frame.y < 0) {
        // the top of the page isn't visible, so start the shadow at the top
        int diff = std::min(-pageRect.y, SHADOW_OFFSET);
        shadow.y -= diff;
        shadow.dy += diff;
    }

    // Draw shadow
    if (!presentation) {
        AutoDeleteBrush brush = CreateSolidBrush(COL_PAGE_SHADOW);
        FillRect(hdc, &shadow.ToRECT(), brush);
    }

    // Draw frame
    ScopedGdiObj<HPEN> pe(CreatePen(PS_SOLID, 1, presentation ? TRANSPARENT : COL_PAGE_FRAME));
    AutoDeleteBrush brush = CreateSolidBrush(gCurrentTheme->window.backgroundColor);
    SelectObject(hdc, pe);
    SelectObject(hdc, brush);
    Rectangle(hdc, frame.x, frame.y, frame.x + frame.dx, frame.y + frame.dy);
}
#else
static void PaintPageFrameAndShadow(HDC hdc, Rect& bounds, Rect& page, bool presentation) {
    // Only shadow the paper, never the viewport edge when zoomed.
    if (!presentation && page.dx>32 && page.dy>32 && page.dx<60000 && page.dy<60000){
        bool light=IsLightColor(ThemeControlBackgroundColor());
        if (gGlobalPrefs->fixedPageUI.gradientColors->size() == 0) {
            // On a solid canvas each one-pixel ring has a known final color.
            // Avoid a GDI+ readback of the entire page to blend its perimeter.
            COLORREF bg = ThemeMainWindowBackgroundColor();
            COLORREF old = GetDCBrushColor(hdc);
            for (int j = 8; j >= 1; --j) {
                int a = (light ? 2 : 4) * (9 - j);
                auto mix = [a](int c, int ink) { return (c * (255-a) + ink * a + 127) / 255; };
                SetDCBrushColor(hdc, RGB(mix(GetRed(bg),12), mix(GetGreen(bg),11), mix(GetBlue(bg),39)));
                RECT r{page.x-j, page.y-j+2, page.x+page.dx+j, page.y+page.dy+j+2};
                FrameRect(hdc, &r, GetStockBrush(DC_BRUSH));
            }
            SetDCBrushColor(hdc, old);
        } else {
            Gdiplus::Graphics g(hdc);
            for(int j=8;j>=1;j--){
                Gdiplus::Pen p(Gdiplus::Color((BYTE)((light?2:4)*(9-j)),12,11,39),1.f);
                g.DrawRectangle(&p,page.x-j,page.y-j+2,page.dx+2*j-1,page.dy+2*j-1);
            }
        }
    }
    AutoDeletePen pen(CreatePen(PS_NULL, 0, 0));
    COLORREF bgCol;
    ThemeDocumentColors(bgCol);
    AutoDeleteBrush brush(CreateSolidBrush(bgCol));
    ScopedSelectPen restorePen(hdc, pen);
    ScopedSelectObject restoreBrush(hdc, brush);
    Rectangle(hdc, bounds.x, bounds.y, bounds.x + bounds.dx + 1, bounds.y + bounds.dy + 1);
}
#endif

/* debug code to visualize links (can block while rendering) */
static void DebugShowLinks(DisplayModel* dm, HDC hdc) {
    if (!gGlobalPrefs->showLinks) {
        return;
    }

    Rect viewPortRect(Point(), dm->GetViewPort().Size());

    ScopedSelectObject autoPen(hdc, CreatePen(PS_SOLID, 1, RGB(0x00, 0x00, 0xff)), true);

    for (int pageNo = dm->PageCount(); pageNo >= 1; --pageNo) {
        PageInfo* pageInfo = dm->GetPageInfo(pageNo);
        if (!pageInfo || !pageInfo->shown || 0.0 == pageInfo->visibleRatio) {
            continue;
        }

        Vec<IPageElement*> els = dm->GetEngine()->GetElements(pageNo);

        for (auto& el : els) {
            if (el->Is(kindPageElementImage)) {
                continue;
            }
            Rect rect = dm->CvtToScreen(pageNo, el->GetRect());
            Rect isect = viewPortRect.Intersect(rect);
            if (!isect.IsEmpty()) {
                isect.Inflate(2, 2);
                DrawRect(hdc, isect);
            }
        }
    }

    if (false && dm->GetZoomVirtual() == kZoomFitContent) {
        // also display the content box when fitting content
        for (int pageNo = dm->PageCount(); pageNo >= 1; --pageNo) {
            PageInfo* pageInfo = dm->GetPageInfo(pageNo);
            if (!pageInfo->shown || 0.0 == pageInfo->visibleRatio) {
                continue;
            }

            auto cbbox = dm->GetEngine()->PageContentBox(pageNo);
            Rect rect = dm->CvtToScreen(pageNo, cbbox);
            DrawRect(hdc, rect);
        }
    }
}

// cf. archived forum thread #3183580
static void GetGradientColor(COLORREF a, COLORREF b, float perc, TRIVERTEX* tv) {
    u8 ar, ag, ab;
    u8 br, bg, bb;
    UnpackColor(a, ar, ag, ab);
    UnpackColor(b, br, bg, bb);

    tv->Red = (COLOR16)((ar + perc * (br - ar)) * 256);
    tv->Green = (COLOR16)((ag + perc * (bg - ag)) * 256);
    tv->Blue = (COLOR16)((ab + perc * (bb - ab)) * 256);
}

// Draw a border around selected annotation
NO_INLINE static void PaintCurrentEditAnnotationMark(WindowTab* tab, HDC hdc, DisplayModel* dm) {
    if (!tab) {
        return;
    }
    Annotation* annot = tab->selectedAnnotation;
    if (!annot) {
        return;
    }
    int pageNo = annot->pageNo;
    if (!dm->PageVisible(pageNo)) {
        // CvtToScreen() might not work if page is not visible because
        // it might not have zoom etc. calculated yet
        return;
    }
    bool dragging = tab->win->annotationBeingDragged == annot;
    bool canResize = AnnotationCanBeResized(annot->type) && (dragging || CanEditAnnotation(annot));

    Rect rect = dm->CvtToScreen(pageNo, GetRect(annot));
    if (!tab->didScrollToSelectedAnnotation) {
        dm->ScrollScreenToRect(pageNo, rect);
        tab->didScrollToSelectedAnnotation = true;
    }
    auto win = tab->win;
    if (dragging) {
        rect = win->annotationPreviewRect;
        auto image = win->annotationPreview.get();
        if (image && image->IsValid() && !(rect == win->annotationOriginalRect)) {
            HDC source = CreateCompatibleDC(hdc);
            auto old = SelectObject(source, image->GetBitmap());
            auto size = image->GetSize();
            AlphaBlend(hdc, rect.x, rect.y, rect.dx, rect.dy, source, 0, 0, size.dx, size.dy,
                       {AC_SRC_OVER, 0, 196, AC_SRC_ALPHA});
            SelectObject(source, old);
            DeleteDC(source);
        }
    }
    Mo::drawMarkFrame(win->hwndCanvas, hdc, AnnotationFrame(win->hwndCanvas, rect), canResize);
}

static bool DrawDocument(MainWindow* win, HDC hdc, RECT* rcArea, bool forCapture = false) {
    ReportIf(!win->AsFixed());
    if (!win->AsFixed()) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    // logf("DrawDocument RenderCache:\n");

    bool isImage = dm->GetEngine()->IsImageCollection();
    // draw comic books and single images on a black background
    // (without frame and shadow)
    bool paintOnBlackWithoutShadow = win->presentation || isImage;
    COLORREF colDocBg;
    COLORREF colDocTxt = ThemeDocumentColors(colDocBg);
    if (isImage) {
        colDocBg = 0x0;
        colDocTxt = 0xffffff;
    }

    bool shouldPaint = false;
    auto* gcols = gGlobalPrefs->fixedPageUI.gradientColors;
    auto nGCols = gcols->size();
    if (paintOnBlackWithoutShadow) {
        AutoDeleteBrush brush = CreateSolidBrush(WIN_COL_BLACK);
        FillRect(hdc, rcArea, brush);
    } else if (0 == nGCols) {
        auto col = ThemeMainWindowBackgroundColor();
        AutoDeleteBrush brush = CreateSolidBrush(col);
        FillRect(hdc, rcArea, brush);
    } else {
        COLORREF colors[3];
        colors[0] = ParseColor(gcols->at(0), WIN_COL_WHITE);
        if (nGCols == 1) {
            colors[1] = colors[2] = colors[0];
        } else if (nGCols == 2) {
            colors[2] = ParseColor(gcols->at(1), WIN_COL_WHITE);
            colors[1] =
                RGB((GetRed(colors[0]) + GetRed(colors[2])) / 2, (GetGreen(colors[0]) + GetGreen(colors[2])) / 2,
                    (GetBlue(colors[0]) + GetBlue(colors[2])) / 2);
        } else {
            colors[1] = ParseColor(gcols->at(1), WIN_COL_WHITE);
            colors[2] = ParseColor(gcols->at(2), WIN_COL_WHITE);
        }
        Size size = dm->GetCanvasSize();
        float percTop = 1.0F * dm->GetViewPort().y / size.dy;
        float percBot = 1.0F * dm->GetViewPort().BR().y / size.dy;
        if (!IsContinuous(dm->GetDisplayMode())) {
            percTop += dm->CurrentPageNo() - 1;
            percTop /= dm->PageCount();
            percBot += dm->CurrentPageNo() - 1;
            percBot /= dm->PageCount();
        }
        Size vp = dm->GetViewPort().Size();
        TRIVERTEX tv[4] = {{0, 0}, {vp.dx, vp.dy / 2}, {0, vp.dy / 2}, {vp.dx, vp.dy}};
        GRADIENT_RECT gr[2] = {{0, 1}, {2, 3}};

        COLORREF col0 = colors[0];
        COLORREF col1 = colors[1];
        COLORREF col2 = colors[2];
        if (percTop < 0.5F) {
            GetGradientColor(col0, col1, 2 * percTop, &tv[0]);
        } else {
            GetGradientColor(col1, col2, 2 * (percTop - 0.5F), &tv[0]);
        }

        if (percBot < 0.5f) {
            GetGradientColor(col0, col1, 2 * percBot, &tv[3]);
        } else {
            GetGradientColor(col1, col2, 2 * (percBot - 0.5F), &tv[3]);
        }

        bool needCenter = percTop < 0.5F && percBot > 0.5F;
        if (needCenter) {
            GetGradientColor(col1, col1, 0, &tv[1]);
            GetGradientColor(col1, col1, 0, &tv[2]);
            tv[1].y = tv[2].y = (LONG)((0.5F - percTop) / (percBot - percTop) * vp.dy);
        } else {
            gr[0].LowerRight = 3;
        }
        // TODO: disable for less than about two screen heights?
        ULONG nMesh = 1;
        if (needCenter) {
            nMesh = 2;
        }
        GradientFill(hdc, tv, dimof(tv), gr, nMesh, GRADIENT_FILL_RECT_V);
    }

    bool rendering = false;
    Rect screen(Point(), dm->GetViewPort().Size());

    bool isRtl = IsUIRtl();
    for (int pageNo = dm->firstVisiblePage; pageNo <= dm->lastVisiblePage; ++pageNo) {
        PageInfo* pageInfo = dm->GetPageInfo(pageNo);
        if (!pageInfo || 0.0F == pageInfo->visibleRatio) {
            continue;
        }
        ReportIf(!pageInfo->shown);
        if (!pageInfo->shown) {
            continue;
        }

        Rect bounds = pageInfo->pageOnScreen.Intersect(screen);
        // Each joined page owns exactly its [top, bottom) rows. Shadow rings
        // and the normal frame would paint into the preceding page's pixels.
        if (!isImage && dm->IsSeamlessContinuous()) {
            COLORREF old = SetDCBrushColor(hdc, colDocBg);
            FillRect(hdc, bounds, GetStockBrush(DC_BRUSH));
            SetDCBrushColor(hdc, old);
        } else if (!isImage) {
            Rect r = pageInfo->pageOnScreen;
            auto presMode = win->presentation;
            PaintPageFrameAndShadow(hdc, bounds, r, presMode);
        }

        bool renderOutOfDateCue = false;
        int renderDelay = gRenderCache->Paint(hdc, bounds, dm, pageNo, pageInfo, &renderOutOfDateCue);
        if (forCapture && (renderDelay != 0 || renderOutOfDateCue)) return false;
        if (renderDelay == 0 || renderDelay == RENDER_DELAY_FAILED) {
            shouldPaint = true;
        }
        if (renderDelay != 0) {
            HFONT fontRightTxt = CreateSimpleFont(hdc, "HarmonyOS Sans SC Medium", 14);
            HGDIOBJ hPrevFont = SelectObject(hdc, fontRightTxt);
            if (renderDelay != RENDER_DELAY_FAILED) {
                if (renderDelay < REPAINT_MESSAGE_DELAY_IN_MS) {
                    ScheduleRepaint(win, REPAINT_MESSAGE_DELAY_IN_MS / 4);
                } else {
                    SetTextColor(hdc, colDocTxt);
                    DrawCenteredText(hdc, bounds, _TRA("Please wait - rendering..."), isRtl);
                }
                rendering = true;
            } else {
#if 0
                AutoDeletePen pen(CreatePen(PS_SOLID, 2, RGB(0xff, 0, 0)));
                ScopedSelectPen restorePen(hdc, pen);
                auto x = bounds.x;
                auto y = bounds.y;
                Rectangle(hdc, x, y, x + bounds.dx, y + bounds.dy);
#endif
                auto prevCol = SetTextColor(hdc, colDocTxt);
                DrawCenteredText(hdc, bounds, _TRA("Couldn't render the page"), isRtl);
                SetTextColor(hdc, prevCol);
            }
            SelectObject(hdc, hPrevFont);
            continue;
        }

        if (!renderOutOfDateCue) {
            continue;
        }

        HDC bmpDC = CreateCompatibleDC(hdc);
        if (!bmpDC) {
            continue;
        }
        SelectObject(bmpDC, gBitmapReloadingCue);
        int size = DpiScale(win->hwndFrame, 16);
        int cx = std::min(bounds.dx, 2 * size);
        int cy = std::min(bounds.dy, 2 * size);
        int x = bounds.x + bounds.dx - std::min((cx + size) / 2, cx);
        int y = bounds.y + std::max((cy - size) / 2, 0);
        int dxDest = std::min(cx, size);
        int dyDest = std::min(cy, size);
        StretchBlt(hdc, x, y, dxDest, dyDest, bmpDC, 0, 0, 16, 16, SRCCOPY);
        DeleteDC(bmpDC);
    }

    // Captures include rendered annotations but never transient handles,
    // search indicators, text selection, toolbars, or other applications.
    if (forCapture) return shouldPaint;
    WindowTab* tab = win->CurrentTab();
    PaintCurrentEditAnnotationMark(tab, hdc, dm);

    if (win->showSelection) {
        PaintSelection(win, hdc);
    }

    if (win->fwdSearchMark.show) {
        PaintForwardSearchMark(win, hdc);
    }

    if (!rendering) {
        DebugShowLinks(dm, hdc);
    }
    return shouldPaint;
}

bool DrawCaptureSnapshot(MainWindow* win, HDC dc, RECT bounds) {
    return DrawDocument(win, dc, &bounds, true);
}

static void OnPaintDocument(MainWindow* win) {
    auto t = TimeGet();
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(win->hwndCanvas, &ps);

    switch (win->presentation) {
        case PM_BLACK_SCREEN:
            FillRect(hdc, &ps.rcPaint, GetStockBrush(BLACK_BRUSH));
            break;
        case PM_WHITE_SCREEN:
            FillRect(hdc, &ps.rcPaint, GetStockBrush(WHITE_BRUSH));
            break;
        default: {
            // Composite the page and both rails once. Hover-only frames can
            // update just the invalid gutter without touching the PDF cache.
            auto dm = win->AsFixed();
            if (win->liveResize) dm->UpdateViewPortSize(win->GetViewPortSize(), true);
            if (Mo::selectionToolsOnly(win, ps.rcPaint)) {
                Mo::flushSelectionTools(win, hdc, ps.rcPaint);
                break;
            }
            auto view = dm->GetViewPort();
            bool railOnly = ps.rcPaint.left >= view.dx || ps.rcPaint.top >= view.dy;
            HDC back = win->buffer->GetDC();
            bool ready = railOnly || DrawDocument(win, back, &ps.rcPaint);
            if (!gNoFlickerRender || ready) {
                if (!railOnly) Mo::paintStroke(win, back, ps.rcPaint);
                Mo::paintDocumentScroll(win, back);
                Mo::flushSelectionTools(win, hdc, ps.rcPaint);
            } else {
                // Leave the last complete page on screen while rendering.
                Mo::paintDocumentScroll(win, hdc);
            }
            break;
        }
    }

    EndPaint(win->hwndCanvas, &ps);
    if (gShowFrameRate) {
        win->frameRateWnd->ShowFrameRateDur(TimeSinceInMs(t));
    }
}

static void SetTextOrArrorCursor(DisplayModel* dm, Point pt) {
    if (dm->IsOverText(pt)) {
        SetCursorCached(IDC_IBEAM);
    } else {
        SetCursorCached(IDC_ARROW);
    }
}

// TODO: this gets called way too often
static LRESULT OnSetCursorMouseNone(MainWindow* win, HWND hwnd) {
    DisplayModel* dm = win->AsFixed();
    Point pt = HwndGetCursorPos(hwnd);
    if (!dm || !GetCursor() || pt.IsEmpty()) {
        win->DeleteToolTip();
        return FALSE;
    }
    if (GetNotificationForGroup(win->hwndCanvas, kNotifCursorPos)) {
        SetCursorCached(IDC_CROSS);
        return TRUE;
    }

    WindowTab* tab = win->CurrentTab();
    Annotation* selected = tab->selectedAnnotation;

    // Check if hovering over resize handle of selected annotation
    if (selected && AnnotationCanBeResized(selected->type) && CanEditAnnotation(selected)) {
        ResizeHandle handle = GetResizeHandleAt(win, pt, selected);
        if (handle != ResizeHandle::None) {
            SetCursorCached(GetCursorForResizeHandle(handle));
            return TRUE;
        }
    }

    if (Mo::handToolActive(win)) {
        SetCursor(Mo::handCursor(hwnd));
        return TRUE;
    }
    Annotation* annot = dm->GetAnnotationAtPos(pt, selected);
    if (annot && (selected || tab->editAnnotsWindow)) {
        SetCursorCached(IDC_HAND);
        return TRUE;
    }

    int pageNo = 0;
    IPageElement* pageEl = dm->GetElementAtPos(pt, &pageNo);
    if (!pageEl) {
        SetTextOrArrorCursor(dm, pt);
        win->DeleteToolTip();
        return TRUE;
    }
    char* text = pageEl->GetValue();
    if (!dm->ValidPageNo(pageNo)) {
        const char* kind = pageEl->GetKind();
        logf("OnSetCursorMouseIdle: page element '%s' of kind '%s' on invalid page %d\n", text, kind, pageNo);
        ReportIf(true);
        return TRUE;
    }
    auto r = pageEl->GetRect();
    Rect rc = dm->CvtToScreen(pageNo, r);
    win->ShowToolTip(text, rc, true);

    bool isLink = pageEl->Is(kindPageElementDest);

    if (isLink) {
        SetCursorCached(IDC_HAND);
    } else {
        SetTextOrArrorCursor(dm, pt);
    }
    return TRUE;
}

static LRESULT OnSetCursor(MainWindow* win, HWND hwnd) {
    ReportIf(win->hwndCanvas != hwnd);
    if (win->mouseAction != MouseAction::None) {
        win->DeleteToolTip();
    }

    switch (win->mouseAction) {
        case MouseAction::Dragging:
            if (win->annotationBeingResized) {
                SetCursorCached(GetCursorForResizeHandle((ResizeHandle)win->resizeHandle));
            } else {
                SetCursor(gCursorDrag);
            }
            return TRUE;
        case MouseAction::Scrolling:
            SetCursorCached(IDC_SIZEALL);
            return TRUE;
        case MouseAction::SelectingText:
            SetCursorCached(IDC_IBEAM);
            return TRUE;
        case MouseAction::Selecting:
            break;
        case MouseAction::None:
            return OnSetCursorMouseNone(win, hwnd);
    }
    return win->presentation ? TRUE : FALSE;
}

float ScaleZoomBy(MainWindow* win, float factor) {
    auto zoomVirt = win->ctrl->GetZoomVirtual(true);
    return factor * zoomVirt;
}

static bool gWheelZoomRelative = true;

// we guess this is part of continous zoom action if WM_MOUSEWHEEL
bool IsFirstWheelMsg(LARGE_INTEGER& lastTime) {
    auto currTime = TimeGet();
    auto elapsedMs = TimeDiffMs(lastTime, currTime);
    // 150 ms is a heuristic based on looking at logs
    if (elapsedMs < 150.0) {
        // logf("IsFirstWheelMsg: no, elapsed: %.f\n", (float)elapsedMs);
        lastTime = currTime;
        return false;
    }
    // logf("IsFirstWheelMsg: yes, elapsed: %.f\n", (float)elapsedMs);
    lastTime = currTime;
    return true;
}

// this does zooming via mouse wheel (with ctrl or right mouse buttone)
static void ZoomByMouseWheel(MainWindow* win, WPARAM wp) {
    // don't show the context menu when zooming with the right mouse-button down
    win->dragStartPending = false;
    // Kill the smooth scroll timer when zooming
    // We don't want to move to the new updated y offset after zooming
    MoStopWheel(win);

    short delta = GET_WHEEL_DELTA_WPARAM(wp);
    Point pt = HwndGetCursorPos(win->hwndCanvas);
    float newZoom;
    float factor = 0;
    if (!gWheelZoomRelative) {
        // before 3.6 we were scrolling by steps
        newZoom = win->ctrl->GetNextZoomStep(delta < 0 ? kZoomMin : kZoomMax);
        bool smartZoom = false; // Note: if true will prioritze selection
        SmartZoom(win, newZoom, &pt, smartZoom);
        return;
    }

    static LARGE_INTEGER lastWheelMsgTime{};
    static int accumDelta = 0;
    static float initialZoomVritual = 0;

    if (IsFirstWheelMsg(lastWheelMsgTime)) {
        initialZoomVritual = win->ctrl->GetZoomVirtual(true);
        accumDelta = 0;
    }

    // special case the value coming from pinch gensture on thinkpad touchpad
    // WHEEL_DELTA is 120, which is too fast, so we slow down zooming
    // 10 is heuristic
    if (delta == WHEEL_DELTA) {
        delta = 10;
    } else if (delta == -WHEEL_DELTA) {
        delta = -10;
    }

    accumDelta += delta;
    // calc zooming factor as centered around 1.f (1 is no change, > 1 is zoom in, < 1 is zoom out)
    // from delta values that are centered around 0
    bool negative = accumDelta < 0;

    factor = (float)std::abs(accumDelta) / 100.F;
    factor = 1.F + factor;
    if (negative) {
        factor = 1.F / factor;
    }
    newZoom = initialZoomVritual * factor;
    bool smartZoom = false; // Note: if true will prioritze selection
    SmartZoom(win, newZoom, &pt, smartZoom);

    // logf("delta: %d, accumDelta: %d, factor: %f, newZoom: %f\n", delta, accumDelta, factor, newZoom);
}

static LRESULT CanvasOnMouseWheel(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    // Scroll the ToC sidebar, if it's visible and the cursor is in it
    if (win->tocVisible && IsCursorOverWindow(win->tocTreeView->hwnd) && !gWheelMsgRedirect) {
        // Note: hwndTocTree's window procedure doesn't always handle
        //       WM_MOUSEWHEEL and when it's bubbling up, we'd return
        //       here recursively - prevent that
        gWheelMsgRedirect = true;
        LRESULT res = SendMessageW(win->tocTreeView->hwnd, msg, wp, lp);
        gWheelMsgRedirect = false;
        return res;
    }

    DisplayModel* dm = win->AsFixed();

    // Note: not all mouse drivers correctly report the Ctrl key's state
    // isCtrl is also set if this is pinch gestore from touchpad (on thinkpad x1 at least).
    bool isCtrl = (LOWORD(wp) & MK_CONTROL) || IsCtrlPressed();
    bool isAlt = (LOWORD(wp) & MK_ALT) || IsAltPressed();
    bool isRightButton = (LOWORD(wp) & MK_RBUTTON);
    bool isZooming = isCtrl || isRightButton;
    if (isZooming) {
        MoStopWheel(win);
        ZoomByMouseWheel(win, wp);
        return 0;
    }

    bool hScroll = (LOWORD(wp) & MK_SHIFT) || IsShiftPressed();
    bool vScroll = !hScroll;
    bool continuous = IsContinuous(win->ctrl->GetDisplayMode());

    // Alt speeds up scrolling but also triggers showing menu
    // this will suppress next menu trigger to avoid accidental triggering of menu
    if (isAlt) {
        gSupressNextAltMenuTrigger = true;
    }

    short delta = GET_WHEEL_DELTA_WPARAM(wp);
    // Handle page-by-page navigation for non-continuous modes and SinglePage mode
    bool isSinglePageMode =
        gGlobalPrefs->scrollbarInSinglePage && (win->ctrl->GetDisplayMode() == DisplayMode::SinglePage);

    // For SinglePage mode with content requiring scrolling, use continuous scrolling behavior
    if (isSinglePageMode && vScroll) {
        if (dm && dm->NeedVScroll()) {
            // Content is larger than viewport, use continuous scrolling
            // Fall through to the default scrolling behavior below
        } else {
            // Content fits in viewport, use page-by-page navigation
            int pageFlipDelta = WHEEL_DELTA; // One wheel click = one page
            win->wheelAccumDelta += delta;
            if (win->wheelAccumDelta >= pageFlipDelta) {
                win->ctrl->GoToPrevPage();
                win->wheelAccumDelta -= pageFlipDelta;
                return 0;
            }
            if (win->wheelAccumDelta <= -pageFlipDelta) {
                win->ctrl->GoToNextPage();
                win->wheelAccumDelta += pageFlipDelta;
                return 0;
            }
            return 0;
        }
    }

    // Continuous fit-content navigation keeps the existing page-flip threshold.
    if (vScroll && continuous && !isSinglePageMode) {
        int pageFlipDelta = WHEEL_DELTA * 3; // Three wheel clicks = one page (original behavior)

        float zoomVirt = win->ctrl->GetZoomVirtual();
        // in fit content we might show vert scrollbar but we want to flip the whole page on mouse wheel
        bool flipPage = zoomVirt == kZoomFitContent;
        if (dm && !dm->NeedVScroll()) {
            // if page/pages fully fit in window, flip the whole page
            // logf("  flipping page because !dm->NeedVScroll()\n");
            flipPage = true;
        }

        //  Note: pre 3.6 didn't care about horizontallScroll and kZoomFitPage was handled below
        if (flipPage) {
            win->wheelAccumDelta += delta;
            if (win->wheelAccumDelta >= pageFlipDelta) {
                win->ctrl->GoToPrevPage();
                win->wheelAccumDelta -= pageFlipDelta;
                return 0;
            }
            if (win->wheelAccumDelta <= -pageFlipDelta) {
                win->ctrl->GoToNextPage();
                win->wheelAccumDelta += pageFlipDelta;
                return 0;
            }
            return 0;
        }
    }

    if (gDeltaPerLine == 0) {
        return 0;
    }

    bool precise = delta % WHEEL_DELTA != 0;
    if (isSinglePageMode && vScroll && dm && dm->NeedVScroll()) {
        int distance = -MulDiv(dm->GetViewPort().dy, delta * 30, WHEEL_DELTA * 100);
        if (!distance) return 0;
        if ((distance < 0 && !dm->yOffset()) || (distance > 0 && dm->yOffset() >= MoScrollLimit(dm))) {
            MoStopWheel(win);
            dm->ScrollYBy(distance, true);
        } else {
            MoWheelBy(win, dm, distance, precise);
        }
        return 0;
    }

    if (gDeltaPerLine < 0 && dm) {
        // scroll by (fraction of a) page
        auto si = Mo::documentScrollInfo(win, hScroll ? SB_HORZ : SB_VERT);
        int scrollBy = -MulDiv(si.nPage, delta, WHEEL_DELTA);
        // on sensitive touchpads delta can be very small
        if (scrollBy == 0) return 0;
        if (hScroll) {
            dm->ScrollXBy(scrollBy);
        } else if (continuous) {
            MoWheelBy(win, dm, scrollBy, precise);
        } else {
            MoStopWheel(win);
            dm->ScrollYBy(scrollBy, true);
        }
        return 0;
    }

    // alt while scrolling will scroll by half a page per tick
    // usefull for browsing long files
    if (isAlt) {
        wp = (delta > 0) ? SB_HALF_PAGEUP : SB_HALF_PAGEDOWN;
        SendMessageW(win->hwndCanvas, WM_VSCROLL, wp, 0);
        return 0;
    }

    if (gGlobalPrefs->fastScrollOverScrollbar) {
        // scroll faster if the cursor is over the scroll bar
        if (IsCursorOverWindow(win->hwndCanvas)) {
            Point pt = HwndGetCursorPos(win->hwndCanvas);
            if (dm && dm->IsVScrollbarVisible() && pt.x >= dm->GetViewPort().dx) {
                wp = (delta > 0) ? SB_HALF_PAGEUP : SB_HALF_PAGEDOWN;
                SendMessageW(win->hwndCanvas, WM_VSCROLL, wp, 0);
                return 0;
            }
        }
    }

    // A detented wheel moves 120 DIP at the default three lines per notch.
    // Small deltas already carry device/surface velocity, so keep their gain.
    const int wheelLine = DpiScale(win->hwndCanvas, precise ? 16 : 40);
    if (vScroll && dm && continuous) {
        int pixels = win->wheelPixelRemainder - delta * wheelLine;
        win->wheelPixelRemainder = pixels % gDeltaPerLine;
        int distance = pixels / gDeltaPerLine;
        if (distance) {
            MoWheelBy(win, dm, distance, precise);
        }
        return 0;
    }

    win->wheelAccumDelta += delta;
    int lines = win->wheelAccumDelta / gDeltaPerLine;
    win->wheelAccumDelta %= gDeltaPerLine;
    if (!lines) return 0;
    if (hScroll) {
        for (int i = 0; i < abs(lines); ++i) {
            SendMessageW(win->hwndCanvas, WM_HSCROLL, lines > 0 ? SB_LINELEFT : SB_LINERIGHT, 0);
        }
    } else if (dm) {
        // Non-continuous mode flips only when already at the page boundary.
        if ((lines > 0 && dm->yOffset() == 0) || (lines < 0 && dm->yOffset() >= MoScrollLimit(dm))) {
            MoStopWheel(win);
            if (lines > 0) win->ctrl->GoToPrevPage(true);
            else win->ctrl->GoToNextPage();
        } else {
            int height = dm->GetZoomVirtual() == kZoomFitPage ? 1 : wheelLine;
            MoWheelBy(win, dm, -lines * height, precise);
        }
    }
    return 0;
}

static LRESULT CanvasOnMouseHWheel(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    // Scroll the ToC sidebar, if it's visible and the cursor is in it
    if (win->tocVisible && IsCursorOverWindow(win->tocTreeView->hwnd) && !gWheelMsgRedirect) {
        // Note: hwndTocTree's window procedure doesn't always handle
        //       WM_MOUSEHWHEEL and when it's bubbling up, we'd return
        //       here recursively - prevent that
        gWheelMsgRedirect = true;
        LRESULT res = SendMessageW(win->tocTreeView->hwnd, msg, wp, lp);
        gWheelMsgRedirect = false;
        return res;
    }

    if (gDeltaPerLine <= 0) return 0;
    short delta = GET_WHEEL_DELTA_WPARAM(wp);
    win->wheelAccumDelta += delta;

    while (win->wheelAccumDelta >= gDeltaPerLine) {
        SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_LINERIGHT, 0);
        win->wheelAccumDelta -= gDeltaPerLine;
    }
    while (win->wheelAccumDelta <= -gDeltaPerLine) {
        SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_LINELEFT, 0);
        win->wheelAccumDelta += gDeltaPerLine;
    }

    return TRUE;
}

static u32 LowerU64(ULONGLONG v) {
    u32 res = (u32)v;
    return res;
}

const char* GiFlagsToStr(DWORD flags) {
    switch (flags) {
        case 0:
            return "";
        case GF_BEGIN:
            return "GF_BEGIN";
        case GF_INERTIA:
            return "GF_INERTIA";
        case GF_END:
            return "GF_END";
        case GF_INERTIA | GF_END:
            return "GF_INERTIA  | GF_END";
    }
    return "unknown";
}

static LRESULT OnGesture(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !touch::SupportsGestures()) {
        return DefWindowProc(win->hwndFrame, msg, wp, lp);
    }

    HGESTUREINFO hgi = (HGESTUREINFO)lp;
    GESTUREINFO gi{};
    gi.cbSize = sizeof(GESTUREINFO);
    TouchState& touchState = win->touchState;

    BOOL ok = touch::GetGestureInfo(hgi, &gi);
    if (!ok) {
        touch::CloseGestureInfoHandle(hgi);
        return 0;
    }

    switch (gi.dwID) {
        case GID_ZOOM: {
            auto curr = (float)LowerU64(gi.ullArguments);
            bool isBegin = gi.dwFlags & GF_BEGIN;
            if (!isBegin) {
                auto prev = (float)touchState.zoomIntermediate;
                float factor = curr / prev;
                Point pt{gi.ptsLocation.x, gi.ptsLocation.y};
                HwndScreenToClient(win->hwndCanvas, pt);
                float newZoom = ScaleZoomBy(win, factor);
                SmartZoom(win, newZoom, &pt, false);
            }
            touchState.zoomIntermediate = curr;
            break;
        }

        case GID_PAN:
            // Flicking left or right changes the page,
            // panning moves the document in the scroll window
            if (gi.dwFlags == GF_BEGIN) {
                touchState.panStarted = true;
                touchState.panPos = gi.ptsLocation;
                touchState.panScrollOrigX = dm->GetViewPort().x;
                // logf("OnGesture: GID_PAN, GF_BEGIN, scrollX: %d\n", touchState.panScrollOrigX);
            } else if (touchState.panStarted) {
                int deltaX = touchState.panPos.x - gi.ptsLocation.x;
                int deltaY = touchState.panPos.y - gi.ptsLocation.y;
                touchState.panPos = gi.ptsLocation;

                // on left / right flick, go to next / prev page
                // unless we can pan/scroll the document
                bool isFlickX = (gi.dwFlags & GF_INERTIA) && (abs(deltaX) > abs(deltaY)) && (abs(deltaX) > 26);
                // logf("OnGesture: GID_PAN, flags: %d (%s), dx: %d, dy: %d, isFlick: %d\n", gi.dwFlags,
                // GiFlagsToStr(gi.dwFlags), deltaX, deltaY, (int)isFlickX);
                bool flipPage = false;
                if (!dm->NeedHScroll()) {
                    // if the page is fully visible
                    flipPage = true;
                    // logf("flipPage becaues !dm->NeedHScroll()");
                }
                if (deltaX > 0 && !dm->CanScrollRight()) {
                    flipPage = true;
                    // logf("flipPage becaues deltaX > 0 && !dm->CanScrollRight()");
                }
                if (deltaX < 0 && !dm->CanScrollLeft()) {
                    flipPage = true;
                    // logf("flipPage becaues deltaX < 0 && !dm->CanScrollLeft()");
                }

                if (isFlickX && flipPage) {
                    if (deltaX < 0) {
                        win->ctrl->GoToPrevPage();
                        // TODO: scroll to show the right-hand part
                        int x = dm->canvasSize.dx - dm->viewPort.dx;
                        // logf("x: %d\n");
                        dm->ScrollXTo(x);
                    } else if (deltaX > 0) {
                        win->ctrl->GoToNextPage();
                        dm->ScrollXTo(0);
                    }
                    // When we switch pages prevent further pan movement
                    // caused by the inertia
                    touchState.panStarted = false;
                } else {
                    // pan / scroll
                    bool canScrollRightBefore = dm->CanScrollRight();
                    bool canScrollLeftBefore = dm->CanScrollLeft();
                    win->MoveDocBy(deltaX, deltaY);

                    // if pan to the rigth edge, we want to "sticK" to it
                    // and only flip page on the next flick motion
                    bool stopPanning = false;
                    if (canScrollRightBefore != dm->CanScrollRight()) {
                        stopPanning = true;
                        // logf("stopPanning because canScrollRightBefore != dm->CanScrollRight()\n");
                    }
                    if (canScrollLeftBefore != dm->CanScrollLeft()) {
                        stopPanning = true;
                        // logf("stopPanning because canScrollLeftBefore != dm->CanScrollLeft()\n");
                    }
                    if (stopPanning) {
                        touchState.panStarted = false;
                    }
                }
            }
            break;

        case GID_ROTATE:
            // Rotate the PDF 90 degrees in one direction
            if (gi.dwFlags == GF_END && dm) {
                // This is in radians
                double rads = GID_ROTATE_ANGLE_FROM_ARGUMENT(LowerU64(gi.ullArguments));
                // The angle from the rotate is the opposite of the MoPDF rotate, thus the negative
                double degrees = -rads * 180 / M_PI;

                // Playing with the app, I found that I often didn't go quit a full 90 or 180
                // degrees. Allowing rotate without a full finger rotate seemed more natural.
                if (degrees < -120 || degrees > 120) {
                    dm->RotateBy(180);
                } else if (degrees < -45) {
                    dm->RotateBy(-90);
                } else if (degrees > 45) {
                    dm->RotateBy(90);
                }
            }
            break;

        case GID_TWOFINGERTAP:
            // Two-finger tap toggles fullscreen mode
            ToggleFullScreen(win);
            break;

        case GID_PRESSANDTAP:
            // Toggle between Fit Page, Fit Width and Fit Content (same as 'z')
            if (gi.dwFlags == GF_BEGIN) {
                win->ToggleZoom();
            }
            break;

        default:
            // A gesture was not recognized
            break;
    }

    touch::CloseGestureInfoHandle(hgi);
    return 0;
}

static LRESULT WndProcCanvasFixedPageUI(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // DbgLogMsg("canvas:", hwnd, msg, wp, lp);

    if (!IsMainWindowValid(win)) {
        bool hwndValid = IsWindow(hwnd);
        logf("WndProcCanvasFixedPageUI: MainWindow win: 0x%p is no longer valid, msg: %d, hwnd valid: %d\n", win,
             (int)msg, (int)hwndValid);
        ReportIfFast(true);
        return 0;
    }

    if ((msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE) &&
        (win->annotationBeingDragged || (win->mouseAction == MouseAction::Dragging && Mo::handToolActive(win)))) {
        StopDraggingAnnotation(win, 0, 0, true);
        win->mouseAction = MouseAction::None;
        win->dragStartPending = false;
    }
    if (win->annotationBeingDragged && (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL)) return 0;
    if (Mo::penInput(win, msg, wp, lp)) return 1;
    int x = GET_X_LPARAM(lp);
    int y = GET_Y_LPARAM(lp);
    switch (msg) {
        case WM_PAINT:
            OnPaintDocument(win);
            return 0;

        case WM_MOUSEMOVE:
            OnMouseMove(win, x, y, wp);
            return 0;

        case WM_LBUTTONDOWN:
            OnMouseLeftButtonDown(win, x, y, wp);
            return 0;

        case WM_LBUTTONUP:
            OnMouseLeftButtonUp(win, x, y, wp);
            return 0;

        case WM_LBUTTONDBLCLK:
            OnMouseLeftButtonDblClk(win, x, y, wp);
            return 0;

        case WM_MBUTTONDOWN:
            SetTimer(hwnd, SMOOTHSCROLL_TIMER_ID, SMOOTHSCROLL_DELAY_IN_MS, nullptr);
            // TODO: Create window that shows location of initial click for reference
            OnMouseMiddleButtonDown(win, x, y, wp);
            return 0;

        case WM_MBUTTONUP:
            OnMouseMiddleButtonUp(win, x, y, wp);
            return 0;

        case WM_RBUTTONDOWN:
            OnMouseRightButtonDown(win, x, y);
            return 0;

        case WM_RBUTTONUP:
            OnMouseRightButtonUp(win, x, y, wp);
            return 0;

        case WM_RBUTTONDBLCLK:
            OnMouseRightButtonDblClick(win, x, y, wp);
            return 0;

        case WM_VSCROLL:
            OnVScroll(win, wp);
            return 0;

        case WM_HSCROLL:
            OnHScroll(win, wp);
            return 0;

        case WM_MOUSEWHEEL:
            return CanvasOnMouseWheel(win, msg, wp, lp);

        case WM_MOUSEHWHEEL:
            return CanvasOnMouseHWheel(win, msg, wp, lp);

        case WM_SETCURSOR:
            if (OnSetCursor(win, hwnd)) {
                return TRUE;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_CONTEXTMENU:
            if (x == -1 || y == -1) {
                // if invoked with a keyboard (shift-F10) use current mouse position
                Point pt = HwndGetCursorPos(hwnd);
                x = pt.x;
                y = pt.y;
            }
            // super defensive
            if (x < 0) {
                x = 0;
            }
            if (y < 0) {
                y = 0;
            }
            OnWindowContextMenu(win, x, y);
            return 0;

        case WM_GESTURE:
            return OnGesture(win, msg, wp, lp);

    }
    return DefWindowProc(hwnd, msg, wp, lp);
}

///// methods needed for ChmUI canvases (should be subclassed by HtmlHwnd) /////

static LRESULT WndProcCanvasChmUI(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SETCURSOR:
            // TODO: make (re)loading a document always clear the infotip
            win->DeleteToolTip();
            return DefWindowProc(hwnd, msg, wp, lp);

        default:
            return DefWindowProc(hwnd, msg, wp, lp);
    }
}

///// methods needed for FixedPageUI canvases with loading error /////

static void OnPaintError(MainWindow* win) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(win->hwndCanvas, &ps);

    HFONT fontRightTxt = CreateSimpleFont(hdc, "HarmonyOS Sans SC Medium", 14);
    HGDIOBJ hPrevFont = SelectObject(hdc, fontRightTxt);
    auto bgCol = ThemeMainWindowBackgroundColor();
    AutoDeleteBrush bgBrush = CreateSolidBrush(bgCol);
    FillRect(hdc, &ps.rcPaint, bgBrush);
    // TODO: should this be "Error opening %s"?
    auto tab = win->CurrentTab();
    const char* filePath = tab->filePath;
    if (filePath) {
        TempStr msg = str::FormatTemp(_TRA("Loading %s ..."), filePath);
        DrawCenteredText(hdc, ClientRect(win->hwndCanvas), msg, IsUIRtl());
    }
    SelectObject(hdc, hPrevFont);

    EndPaint(win->hwndCanvas, &ps);
}

static LRESULT WndProcCanvasLoadError(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT:
            OnPaintError(win);
            return 0;

        case WM_SETCURSOR:
            // TODO: make (re)loading a document always clear the infotip
            win->DeleteToolTip();
            return DefWindowProc(hwnd, msg, wp, lp);

        default:
            return DefWindowProc(hwnd, msg, wp, lp);
    }
}

///// methods needed for all types of canvas /////

struct RepaintTaskData {
    MainWindow* win = nullptr;
    int delayInMs = 0;
};

static void RepaintTask(RepaintTaskData* d) {
    AutoDelete delData(d);

    auto win = d->win;
    if (!IsMainWindowValid(win)) {
        return;
    }
    if (!d->delayInMs) {
        WndProcCanvas(win->hwndCanvas, WM_TIMER, REPAINT_TIMER_ID, 0);
    } else if (!win->delayedRepaintTimer) {
        win->delayedRepaintTimer = SetTimer(win->hwndCanvas, REPAINT_TIMER_ID, (uint)d->delayInMs, nullptr);
    }
}

void ScheduleRepaint(MainWindow* win, int delayInMs) {
    // logf("ScheduleRepaint RenderCache:\n");
    auto data = new RepaintTaskData;
    data->win = win;
    data->delayInMs = delayInMs;
    auto fn = MkFunc0<RepaintTaskData>(RepaintTask, data);
    // even though RepaintAsync is mostly called from the UI thread,
    // we depend on the repaint message to happen asynchronously
    uitask::Post(fn, nullptr);
}

static void OnTimer(MainWindow* win, HWND hwnd, WPARAM timerId) {
    Point pt;

    if (!win || !IsMainWindowValid(win) || win->isBeingClosed) {
        return;
    }

    switch (timerId) {
        case REPAINT_TIMER_ID:
            win->delayedRepaintTimer = 0;
            KillTimer(hwnd, REPAINT_TIMER_ID);
            win->RedrawAllIncludingNonClient();
            break;

        case SMOOTHSCROLL_TIMER_ID:
            if (MouseAction::Scrolling == win->mouseAction) {
                win->MoveDocBy(win->xScrollSpeed, win->yScrollSpeed);
            } else if (MouseAction::Selecting == win->mouseAction || MouseAction::SelectingText == win->mouseAction) {
                pt = HwndGetCursorPos(win->hwndCanvas);
                if (NeedsSelectionEdgeAutoscroll(win, pt.x, pt.y)) {
                    OnMouseMove(win, pt.x, pt.y, MK_CONTROL);
                }
            } else {
                KillTimer(hwnd, SMOOTHSCROLL_TIMER_ID);
                win->yScrollSpeed = 0;
                win->xScrollSpeed = 0;
            }
            break;

        case kHideCursorTimerID:
            // logf("got kHideCursorTimerID\n");
            KillTimer(hwnd, kHideCursorTimerID);
            if (win->InPresentation()) {
                // logf("hiding cursor because win->presentations\n");
                SetCursor((HCURSOR) nullptr);
            }
            break;

        case HIDE_FWDSRCHMARK_TIMER_ID:
            win->fwdSearchMark.hideStep++;
            if (1 == win->fwdSearchMark.hideStep) {
                SetTimer(hwnd, HIDE_FWDSRCHMARK_TIMER_ID, HIDE_FWDSRCHMARK_DECAYINTERVAL_IN_MS, nullptr);
            } else if (win->fwdSearchMark.hideStep >= HIDE_FWDSRCHMARK_STEPS) {
                KillTimer(hwnd, HIDE_FWDSRCHMARK_TIMER_ID);
                win->fwdSearchMark.show = false;
                ScheduleRepaint(win, 0);
            } else {
                ScheduleRepaint(win, 0);
            }
            break;

        case AUTO_RELOAD_TIMER_ID: {
            KillTimer(hwnd, AUTO_RELOAD_TIMER_ID);
            auto tab = win->CurrentTab();
            if (tab && tab->reloadOnFocus) ReloadDocument(win, true);
            break;
        }

        case kSmoothScrollTimerID:
            MoWheelFrame(win);
            break;
    }
}

static void GetDropFilesResolved(HDROP hDrop, bool dragFinish, StrVec& files) {
    int nFiles = DragQueryFile(hDrop, DRAGQUERY_NUMFILES, nullptr, 0);
    std::wstring pathW;
    char* path = nullptr;
    for (int i = 0; i < nFiles; i++) {
        UINT length = DragQueryFileW(hDrop, i, nullptr, 0);
        pathW.resize(length + 1);
        if (!length || !DragQueryFileW(hDrop, i, pathW.data(), length + 1)) continue;
        path = ToUtf8Temp(pathW.c_str());
        if (str::EndsWithI(path, ".lnk")) {
            char* resolved = ResolveLnkTemp(path);
            if (resolved) {
                path = resolved;
            }
        }
        files.Append(path);
    }
    if (dragFinish) {
        DragFinish(hDrop);
    }
}

static void OnDropFiles(MainWindow* win, HDROP hDrop, bool dragFinish) {
    StrVec files;
    bool isShift = IsShiftPressed();

    GetDropFilesResolved(hDrop, dragFinish, files);
    if (win && win->IsCurrentTabShelf()) {
        BookShelfDrop(win, files);
        return;
    }
    for (char* path : files) {
        // The first dropped document may override the current window
        LoadArgs args(path, win);
        if (isShift && !win) {
            win = CreateAndShowMainWindow(nullptr);
            args.win = win;
        }
        StartLoadDocument(&args);
    }
}

LRESULT CALLBACK WndProcCanvas(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // messages that don't require win

    MainWindow* win = FindMainWindowByHwnd(hwnd);
    switch (msg) {
        case WM_DROPFILES:
            ReportIf(lp != 0 && lp != 1);
            OnDropFiles(win, (HDROP)wp, !lp);
            return 0;

            // https://docs.microsoft.com/en-us/windows/win32/winmsg/wm-erasebkgnd
        case WM_ERASEBKGND:
            // return non-zero to indicate we erased
            // helps to avoid flicker
            return 1;
    }

    if (!win) {
        return DefWindowProc(hwnd, msg, wp, lp);
    }

    // Never leave a home visual above a document or a resized backing bitmap.
    if (win->homeSlide && ((msg == WM_SIZE && ClientRect(hwnd) != win->canvasRc) ||
                           (msg == WM_PAINT && !win->IsCurrentTabAbout()))) {
        win->homeSlide.reset();
        if (msg == WM_SIZE) InvalidateRect(hwnd, nullptr, FALSE);
    }
    // messages that require win
    switch (msg) {
        case WM_TIMER:
            if (wp == Mo::selectionPulse) {
                Mo::tickSelectionTools(win);
                return 0;
            }
            if(wp==0x4d51){
                if(win->IsCurrentTabAbout()&&IsWindowVisible(hwnd)&&!IsIconic(win->hwndFrame))Mo::presentHome(win);
                else{win->homeSlide.reset();Mo::stop(hwnd,wp);}
                return 0;
            }
            if (wp==0x4d50) {
                if(win->IsCurrentTabAbout()&&IsWindowVisible(hwnd)&&!IsIconic(win->hwndFrame)){
                    if(!Mo::tickFan(win))InvalidateRect(hwnd,nullptr,FALSE);
                }
                else{Mo::stop(hwnd,wp);RemovePropW(hwnd,L"Mo.HomeTick");}
                return 0;
            }
            OnTimer(win, hwnd, wp);
            return 0;

        case WM_SIZE:
            if (!IsIconic(win->hwndFrame)) {
                win->UpdateCanvasSize();
            }
            return 0;

        case WM_GETOBJECT:
            // TODO: should we check for UiaRootObjectId, as in
            // http://msdn.microsoft.com/en-us/library/windows/desktop/ff625912.aspx ???
            // On the other hand
            // http://code.msdn.microsoft.com/windowsdesktop/UI-Automation-Clean-94993ac6/sourcecode?fileId=42883&pathId=2071281652
            // says that UiaReturnRawElementProvider() should be called regardless of lParam
            // Don't expose UIA automation in plugin mode yet. UIA is still too experimental
            if (gPluginMode) {
                return DefWindowProc(hwnd, msg, wp, lp);
            }
            // disable UIAutomation in release builds until concurrency issues and
            // memory leaks have been figured out and fixed
            if (!gIsDebugBuild) {
                return DefWindowProc(hwnd, msg, wp, lp);
            }
            if (!win->CreateUIAProvider()) {
                return DefWindowProc(hwnd, msg, wp, lp);
            }
            // TODO: should win->uiaProvider->Release() as in
            // http://msdn.microsoft.com/en-us/library/windows/desktop/gg712214.aspx
            // and http://www.code-magazine.com/articleprint.aspx?quickid=0810112&printmode=true ?
            // Maybe instead of having a single provider per win, we should always create a new one
            // like in this sample:
            // http://code.msdn.microsoft.com/windowsdesktop/UI-Automation-Clean-94993ac6/sourcecode?fileId=42883&pathId=2071281652
            // currently win->uiaProvider refCount is really out of wack in MainWindow::~MainWindow
            // from logging it seems that UiaReturnRawElementProvider() increases refCount by 1
            // and since WM_GETOBJECT is called many times, it accumulates
            return UiaReturnRawElementProvider(hwnd, wp, lp, win->uiaProvider);

        default:
            // TODO: achieve this split through subclassing or different window classes
            if (win->AsFixed()) {
                return WndProcCanvasFixedPageUI(win, hwnd, msg, wp, lp);
            }

            if (win->AsChm()) {
                return WndProcCanvasChmUI(win, hwnd, msg, wp, lp);
            }

            if (win->IsCurrentTabAbout()) {
                return WndProcCanvasAbout(win, hwnd, msg, wp, lp);
            }

            return WndProcCanvasLoadError(win, hwnd, msg, wp, lp);
    }
}
