/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "utils/BaseUtil.h"
#include "MoSurface.h"
#include <algorithm>
#include "utils/ScopedWin.h"
#include "utils/BitManip.h"
#include "utils/WinUtil.h"
#include "utils/Dpi.h"
#include "utils/WinDynCalls.h"

#include "wingui/UIModels.h"

#include "wingui/Layout.h"
#include "wingui/WinGui.h"

#include "Theme.h"

#include "utils/Log.h"

// Forward declaration - defined in MainWindow.cpp
struct MainWindow;
MainWindow* FindMainWindowByHwnd(HWND hwnd);

//--- Tabs

Kind kindTabs = "tabs";
namespace Mo {
bool tabInk(Gdiplus::Graphics&, const wchar_t*, Gdiplus::RectF, int, Gdiplus::Color, int);
}

using Gdiplus::Bitmap;
using Gdiplus::Color;
using Gdiplus::Font;
using Gdiplus::Graphics;
using Gdiplus::GraphicsPath;
using Gdiplus::Ok;
using Gdiplus::Pen;
using Gdiplus::SolidBrush;
using Gdiplus::StringAlignmentCenter;
using Gdiplus::StringFormat;
using Gdiplus::TextRenderingHintClearTypeGridFit;
using Gdiplus::UnitPixel;

static void HwndTabsSetItemSize(HWND hwnd, Size sz) {
    TabCtrl_SetItemSize(hwnd, sz.dx, sz.dy);
}

TabInfo::~TabInfo() {
    str::Free(text);
    str::Free(tooltip);
}

void TabsCtrl::ScheduleRepaint() {
    HwndScheduleRepaint(hwnd);
}

// Calculates tab's elements, based on its width and height.
void TabsCtrl::LayoutTabs() {
    Rect rect = ClientRect(hwnd);
    int dy = rect.dy;
    int nTabs = TabCount();
    if (nTabs == 0) {
        // logfa("TabsCtrl::Layout size: (%d, %d), no tabs\n", rect.dx, rect.dy);
        HwndScheduleRepaint(hwnd);
        return;
    }
    auto maxDx = (rect.dx - 5) / nTabs;
    int dx = std::max(1, std::min(DpiScale(hwnd,tabDefaultDx), maxDx));
    bool resized = tabSize.dx != dx || tabSize.dy != dy;
    tabSize = {dx, dy};
    // logfa("TabsCtrl::Layout size: (%d, %d), tab size: (%d, %d)\n", rect.dx, rect.dy, tabSize.dx, tabSize.dy);

    int closeDy = DpiScale(hwnd, 8);
    int closeDx = closeDy;
    int closeY = (dy - closeDy) / 2;
    // logfa("  closeDx: %d, closeDy: %d\n", closeDx, closeDy);

    bool isRtl = HwndIsRtl(hwnd);

    int x = isRtl ? rect.dx : 0;
    int xEnd;
    TooltipInfo* tools = AllocArrayTemp<TooltipInfo>(nTabs);
    for (int i = 0; i < nTabs; i++) {
        TabInfo* ti = GetTab(i);
        if (isRtl) {
            xEnd = x - dx;
            ti->r = {xEnd, 0, dx, dy};
            ti->rClose = {xEnd + DpiScale(hwnd,12), closeY, closeDx, closeDy};
        } else {
            xEnd = x + dx;
            ti->r = {x, 0, dx, dy};
            ti->rClose = {xEnd - closeDx - DpiScale(hwnd,12), closeY, closeDx, closeDy};
        }
        if (resized || !ti->left.stamp) ti->left.aim((float)ti->r.x, true);
        if (withToolTips) {
            tools[i].s = ti->tooltip;
            tools[i].id = i;
            tools[i].r = ti->r;
        }
        x = xEnd;
    }
    if (withToolTips) {
        HWND ttHwnd = GetToolTipsHwnd();
        TooltipRemoveAll(ttHwnd);
        TooltipAddTools(ttHwnd, hwnd, tools, nTabs);
    }

    HwndTabsSetItemSize(hwnd, tabSize);
}

// Finds the index of the tab, which contains the given point.
TabsCtrl::MouseState TabsCtrl::TabStateFromMousePosition(const Point& p) {
    TabsCtrl::MouseState res;
    // WS_EX_LAYOUTRTL mirrors client coordinates in mouse messages,
    // but GDI+ (used for painting) doesn't respect DC mirroring.
    // Un-mirror so mouse coords match our manually laid out tab rects.
    Point pt = p;
    if (HwndIsRtl(hwnd)) {
        Rect rc = ClientRect(hwnd);
        pt.x = rc.dx - 1 - pt.x;
    }
    if (pt.x < 0 || pt.y < 0) {
        return res;
    }
    int nTabs = (int)tabs.Size();
    for (int i = 0; i < nTabs; i++) {
        TabInfo* ti = tabs[i];
        Rect r = ti->r;
        // logfa("testing i=%d rect: %d %d %d %d pt: %d %d\n", i, ti->r.x, ti->r.y, ti->r.dx, ti->r.dy, pt.x, pt.y);
        if (!r.Contains(pt)) {
            continue;
        }
        res.tabIdx = i;
        res.overClose = ti->rClose.Contains(pt);
        res.tabInfo = ti;
        Rect rightHalf = r;
        int halfDx = r.dx / 2;
        rightHalf.x = r.x + halfDx;
        rightHalf.dx = halfDx;
        res.inRightHalf = rightHalf.Contains(pt);
        return res;
    }

    return res;
}

Gdiplus::Color GdipCol(COLORREF c) {
    return GdiRgbFromCOLORREF(c);
}

bool TabsCtrl::IsValidIdx(int idx) {
    return idx >= 0 && idx < TabCount();
}

// Critically damped translation in physical pixels. Keep the position on
// interruption and brake the previous direction before heading back.
void TabsCtrl::ActiveTab::follow(float target, double now, bool instant) {
    float dt = (float)std::clamp(now - last, 0., 32.);
    if (instant || !last) {
        x = target;
        speed = 0;
    } else {
        constexpr float rate = .034f;
        float gap = target - x;
        float cap = fabsf(gap) * rate;
        if (gap * speed < 0) speed = 0;
        speed = std::clamp(speed, -cap, cap);
        float c = speed - gap * rate, decay = expf(-rate * dt);
        x = target - (gap - c * dt) * decay;
        speed = (speed - rate * c * dt) * decay;
        if (fabsf(target - x) < .3f && fabsf(speed) < .015f) {
            x = target;
            speed = 0;
        }
    }
    last = now;
    moving = x != target;
}

void TabsCtrl::Paint(HDC hdc, const RECT& rc) {
    const auto& scheme = Mo::colors();
    const int n = std::min(TabCount(), (int)tabs.Size());
    const int selected = IsValidIdx(tabForceShowSelected) ? tabForceShowSelected : GetSelected();
    const bool hasSelection = selected >= 0 && selected < n;
    const bool dragging = draggingTab && hasSelection && pressTab == selected;
    const bool rtl = HwndIsRtl(hwnd);
    const float dpi = DpiScale(hwnd, 96) / 96.f;
    const int em = DpiScale(hwnd, 13);
    const double now = Mo::frameTime();
    const bool first = moIndex < 0;
    const bool changed = hasSelection && selected != moIndex;
    const auto hit = dragging ? MouseState{} : TabStateFromMousePosition(lastMousePos);

    // DWM composites the extended caption using per-pixel alpha. Clearing an
    // HDC can leave alpha at zero, so the desktop brightens antialiased edges
    // a second time. Compose the whole strip on an opaque PARGB surface.
    Graphics gfx(stripBuffer);
    gfx.SetPageUnit(UnitPixel);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    gfx.Clear(GdipCol(ThemeControlBackgroundColor()));
    if (!n || tabSize.dx < 1 || tabSize.dy < 1) {
        selection = {};
        hoverTrack = {};
        moIndex = moHover = -1;
        if (motionActive) Mo::stop(hwnd, 0x4d54);
        motionActive = false;
        return;
    }
    auto color = [](unsigned rgb, int alpha = 255) {
        return Color((BYTE)alpha, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb);
    };
    SolidBrush br(color(scheme.fg));
    bool running = false;
    // Reordering is only a visual preview until mouse-up. The tab model and
    // its hit rectangles stay stable even while neighbouring tabs make space.
    for (int i = 0; i < n; ++i) {
        auto ti = tabs[i];
        int slot = i;
        if (dragging) {
            if (i > selected && i <= dropSlot) --slot;
            if (i < selected && i >= dropSlot) ++slot;
        }
        auto& left = ti->left;
        float target = (float)tabs[slot]->r.x;
        if (dragging && i == selected) left.aim((float)dragX, true);
        else if (!left.stamp || left.target != target) left.aim(target, !left.stamp || !Mo::motion());
        left.advance(now);
        ti->activeTint.move(i == selected ? 1.f : 0.f, first);
        ti->closeTint.move(i == hit.tabIdx && hit.overClose && ti->canClose ? 1.f : 0.f);
        running |= left.moving || ti->activeTint.running() || ti->closeTint.running();
    }

    // A single moving selection surface. Only its silhouette stretches;
    // glyphs and close buttons remain pixel-aligned at their full opacity.
    auto pill = [&](float x, float stretch, Color fill) {
        // Align resting edges to whole pixels, preserving fractional motion.
        float inset = roundf(3.f * dpi);
        float y = inset + stretch * .055f;
        float l = std::max(inset, x + inset - stretch);
        float r = std::min((float)(rc.right - rc.left) - inset, x + tabSize.dx - inset + stretch);
        float b = tabSize.dy - y;
        float d = std::min({18.f * dpi, b - y, r - l});
        if (d <= 0) return;
        GraphicsPath path;
        path.AddArc(l, y, d, d, 180.f, 90.f);
        path.AddArc(r-d, y, d, d, 270.f, 90.f);
        path.AddArc(r-d, b-d, d, d, 0.f, 90.f);
        path.AddArc(l, b-d, d, d, 90.f, 90.f);
        path.CloseFigure();
        br.SetColor(fill);
        gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        gfx.FillPath(&br, &path);
        gfx.SetPixelOffsetMode(Gdiplus::PixelOffsetModeDefault);
    };
    int hot = hit.tabIdx == selected ? -1 : hit.tabIdx;
    if (hot >= 0 && hot < n) {
        float x = (float)tabs[hot]->r.x;
        if (hot != moHover || hoverTrack.position.target != x)
            hoverTrack.show(x, moHover == hot);
    } else if (moHover >= 0) {
        hoverTrack.hide(dragging);
    }
    moHover = hot;
    hoverTrack.position.advance(now);
    float amount = hoverTrack.opacity.val();
    if (amount > 0 && !dragging)
        pill(hoverTrack.position.value, 0, color(scheme.accent, (int)(amount * 24)));
    running |= hoverTrack.running();

    if (hasSelection) {
        auto& left = tabs[selected]->left;
        bool followTab = dragging || left.moving || (!changed && !selection.moving);
        if (changed && !selection.moving) selection.last = now;
        selection.follow(left.value, now, first || followTab || (changed && !Mo::motion()));
        moIndex = selected;
        running |= selection.moving;
    } else {
        selection = {};
        moIndex = -1;
    }
    auto selectedSurface = [&] {
        float stretch = std::min({fabsf(selection.speed) * 6.f, tabSize.dx * .075f, 16.f * dpi});
        pill(selection.x, stretch, color(scheme.active));
    };
    if (hasSelection && !dragging) selectedSurface();

    StringFormat sf(StringFormat::GenericDefault());
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    if (rtl) sf.SetAlignment(Gdiplus::StringAlignmentFar);

    auto label = [&](int i) {
        auto ti = tabs[i];
        int dx = (int)roundf(ti->left.value) - ti->r.x;
        Rect r = ti->rClose;
        r.x += dx;
        if (ti->canClose && tabSize.dx > DpiScale(hwnd, 24)) {
            float t = ti->closeTint.val();
            unsigned rose = (Mo::schemeIndex() & 1) ? 0xffaca8 : 0xb63b46;
            if (t > 0) {
                float pad = dpi * (2 + 4*t);
                br.SetColor(color(rose, (int)(40*t)));
                gfx.FillEllipse(&br, r.x-pad, r.y-pad, r.dx+2*pad, r.dy+2*pad);
            }
            Pen cross(color(Mo::blend(scheme.low, rose, (int)(255*t))), 1.15f * dpi);
            cross.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
            gfx.DrawLine(&cross, r.x, r.y, r.x+r.dx, r.y+r.dy);
            gfx.DrawLine(&cross, r.x+r.dx, r.y, r.x, r.y+r.dy);
        }
        Color ink = color(Mo::blend(scheme.fg, scheme.accent, (int)roundf(ti->activeTint.val()*255)));
        br.SetColor(ink);
        auto text = ToGdipRectF(ti->r);
        text.X += dx + (rtl ? DpiScale(hwnd, 18) + r.dx : DpiScale(hwnd, 14));
        text.Width -= DpiScale(hwnd, 32) + r.dx;
        if (text.Width <= 0) return;
        if (!rtl && text.Width > DpiScale(hwnd, 74)) {
            wchar_t mark[] = {(wchar_t)(ti->isPinned ? 0xe80f : 0xe8a5), 0};
            Gdiplus::RectF icon(text.X-3, text.Y, em+6.f, text.Height);
            if (!Mo::tabInk(gfx, mark, icon, em, ink, 6)) {
                Font fallback(L"Segoe MDL2 Assets", (float)em, Gdiplus::FontStyleRegular, UnitPixel);
                gfx.DrawString(mark, -1, &fallback, text, &sf, &br);
            }
            text.X += DpiScale(hwnd, 21);
            text.Width -= DpiScale(hwnd, 21);
        }
        TempWStr title = ToWStrTemp(ti->text);
        if (rtl || !Mo::tabInk(gfx, title, text, em, ink, 0)) {
            Font fallback(hdc, GetFont());
            gfx.DrawString(title, -1, &fallback, text, &sf, &br);
        }
    };
    for (int i = 0; i < n; ++i) {
        if (!dragging || i != selected) label(i);
    }
    if (dragging) {
        selectedSurface();
        label(selected);
    }
    if (running != motionActive) {
        if (running) motionActive = Mo::animate(hwnd, 0x4d54);
        else { Mo::stop(hwnd, 0x4d54); motionActive = false; }
    }
}

TabsCtrl::TabsCtrl() {
    kind = kindTabs;
}

// must be called after LayoutTabs()
static void TabsCtrlUpdateAfterChangingTabsCount(TabsCtrl* tabs) {
    HWND hwnd = tabs->hwnd;
    tabs->EndTabPress();
    tabs->tabBeingClosed = -1;
    Point mousePos = HwndGetCursorPos(hwnd);
    auto tabState = tabs->TabStateFromMousePosition(mousePos);
    bool canClose = tabState.tabInfo && tabState.tabInfo->canClose;
    bool overClose = tabState.overClose && canClose;
    int tabUnderMouse = tabState.tabIdx;
    tabs->tabHighlighted = tabUnderMouse;
    tabs->tabHighlightedClose = overClose ? tabUnderMouse : -1;
    tabs->lastMousePos = mousePos;
    InvalidateRect(hwnd, nullptr, FALSE);
}

TabsCtrl::~TabsCtrl() {
    delete stripBuffer;
}

static void TriggerSelectionChanged(TabsCtrl* tabs) {
    if (!tabs->onSelectionChanged.IsValid()) {
        return;
    }
    TabsCtrl::SelectionChangedEvent ev;
    ev.tabs = tabs;
    tabs->onSelectionChanged.Call(&ev);
}

static bool TriggerSelectionChanging(TabsCtrl* tabs) {
    if (!tabs->onSelectionChanging.IsValid()) {
        // allow changing
        return false;
    }

    TabsCtrl::SelectionChangingEvent ev;
    tabs->onSelectionChanging.Call(&ev);
    return (LRESULT)ev.preventChanging;
}

static void TriggerTabMigration(TabsCtrl* tabs, int tabIdx, Point p) {
    if (!tabs->onTabMigration.IsValid()) {
        return;
    }
    TabsCtrl::MigrationEvent ev;
    ev.tabs = tabs;
    ev.tabIdx = tabIdx;
    ev.releasePoint = p;
    tabs->onTabMigration.Call(&ev);
}

static void TriggerTabClosed(TabsCtrl* tabs, int tabIdx) {
    if ((tabIdx < 0) || !tabs->onTabClosed.IsValid()) {
        return;
    }
    TabsCtrl::ClosedEvent ev;
    ev.tabs = tabs;
    ev.tabIdx = tabIdx;
    tabs->onTabClosed.Call(&ev);
}

static void TriggerTabDragged(TabsCtrl* tabs, int tab1, int tab2) {
    if (!tabs->onTabDragged.IsValid()) {
        return;
    }
    TabsCtrl::DraggedEvent ev;
    ev.tabs = tabs;
    ev.tab1 = tab1;
    ev.tab2 = tab2;
    tabs->onTabDragged.Call(&ev);
}

static void UpdateAfterDrag(TabsCtrl* tabsCtrl, int tabIdxFrom, int tabIdxTo) {
    int nTabs = tabsCtrl->TabCount();
    bool badState =
        (tabIdxFrom == tabIdxTo) || (tabIdxFrom < 0) || (tabIdxTo < 0) || (tabIdxFrom >= nTabs) || (tabIdxTo > nTabs);
    if (badState) {
        logfa("tabIdxFrom: %d, tabIdxTo: %d, nTabs: %d\n", tabIdxFrom, tabIdxTo, nTabs);
        ReportDebugIf(true);
        return;
    }

    auto&& tabs = tabsCtrl->tabs;
    TabInfo* moved = tabs.At(tabIdxFrom);
    tabs.RemoveAt(tabIdxFrom);
    if (tabIdxFrom < tabIdxTo) {
        // we moved from left to right e.g. from 1 to 3
        // after removing 1 we insert not at 3 but 2
        tabIdxTo -= 1;
    }
    tabs.InsertAt(tabIdxTo, moved);
    tabsCtrl->LayoutTabs();
    tabsCtrl->SetSelected(tabIdxTo);
    TabsCtrlUpdateAfterChangingTabsCount(tabsCtrl);
}

LRESULT TabsCtrl::OnNotifyReflect(WPARAM wp, LPARAM lp) {
    NMHDR* hdr = (NMHDR*)lp;
    switch (hdr->code) {
        case TCN_SELCHANGING:
            return (LRESULT)TriggerSelectionChanging(this);

        case TCN_SELCHANGE:
            TriggerSelectionChanged(this);
            break;

        case TTN_GETDISPINFOA:
        case TTN_GETDISPINFOW:
            break;
    }
    return 0;
}

extern bool AppIsValidHWND(HWND);

void TabsCtrl::EndTabPress() {
    bool wasDragging = draggingTab;
    draggingTab = false;
    pressTab = dropSlot = -1;
    if (GetCapture() == hwnd) ReleaseCapture();
    if (wasDragging) InvalidateRect(hwnd, nullptr, FALSE);
}

void TabsCtrl::MoveTabPress(Point pt) {
    if (!IsValidIdx(pressTab) || GetSelected() != pressTab || tabSize.dx < 1) {
        EndTabPress();
        return;
    }
    int dx = pt.x - pressPoint.x;
    int dy = pt.y - pressPoint.y;
    if (!draggingTab) {
        // A caption relayout can synthesize WM_MOUSEMOVE during a click.
        // Respect both the system drag threshold and a small DPI-scaled slop.
        int tolerance = DpiScale(hwnd, 5);
        if (abs(dx) < std::max(tolerance, GetSystemMetrics(SM_CXDRAG)) &&
            abs(dy) < std::max(tolerance, GetSystemMetrics(SM_CYDRAG))) return;
        draggingTab = true;
    }
    int first = pressTab, last = pressTab;
    while (first > 0 && !tabs[first-1]->isPinned) --first;
    while (last+1 < TabCount() && !tabs[last+1]->isPinned) ++last;
    int a = tabs[first]->r.x, b = tabs[last]->r.x;
    dragX = std::clamp(tabs[pressTab]->r.x + (HwndIsRtl(hwnd) ? -dx : dx), std::min(a,b), std::max(a,b));
    dropSlot = std::clamp(pressTab + (int)roundf(dx / (float)tabSize.dx), first, last);
    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
    InvalidateRect(hwnd, nullptr, FALSE);
}

LRESULT TabsCtrl::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Point mousePos = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (WM_MOUSELEAVE == msg) {
        mousePos = {-1,-1};
    }

    TabsCtrl::MouseState tabState;

    bool overClose = false;
    bool canClose = true;
    int tabUnderMouse = -1;

    if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg == WM_MOUSELEAVE)) {
        // TODO: ugly hack, this code should not know about MainWindow
        // MainWindow might have been deleted
        if (!AppIsValidHWND(hwnd)) {
            return 0;
        }

        tabState = TabStateFromMousePosition(mousePos);
        tabUnderMouse = tabState.tabIdx;
        canClose = tabState.tabInfo && tabState.tabInfo->canClose;
        overClose = tabState.overClose && canClose;
        lastMousePos = mousePos;
        // TempStr msgName = WinMsgNameTemp(msg);
        //  logfa("msg; %s, tabUnderMouse: %d, overClose: %d\n", msgName, tabUnderMouse, (int)overClose);
    }

    switch (msg) {
        case WM_NCHITTEST: {
            if (false) {
                return HTCLIENT;
            }
            // parts that are HTTRANSPARENT are used to move the window
            if (!inTitleBar || hwnd == GetCapture()) {
                return HTCLIENT;
            }
            HwndScreenToClient(hwnd, mousePos);
            tabState = TabStateFromMousePosition(mousePos);
            if (tabState.tabIdx >= 0) {
                return HTCLIENT;
            }
            return HTTRANSPARENT;
        }

        case WM_SIZE:
            LayoutTabs();
            break;

        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            EndTabPress();
            tabBeingClosed = -1;
            break;

        case WM_MOUSELEAVE:
            if (draggingTab) return 0;
            tabHighlighted = tabHighlightedClose = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            break;

        case WM_MOUSEMOVE: {
            TrackMouseLeave(hwnd);
            if (pressTab >= 0 && GetCapture() == hwnd) {
                if (wp & MK_LBUTTON) MoveTabPress(mousePos);
                else EndTabPress();
                return 0;
            }
            int x = overClose ? tabUnderMouse : -1;
            if (tabHighlighted != tabUnderMouse || tabHighlightedClose != x) {
                tabHighlighted = tabUnderMouse;
                tabHighlightedClose = x;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            tabBeingClosed = -1;
            tabHighlighted = tabUnderMouse;
            if (overClose) {
                HwndScheduleRepaint(hwnd);
                tabBeingClosed = tabUnderMouse;
                return 0;
            }
            if (tabUnderMouse < 0) {
                return 0;
            }

            int selectedTab = GetSelected();
            if (tabUnderMouse != selectedTab) {
                bool stopChange = TriggerSelectionChanging(this);
                if (stopChange) {
                    return 0;
                }
                SetSelected(tabUnderMouse);
                TriggerSelectionChanged(this);
            }
            if (!IsWindow(hwnd) || !IsValidIdx(tabUnderMouse) || GetSelected() != tabUnderMouse) return 0;
            if (!tabs[tabUnderMouse]->isPinned) {
                pressPoint = mousePos;
                pressTab = dropSlot = tabUnderMouse;
                SetCapture(hwnd);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            int close = tabBeingClosed;
            tabBeingClosed = -1;
            int src = pressTab, dst = dropSlot;
            bool reorder = draggingTab && IsValidIdx(src) && GetSelected() == src;
            EndTabPress();
            tabHighlighted = tabUnderMouse;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (close >= 0 && close == tabUnderMouse && overClose) {
                TriggerTabClosed(this, close);
                return 0;
            }
            if (!reorder) return 0;
            if (tabUnderMouse < 0) {
                POINT pt{mousePos.x, mousePos.y};
                ClientToScreen(hwnd, &pt);
                TriggerTabMigration(this, src, Point(pt.x, pt.y));
                return 0;
            }
            if (dst == src || !IsValidIdx(dst) || tabs[dst]->isPinned) return 0;
            int insert = dst > src ? dst + 1 : dst;
            TriggerTabDragged(this, src, insert);
            UpdateAfterDrag(this, src, insert);
            return 0;
        }

        case WM_MBUTTONDOWN: {
            // middle-clicking unconditionally closes the tab

            tabBeingClosed = tabUnderMouse;
            if (tabBeingClosed < 0 || !canClose) {
                return 0;
            }
            TriggerTabClosed(this, tabBeingClosed);
            // TriggerTabClosed() might have destroyed the window and this TabsCtrl
            if (!FindMainWindowByHwnd(hwnd)) {
                return 0;
            }
            HwndScheduleRepaint(hwnd);
            return 0;
        }

        case WM_TIMER:
            if(wp==0x4d54){
                if(!IsWindowVisible(hwnd)){Mo::stop(hwnd,wp);motionActive=false;}
                else InvalidateRect(hwnd,nullptr,FALSE);
                return 0;
            }
            break;
        case WM_ERASEBKGND:
            return TRUE; // we handled it so don't erase

        case WM_DESTROY:
            if (motionActive) Mo::stop(hwnd, 0x4d54);
            motionActive = false;
            delete stripBuffer;
            stripBuffer = nullptr;
            break;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            Rect size = ClientRect(hwnd);
            if (!size.IsEmpty()) {
                if (!stripBuffer || (int)stripBuffer->GetWidth() < size.dx || (int)stripBuffer->GetHeight() != size.dy) {
                    delete stripBuffer;
                    stripBuffer = new Bitmap((size.dx + 255) & ~255, size.dy, PixelFormat32bppPARGB);
                }
                Paint(hdc, ClientRECT(hwnd));
                Graphics output(hdc);
                Gdiplus::Rect area(0, 0, size.dx, size.dy);
                output.DrawImage(stripBuffer, area, 0, 0, size.dx, size.dy, UnitPixel);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
    }

    return WndProcDefault(hwnd, msg, wp, lp);
}

HWND TabsCtrl::Create(TabsCtrl::CreateArgs& args) {
    CreateControlArgs cargs;
    cargs.parent = args.parent;
    cargs.isRtl = args.isRtl;
    cargs.font = args.font;
    cargs.className = WC_TABCONTROLW;
    withToolTips = args.withToolTips;
    tabDefaultDx = args.tabDefaultDx;

    cargs.style = WS_CHILD | WS_CLIPSIBLINGS | WS_VISIBLE | TCS_FOCUSNEVER | TCS_FIXEDWIDTH | TCS_FORCELABELLEFT;
    if (withToolTips) {
        cargs.style |= TCS_TOOLTIPS;
    }

    HWND hwnd = CreateControl(cargs);
    if (!hwnd) {
        return nullptr;
    }

    if (withToolTips) {
        HWND ttHwnd = GetToolTipsHwnd();
        SetWindowStyle(ttHwnd, TTS_NOPREFIX, true);
    }
    return hwnd;
}

Size TabsCtrl::GetIdealSize() {
    Size sz{32, 128};
    return sz;
}

int TabsCtrl::TabCount() {
    int n = TabCtrl_GetItemCount(hwnd);
    return n;
}

// takes ownership of tab
int TabsCtrl::InsertTab(int idx, TabInfo* tab) {
    ReportIf(idx < 0);
    TCITEMW item{};
    item.mask = TCIF_TEXT;
    item.pszText = ToWStrTemp(tab->text);
    int res = TabCtrl_InsertItem(hwnd, idx, &item);
    if (res < 0) {
        return res;
    }
    tabs.InsertAt(idx, tab);
    // LayoutTabs() must be before SetSelected() because SetSelected()
    // triggers sync repaint which paints tab texts in wrong positions
    // because we didn't position them yet in layout.
    LayoutTabs();
    SetSelected(idx);
    TabsCtrlUpdateAfterChangingTabsCount(this);
    return idx;
}

void TabsCtrl::SetTextAndTooltip(int idx, const char* text, const char* tooltip) {
    TabInfo* tab = GetTab(idx);
    str::ReplaceWithCopy(&tab->text, text);
    str::ReplaceWithCopy(&tab->tooltip, tooltip);
    LayoutTabs();
}

// returns userData because it's not owned by TabsCtrl
UINT_PTR TabsCtrl::RemoveTab(int idx) {
    ReportIf(idx < 0);
    ReportIf(idx >= TabCount());
    BOOL ok = TabCtrl_DeleteItem(hwnd, idx);
    ReportIf(!ok);
    TabInfo* tab = tabs[idx];
    UINT_PTR userData = tab->userData;
    tabs.RemoveAt(idx);
    delete tab;
    int selectedTab = GetSelected();
    if (idx < selectedTab) {
        SetSelected(selectedTab - 1);
    } else if (idx == selectedTab) {
        SetSelected(0);
    }
    LayoutTabs();
    TabsCtrlUpdateAfterChangingTabsCount(this);
    return userData;
}

void TabsCtrl::SwapTabs(int idx1, int idx2) {
    TabInfo* tmp = tabs[idx1];
    tabs[idx1] = tabs[idx2];
    tabs[idx2] = tmp;
}

// Note: the caller should take care of deleting userData
void TabsCtrl::RemoveAllTabs() {
    TabCtrl_DeleteAllItems(hwnd);
    DeleteVecMembers(tabs);
    tabs.Reset();
    LayoutTabs();
    TabsCtrlUpdateAfterChangingTabsCount(this);
}

TabInfo* TabsCtrl::GetTab(int idx) {
    return tabs[idx];
}

int TabsCtrl::GetSelected() {
    int idx = TabCtrl_GetCurSel(hwnd);
    return idx;
}

int TabsCtrl::SetSelected(int idx) {
    int nTabs = TabCount();
    if (idx < 0 || idx >= nTabs) {
        logf("TabsCtrl::SetSelected(): idx: %d, TabsCount(): %d\n", idx, nTabs);
    }
    ReportIf(idx < 0 || idx >= nTabs);
    int prevSelectedIdx = TabCtrl_SetCurSel(hwnd, idx);
    if (idx != prevSelectedIdx) InvalidateRect(hwnd, nullptr, FALSE);
    return prevSelectedIdx;
}

void TabsCtrl::SetHighlighted(int idx) {
    tabForceShowSelected = idx;
    HwndRepaintNow(hwnd);
}

HWND TabsCtrl::GetToolTipsHwnd() {
    HWND res = TabCtrl_GetToolTips(hwnd);
    return res;
}
