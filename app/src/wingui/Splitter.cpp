/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "utils/BaseUtil.h"
#include "utils/ScopedWin.h"
#include "utils/BitManip.h"
#include "utils/WinUtil.h"
#include "utils/Dpi.h"
#include "utils/WinDynCalls.h"

#include "wingui/UIModels.h"

#include "wingui/Layout.h"
#include "wingui/WinGui.h"

#include "Theme.h"
#include "MoSurface.h"

#include "utils/Log.h"

//- Splitter

// the technique for drawing the splitter for non-live resize is described
// at http://www.catch22.net/tuts/splitter-windows

Kind kindSplitter = "splitter";

static void OnSplitterPaint(HWND hwnd, COLORREF bgCol) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    AutoDeleteBrush br = CreateSolidBrush(bgCol);
    FillRect(hdc, &ps.rcPaint, br);
    EndPaint(hwnd, &ps);
}

static void DrawXorBar(HDC hdc, HBRUSH br, int x1, int y1, int width, int height) {
    SetBrushOrgEx(hdc, x1, y1, nullptr);
    HBRUSH hbrushOld = (HBRUSH)SelectObject(hdc, br);
    PatBlt(hdc, x1, y1, width, height, PATINVERT);
    SelectObject(hdc, hbrushOld);
}

static HDC InitDraw(HWND hwnd, Rect& rc) {
    rc = ChildPosWithinParent(hwnd);
    HDC hdc = GetDC(GetParent(hwnd));
    SetROP2(hdc, R2_NOTXORPEN);
    return hdc;
}

static void DrawResizeLineV(HWND hwnd, HBRUSH br, int x) {
    Rect rc;
    HDC hdc = InitDraw(hwnd, rc);
    DrawXorBar(hdc, br, x, rc.y, 4, rc.dy);
    ReleaseDC(GetParent(hwnd), hdc);
}

static void DrawResizeLineH(HWND hwnd, HBRUSH br, int y) {
    Rect rc;
    HDC hdc = InitDraw(hwnd, rc);
    DrawXorBar(hdc, br, rc.x, y, rc.dx, 4);
    ReleaseDC(GetParent(hwnd), hdc);
}

static void DrawResizeLineVH(HWND hwnd, HBRUSH br, bool isVert, Point pos) {
    if (isVert) {
        DrawResizeLineV(hwnd, br, pos.x);
    } else {
        DrawResizeLineH(hwnd, br, pos.y);
    }
}

static void DrawResizeLine(HWND hwnd, HBRUSH br, SplitterType stype, bool erasePrev, bool drawCurr,
                           Point& prevResizeLinePos) {
    Point pos = HwndGetCursorPos(GetParent(hwnd));
    bool isVert = stype != SplitterType::Horiz;

    if (erasePrev) {
        DrawResizeLineVH(hwnd, br, isVert, prevResizeLinePos);
    }
    if (drawCurr) {
        DrawResizeLineVH(hwnd, br, isVert, pos);
    }
    prevResizeLinePos = pos;
}

static WORD dotPatternBmp[8] = {0x00aa, 0x0055, 0x00aa, 0x0055, 0x00aa, 0x0055, 0x00aa, 0x0055};

Splitter::Splitter() {
    kind = kindSplitter;
}

Splitter::~Splitter() {
    DeleteObject(brush);
    DeleteObject(bmp);
}

HWND Splitter::Create(const CreateArgs& args) {
    ReportIf(!args.parent);

    isLive = args.isLive;
    type = args.type;
    auto bgCol = args.backgroundColor;
    if (bgCol == kColorUnset) {
        bgCol = GetSysColor(COLOR_BTNFACE);
    }
    SetColors(kColorUnset, bgCol);

    bmp = CreateBitmap(8, 8, 1, 1, dotPatternBmp);
    ReportIf(!bmp);
    brush = CreatePatternBrush(bmp);
    ReportIf(!brush);

    DWORD style = GetWindowLong(args.parent, GWL_STYLE);
    parentClipsChildren = bit::IsMaskSet<DWORD>(style, WS_CLIPCHILDREN);

    CreateCustomArgs cargs;
    // cargs.className = L"SplitterWndClass";
    cargs.parent = args.parent;
    cargs.style = WS_CHILDWINDOW | WS_CLIPSIBLINGS;
    cargs.exStyle = 0;
    CreateCustom(cargs);

    return hwnd;
}

LRESULT Splitter::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (WM_ERASEBKGND == msg) {
        // TODO: should this be FALSE?
        return TRUE;
    }

    constexpr UINT_PTR resizeFrame = 0x4d53;
    auto moveToPointer = [&] {
        // Store the position in the stationary parent, not the moving splitter.
        POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        MapWindowPoints(hwnd, GetParent(hwnd), &pt, 1);
        pendingPos = {pt.x - grabOffset.x, pt.y - grabOffset.y};
    };
    auto applyMove = [&](bool finished) {
        MoveEvent arg;
        arg.w = this;
        arg.pos = pendingPos;
        arg.finishedDragging = finished;
        onMove.Call(&arg);
        return arg.resizeAllowed;
    };
    if (WM_TIMER == msg && wparam == resizeFrame) {
        Mo::stop(hwnd, resizeFrame);
        bool pending = moveQueued;
        moveQueued = false;
        if (pending && GetCapture() == hwnd) applyMove(false);
        return 0;
    }
    if ((msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE) && moveQueued) {
        Mo::stop(hwnd, resizeFrame);
        moveQueued = false;
    }
    if (WM_LBUTTONDOWN == msg) {
        grabOffset = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        SetCapture(hwnd);
        if (!isLive) {
            if (parentClipsChildren) {
                SetWindowStyle(GetParent(hwnd), WS_CLIPCHILDREN, false);
            }
            DrawResizeLine(hwnd, brush, type, false, true, prevResizeLinePos);
        }
        return 1;
    }

    if (WM_LBUTTONUP == msg) {
        if (GetCapture() != hwnd) return 0;
        moveToPointer();
        if (!isLive) {
            DrawResizeLine(hwnd, brush, type, true, false, prevResizeLinePos);
            if (parentClipsChildren) {
                SetWindowStyle(GetParent(hwnd), WS_CLIPCHILDREN, true);
            }
        }
        ReleaseCapture();
        applyMove(true); // commit the last sample even between display frames
        HwndScheduleRepaint(hwnd);
        return 0;
    }

    if (WM_MOUSEMOVE == msg) {
        LPWSTR curId = IDC_SIZENS;
        if (SplitterType::Vert == type) {
            curId = IDC_SIZEWE;
        }
        // Windows can synthesize moves as the resized window shifts under
        // the pointer. Never apply a hover sample after the button is up.
        if (hwnd == GetCapture() && (wparam & MK_LBUTTON)) {
            moveToPointer();
            if (isLive) {
                // At high mouse polling rates, lay out only the latest sample per frame.
                if (!moveQueued) {
                    moveQueued = Mo::animate(hwnd, resizeFrame);
                    if (!moveQueued) applyMove(false);
                }
            } else if (!applyMove(false)) {
                curId = IDC_NO;
            } else {
                DrawResizeLine(hwnd, brush, type, true, true, prevResizeLinePos);
            }
        }
        SetCursorCached(curId);
        return 0;
    }

    if (WM_PAINT == msg) {
        OnSplitterPaint(hwnd, bgColor);
        return 0;
    }

    return WndProcDefault(hwnd, msg, wparam, lparam);
}
