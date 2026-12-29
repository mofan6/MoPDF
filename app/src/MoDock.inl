// Adaptive reading dock. Original edit HWNDs retain the search and navigation machinery.
namespace Mo {
constexpr UINT_PTR pulse=0x5072;
constexpr int pageCell=-1,totalCell=-2,findCell=-3,foldCell=-4,gripCell=-5,blankCell=-6;
static bool dragSurface(int cmd){return cmd==gripCell||cmd==blankCell;}
constexpr UINT dockEditFocus=WM_APP+0x64b;
enum PenCell {firstMarkCell=-24,undoCell=-20,markerCell=-19,markerOptions=-18,penCell=-17,penOptions=-16,
               eraserCell=-15,writeCell=-14,redoCell=-13,shapeCell=-12,libraryCell=-11,handCell=-10,toolsCell=-9};
static bool penCellId(int id){return id>=firstMarkCell&&id<=toolsCell;}
static bool directMark(int id){return id>=firstMarkCell&&id<undoCell;}
static bool canMark(MainWindow* win){
    auto dm=win->AsFixed();
    return dm&&win->CurrentTab()&&!win->presentation&&!win->isFullScreen&&CanAccessDisk()&&
           EngineSupportsAnnotations(dm->GetEngine());
}
static void choosePen(MainWindow*,int,POINT);
static const wchar_t* textMarkLabel(int);
static void drawTool(G&,WindowTab::PaperTools&,int,float,float,float,C,float);
constexpr int penMenu=6,dockMenu=10;
static bool drawPenOption(G&,int,float,float,bool,C);
// Stable IDs double as bit positions in ToolbarOverrides. Store only deviations
// from the defaults so older profiles pick up new controls automatically.
enum DockOption {
    dockOpen=1,dockSave=2,dockPrint=3,dockOutline=4,dockFit=5,dockRotate=6,
    dockCapture=7,dockSettings=8,dockTheme=9,dockFullscreen=10,dockPensFirst=11,dockReset=12
};
static bool dockChecked(int id){
    if(id<dockOpen||id>=dockReset)return false;
    bool initial=id!=dockPensFirst;
    return initial!=bool(gGlobalPrefs->toolbarOverrides&(1<<(id-1)));
}
static void applyDockOption(int id){
    if(id<dockOpen||id>dockReset)return;
    int& overrides=gGlobalPrefs->toolbarOverrides;
    overrides=id==dockReset?0:overrides^(1<<(id-1));
    for(auto frame:gWindows)layoutDock(frame);
    ScheduleSaveSettings();
}
static int dockOptionIcon(int id){
    static constexpr int icons[]={0,0xe8b7,0xe74e,0xe749,0xe8fd,0xe9a6,0xe7ad,0xe722,0xe713,0xe708,0xe740,0xe70f,0xe72c};
    static_assert(dimofi(icons)==dockReset+1);
    return id>=dockOpen&&id<=dockReset?icons[id]:0;
}
struct Cell{int cmd,icon;float x,w;const wchar_t* tip;int band;};
struct DockBand {
    HoverTrack left;
    Glide width;
    bool dirty=false;
    void show(const Cell& c){
        bool snap=left.opacity.val()<.02f;
        left.show(c.x,snap);
        width.aim(c.w,snap||!left.position.moving);
    }
    bool tick(double now){
        left.position.advance(now);width.advance(now);
        return left.running()||width.moving;
    }
};
static LRESULT CALLBACK hintProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto title=(const wchar_t*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(title){
        if(m==WM_NCHITTEST)return HTTRANSPARENT;
        if(m==WM_ERASEBKGND)return TRUE;
        if(m==WM_PAINT||m==WM_PRINTCLIENT)return render(h,m,w,[&](G& g,float W,float H,float s){
            paintGlass(h,g,W,H);
            text(g,title,4,0,W-8,H,12,fg(),false,true);
        });
    }
    return DefWindowProcW(h,m,w,l);
}
// Keep the native editor, caret, IME and selection when the user is typing.
// The resting single-line fields share the same rasterizer as surrounding labels.
enum FieldKind {findField,pageField};
static bool editMenu(HWND field,LPARAM point);
static LRESULT CALLBACK cueProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR field){
    if(m==WM_NCDESTROY)RemoveWindowSubclass(h,cueProc,id);
    if(m==WM_SETFOCUS)SendMessageW(GetParent(h),dockEditFocus,TRUE,0);
    if(m==WM_KILLFOCUS)PostMessageW(GetParent(h),dockEditFocus,FALSE,0);
    if(m==WM_CONTEXTMENU&&editMenu(h,l))return 0;
    if((m==WM_PAINT||m==WM_PRINTCLIENT)&&GetFocus()!=h&&
       !(GetWindowLongW(h,GWL_STYLE)&(ES_MULTILINE|ES_PASSWORD))&&!SendMessageW(h,EM_GETPASSWORDCHAR,0,0)){
        return render(h,m,w,[&](G& g,float W,float H,float s){
            wchar_t label[1024]{};GetWindowTextW(h,label,1024);
            g.Clear(tile());
            if(field==findField&&!*label)
                text(g,ui("Find",W>126?"搜索文档   Ctrl + F":"搜索文档","Find   Ctrl + F"),1,0,W-1,H,12,low(201));
            else if(*label){
                float inset=1.f;
                text(g,label,inset,0,W-inset*2,H,13.f,IsWindowEnabled(h)?fg():low(),false,field==pageField);
            }
        });
    }
    auto result=DefSubclassProc(h,m,w,l);
    if(m==WM_KILLFOCUS||m==WM_SETFOCUS||m==WM_SETTEXT||m==WM_ENABLE)InvalidateRect(h,nullptr,FALSE);
    return result;
}
static bool warmSwatch(float ratio);
static void floatingGlyph(G& g,float x,float y,C col){
    box(g,x-8,y-6.5f,16,13,2.5f,ink(0,0),col);
    box(g,x-4.5f,y+2,9,2,1,col);
}
static void captureGlyph(G& g,float x,float y,C col,float a=7.5f){
    for(int i:{-1,1})for(int j:{-1,1}){
        stroke(g,x+a*i,y+a*j,x+(a-4)*i,y+a*j,col,1.4f);
        stroke(g,x+a*i,y+a*j,x+a*i,y+(a-4)*j,col,1.4f);
    }
    stroke(g,x-3,y,x+3,y,col,1.3f);
    stroke(g,x,y-3,x,y+3,col,1.3f);
}
// Keep the real toolbar HWND, its IME and keyboard focus. Only the soft rim
// lives in a click-through child; scrolling never re-rasterizes the shadow.
struct DockRim {
    HWND layer=nullptr;
    Rect last{},clip{};
    int theme=-1,dpi=0;
    ~DockRim(){if(layer&&IsWindow(layer))DestroyWindow(layer);}
    void clear(HWND bar){
        if(layer)ShowWindow(layer,SW_HIDE);
        if(!last.IsEmpty())SetWindowRgn(bar,nullptr,TRUE);
        last={};clip={};theme=-1;
    }
    void sync(MainWindow* win,float fold){
        HWND bar=win->hwndReBar;
        RECT rect{};GetWindowRect(bar,&rect);
        MapWindowPoints(nullptr,win->hwndFrame,(POINT*)&rect,2);
        Rect bounds=ToRect(rect);
        if(bounds.IsEmpty())return;
        int current=DpiGet(bar);
        float s=current/96.f;
        // Retract toward the chevron, leaving the bottom of the page readable.
        int inset=px(9*s*fold),cut=std::max(0,px((bounds.dy-32*s)*.5f*fold));
        int width=std::max(1,bounds.dx-px((bounds.dx-36*s)*fold));
        Rect local(bounds.dx-width-inset,cut,width,bounds.dy-2*cut);
        Rect shape=local;shape.Offset(bounds.x,bounds.y);
        bool resize=last.dx!=shape.dx||last.dy!=shape.dy||dpi!=current;
        bool refresh=resize||theme!=schemeIndex();
        if(last==shape&&clip==local&&!refresh)return;
        int radius=std::min(px(17*s),shape.dy/2);
        // The compact handle stays the same size when the document narrows,
        // but its hit region must still move with the right edge of the bar.
        if(clip!=local||resize){
            int x=local.x,y=local.y;
            HRGN mask=CreateRoundRectRgn(x,y,x+shape.dx+1,y+shape.dy+1,radius*2,radius*2);
            if(!mask)return;
            if(!SetWindowRgn(bar,mask,TRUE)){DeleteObject(mask);return;}
            clip=local;
        }
        last=shape;theme=schemeIndex();dpi=current;
        if(!layer)layer=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TRANSPARENT|WS_EX_LAYERED|WS_EX_NOPARENTNOTIFY,
            WC_STATICW,L"",WS_CHILD,0,0,0,0,win->hwndFrame,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!layer)return;
        int pad=px(13*s);
        if(refresh){
            // Render the two rounded ends and one repeatable column. Even at
            // 4K, resizing/folding never runs nine blends across the full bar.
            static Surface frame;
            int w=shape.dx+2*pad,h=shape.dy+2*pad;
            if((!frame.dc||frame.w<w||frame.h<h)&&!frame.init((w+255)&~255,(h+63)&~63)){
                ShowWindow(layer,SW_HIDE);theme=-1;return;
            }
            int mid=std::min(pad+radius+3,(w-1)/2);
            {
                gp::Bitmap image(2*mid+1,h,frame.w*4,PixelFormat32bppPARGB,(BYTE*)frame.bits);
                G g(&image);prep(g,1);g.Clear(ink(0,0));
                auto border=[&](float extra,float drop,C color,C line=ink(0,0)){
                    box(g,pad-extra,pad-extra+drop,2*(mid-pad)+1+extra*2,shape.dy+extra*2,radius+extra,color,line);
                };
                for(int i=9;i>0;--i)border(i*s,2.5f*s,ink(0x120c24,(10-i)*(dark()?2:1)));
                // The anti-aliased rim covers the native control's binary edge.
                border(1.5f*s,0,panel(),fg(dark()?45:35));
                g.SetCompositingMode(gp::CompositingModeSourceCopy);
                border(-1.5f*s,0,ink(0,0));
            }
            for(int y=0;y<h;++y){
                auto row=frame.bits+frame.w*y;
                memmove(row+w-mid,row+mid+1,mid*sizeof(DWORD));
                std::fill(row+mid+1,row+w-mid,row[mid]);
            }
            POINT src{};SIZE sz{w,h};BLENDFUNCTION alpha{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
            if(!UpdateLayeredWindow(layer,nullptr,nullptr,&sz,frame.dc,&src,0,&alpha,ULW_ALPHA)){
                ShowWindow(layer,SW_HIDE);theme=-1;return;
            }
        }
        SetWindowPos(layer,bar,shape.x-pad,shape.y-pad,0,0,SWP_SHOWWINDOW|SWP_NOACTIVATE|SWP_NOSIZE);
    }
};
struct Dock {
    MainWindow* win=nullptr;
    Surface scratch;
    DockRim rim;
    bool floating=false,folding=false,collapsed=false;
    Spring fold{0,0,0,190};
    // Travel is the range of valid origins in frame coordinates. A fraction
    // survives DPI changes, closing the sidebar and resizing the document.
    Rect travel;
    Spring across{0,.5f,.5f,185},along{0,1,1,185};
    Point pressAt;
    PointF pressOrigin;
    bool dragging=false,movePending=false;
    void loadPlacement(){
        auto prefs=gGlobalPrefs;
        if(!prefs)return;
        auto ratio=[](float value,float fallback){return value>=0&&value<=1?value:fallback;};
        across.move(ratio(prefs->floatingToolbarX,.5f),true);
        along.move(ratio(prefs->floatingToolbarY,1.f),true);
        collapsed=prefs->floatingToolbarCollapsed;
    }
    void saveOrigin(){
        auto prefs=gGlobalPrefs;
        if(!prefs||(prefs->floatingToolbarX==across.to&&prefs->floatingToolbarY==along.to))return;
        prefs->floatingToolbarX=across.to;
        prefs->floatingToolbarY=along.to;
        ScheduleSaveSettings();
    }
    Point origin()const{
        return {travel.x+px(travel.dx*std::clamp(across.val(),0.f,1.f)),
                travel.y+px(travel.dy*std::clamp(along.val(),0.f,1.f))};
    }
    Point pointer(LPARAM l)const{
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        MapWindowPoints(win->hwndToolbar,win->hwndFrame,&p,1);
        return {p.x,p.y};
    }
    void place(){
        movePending=across.running()||along.running();
        Point at=origin();
        int x=at.x+rim.clip.x,y=at.y+rim.clip.y;
        if(rim.last.x==x&&rim.last.y==y)return;
        // Move both siblings in one transaction. No toolbar re-layout,
        // bitmap allocation or re-render of the shadow while dragging.
        DeferWinPosHelper batch;
        constexpr UINT flags=SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOSIZE;
        batch.SetWindowPos(win->hwndReBar,nullptr,at.x,at.y,0,0,flags);
        if(rim.layer){
            int pad=DpiScale(win->hwndReBar,13);
            batch.SetWindowPos(rim.layer,nullptr,x-pad,y-pad,0,0,flags);
        }
        batch.End();
        rim.last.x=x;rim.last.y=y;
        UpdateWindow(win->hwndCanvas);
    }
    void resetOrigin(){
        bool snap=!Mo::animate(win->hwndToolbar,pulse);
        across.move(.5f,snap);along.move(1,snap);
        saveOrigin();
        place();
    }
    bool canDrag(int cmd)const{
        return floating&&(dragSurface(cmd)||(cmd==foldCell&&fold.to));
    }
    void beginDrag(LPARAM l){
        pressAt=pointer(l);
        pressOrigin={across.val(),along.val()};
        dragging=false;
    }
    void drag(LPARAM l,bool final){
        Point pt=pointer(l);
        int dx=pt.x-pressAt.x,dy=pt.y-pressAt.y;
        bool first=!dragging;
        if(first&&std::max(abs(dx),abs(dy))<DpiScale(win->hwndToolbar,3))return;
        dragging=true;
        // Preserve the untouched axis exactly, even with an odd pixel range.
        if(travel.dx)across.move(std::clamp(pressOrigin.x+float(dx)/travel.dx,0.f,1.f),true);
        if(travel.dy)along.move(std::clamp(pressOrigin.y+float(dy)/travel.dy,0.f,1.f),true);
        // First and last samples are immediate. Coalesce high-rate mouse
        // input to the display clock between them.
        movePending=true;
        if(first||final||!Mo::animate(win->hwndToolbar,pulse))place();
        if(final)saveOrigin();
    }
    bool editing()const{
        HWND focus=GetFocus();
        return focus&&(focus==win->hwndPageEdit||focus==win->hwndFindEdit);
    }
    void toggleFold(){
        collapsed=!fold.to;
        if(gGlobalPrefs&&gGlobalPrefs->floatingToolbarCollapsed!=collapsed){
            gGlobalPrefs->floatingToolbarCollapsed=collapsed;
            ScheduleSaveSettings();
        }
        retract(collapsed);
    }
    void retract(bool hide,bool snap=false){
        if(!floating||(!snap&&fold.to==float(hide)))return;
        if(hide&&editing())SetFocus(win->hwndFrame);
        cancelTip();
        fold.move(hide?1.f:0.f,snap);
        folding=fold.running();
        if(folding&&!Mo::animate(win->hwndToolbar,pulse)){fold.move(fold.to,true);folding=false;}
        if(!folding)rim.sync(win,fold.to);
        InvalidateRect(win->hwndToolbar,nullptr,FALSE);
    }
    static constexpr int capacity=40;
    Cell cells[capacity]{};int n=0,hot=0,down=0;
    Spring progress;
    HoverItems<capacity> hover,pressed;
    DockBand bands[capacity]{};
    int index(int cmd){
        auto c=get(cmd);
        return c?(int)(c-cells):-1;
    }
    // A moving highlight can cross every cell of its own button group.
    // Invalidate that group (including spring overshoot), not the whole dock.
    void invalidateBand(int i){
        if(i<0)return;
        int first=cells[i].band,last=i;
        while(last+1<n&&cells[last+1].band==first)++last;
        bands[first].dirty=true;
        HWND h=win->hwndToolbar;
        float s=scale(h);
        RECT r{px((cells[first].x-12)*s),0,px((cells[last].x+cells[last].w+12)*s),ClientRect(h).dy};
        InvalidateRect(h,&r,FALSE);
    }
    void updateCells(int old,int next){
        invalidateBand(old);
        if(next>=0&&(old<0||cells[old].band!=cells[next].band))invalidateBand(next);
        Mo::animate(win->hwndToolbar,pulse);
    }
    void setHot(int cmd){
        int old=index(hot),next=index(cmd);
        hover.change(old,next);
        if(old>=0)bands[cells[old].band].left.hide();
        if(next>=0&&cmd!=pageCell&&cmd!=findCell)bands[cells[next].band].show(cells[next]);
        hot=cmd;
        updateCells(old,next);
    }
    void pressCell(int cmd){
        if(cmd==down)return;
        int old=index(down),next=index(cmd);
        pressed.change(old,next);down=cmd;
        updateCells(old,next);
    }
    bool progressMoving=false;
    bool tick(HWND h){
        bool active=false;
        if(movePending)place();
        double now=nowMs();
        for(int i=0;i<n;i++)if(bands[i].dirty){
            auto& band=bands[i];
            invalidateBand(i);
            band.dirty=band.tick(now);
            for(int j=i;j<n&&cells[j].band==i;j++)
                band.dirty|=hover.items[j].running()||pressed.items[j].running();
            active|=band.dirty;
        }
        if(progressMoving){
            RECT strip{};GetClientRect(h,&strip);
            strip.top=std::max(0L,strip.bottom-DpiScale(h,3));
            InvalidateRect(h,&strip,FALSE);
            progressMoving=progress.running();
        }
        if(folding){
            folding=fold.running();
            rim.sync(win,folding?fold.val():fold.to);
            InvalidateRect(h,nullptr,FALSE);
        }
        return active||progressMoving||folding||movePending;
    }
    float start[8]{},end[8]{};int groups=0;
    HWND tip=nullptr;HFONT font=nullptr;float prevW=0;
    int fontDpi=0,editHeight=0;
    void updateFont(HWND h,int dpi){
        if(font&&fontDpi==dpi)return;
        int size=MulDiv(13,dpi,96);
        HFONT next=CreateFontW(-size,0,0,0,FW_MEDIUM,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,uiFace);
        if(!next){if(!font)editHeight=size+3;return;}
        HDC dc=GetDC(h);
        auto old=SelectObject(dc,next);
        TEXTMETRICW tm{};
        editHeight=GetTextMetricsW(dc,&tm)?tm.tmHeight+1:size+3;
        SelectObject(dc,old);ReleaseDC(h,dc);
        for(HWND edit:{win->hwndPageEdit,win->hwndFindEdit})
            SendMessageW(edit,WM_SETFONT,(WPARAM)next,TRUE);
        if(font)DeleteObject(font);
        font=next;fontDpi=dpi;
    }
    void cancelTip(){
        KillTimer(win->hwndToolbar,pulse+2);KillTimer(win->hwndToolbar,pulse+1);if(tip&&IsWindow(tip))DestroyWindow(tip);tip=nullptr;
    }
    void showTip(){
        auto c=get(hot);if(!c||!c->tip[0]||down||transitioning())return;
        HWND h=win->hwndToolbar;POINT mouse{};GetCursorPos(&mouse);
        if(WindowFromPoint(mouse)!=h)return;
        float s=scale(h);auto r=WindowRect(h),frame=WindowRect(win->hwndFrame);
        // Cell tips are literals or retained by the translation cache.
        auto title=hot==foldCell&&fold.to?ui("Expand toolbar","展开工具栏","Expand toolbar"):c->tip;
        if(hot==markerCell&&win->CurrentTab())title=textMarkLabel(win->CurrentTab()->tools.textMark);
        int width=px(24*s)+HwndMeasureText(h,ToUtf8Temp(title),font).dx,height=px(32*s);
        int x=std::max(frame.x+12,std::min(r.x+px((c->x+c->w*.5f)*s)-width/2,frame.x+frame.dx-width-12)),y=r.y+r.dy+4;
        if(floating){
            auto canvas=WindowRect(win->hwndCanvas);
            int gap=px(6*s);
            y=r.y+r.dy/2>=canvas.y+canvas.dy/2?r.y-height-gap:r.y+r.dy+gap;
        }
        tip=surfaceWnd(win->hwndFrame,L"MoPDF.Hint",hintProc,const_cast<wchar_t*>(title),x,y,width,height,WS_EX_LAYERED|WS_EX_TRANSPARENT);
        if(tip){
            mountGlass(tip,win->hwndFrame,9);ShowWindow(tip,SW_SHOWNOACTIVATE);
            SetTimer(h,pulse+2,3500,nullptr);
        }
    }
    Cell* get(int cmd){for(int i=0;i<n;i++)if(cells[i].cmd==cmd)return cells+i;return nullptr;}
    bool enabled(int cmd){
        if(cmd==CmdCaptureRegion)return canCaptureRegion(win);
        if(directMark(cmd))return cmd==firstMarkCell||HasPermission(Perm::CopySelection);
        if(cmd==undoCell)return canMark(win)&&CanUndoAnnotation(win->AsFixed()->GetEngine());
        if(cmd==redoCell)return canMark(win)&&CanRedoAnnotation(win->AsFixed()->GetEngine());
        if(cmd==CmdSaveAnnotations)return GetWindowTextLengthW(win->hwndTbWarningMsg)>0;
        if(cmd<=0||cmd==CmdFindFirst||cmd==CmdZoomCustom||cmd==CmdCommandPalette||cmd==CmdSelectNextTheme)return true;
        LRESULT state=SendMessageW(win->hwndToolbar,TB_GETSTATE,cmd,0);
        return state==-1||((state&TBSTATE_ENABLED)&&!(state&TBSTATE_HIDDEN));
    }
    int hit(float x,float y,float h){
        if(floating&&fold.to){
            auto grip=get(foldCell);
            return grip&&fabsf(x-grip->x-grip->w/2)<=18&&fabsf(y-h*.5f)<=16?foldCell:0;
        }
        if(fabsf(y-h*.5f)<=19){
            for(int i=0;i<n;i++){
                auto& c=cells[i];
                // Disabled controls still own their space. Only gaps and padding drag.
                if(x>=c.x&&x<c.x+c.w)return enabled(c.cmd)?c.cmd:0;
            }
        }
        return floating?blankCell:0;
    }
    void layout(){
        HWND hwnd=win->hwndToolbar;
        if(!hwnd||!win->hwndPageEdit||!win->hwndFindEdit)return;
        int dpi=DpiGet(hwnd);
        float s=dpi/96.f;Rect r=ClientRect(hwnd);float full=r.dx/s;
        if(full<20)return;
        // Reserve the end controls before fitting optional commands.
        bool capture=dockChecked(dockCapture);
        float W=full-(capture?34:0)-(floating?30:0);
        bool changed=fontDpi!=dpi;
        updateFont(hwnd,dpi);
        int prevCount=n;n=groups=0;
        bool dirty=GetWindowTextLengthW(win->hwndTbWarningMsg)>0,tools=canMark(win);
        bool slim=tools&&W<850;
        float x=floating?5.f:W>680?(slim?10.f:14.f):6.f;
        float gap=W>760&&!slim?8.f:5.f;
        auto add=[&](int id,int ico,const wchar_t* title,float w=34.f){
            // A single moving highlight for adjacent actions. Never travel
            // through the page editor, search field or another button group.
            int band=n;
            if(n&&cells[n-1].x+cells[n-1].w==x&&((cells[n-1].cmd>0&&id>0)||
               (penCellId(cells[n-1].cmd)&&penCellId(id))))band=cells[n-1].band;
            changed|=cells[n].cmd!=id||cells[n].x!=x||cells[n].w!=w;
            cells[n++]={id,ico,x,w,title,band};x+=w;
        };
        auto begin=[&](){start[groups]=x;x+=3;};
        auto finish=[&](){x+=3;end[groups++]=x;x+=gap;};
        if(floating){
            add(gripCell,0,ui("Move toolbar","拖动工具栏 · 双击恢复底部居中","Drag toolbar · Double-click to reset"),26);
            x+=3;
        }
        int count=win->ctrl?win->ctrl->PageCount():0;
        float step=slim?25.f:30.f;
        auto dm=win->AsFixed();
        bool reverse=dm&&dm->IsComic()&&dm->GetDisplayR2L();
        auto arrow=[&](bool left){
            bool prev=left!=reverse;
            add(prev?CmdGoToPrevPage:CmdGoToNextPage,left?0xe76b:0xe76c,
                prev?ui("Previous Page","上一页","Previous page"):ui("Next Page","下一页","Next page"),step);
        };
        int digits=1;
        for(int value=count;value>=10;value/=10)++digits;
        float pageWidth=std::max(slim?33.f:38.f,10.f+9.f*digits);
        float totalWidth=std::max(slim?34.f:37.f,15.f+9.f*digits);
        bool fullscreen=W>500&&dockChecked(dockFullscreen),theme=W>250&&dockChecked(dockTheme);
        float right=W-12-(theme?36:0)-(fullscreen?36:0);
        constexpr float toolMenuWidth=40;
        float toolFloor=tools?toolMenuWidth+12:0;
        float nav=6+2*step+pageWidth+totalWidth+gap;
        float fileStart=x;
        if(W>(floating?465:490)){
            if(dockChecked(dockOpen))add(CmdOpenFile,0xe8b7,ui("Open","打开文件   Ctrl + O","Open   Ctrl + O"));
            if((dirty||tools)&&dockChecked(dockSave))
                add(CmdSaveAnnotations,0xe74e,ui("Save annotations","保存标注   Ctrl + Shift + S","Save annotations   Ctrl + Shift + S"));
            if(dockChecked(dockPrint)&&right-x>=toolFloor+nav+108)
                add(CmdPrint,0xe749,ui("Print","打印   Ctrl + P","Print   Ctrl + P"));
        }
        if(dockChecked(dockOutline)&&W>316&&right-x>=toolFloor+nav+108)
            add(CmdToggleBookmarks,0xe8fd,ui("Bookmarks","文档目录   F12","Outline   F12"));
        if(x!=fileStart)x+=gap;
        // Measure once, then emit the same reading group on either side of
        // the pens. Changing order must never make controls disappear.
        float budget=right-x-toolFloor;
        bool total=budget>=nav+69;
        bool pageArrows=budget>=nav-totalWidth+69;
        bool page=budget>=pageWidth+6+gap+69;
        if(!total)nav-=totalWidth;
        if(!pageArrows)nav-=2*step;
        if(!page)nav=0;
        budget-=nav;
        float zoomWidth=slim?60.f:73.f;
        bool zoomButtons=W>(count>999?436:415)&&budget>=74+zoomWidth+gap;
        float zoom=zoomButtons?74+zoomWidth+gap:budget>=69?69.f:0.f;
        budget-=zoom;
        bool gear=dockChecked(dockSettings)&&budget>=(floating?36:43);
        if(gear){right-=36;budget-=36;}
        bool search=NeedsFindUI(win);
        // Keep text markup, insert text and shapes within one click before
        // spending extra space on page fitting and rotation shortcuts.
        float extra=budget+toolFloor-(tools?8*31+6+gap:0)-(search?47:0);
        bool fit=dockChecked(dockFit)&&!win->AsChm()&&extra>=74+gap;
        float view=fit?74+gap:0;
        int turns=0;
        if(dockChecked(dockRotate)&&!win->AsChm()){
            float left=extra-(fit?view:6+gap);
            turns=left>=68?2:left>=34?1:0;
            if(turns)view=(fit?view:6+gap)+34*turns;
        }
        auto reading=[&](){
            if(page){
                begin();
                if(pageArrows)arrow(true);
                add(pageCell,0,L"",pageWidth);
                if(total)add(totalCell,0,ui("Go to page","跳转到页   Ctrl + G","Go to page   Ctrl + G"),totalWidth);
                if(pageArrows)arrow(false);
                finish();
            }
            if(zoomButtons){
                begin();add(CmdZoomOut,0xe738,ui("Zoom Out","缩小   Ctrl + −","Zoom out   Ctrl + −"));
                add(CmdZoomCustom,0,ui("Zoom","缩放与适配","Zoom & fit"),zoomWidth);
                add(CmdZoomIn,0xe710,ui("Zoom In","放大   Ctrl + +","Zoom in   Ctrl + +"));finish();
            }else if(zoom)add(CmdZoomCustom,0,ui("Zoom","缩放","Zoom"),zoom);
            if(view){
                begin();
                if(fit){
                    add(CmdZoomFitWidthAndContinuous,0xe9a6,ui("Fit Width","适合宽度，连续阅读","Fit width"));
                    add(CmdZoomFitPageAndSinglePage,0xe9a7,ui("Fit Page","整页阅读","Fit page"));
                }
                if(turns==2)add(CmdRotateLeft,0xe7ad,ui("Rotate Left","向左旋转","Rotate left"));
                if(turns)add(CmdRotateRight,0xe7ad,ui("Rotate Right","向右旋转","Rotate right"));
                finish();
            }
        };
        float toolSpace=right-x-nav-zoom-view;
        bool pensFirst=tools&&dockChecked(dockPensFirst);
        if(!pensFirst)reading();
        if(tools&&toolSpace>=toolFloor){
            float findBudget=toolSpace>=10*31+6+gap+126?126.f:47.f;
            float room=toolSpace-(search?findBudget:0)-6-gap;
            // The single selector becomes four direct buttons when the search
            // field and every other annotation command already have room.
            constexpr int extraMarks=undoCell-firstMarkCell-1;
            bool expandMarks=room>=(10+extraMarks)*31;
            int slots=std::clamp((int)(room/31.f),0,10);
            auto handTip=ui("Hand tool","手形工具 · 拖动页面，双击笔迹或图形进行调整","Hand tool · Pan or double-click a drawing to edit");
            if(slots>=2){
                float units=slots==4?3.5f:float(slots+(expandMarks?extraMarks:0));
                float width=std::min(35.f,room/units);
                begin();
                if(slots>=9)add(undoCell,0xe7a7,ui("Undo","撤销标注   Ctrl + Z","Undo annotation   Ctrl + Z"),width);
                if(slots>=10)add(redoCell,0xe7a6,ui("Redo","重做标注   Ctrl + Shift + Z","Redo annotation   Ctrl + Shift + Z"),width);
                add(handCell,0,handTip,width);
                if(expandMarks){
                    for(int mark=firstMarkCell;mark<undoCell;mark++)
                        add(mark,0,textMarkLabel(mark-firstMarkCell),width);
                }else if(slots>=3)add(markerCell,0xe7e6,ui("&Highlight","荧光笔","Highlighter"),width);
                if(slots>=4)add(markerOptions,0xe70d,ui("Text markup","文字标记与样式","Text markup & style"),width*.5f);
                if(slots>=5)add(penCell,0xe70f,ui("Draw","绘制","Draw"),width);
                if(slots>=5)add(penOptions,0xe70d,ui("Pen color","画笔样式","Pen options"),width*.5f);
                if(slots>=6)add(eraserCell,0xe75c,ui("Eraser","橡皮擦 · 笔迹、文字标记、图形和便笺","Erase ink, markup, shapes and notes"),width);
                if(slots>=7)add(writeCell,0xe8d2,ui("&Free Text","添加文字","Add text"),width);
                if(slots>=8)add(shapeCell,0xe7a8,ui("Shapes","图形与便笺","Shapes and notes"),width);
                if(slots>=10)add(libraryCell,0xe8fd,ui("Annotations","管理标注","Manage annotations"),width);
                if(slots<10)add(toolsCell,0xe712,ui("Annotations","更多标注工具","More tools"),width);
                finish();
            }else{
                add(toolsCell,0xe70f,ui("Annotations","标注工具","Annotation tools"),toolMenuWidth);
                x+=6;
            }
        }
        if(pensFirst)reading();
        float space=right-x-12;
        if(search&&space>104){
            float size=std::min(294.f,space);x=right-size-8;begin();
            bool aa=size>218,arrows=size>175;
            add(findCell,0xe721,ui("Find","查找   Ctrl + F","Find   Ctrl + F"),size-6-(aa?34:0)-(arrows?54:0));
            if(aa)add(CmdFindToggleMatchCase,0,ui("&Match case","区分大小写","Match case"));
            if(arrows){add(CmdFindPrev,0xe70e,ui("Find Previous","上一项","Previous match"),27);add(CmdFindNext,0xe70d,ui("Find Next","下一项","Next match"),27);}
            finish();
        }else if(search&&space>31){x=right-40;add(CmdFindFirst,0xe721,L"Ctrl + F");}
        x=std::max(0.f,right);
        if(capture)add(CmdCaptureRegion,0xe722,ui("Capture region","区域截图   Ctrl + Shift + C","Capture region   Ctrl + Shift + C"));
        if(gear)add(CmdCommandPalette,0xe713,ui("&Settings","设置   Ctrl + K","Settings   Ctrl + K"),36);
        if(theme)add(CmdSelectNextTheme,dark()?0xe706:0xe708,ui("Select next theme","切换明暗主题","Switch theme"),36);
        if(fullscreen)add(CmdToggleFullscreen,0xe740,ui("Toggle Fullscreen","全屏   F11","Fullscreen   F11"),36);
        if(floating)add(foldCell,0xe70d,ui("Collapse toolbar","收起工具栏","Collapse toolbar"),30);
        if(changed||prevCount!=n){
            for(auto& b:bands)b={};
            hover={};pressed={};hot=down=0;cancelTip();
            if(GetCapture()==hwnd)ReleaseCapture();
        }
        auto position=[&](int id,HWND edit){
            Cell* c=get(id);
            if(c){
                int dx=id==pageCell?3:32;
                int eh=editHeight;
                int X=px((c->x+dx)*s),Y=(r.dy-eh)/2,cw=px((c->w-dx-3)*s);
                RECT er{};GetWindowRect(edit,&er);MapWindowPoints(nullptr,hwnd,(POINT*)&er,2);
                if(er.left!=X||er.top!=Y||er.right-er.left!=cw||er.bottom-er.top!=eh)
                    SetWindowPos(edit,nullptr,X,Y,cw,eh,SWP_NOACTIVATE|SWP_NOZORDER);
            }
            if(!c&&GetFocus()==edit)SetFocus(win->hwndFrame);
            if(!!(GetWindowLongW(edit,GWL_STYLE)&WS_VISIBLE)!=!!c)ShowWindow(edit,c?SW_SHOWNA:SW_HIDE);
        };
        position(pageCell,win->hwndPageEdit);position(findCell,win->hwndFindEdit);
        if(!floating){
            float target=count?win->ctrl->CurrentPageNo()/(float)count:0;
            progress.move(target,prevW==0);prevW=W;
            progressMoving=progress.running();
            if(progressMoving)Mo::animate(hwnd,pulse);
        }
        InvalidateRect(hwnd,nullptr,FALSE);
    }
    void paintProgress(G& g,float W,float H){
        if(floating)return;
        stroke(g,0,H-.5f,W,H-.5f,rule());
        float p=progress.val();
        if(p>0)stroke(g,0,H-1,W*p,H-1,violet(165),1.6f);
    }
    void paint(G& g,float W,float H,float s,const RECT* dirty){
        float mid=H/2;g.Clear(panel());
        if(floating&&fold.to&&!folding){
            float cx=W-27;
            int pos=index(foldCell);
            float over=pos>=0?hover.tint(pos):0;
            box(g,cx-16,mid-15,32,30,14,violet(px(36*over)));
            symbol(g,0xe70e,cx,mid-1.5f*over,14,violet());
            return;
        }
        if(dirty&&dirty->top>=px((H-3)*s)){paintProgress(g,W,H);return;}
        auto visible=[&](float x,float w){return !dirty||((x+w+3)*s>dirty->left&&(x-3)*s<dirty->right);};
        for(int i=0;i<groups;i++){
            float x=start[i],w=end[i]-x;
            if(!visible(x,w))continue;
            bool focus=false;
            for(int id:{pageCell,findCell}){
                Cell* c=get(id);
                if(c&&c->x>=x&&c->x<end[i]&&GetFocus()==(id==findCell?win->hwndFindEdit:win->hwndPageEdit))focus=true;
            }
            box(g,x,mid-16,w,36,12,ink(0x000000,dark()?38:10));
            box(g,x,mid-18,w,36,12,tile(),focus?violet(175):rule());
        }
        for(int i=0;i<n;i++){
            if(cells[i].band!=i)continue;
            auto& band=bands[i];float a=band.left.opacity.val();
            if(a<=0||!visible(band.left.position.value,band.width.value))continue;
            auto& x=band.left.position;
            float stretch=std::min(1.f,fabsf(x.speed)/1150.f);
            float inset=1+(1-a)*2-stretch;
            box(g,x.value+inset,mid-15+stretch,band.width.value-2*inset,30-2*stretch,9,violet(px(32*a)));
        }
        for(int i=0;i<n;i++){
            auto& c=cells[i];int cmd=c.cmd;float cx=c.x+c.w*.5f;
            if(!visible(c.x,c.w))continue;
            bool on=cmd==CmdToggleBookmarks?win->tocVisible:
             (cmd==CmdFindToggleMatchCase||cmd==CmdZoomFitWidthAndContinuous||cmd==CmdZoomFitPageAndSinglePage)&&
             SendMessageW(win->hwndToolbar,TB_ISBUTTONCHECKED,cmd,0);
            if(penCellId(cmd)&&win->CurrentTab()){
                auto& tools=win->CurrentTab()->tools;
                int current=tools.mode;
                if(current==markerCell&&get(firstMarkCell))current=firstMarkCell+tools.textMark;
                on=cmd==current||(cmd==toolsCell&&current!=0&&!get(current));
            }
            bool ok=enabled(cmd);
            float t=hover.tint(i),push=pressed.tint(i),inset=1.6f*push;
            int tone=px(t*8)*255/8;
            C col=!ok?low(105):on?violet():ink(blend(colors().fg,colors().accent,tone),224+tone*31/255);
            if(cmd!=pageCell&&cmd!=findCell){
                if(on||push>0)box(g,c.x+1+inset,mid-15+inset,c.w-2-2*inset,30-2*inset,9,
                    on?ink(blend(colors().active,colors().accent,px(20*t+12*push))):violet(px(26*push)));
            }
            if(cmd==pageCell)continue;
            if(cmd==totalCell){
                wchar_t total[48];swprintf_s(total,L"/ %d",win->ctrl?win->ctrl->PageCount():0);
                text(g,total,c.x,mid-15,c.w,30,13,low(),false,true,true);continue;
            }
            if(cmd==CmdZoomCustom){
                float z=win->ctrl?win->ctrl->GetZoomVirtual(true):100;
                wchar_t label[32];swprintf_s(label,L"%d%%",px(z));
                text(g,label,c.x,mid-15,c.w-15,30,13,col,true,true,true);
                symbol(g,0xe70d,c.x+c.w-10,mid+1.8f*t,10,ink(blend(colors().low,colors().accent,tone)));continue;
            }
            if(cmd==findCell){symbol(g,0xe721,c.x+15,mid,15,GetFocus()==win->hwndFindEdit?violet():low());continue;}
            if(cmd==CmdFindToggleMatchCase){text(g,L"Aa",c.x,mid-15,c.w,30,14,col,true,true,true);continue;}
            if(cmd==CmdCaptureRegion){
                captureGlyph(g,cx,mid,col,7.5f-push+1.1f*t);
                continue;
            }
            if(cmd==gripCell){
                float step=5.3f+.55f*t-.55f*push,r=1.48f+.12f*t;
                gp::SolidBrush dot(ink(blend(colors().low,colors().accent,tone),202+tone/5));
                for(int j=-1;j<=1;++j)for(int k:{-1,1})
                    g.FillEllipse(&dot,cx+k*.5f*step-r,mid+j*step-r,2*r,2*r);
                continue;
            }
            if(cmd==foldCell){
                auto old=g.Save();
                g.TranslateTransform(cx,mid+1.4f*t);g.RotateTransform(90.f+180.f*fold.val());
                chevron(g,0,0,col,1.5f);g.Restore(old);continue;
            }
            if(cmd==CmdSaveAnnotations&&ok){
                col=violet();
                box(g,cx+5,mid-11,7,7,3.5f,panel());
                box(g,cx+6,mid-10,5,5,2.5f,ink(dark()?0xffba62:0xe48021));
            }
            if(penCellId(cmd)&&win->CurrentTab()){
                drawTool(g,win->CurrentTab()->tools,cmd,cx,mid,c.w,col,t);
                if(on)box(g,c.x+4,mid+13,c.w-8,2,1,violet());
                continue;
            }
            if(cmd==CmdZoomFitWidthAndContinuous||cmd==CmdZoomFitPageAndSinglePage){
                bool width=cmd==CmdZoomFitWidthAndContinuous;float a=width?8.f:6.f,b=width?6.f:8.f;
                box(g,cx-a,mid-b,a*2,b*2,2,ink(0,0),col);
                if(width){stroke(g,cx-5,mid,cx+5,mid,col);for(int j:{-1,1})for(int k:{-1,1})stroke(g,cx+5*j,mid,cx+3*j,mid+k*2,col);}
                else {stroke(g,cx-3,mid-2,cx+3,mid-2,col);stroke(g,cx-3,mid+1,cx+1,mid+1,col);}
                continue;
            }
            if(cmd==CmdSelectNextTheme)c.icon=dark()?0xe706:0xe708;
            auto state=g.Save();
            if(cmd==CmdRotateLeft){g.TranslateTransform(cx*2,0);g.ScaleTransform(-1,1);}
            bool page=cmd==CmdGoToNextPage||cmd==CmdGoToPrevPage,find=cmd==CmdFindPrev||cmd==CmdFindNext;
            float offset=(c.icon==0xe76b||cmd==CmdFindPrev?-1.9f:1.9f)*t;
            symbol(g,c.icon,cx+(page?offset:0),mid+(find?offset:0),(page||find?12.f:16.f)-px(push*3)*.5f,col);
            g.Restore(state);
        }
        paintProgress(g,W,H);
    }
};
static Dock* dock(HWND h){return (Dock*)GetPropW(h,L"Mo.Dock");}
static void customizeDock(Dock* d,POINT pt){
    auto menu=CreatePopupMenu();
    if(!menu)return;
    d->cancelTip();
    d->setHot(0);
    auto h=d->win->hwndToolbar;
    auto bar=WindowRect(h);
    if(pt.x==-1&&pt.y==-1)pt.x=bar.x+DpiScale(h,8);
    pt.y=bar.y+bar.dy-1;
    auto add=[&](DockOption item,const wchar_t* title){
        AppendMenuW(menu,MF_STRING|(dockChecked(item)?MF_CHECKED:0),item,title);
    };
    add(dockOpen,ui("Open","打开文件"));
    add(dockSave,ui("Save annotations","保存标注"));
    add(dockPrint,ui("Print","打印"));
    add(dockOutline,ui("Bookmarks","文档目录"));
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(dockFit,ui("Page fitting","页面适配"));
    add(dockRotate,ui("Rotate","旋转页面"));
    add(dockCapture,ui("Capture region","区域截图"));
    add(dockSettings,ui("&Settings","设置","Settings"));
    add(dockTheme,ui("Switch theme","切换明暗主题"));
    add(dockFullscreen,ui("Toggle Fullscreen","全屏","Fullscreen"));
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(dockPensFirst,ui("Annotation tools first","标注工具靠左"));
    add(dockReset,ui("Restore defaults","恢复默认布局"));
    int cmd=popup(d->win,menu,pt.x,pt.y,dockMenu,0,ui("Customize toolbar","自定义工具栏"));
    DestroyMenu(menu);
    // Only the native TrackPopupMenu fallback returns an item. The themed
    // menu applies each check immediately and stays open for more changes.
    if(cmd&&dock(h)==d)applyDockOption(cmd);
}
static POINT themeOrigin(MainWindow* win){
    HWND h=win->hwndToolbar;auto d=dock(h);Cell* c=d?d->get(CmdSelectNextTheme):nullptr;
    POINT pt={c?px((c->x+c->w/2)*scale(h)):0,ClientRect(h).dy/2};ClientToScreen(h,&pt);return pt;
}
static void doCell(Dock* d,int cmd){
    auto win=d->win;HWND h=win->hwndToolbar;auto c=d->get(cmd);if(!c)return;
    if(cmd==foldCell){d->toggleFold();return;}
    if(penCellId(cmd)){
        POINT pt{px((c->x+c->w/2-95)*scale(h)),ClientRect(h).dy-3};ClientToScreen(h,&pt);
        choosePen(win,cmd,pt);return;
    }
    if(cmd==pageCell||cmd==findCell){
        HWND e=cmd==pageCell?win->hwndPageEdit:win->hwndFindEdit;
        SetFocus(e);SendMessageW(e,EM_SETSEL,0,-1);return;
    }
    if(cmd==totalCell)cmd=CmdGoToPage;
    if(cmd==CmdZoomCustom){
        POINT pt{px((c->x-36)*scale(h)),ClientRect(h).dy-4};ClientToScreen(h,&pt);
        HMENU menu=CreatePopupMenu();
        auto add=[&](int id,const wchar_t* title){AppendMenuW(menu,MF_STRING,id,title);};
        add(CmdZoomFitPage,ui("Fit Page","适合整页","Fit page"));add(CmdZoomFitWidth,ui("Fit Width","适合宽度","Fit width"));
        add(CmdZoomFitContent,ui("Fit Content","适合内容","Fit content"));AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        add(CmdZoom50,L"50%");add(CmdZoom100,L"100%");add(CmdZoom125,L"125%");add(CmdZoom150,L"150%");add(CmdZoom200,L"200%");add(CmdZoom400,L"400%");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);add(CmdZoomCustom,ui("Custom &Zoom...","自定义缩放…","Custom zoom…"));
        cmd=popup(win,menu,pt.x,pt.y,2);DestroyMenu(menu);
        if(!cmd||dock(h)!=d||!IsMainWindowValid(win))return;
    }
    if(cmd==CmdCommandPalette||cmd==CmdGoToPage)fromButton(win->hwndFrame,c->w-2,30,9);
    if(cmd>0)PostMessageW(win->hwndFrame,WM_COMMAND,cmd,(LPARAM)h);
}
static LRESULT CALLBACK dockProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
    auto d=(Dock*)data;
    switch(m){
        case WM_ERASEBKGND:return TRUE;
        case WM_CONTEXTMENU:
            if((HWND)w!=h)break;
            if(!d->down)customizeDock(d,{GET_X_LPARAM(l),GET_Y_LPARAM(l)});
            return 0;
        case WM_RBUTTONDOWN:return 0;
        case WM_RBUTTONUP:{
            POINT at{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            ClientToScreen(h,&at);
            if(!d->down)customizeDock(d,at);
            return 0;
        }
        case dockEditFocus:
            // Ctrl+G/F borrows the full dock. Let focus settle between edit
            // fields before restoring the user's choice, without saving it.
            if(d->floating&&d->collapsed){
                if(w&&d->fold.to)d->retract(false,true);
                if(!w&&!d->down&&!d->editing())d->retract(true);
            }
            return 0;
        case WM_PAINT:case WM_PRINTCLIENT:{
            if(d->floating&&d->rim.theme!=schemeIndex())d->rim.sync(d->win,d->fold.val());
            RECT dirty{};
            bool partial=m==WM_PAINT&&GetUpdateRect(h,&dirty,FALSE);
            return render(h,m,w,[&](G& g,float W,float H,float s){d->paint(g,W,H,s,partial?&dirty:nullptr);},&d->scratch);
        }
        case WM_SIZE:case WM_DPICHANGED_AFTERPARENT:{
            auto v=DefSubclassProc(h,m,w,l);
            if(dock(h)!=d)return v;
            if(m==WM_DPICHANGED_AFTERPARENT){
                updateDockHeight(d->win);
                RelayoutWindow(d->win);
            }
            d->layout();return v;
        }
        case WM_MOUSEWHEEL:case WM_MOUSEHWHEEL:
            if(d->floating)return SendMessageW(d->win->hwndFrame,m,w,l);
            break;
        case WM_CTLCOLOREDIT:{
            HDC dc=(HDC)w;SetBkColor(dc,tile().ToCOLORREF());SetDCBrushColor(dc,tile().ToCOLORREF());
            SetTextColor(dc,fg().ToCOLORREF());return (LRESULT)GetStockObject(DC_BRUSH);
        }
        case WM_COMMAND:InvalidateRect(h,nullptr,FALSE);break;
        case WM_SHOWWINDOW:if(!w){d->cancelTip();if(d->hot)d->setHot(0);}break;
        case WM_TIMER:
        if(w==pulse+6){if(!warmSwatch(scale(h)))KillTimer(h,w);return 0;}
        if(w==pulse+1){KillTimer(h,w);d->showTip();return 0;}
        if(w==pulse+2){KillTimer(h,w);d->cancelTip();return 0;}
        if(w==pulse){
            if(!d->tick(h))Mo::stop(h,pulse);return 0;
        }break;
        case WM_CANCELMODE:
            if(GetCapture()==h)ReleaseCapture();
            break;
        case WM_CAPTURECHANGED:
            d->dragging=false;d->pressCell(0);
            if(d->collapsed&&!d->fold.to)PostMessageW(h,dockEditFocus,FALSE,0);
            return 0;
        case WM_SETCURSOR:
            if((HWND)w==h&&(dragSurface(d->hot)||d->dragging)){SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));return TRUE;}
            break;
        case WM_MOUSEMOVE:case WM_MOUSELEAVE:case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:case WM_LBUTTONUP:{
            if(d->canDrag(d->down)&&GetCapture()==h){
                if(m==WM_MOUSELEAVE)return 0;
                if(m==WM_MOUSEMOVE||m==WM_LBUTTONUP){
                    d->drag(l,m==WM_LBUTTONUP);
                    if(m==WM_MOUSEMOVE){
                        SetCursor(LoadCursorW(nullptr,IDC_SIZEALL));
                        return 0;
                    }
                    if(d->dragging||dragSurface(d->down)){
                        ReleaseCapture();
                        d->setHot(0);
                        return 0;
                    }
                }
            }
            float s=scale(h);int cmd=m==WM_MOUSELEAVE?0:d->hit(GET_X_LPARAM(l)/s,GET_Y_LPARAM(l)/s,ClientRect(h).dy/s);
            if(d->hot!=cmd){
                d->setHot(cmd);if(cmd)leave(h);
                d->cancelTip();if(cmd&&cmd!=blankCell)SetTimer(h,pulse+1,480,nullptr);
            }
            if(cmd)SetCursor(LoadCursorW(nullptr,dragSurface(cmd)?IDC_SIZEALL:IDC_HAND));
            if(m==WM_LBUTTONDOWN||m==WM_LBUTTONDBLCLK){
                d->cancelTip();
                if(cmd==gripCell&&m==WM_LBUTTONDBLCLK){d->setHot(0);d->resetOrigin();return 0;}
                d->pressCell(cmd);if(cmd)SetCapture(h);
                if(d->canDrag(cmd))d->beginDrag(l);
                if(cmd==CmdSelectNextTheme||cmd==CmdCommandPalette||cmd==libraryCell)
                    prepareTheme(d->win->hwndFrame);
                if(cmd==libraryCell)press.prepareBlur();
            }
            if(m==WM_LBUTTONUP){
                int prev=d->down;d->pressCell(0);if(GetCapture()==h)ReleaseCapture();
                InvalidateRect(h,nullptr,FALSE);if(cmd&&cmd==prev)doCell(d,cmd);
            }
            return 0;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(h,dockProc,id);RemovePropW(h,L"Mo.Dock");
            if(d->tip)DestroyWindow(d->tip);DeleteObject(d->font);delete d;break;
    }
    return DefSubclassProc(h,m,w,l);
}
void layoutDock(MainWindow* win){if(auto d=dock(win->hwndToolbar))d->layout();}
Rect floatingDockRect(MainWindow* win,Rect viewport){
    HWND frame=win->hwndFrame;
    int w=std::clamp(viewport.dx-std::max(DpiScale(frame,64),viewport.dx/8),1,DpiScale(frame,1432));
    int h=WindowRect(win->hwndReBar).dy;
    int side=std::min(DpiScale(frame,18),std::max(0,(viewport.dx-w)/2));
    int top=std::min(DpiScale(frame,18),std::max(0,viewport.dy-h));
    Rect travel(viewport.x+side,viewport.y+top,std::max(0,viewport.dx-w-2*side),
                std::max(0,viewport.dy-h-top-DpiScale(frame,24)));
    Point p(travel.x+travel.dx/2,travel.Bottom());
    if(auto d=dock(win->hwndToolbar)){
        d->travel=travel;
        p=d->origin();
    }
    return Rect(p,Size(w,h));
}
void syncDockFrame(MainWindow* win,bool floating){
    auto d=win->hwndToolbar?dock(win->hwndToolbar):nullptr;
    if(!d)return;
    if(d->floating!=floating){
        d->floating=floating;
        d->fold.move(floating&&d->collapsed&&!d->editing()?1.f:0.f,true);
        d->folding=false;d->cancelTip();
        d->movePending=false;d->dragging=false;
        d->progressMoving=false;d->prevW=0;
        if(GetCapture()==win->hwndToolbar)ReleaseCapture();
        if(!floating)d->rim.clear(win->hwndReBar);
        d->layout();
    }
    if(floating)d->rim.sync(win,d->fold.val());
}
void mountDock(MainWindow* win){
    HWND h=win->hwndToolbar;
    if(!h||dock(h))return;
    auto d=new Dock;d->win=win;d->loadPlacement();
    if(!SetPropW(h,L"Mo.Dock",d)||!SetWindowSubclass(h,dockProc,1,(DWORD_PTR)d)){
        RemovePropW(h,L"Mo.Dock");delete d;return;
    }
    for(HWND v:{win->hwndFindLabel,win->hwndPageLabel,win->hwndPageTotal,win->hwndPageBg,win->hwndFindBg,win->hwndTbWarningMsg})ShowWindow(v,SW_HIDE);
    SetWindowSubclass(win->hwndFindEdit,cueProc,42,findField);
    SetWindowSubclass(win->hwndPageEdit,cueProc,42,pageField);
    d->layout();SetTimer(h,pulse+6,45,nullptr);
}
}
