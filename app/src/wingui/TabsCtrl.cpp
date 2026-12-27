/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "utils/BaseUtil.h"
#include "MoSurface.h"
#include <algorithm>
#include <vector>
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
Gdiplus::Bitmap* softTab(Gdiplus::Bitmap&, float);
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

// Share the very same geometry between layout, painting, and hit testing.
// Native items and tooltips are laid out once, never on each animation tick.
struct TabMetrics {
    int glyph, margin, pad, minWidth;
    explicit TabMetrics(HWND h)
        : glyph(DpiScale(h, 8)), margin(DpiScale(h, 12)), pad(DpiScale(h, 7)), minWidth(DpiScale(h, 24)) {}

    void place(TabInfo* ti, Rect r, bool rtl) const {
        ti->r = r;
        ti->rClose = {rtl ? r.x + margin : r.Right() - glyph - margin, (r.dy - glyph) / 2, glyph, glyph};
        ti->closeHit = {};
        if (r.dx > minWidth && ti->canClose) {
            ti->closeHit = ti->rClose;
            ti->closeHit.Inflate(pad, pad);
            ti->closeHit = ti->closeHit.Intersect(r);
        }
    }
};

static int iconThreshold(HWND hwnd) {
    return DpiScale(hwnd, 32) + DpiScale(hwnd, 8) + DpiScale(hwnd, 74);
}

// Keep only pixels, never a document or a deleted tab. Each slot is the
// number of surviving tabs before it, so rapid closes can overlap in time.
struct TabsCtrl::Fold {
    struct Slice {
        int slot;
        double start = 0;
        float width;
        std::unique_ptr<Bitmap> image, soft;
        Mo::TabFoldMotion phase{};
        bool trailingHome = false;

        void paint(Graphics& gfx, int x, int dx, bool rtl) {
            if (dx < 1 || phase.opacity < 1.f / 255) return;
            int w = image->GetWidth(), h = image->GetHeight();
            dx = std::min(dx, w);
            // The content keeps its original size under a narrowing viewport.
            auto layer = [&](Bitmap* bmp, float alpha) {
                if (!bmp || alpha <= 0) return;
                Gdiplus::ColorMatrix tint{};
                tint.m[0][0] = tint.m[1][1] = tint.m[2][2] = tint.m[4][4] = 1;
                tint.m[3][3] = alpha;
                Gdiplus::ImageAttributes attr;
                attr.SetColorMatrix(&tint);
                gfx.DrawImage(bmp, Gdiplus::Rect(x, 0, dx, h), rtl ? w - dx : 0, 0, dx, h, UnitPixel, &attr);
            };
            float mix = soft ? phase.opacity * std::min(1.f, phase.blur * 1.8f) : 0;
            layer(image.get(), (phase.opacity - mix) / (1 - mix));
            layer(soft.get(), mix);
            // Feather the moving crop so it doesn't leave a slice of the
            // pressed cross or a hard vertical cut through the selection pill.
            int fade = std::min({w - dx, dx, h});
            if (fade < 2) return;
            auto bg = GdiRgbFromCOLORREF(ThemeControlBackgroundColor());
            Color clear(0, bg.GetR(), bg.GetG(), bg.GetB());
            int l = rtl ? x : x + dx - fade;
            Gdiplus::LinearGradientBrush edge(Gdiplus::Point(l, 0), Gdiplus::Point(l + fade, 0),
                                             rtl ? bg : clear, rtl ? clear : bg);
            gfx.FillRectangle(&edge, l, 0, fade, h);
        }
    };
    std::vector<Slice> slices;
    int scheme = Mo::schemeIndex();
    float startWidth = 0, startGaps = 0, liveWidth = 0;
    float startIcon = 0, icon = 0;
    bool pulsed = false;

    bool draw(TabsCtrl& strip, Graphics& gfx, double now, bool rtl, int width) {
        float gaps = 0;
        bool visible = false;
        for (auto& part : slices) {
            if (!part.start) part.start = now + (part.trailingHome ? 30 : 0);
            part.phase = Mo::TabFoldMotion::at(now - part.start);
            part.width = part.image->GetWidth() * part.phase.width;
            gaps += part.width;
            visible |= part.phase.opacity >= 1.f / 255;
        }
        // A crowded row grows back to its natural width as the gaps collapse.
        // Round shared edges only, so the last tab cannot drift off the strip.
        int target = strip.tabSize.dx;
        if (!visible && strip.tabs.IsEmpty()) return false;
        float remaining = gaps >= .5f ? gaps / startGaps : 0;
        liveWidth = target + (startWidth - target) * remaining;
        icon = target > iconThreshold(strip.hwnd) ? 1 - (1 - startIcon) * remaining : 0;
        float edge = rtl ? (float)width : 0;
        auto next = [&](float dx) {
            int a = (int)roundf(edge);
            edge += rtl ? -dx : dx;
            int b = (int)roundf(edge);
            return Rect(std::min(a, b), 0, abs(b - a), strip.tabSize.dy);
        };
        auto part = slices.begin();
        TabMetrics metrics(strip.hwnd);
        int count = (int)strip.tabs.Size();
        for (int i = 0; i <= count; ++i) {
            while (part != slices.end() && part->slot == i) {
                Rect r = next(part->width);
                part->paint(gfx, r.x, r.dx, rtl);
                ++part;
            }
            if (i == count) break;
            auto ti = strip.tabs[i];
            Rect r = next(liveWidth);
            metrics.place(ti, r, rtl);
            ti->left.aim((float)r.x, true);
        }
        return gaps >= .5f;
    }
};

void TabsCtrl::FoldTab(int idx) {
    if (!stripBuffer || !Mo::motion() || !IsWindowVisible(hwnd) || draggingTab) {
        CancelFold();
        return;
    }
    auto ti = tabs[idx];
    Rect r = ti->r;
    if (ti->left.stamp) r.x = (int)roundf(ti->left.value);
    r = r.Intersect(ClientRect(hwnd));
    if (r.IsEmpty()) {
        CancelFold();
        return;
    }
    Fold::Slice slice{};
    slice.image.reset(stripBuffer->Clone(r.x, r.y, r.dx, r.dy, PixelFormat32bppPARGB));
    if (!slice.image || slice.image->GetLastStatus() != Ok ||
        (!motionActive && !Mo::animate(hwnd, 0x4d54))) {
        CancelFold();
        return;
    }
    motionActive = true;
    slice.soft.reset(Mo::softTab(*slice.image, (float)DpiScale(hwnd, 12)));
    slice.slot = idx;
    slice.width = (float)r.dx;
    slice.trailingHome = ti->isPinned && tabs.Size() == 1 && fold;
    if (!fold) {
        fold = std::make_unique<Fold>();
        fold->liveWidth = (float)ti->r.dx;
        fold->icon = ti->r.dx > iconThreshold(hwnd) ? 1.f : 0.f;
    }
    auto& items = fold->slices;
    auto pos = std::find_if(items.begin(), items.end(), [idx](auto& item) { return item.slot > idx; });
    for (auto it = pos; it != items.end(); ++it) --it->slot;
    items.insert(pos, std::move(slice));
    fold->startWidth = fold->liveWidth;
    fold->startIcon = fold->icon;
    fold->startGaps = 0;
    for (auto& item : items) fold->startGaps += item.width;
    fold->pulsed = false;
    hoverTrack = {};
    moHover = -1;
}

void TabsCtrl::CancelFold() {
    if (!fold) return;
    fold.reset();
    if (hideAfterFold) {
        hideAfterFold = false;
        SetIsVisible(false);
    }
}

// Calculates tab's elements, based on its width and height.
void TabsCtrl::LayoutTabs() {
    Rect rect = ClientRect(hwnd);
    int dy = rect.dy;
    int nTabs = TabCount();
    if (nTabs == 0) {
        if (withToolTips) TooltipRemoveAll(GetToolTipsHwnd());
        HwndScheduleRepaint(hwnd);
        return;
    }
    auto maxDx = (rect.dx - 5) / nTabs;
    int dx = std::max(1, std::min(DpiScale(hwnd,tabDefaultDx), maxDx));
    bool resized = tabSize.dx != dx || tabSize.dy != dy;
    tabSize = {dx, dy};
    // logfa("TabsCtrl::Layout size: (%d, %d), tab size: (%d, %d)\n", rect.dx, rect.dy, tabSize.dx, tabSize.dy);

    TabMetrics metrics(hwnd);
    bool rtl = HwndIsRtl(hwnd);
    TooltipInfo* tools = AllocArrayTemp<TooltipInfo>(nTabs);
    for (int i = 0; i < nTabs; i++) {
        auto ti = GetTab(i);
        Rect slot(rtl ? rect.dx - (i + 1) * dx : i * dx, 0, dx, dy);
        if (!fold) {
            metrics.place(ti, slot, rtl);
            if (resized || !ti->left.stamp) ti->left.aim((float)slot.x, true);
        }
        if (withToolTips) {
            tools[i].s = ti->tooltip;
            tools[i].id = i;
            tools[i].r = slot;
        }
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
        // Hit the visible tab during the slide after a close or reorder.
        // Drag-and-drop itself still uses the fixed model slots.
        Point local = pt;
        if (!draggingTab && ti->left.stamp) local.x -= (int)roundf(ti->left.value) - r.x;
        if (!r.Contains(local)) {
            continue;
        }
        res.tabIdx = i;
        res.overClose = ti->canClose && ti->closeHit.Contains(local);
        res.tabInfo = ti;
        Rect rightHalf = r;
        int halfDx = r.dx / 2;
        rightHalf.x = r.x + halfDx;
        rightHalf.dx = halfDx;
        res.inRightHalf = rightHalf.Contains(local);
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
    const bool animate = Mo::motion();

    // Closing the last document synchronously selects Home, repaints, then
    // removes Home. Preserve the displayed pair through that intermediate paint.
    // A real frame tick releases the hold even if a print prompt interrupts it.
    if (fold && (!Mo::motion() || fold->scheme != Mo::schemeIndex())) {
        CancelFold();
        LayoutTabs();
    }
    if (fold && !fold->pulsed && n == 1 && tabs[0]->isPinned) return;

    // DWM composites the extended caption using per-pixel alpha. Clearing an
    // HDC can leave alpha at zero, so the desktop brightens antialiased edges
    // a second time. Compose the whole strip on an opaque PARGB surface.
    Graphics gfx(stripBuffer);
    gfx.SetPageUnit(UnitPixel);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    gfx.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    gfx.Clear(GdipCol(ThemeControlBackgroundColor()));
    if (fold && !fold->draw(*this, gfx, now, rtl, rc.right - rc.left)) fold.reset();
    if (!n || tabSize.dx < 1 || tabSize.dy < 1) {
        selection = {};
        hoverTrack = {};
        moIndex = moHover = -1;
        if (fold) return;
        if (motionActive) Mo::stop(hwnd, 0x4d54);
        motionActive = false;
        return;
    }
    auto color = [](unsigned rgb, int alpha = 255) {
        return Color((BYTE)alpha, (BYTE)(rgb >> 16), (BYTE)(rgb >> 8), (BYTE)rgb);
    };
    SolidBrush br(color(scheme.fg));
    bool running = fold != nullptr;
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
        running |= ti->activeTint.advance(i == selected ? 1.f : 0.f, now, Mo::SegmentMotion::Ink, first || !animate);
        running |= left.moving;
    }
    const auto hit = dragging ? MouseState{} : TabStateFromMousePosition(lastMousePos);
    if (!dragging) {
        // Animating neighbours can move under a stationary cursor.
        tabHighlighted = hit.tabIdx;
        tabHighlightedClose = hit.overClose ? hit.tabIdx : -1;
    }
    int hotClose = hit.overClose && pressTab < 0 && (tabBeingClosed < 0 || tabBeingClosed == hit.tabIdx)
                       ? hit.tabIdx : -1;
    for (int i = 0; i < n; ++i) {
        auto& tint = tabs[i]->closeTint;
        float feedback = i == pressTab ? -1.f : (i == hit.tabIdx && !hit.overClose ? 1.f : 0.f);
        running |= tabs[i]->feedback.advance(dragging ? 0.f : feedback, now, Mo::SegmentMotion::Feedback,
                                             !animate || dragging);
        // Show feedback in the very first paint, even if the next animation
        // pulse is a whole refresh interval away.
        if (i == hotClose && tint.to == 0 && tint.val() < .45f) tint.move(.45f, true);
        tint.move(i == hotClose ? 1.f : 0.f, i == hotClose && i == tabBeingClosed);
        running |= tint.running();
    }

    // One fixed shape slides behind the labels, like Moect's annual selector.
    // Preserve the contour throughout the rebound, including the end slots.
    const float inset = roundf(3.f * dpi);
    auto pill = [&](float x, int width, Color fill) {
        float y = inset, b = tabSize.dy - inset;
        float l = x + inset, r = x + width - inset;
        float d = std::min(b - y, r - l);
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
    if (changed) {
        hoverTrack = {};
        moHover = -1;
    }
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
    if (amount > 0 && !dragging) {
        int width = hot >= 0 ? tabs[hot]->r.dx : tabSize.dx;
        pill(hoverTrack.position.value, width, color(scheme.accent, (int)(amount * 24)));
    }
    running |= hoverTrack.running();

    bool switching = false;
    if (hasSelection) {
        // A close or drag owns the geometry. Subsequent clicks can still
        // redirect the slider while the other tabs are filling the gap.
        bool snap = first || !animate || dragging || tabs[selected]->left.moving || (fold && !fold->pulsed);
        switching = selection.advance((float)selected, now, Mo::SegmentMotion::Indicator, snap);
        moIndex = selected;
        running |= switching;
    } else {
        selection = {};
        moIndex = -1;
    }
    auto selectedSurface = [&] {
        float slot = std::clamp(selection.value, 0.f, (float)(n - 1));
        int a = (int)slot, b = std::min(a + 1, n - 1);
        float x = tabs[a]->left.value + (tabs[b]->left.value - tabs[a]->left.value) * (slot - a);
        // The lift curve peaks 4.1% past its target. Ease that excursion into
        // the available margin instead of clipping the leading rounded edge.
        float overshoot = (selection.value - slot) * (rtl ? -1.f : 1.f);
        float room = overshoot < 0 ? x : (rc.right - rc.left) - x - tabs[selected]->r.dx;
        float limit = std::max(0.f, room + inset - .5f) / .042f;
        x += overshoot * std::min(limit, (float)tabs[selected]->r.dx);
        int opacity = fold && !switching ? (int)roundf(255 * tabs[selected]->activeTint.value) : 255;
        pill(x, tabs[selected]->r.dx, color(scheme.active, opacity));
    };
    if (hasSelection && !dragging) selectedSurface();

    StringFormat sf(StringFormat::GenericDefault());
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    if (rtl) sf.SetAlignment(Gdiplus::StringAlignmentFar);

    float iconAmount = rtl ? 0.f : fold ? fold->icon : (tabSize.dx > iconThreshold(hwnd) ? 1.f : 0.f);
    int iconSpace = (int)roundf(DpiScale(hwnd, 21) * iconAmount);
    auto label = [&](int i) {
        auto ti = tabs[i];
        int dx = (int)roundf(ti->left.value) - ti->r.x;
        Rect r = ti->rClose;
        r.x += dx;
        if (ti->canClose && !ti->closeHit.IsEmpty()) {
            float t = ti->closeTint.val();
            unsigned rose = (Mo::schemeIndex() & 1) ? 0xffaca8 : 0xb63b46;
            if (t > 0) {
                bool pressed = i == tabBeingClosed && i == hotClose;
                float pad = dpi * (2 + (pressed ? 3 : 4) * t);
                br.SetColor(color(rose, (int)((pressed ? 68 : 40) * t)));
                gfx.FillEllipse(&br, r.x-pad, r.y-pad, r.dx+2*pad, r.dy+2*pad);
            }
            Pen cross(color(Mo::blend(scheme.low, rose, (int)(255*t))), 1.15f * dpi);
            cross.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
            gfx.DrawLine(&cross, r.x, r.y, r.x+r.dx, r.y+r.dy);
            gfx.DrawLine(&cross, r.x+r.dx, r.y, r.x, r.y+r.dy);
        }
        Color ink = color(Mo::blend(scheme.fg, scheme.accent, (int)roundf(ti->activeTint.value*255)));
        br.SetColor(ink);
        auto text = ToGdipRectF(ti->r);
        text.X += dx + (rtl ? DpiScale(hwnd, 18) + r.dx : DpiScale(hwnd, 14));
        // Apply the 1 DIP lift and the .965 press to the label spacing.
        // Keep the font, icon and close target at native pixel resolution.
        float response = ti->feedback.value;
        text.Y -= roundf(std::max(0.f, response) * dpi);
        text.X += roundf(std::max(0.f, -response) * ti->r.dx * .0175f) * (rtl ? -1 : 1);
        text.Width -= DpiScale(hwnd, 32) + r.dx;
        if (text.Width <= 0) return;
        if (iconSpace > 0) {
            // In a crowded strip the icon may fit again. Ease the title over
            // while revealing the icon at its native size.
            if (iconAmount > .4f) {
                wchar_t mark[] = {ti->icon, 0};
                float offset = iconSpace - DpiScale(hwnd, 21);
                Gdiplus::RectF icon(text.X - 3 + offset, text.Y, em + 6.f, text.Height);
                Color glyph((BYTE)roundf(255 * (iconAmount - .4f) / .6f), ink.GetR(), ink.GetG(), ink.GetB());
                if (!Mo::tabInk(gfx, mark, icon, em, glyph, 6)) {
                    Font fallback(L"Segoe MDL2 Assets", (float)em, Gdiplus::FontStyleRegular, UnitPixel);
                    SolidBrush markBrush(glyph);
                    gfx.DrawString(mark, -1, &fallback, icon, &sf, &markBrush);
                }
            }
            text.X += iconSpace;
            text.Width -= iconSpace;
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
    int tabUnderMouse = tabState.tabIdx;
    tabs->tabHighlighted = tabUnderMouse;
    tabs->tabHighlightedClose = tabState.overClose ? tabUnderMouse : -1;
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
    bool wasPressed = pressTab >= 0;
    draggingTab = false;
    pressTab = dropSlot = -1;
    if (GetCapture() == hwnd) ReleaseCapture();
    if (wasPressed) InvalidateRect(hwnd, nullptr, FALSE);
}

void TabsCtrl::MoveTabPress(Point pt) {
    if (!IsValidIdx(pressTab) || GetSelected() != pressTab || tabSize.dx < 1) {
        EndTabPress();
        return;
    }
    if (tabs[pressTab]->isPinned) return;
    int dx = pt.x - pressPoint.x;
    int dy = pt.y - pressPoint.y;
    if (!draggingTab) {
        // A caption relayout can synthesize WM_MOUSEMOVE during a click.
        // Respect both the system drag threshold and a small DPI-scaled slop.
        int tolerance = DpiScale(hwnd, 5);
        if (abs(dx) < std::max(tolerance, GetSystemMetrics(SM_CXDRAG)) &&
            abs(dy) < std::max(tolerance, GetSystemMetrics(SM_CYDRAG))) return;
        if (fold) {
            CancelFold();
            LayoutTabs();
        }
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

        if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) HwndScreenToClient(hwnd, mousePos);
        tabState = TabStateFromMousePosition(mousePos);
        tabUnderMouse = tabState.tabIdx;
        canClose = tabState.tabInfo && tabState.tabInfo->canClose;
        overClose = tabState.overClose;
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
            CancelFold();
            LayoutTabs();
            break;

        case WM_CAPTURECHANGED:
        case WM_CANCELMODE:
            if (tabBeingClosed >= 0) {
                tabBeingClosed = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            EndTabPress();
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
                bool closeChanged = tabHighlightedClose != x;
                tabHighlighted = tabUnderMouse;
                tabHighlightedClose = x;
                InvalidateRect(hwnd, nullptr, FALSE);
                if (closeChanged) UpdateWindow(hwnd);
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK:
            // Windows replaces the second down in a rapid pair of clicks.
            if (!overClose) break;
            [[fallthrough]];
        case WM_LBUTTONDOWN: {
            tabBeingClosed = -1;
            tabHighlighted = tabUnderMouse;
            tabHighlightedClose = overClose ? tabUnderMouse : -1;
            if (overClose) {
                tabBeingClosed = tabUnderMouse;
                pressedDuringFold = fold != nullptr;
                pressPoint = mousePos;
                SetCapture(hwnd);
                InvalidateRect(hwnd, nullptr, FALSE);
                UpdateWindow(hwnd);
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
            pressPoint = mousePos;
            pressTab = dropSlot = tabUnderMouse;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONUP: {
            int close = tabBeingClosed;
            tabBeingClosed = -1;
            int src = pressTab, dst = dropSlot;
            bool reorder = draggingTab && IsValidIdx(src) && GetSelected() == src;
            EndTabPress();
            tabHighlighted = tabUnderMouse;
            tabHighlightedClose = overClose ? tabUnderMouse : -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            // A neighbour can keep sliding under a stationary click. Capture
            // identifies the original button, even if it moved before release.
            bool held = close >= 0 && pressedDuringFold && abs(mousePos.x - pressPoint.x) < GetSystemMetrics(SM_CXDRAG) &&
                        abs(mousePos.y - pressPoint.y) < GetSystemMetrics(SM_CYDRAG);
            if (close >= 0 && ((close == tabUnderMouse && overClose) || held)) {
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

            if (tabUnderMouse < 0 || !canClose) {
                return 0;
            }
            TriggerTabClosed(this, tabUnderMouse);
            // TriggerTabClosed() might have destroyed the window and this TabsCtrl
            if (!FindMainWindowByHwnd(hwnd)) {
                return 0;
            }
            HwndScheduleRepaint(hwnd);
            return 0;
        }

        case WM_TIMER:
            if (wp == 0x4d54) {
                if (!IsWindowVisible(hwnd)) {
                    Mo::stop(hwnd, wp);
                    motionActive = false;
                    if (fold) {
                        CancelFold();
                        LayoutTabs();
                    }
                } else {
                    if (fold) fold->pulsed = true;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            break;
        case WM_ERASEBKGND:
            return TRUE; // we handled it so don't erase

        case WM_DESTROY:
            fold.reset();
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
            if (hideAfterFold && !fold) {
                hideAfterFold = false;
                SetIsVisible(false);
            }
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
    CancelFold();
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
    int selectedTab = GetSelected();
    BOOL ok = TabCtrl_DeleteItem(hwnd, idx);
    ReportIf(!ok);
    FoldTab(idx);
    TabInfo* tab = tabs[idx];
    UINT_PTR userData = tab->userData;
    tabs.RemoveAt(idx);
    delete tab;
    if (idx < selectedTab) {
        SetSelected(selectedTab - 1);
    }
    LayoutTabs();
    TabsCtrlUpdateAfterChangingTabsCount(this);
    return userData;
}

void TabsCtrl::SwapTabs(int idx1, int idx2) {
    CancelFold();
    TabInfo* tmp = tabs[idx1];
    tabs[idx1] = tabs[idx2];
    tabs[idx2] = tmp;
}

// Note: the caller should take care of deleting userData
void TabsCtrl::RemoveAllTabs() {
    // A whole window being destroyed is already hidden. For a live caption
    // also fold the final home (or the document if Home tabs are disabled).
    if (inTitleBar && tabs.Size() == 1) FoldTab(0);
    else CancelFold();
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
