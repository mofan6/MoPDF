// Native reading surfaces, MoPDF 2026. GPLv3
#pragma once
#include "MoScheme.h"
struct MainWindow;
struct LabelWithCloseWnd;
namespace Mo {
constexpr const wchar_t* uiFace=L"HarmonyOS Sans SC Medium";
// Stable pointers for retained tooltips and menu entries, also after a language change.
const char* local(const char* key,const char* simplified,const char* english=nullptr);
const wchar_t* ui(const char* key,const char* simplified,const char* english=nullptr);
void registerFace(ByteSlice& prepared);
void captionMark(HDC,int,int,int,bool hot);
void settings(MainWindow*);
void toggleReadingOption(MainWindow*, int);
bool pdfiumAvailable();
void refreshPdfRenderer();
bool canCaptureRegion(MainWindow*);
void captureRegion(MainWindow*);
void fileAssociations(MainWindow*);
void closeFrames();
void handleRevealInput(UINT);
double frameTime();
bool animate(HWND,UINT_PTR);
void stop(HWND,UINT_PTR);
void mountDock(MainWindow*);
bool penInput(MainWindow*,UINT,WPARAM,LPARAM);
bool handToolActive(MainWindow*);
HCURSOR handCursor(HWND);
void paintStroke(MainWindow*,HDC,const RECT&);
constexpr UINT_PTR selectionPulse=0x4d58;
void showSelectionTools(MainWindow*);
void tickSelectionTools(MainWindow*);
bool selectionToolsOnly(MainWindow*,const RECT&);
void flushSelectionTools(MainWindow*,HDC,const RECT&);
void drawMarkFrame(HWND,HDC,Rect,bool);
bool exitPen(MainWindow*);
bool replayMark(MainWindow*,bool redo);
void mountDocumentScroll(HWND);
SCROLLINFO documentScrollInfo(MainWindow*, int axis);
void paintDocumentScroll(MainWindow*, HDC);
int scrollTrackPos(HWND, int axis, int nativePosition);
void layoutDock(MainWindow*);
void hoverHome(MainWindow*,int);
void stageHomeSlide(MainWindow*);
bool homeHit(MainWindow*,int& x,int& y);
bool drawHomeSlide(MainWindow*,HDC,bool);
void presentHome(MainWindow*,HDC dc=nullptr);
void mountOutline(LabelWithCloseWnd*,HWND);
constexpr int shelfSortMenu = 7; // anchored at the lower right of the sort button
constexpr int shelfGroupMenu = 8;
constexpr int shelfItemMenu = 9;
float shelfSortWidth();
int popup(MainWindow*,HMENU,int,int,int kind=0,wchar_t accelerator=0,const wchar_t* title=nullptr);
void prepareTheme(HWND frame);
int propertyViewport(HWND,HDC,int top,int bottom,int height);
void propertyRow(HDC,HWND,const char*,const char*,RECT,RECT,bool path,bool shaded);
void reveal(MainWindow*, const char*,HWND origin=nullptr,int x=-1,int y=-1);
void dress(HWND,bool modal=false,HWND owner=nullptr,bool largeText=false);
void glassBackground(HWND,HDC);
void dismissGlass(HWND);
struct AboutLinks {
    static constexpr int y=154,w=104,h=36;
    static constexpr int x(int i){return 24+114*i;}
    static int hit(float px,float py){
        if(py>=y&&py<y+h)for(int i=0;i<3;++i)if(px>=x(i)&&px<x(i)+w)return i;
        return -1;
    }
};
void chooseZoom(HWND combo);
void paletteRow(HWND,HDC,const RECT&,const wchar_t*,const wchar_t*,bool,bool,const RECT* matches=nullptr,int count=0);
void toast(HWND);
void paintToast(HWND,HDC,const WCHAR*,int,int,bool,bool);
}
