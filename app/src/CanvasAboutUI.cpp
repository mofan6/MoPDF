/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "utils/BaseUtil.h"
#include "MoSurface.h"
#include "utils/Dpi.h"
#include "utils/Timer.h"
#include "utils/WinUtil.h"

#include "wingui/UIModels.h"

#include "wingui/Layout.h"
#include "wingui/FrameRateWnd.h"

#include "AppColors.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "GlobalPrefs.h"
#include "MoPDFConfig.h"
#include "FileHistory.h"
#include "Annotation.h"
#include "MoPDF.h"
#include "MainWindow.h"
#include "resource.h"
#include "Commands.h"
#include "Canvas.h"
#include "Menu.h"
#include "HomePage.h"
#include "Translations.h"
#include "Theme.h"

static void OnPaintAbout(MainWindow* win) {
    auto t = TimeGet();
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(win->hwndCanvas, &ps);
    HDC bufDC = win->buffer->GetDC();
    DrawHomePage(win, bufDC);
    Mo::presentHome(win,hdc);

    EndPaint(win->hwndCanvas, &ps);
    if (gShowFrameRate) {
        win->frameRateWnd->ShowFrameRateDur(TimeSinceInMs(t));
    }
}

static void OnMouseLeftButtonDownAbout(MainWindow* win, int x, int y, WPARAM) {
    if (!Mo::homeHit(win, x, y)) {
        win->urlOnLastButtonDown.Set(nullptr);
        return;
    }

    // remember a link under so that on mouse up we only activate
    // link if mouse up is on the same link as mouse down
    win->urlOnLastButtonDown.SetCopy(GetStaticLinkAtTemp(win->staticLinks, x, y, nullptr));
    if (str::Eq(win->urlOnLastButtonDown,"<mo.theme>")||str::Eq(win->urlOnLastButtonDown,"<mo.about>")||
        str::Eq(win->urlOnLastButtonDown,"<mo.settings>"))
        Mo::prepareTheme(win->hwndFrame);
}

static bool IsLink(const char* url) {
    if (str::StartsWithI(url, "http:")) {
        return true;
    }
    if (str::StartsWithI(url, "https:")) {
        return true;
    }
    if (str::StartsWithI(url, "mailto:")) {
        return true;
    }
    return false;
}

static void OnMouseLeftButtonUpAbout(MainWindow* win, int x, int y, WPARAM) {
    char* url = Mo::homeHit(win, x, y) ? GetStaticLinkAtTemp(win->staticLinks, x, y, nullptr) : nullptr;
    char* prevUrl = win->urlOnLastButtonDown;
    bool clickedURL = url && str::Eq(url, prevUrl);
    win->urlOnLastButtonDown.Set(nullptr);
    if (!clickedURL) {
        return;
    }
    if (BookShelfAction(win, url, x, y)) return;
    if (str::Eq(url, kLinkOpenFile)) {
        HwndSendCommand(win->hwndFrame, CmdOpenFile);
    } else if (str::Eq(url, kLinkHideList)) {
        gGlobalPrefs->showStartPage = false;
        win->RedrawAll(true);
    } else if (str::Eq(url, kLinkShowList)) {
        gGlobalPrefs->showStartPage = true;
        win->RedrawAll(true);
    } else if (str::Eq(url,"<mo.options>")) {
        HwndSendCommand(win->hwndFrame,CmdOptions);
    } else if (str::Eq(url,"<mo.settings>")) {
        HwndSendCommand(win->hwndFrame,CmdCommandPalette);
    } else if (str::Eq(url,"<mo.keys>")) {
        HwndSendCommand(win->hwndFrame,CmdHelpOpenKeyboardShortcuts);
    } else if (str::Eq(url,"<mo.about>")) {
        HwndSendCommand(win->hwndFrame,CmdHelpAbout);
    } else if (str::Eq(url,"<mo.page+>") || str::Eq(url,"<mo.page->")) {
        win->moPage+=str::Eq(url,"<mo.page+>") ? 1 : -1;
        win->RedrawAll(true);
    } else if (str::Eq(url,"<mo.sort>")) {
        win->moPage=0;
        gGlobalPrefs->homePageSortByFrequentlyRead=!gGlobalPrefs->homePageSortByFrequentlyRead;
        win->RedrawAll(true);
    } else if (str::Eq(url,"<mo.theme>")) {
        StaticLink* hit=nullptr;
        GetStaticLinkAtTemp(win->staticLinks,x,y,&hit);
        if(hit){x=hit->rect.x+hit->rect.dx/2;y=hit->rect.y+hit->rect.dy/2;}
        Mo::reveal(win,Mo::opposite(),win->hwndCanvas,x,y);
    } else if (IsLink(url)) {
        MoPDFLaunchBrowser(url);
    } else {
        // assume it's a thumbnail of a document
        auto path = url;
        ReportIf(!path);
        LoadArgs args(path, win);
        // ctrl forces always opening
        args.activateExisting = !IsCtrlPressed();
        StartLoadDocument(&args);
    }
    // HwndSetFocus(win->hwndFrame);
}

static void OnMouseRightButtonDownAbout(MainWindow* win, int x, int y, WPARAM) {
    // lf("Right button clicked on %d %d", x, y);
    HwndSetFocus(win->hwndFrame);
    win->dragStart = Point(x, y);
}

static void OnMouseRightButtonUpAbout(MainWindow* win, int x, int y, WPARAM) {
    int isDrag = IsDragDistance(x, win->dragStart.x, y, win->dragStart.y);
    if (isDrag || !Mo::homeHit(win, x, y)) {
        return;
    }
    if (win->IsCurrentTabShelf()) {
        BookShelfAction(win, GetStaticLinkAtTemp(win->staticLinks, x, y, nullptr), x, y, true);
        return;
    }
    OnAboutContextMenu(win, x, y);
}

static LRESULT OnSetCursorAbout(MainWindow* win, HWND hwnd) {
    // Do not recreate a chip tooltip above the reader's frozen backdrop.
    if(GetPropW(win->hwndFrame,L"Mo.Depth")){
        win->DeleteToolTip();
        return FALSE;
    }
    Point pt = HwndGetCursorPos(hwnd);
    if (!pt.IsEmpty() && Mo::homeHit(win, pt.x, pt.y)) {
        StaticLink* link;
        if (GetStaticLinkAtTemp(win->staticLinks, pt.x, pt.y, &link)) {
            if (!win->homeSlide) win->ShowToolTip(link->tooltip, link->rect);
            SetCursorCached(IDC_HAND);
        } else {
            win->DeleteToolTip();
            SetCursorCached(IDC_ARROW);
        }
        return TRUE;
    }

    win->DeleteToolTip();
    return FALSE;
}

LRESULT WndProcCanvasAbout(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    int x = GET_X_LPARAM(lp);
    int y = GET_Y_LPARAM(lp);
    switch (msg) {
        case WM_MOUSEWHEEL:
            if (BookShelfWheel(win, wp, lp)) return 0;
            return DefWindowProc(hwnd, msg, wp, lp);
        case WM_MOUSELEAVE:
        case WM_MOUSEMOVE: {
            int index = -1;
            if (msg==WM_MOUSEMOVE) {
                if(!win->moTracking) {
                    TRACKMOUSEEVENT e{sizeof(e),TME_LEAVE,hwnd,0};
                    win->moTracking=TrackMouseEvent(&e)!=FALSE;
                }
                for (int i=0;i<win->staticLinks.Size();++i) {
                    if (win->staticLinks.At(i)->rect.Contains(Point(x,y))) { index=i;break; }
                }
            } else {
                win->moTracking=false;
                win->DeleteToolTip();
            }
            if(index!=win->moHovered)Mo::hoverHome(win,index);
            return 0;
        }
        case WM_LBUTTONDOWN:
            OnMouseLeftButtonDownAbout(win, x, y, wp);
            return 0;

        case WM_LBUTTONUP:
            OnMouseLeftButtonUpAbout(win, x, y, wp);
            return 0;

        case WM_LBUTTONDBLCLK:
            // The second click on Bookshelf can land on the new Add files button.
            if (win->homeSlide) return 0;
            OnMouseLeftButtonDownAbout(win, x, y, wp);
            return 0;

        case WM_RBUTTONDOWN:
            OnMouseRightButtonDownAbout(win, x, y, wp);
            return 0;

        case WM_RBUTTONUP:
            OnMouseRightButtonUpAbout(win, x, y, wp);
            return 0;

        case WM_SETCURSOR:
            if (OnSetCursorAbout(win, hwnd)) {
                return TRUE;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_CONTEXTMENU:
            OnAboutContextMenu(win, 0, 0);
            return 0;

        case WM_PAINT:
            OnPaintAbout(win);
            return 0;

        default:
            return DefWindowProc(hwnd, msg, wp, lp);
    }
}
