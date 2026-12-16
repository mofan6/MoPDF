namespace Mo {
static POINT themeOrigin(MainWindow*);
static void CALLBACK expirePress(HWND,UINT,UINT_PTR id,DWORD){
    if(press.timer==id)press.discard();
}
void prepareTheme(HWND frame){
    press.discard();
    if(depthOf(frame)||!motion()||!IsWindowVisible(frame)||IsIconic(frame))return;
    press.bounds=WindowRect(frame);press.owner=frame;press.scheme=schemeIndex();press.time=nowMs();
    if(!press.frame.snapshot(frame)||(press.timer=SetTimer(nullptr,0,550,expirePress))==0)press.discard();
}
struct Reveal {
    ThemeScene scene;
    FrameMask mask;
    Surface capture;
    HWND owner=nullptr;
    Rect bounds;
    double start=0;
    POINT pt{};
    bool fade=false;
    int limit=0;
};
static std::vector<HWND> reveals;
static bool transitioning(){return !reveals.empty();}
static void endTransition(){
    while(!reveals.empty()){
        auto h=reveals.back();reveals.pop_back();
        if(IsWindow(h))DestroyWindow(h);
    }
}
void handleRevealInput(UINT m){
    if(!transitioning())return;
    switch(m){
        case WM_KEYDOWN:case WM_SYSKEYDOWN:case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:case WM_MBUTTONDOWN:case WM_XBUTTONDOWN:case WM_NCLBUTTONDOWN:
        case WM_MOUSEWHEEL:case WM_MOUSEHWHEEL:case WM_POINTERDOWN:case WM_GESTURE:
        case WM_COMMAND:case WM_SYSCOMMAND:case WM_CLOSE:
            endTransition();break;
    }
}
static LRESULT CALLBACK revealProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto a=(Reveal*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(!a)return DefWindowProcW(h,m,w,l);
    if(m==WM_NCHITTEST)return HTTRANSPARENT;
    if(m==WM_ERASEBKGND)return TRUE;
    if(m==WM_TIMER){
        Rect r=WindowRect(a->owner);
        double t=(nowMs()-a->start)/(1000.*(a->fade?ThemeScene::fadeTime:ThemeScene::duration));
        if(t>=1||!IsWindowVisible(a->owner)||IsIconic(a->owner)||memcmp(&r,&a->bounds,sizeof(r))){DestroyWindow(h);return 0;}
        if(a->scene.playing)return 0;
        if(a->fade){SetLayeredWindowAttributes(h,0,(BYTE)px(255*(1-ease(t))),LWA_ALPHA);return 0;}
        double z=t*(1.14+t*(.72-.86*t));
        int rad=px((float)(a->limit*z)),x=a->pt.x,y=a->pt.y;
        HRGN full=a->mask.region(),hole=CreateEllipticRgn(x-rad,y-rad,x+rad,y+rad);
        CombineRgn(full,full,hole,RGN_DIFF);DeleteObject(hole);
        if(!SetWindowRgn(h,full,FALSE))DeleteObject(full);
        return 0;
    }
    if(m==WM_PAINT||m==WM_PRINTCLIENT){
        PAINTSTRUCT ps{};HDC out=m==WM_PAINT?BeginPaint(h,&ps):(HDC)w;
        if(!a->scene.attached)BitBlt(out,0,0,a->capture.w,a->capture.h,a->capture.dc,0,0,SRCCOPY);
        if(m==WM_PAINT)EndPaint(h,&ps);return 0;
    }
    if(m==WM_NCDESTROY){
        reveals.erase(std::remove(reveals.begin(),reveals.end(),h),reveals.end());
        SetWindowLongPtrW(h,GWLP_USERDATA,0);delete a;
    }
    return DefWindowProcW(h,m,w,l);
}
static void coverForTheme(HWND owner,POINT point,int limit,bool fade,bool accelerate,HWND above){
    auto a=new Reveal;a->owner=owner;a->bounds=WindowRect(owner);
    auto r=a->bounds;a->limit=limit;a->pt={point.x-r.x,point.y-r.y};a->fade=fade;
    auto cached=press.valid(owner,r)?&press.frame:retainedFrame(owner);
    if(!cached&&!a->capture.snapshot(owner)){delete a;return;}
    auto host=hostFor(owner);
    if(host&&!host->framed){
        a->mask.rect={0,0,r.dx,r.dy};a->mask.radius=px(host->radius*host->dpi);
    }else a->mask.init(owner,r);
    HWND layer=surfaceWnd(owner,host?L"MoPDF.SheetReveal":L"MoPDF.Reveal",revealProc,a,r.x,r.y,r.dx,r.dy,
        WS_EX_TRANSPARENT|(accelerate?WS_EX_NOREDIRECTIONBITMAP:WS_EX_LAYERED));
    if(!layer){delete a;return;}
    if(!accelerate||!a->scene.cover(layer,cached?*cached:a->capture,a->mask)){
        if(cached){
            if(!a->capture.init(r.dx,r.dy)){DestroyWindow(layer);return;}
            BitBlt(a->capture.dc,0,0,r.dx,r.dy,cached->dc,0,0,SRCCOPY);
        }
        auto clip=a->mask.region();
        if(!SetWindowRgn(layer,clip,FALSE))DeleteObject(clip);
        a->scene.detach();
        SetWindowLongW(layer,GWL_EXSTYLE,(GetWindowLongW(layer,GWL_EXSTYLE)&~WS_EX_NOREDIRECTIONBITMAP)|WS_EX_LAYERED);
        SetLayeredWindowAttributes(layer,0,255,LWA_ALPHA);
    }
    reveals.push_back(layer);
    SetWindowPos(layer,above,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
    UpdateWindow(layer);
}
void reveal(MainWindow* win,const char* theme,HWND origin,int x,int y){
    endTransition();
    HWND f=win->hwndFrame;
    removeExit(f);
    if(auto d=depthOf(f)){
        if(d->exiting)DestroyWindow(d->h);
        else{stop(d->h,depthClock);d->opacity(1);}
    }
    bool fade=false;
    if(theme)for(int i=0;i<schemeCount;i++)if(str::EqI(theme,schemes[i].key)){
        if(i==schemeIndex())return;
        fade=((i^schemeIndex())&1)==0;
        break;
    }
    std::vector<HWND> popups;
    for(auto host:hosts){
        if(host->child)continue;
        if(host->parent==f&&IsWindowVisible(host->h)&&!IsIconic(host->h)){
            host->finish();
            popups.push_back(host->h);
        }
    }
    if(motion()){
        POINT pt{};
        if(x<0&&origin&&origin==win->hwndToolbar)pt=themeOrigin(win);
        else if(x>=0){pt={x,y};ClientToScreen(origin,&pt);}
        else GetCursorPos(&pt);
        // A single circle in screen coordinates, even for a panel that extends
        // beyond the owner. Each visual clips its part of the same wave.
        int limit=0;
        auto extend=[&](HWND h){
            auto r=WindowRect(h);
            int u=pt.x-r.x,v=pt.y-r.y;
            limit=std::max(limit,(int)hypot(std::max(u,r.dx-u),std::max(v,r.dy-v))+4);
        };
        extend(f);
        for(auto h:popups)extend(h);
        bool accelerate=warmed()&&compositor.init();
        // Insert covers in their original z-order. Never activate the overlay.
        auto veil=depthOf(f);
        auto prior=GetWindow(veil?veil->h:f,GW_HWNDPREV);
        coverForTheme(f,pt,limit,fade,accelerate,prior);
        for(auto h:popups)coverForTheme(h,pt,limit,fade,accelerate,GetWindow(h,GW_HWNDPREV));
    }
    press.discard();
    if(theme)SetTheme(theme);else SelectNextTheme();
    if(auto d=depthOf(f)){
        if(!d->refresh())DestroyWindow(d->h);
        else UpdateWindow(d->h);
    }
    for(auto h:popups)if(IsWindow(h))
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN|RDW_UPDATENOW);
    // Stage all visual trees before the commit so DWM starts them in a single frame.
    auto pending=reveals;
    for(auto h:pending){
        auto a=(Reveal*)GetWindowLongPtrW(h,GWLP_USERDATA);
        if(!a||!a->scene.attached)continue;
        if(!(fade?a->scene.dissolve():a->scene.play(a->owner,a->pt,(float)a->limit))) {DestroyWindow(h);continue;}
        a->capture.reset();
    }
    if(transitioning()&&warmed()&&compositor.comp&&FAILED(compositor.comp->Commit()))endTransition();
    double start=nowMs();
    for(auto h:pending){
        if(!IsWindow(h))continue;
        auto a=(Reveal*)GetWindowLongPtrW(h,GWLP_USERDATA);
        if(!a)continue;
        a->start=start;
        if(a->scene.playing?!SetTimer(h,41,16,nullptr):!animate(h,41))DestroyWindow(h);
    }
    if(HasPermission(Perm::SavePreferences))SaveSettings();
}
}
