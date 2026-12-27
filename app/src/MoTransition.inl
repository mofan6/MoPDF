namespace Mo {
// Cache the home page on the left and the shelf on the right. Both pages
// share one viewport and one pixel boundary, even at fractional DPI.
struct HomeSlide {
    Surface strip,softwareFrame;
    ThemeScene scene;
    int scheme=schemeIndex(),offset=0;
    bool canvasReady=false;
    double start=0,duration=0,from=0,target=0,carry=0,velocity=0;
    bool play(MainWindow*);
    bool matches(MainWindow* win)const{
        auto r=win->canvasRc;
        return 2*r.dx==strip.w&&r.dy==strip.h&&scheme==schemeIndex()&&!win->liveResize;
    }
    void aim(int end){
        int width=strip.w/2;
        canvasReady=false;
        from=offset;
        target=end;
        duration=(end?575.:505.)*sqrt(fabs(target-from)/width);
        // On reversal keep the current speed, bounded by the remaining runway.
        carry=start?std::clamp(velocity*duration,-6.*from,6.*(width-from)):.33*(target-from);
        start=0;
    }
    double position(double t)const{
        // A continuous start, with both speed and acceleration zero on arrival.
        double u=1-t,distance=target-from;
        return std::clamp(target+(-distance*(1+3*t)+carry*t)*u*u*u,0.,strip.w*.5);
    }
};
#include "MoHomeScene.inl"
bool homeHit(MainWindow* win,int& x,int& y){
    if(!win->homeSlide)return true;
    const auto& slide=*win->homeSlide;
    if(!slide.start)return false;
    int width=slide.strip.w/2;
    bool shelf=win->IsCurrentTabShelf();
    if(slide.scene.playing){
        auto& layout=win->homeAnchors;
        float p=(float)slide.offset/width,dpi=scale(win->hwndCanvas);
        auto a=ShelfComposer::anchor(layout,dpi,p);
        Rect button=shelf?layout.back:layout.chip;
        int bw=shelf||p>.18f?layout.back.dx:button.dx;
        if(Rect(px(a.x),px(a.y),bw,button.dy).Contains(x,y)){
            x+=button.x-px(a.x);y+=button.y-px(a.y);
            return true;
        }
        if(!shelf&&y<layout.chip.y+layout.chip.dy+px(3*dpi)){
            if(x>=layout.chip.x+layout.chip.dx){
                if(p>.18f)return false;
                x-=px(12*dpi*ShelfComposer::ramp(p,0,.21f));return true;
            }
            x+=slide.offset;return x<layout.chip.x;
        }
        if(shelf){
            x+=slide.offset-width;
            if(x<0||layout.back.Contains(x,y))return false;
            if(y>=layout.rail.y&&x<layout.rail.x+layout.rail.dx+px(12*dpi)){
                auto pos=ShelfComposer::railPose(p,dpi);
                if(pos.alpha<=.2f)return false;
                x-=px(pos.x);
            }else for(auto& card:layout.cards){
                auto pos=ShelfComposer::cardPose(card,width,slide.strip.h,p,dpi);
                int u=x-px(pos.x),v=y-px(pos.y);
                if(card.Contains(u,v)){
                    x=u;y=v;return pos.alpha>.2f;
                }
                if(card.Contains(x,y))return false;
            }
            return x>=0;
        }
    }
    x+=slide.offset-(shelf?width:0);
    return x>=0&&x<width;
}
void stageHomeSlide(MainWindow* win){
    auto slide=std::move(win->homeSlide);
    HWND h=win->hwndCanvas;
    auto r=win->canvasRc;
    if(!motion()||win->liveResize||!IsWindowVisible(h)||IsIconic(win->hwndFrame)||
       !win->buffer||!win->buffer->hdcBuffer||win->staticLinks.IsEmpty()||r.IsEmpty()||
       (INT64)r.dx*r.dy>12*1024*1024||r!=ClientRect(h))return;
    int target=win->IsCurrentTabShelf()?r.dx:0;
    if(!slide||!slide->matches(win)){
        slide=std::make_shared<HomeSlide>();
        slide->offset=r.dx-target;
        if(!slide->strip.init(2*r.dx,r.dy)||
           !BitBlt(slide->strip.dc,slide->offset,0,r.dx,r.dy,win->buffer->hdcBuffer,0,0,SRCCOPY))return;
    }
    if(slide->offset==target)return;
    slide->aim(target);
    win->homeSlide=std::move(slide);
}
bool drawHomeSlide(MainWindow* win,HDC out,bool painting){
    auto& slide=*win->homeSlide;
    if(!slide.matches(win)||!motion()||!out)return false;
    int w=slide.strip.w/2,h=slide.strip.h;
    if(painting&&!BitBlt(slide.strip.dc,(int)slide.target,0,w,h,win->buffer->hdcBuffer,0,0,SRCCOPY))return false;
    if(!slide.start){
        if(!painting)return true;
        if(!animate(win->hwndCanvas,0x4d51))return false;
        slide.scene.playing=warmed()&&slide.play(win);
        if(!slide.scene.playing){
            slide.scene.detach();
            if(!slide.softwareFrame.dc)slide.softwareFrame.init(w,h);
        }
        slide.start=nowMs();
    }
    double t=(nowMs()-slide.start)/slide.duration;
    // While DirectComposition still covers the canvas, replace the previous
    // page underneath it. Timer DCs, unlike BeginPaint, cover the entire
    // client area. Even after a late tick, detach only on a later frame.
    if(slide.scene.playing&&!slide.canvasReady&&t>=.70){
        if(!painting){
            win->buffer->Flush(out);
            GdiFlush();
            slide.canvasReady=true;
        }
        if(t>=1){slide.offset=(int)slide.target;return true;}
    }
    if(t>=1)return false;
    slide.velocity=(12*(slide.target-slide.from)*t+slide.carry*(1-4*t))*(1-t)*(1-t)/slide.duration;
    int offset=(int)round(slide.position(t));
    if(slide.scene.playing){slide.offset=offset;return true;}
    if(offset==slide.offset&&!painting)return true;
    // Only allocate a scratch frame for software rendering. Keep both source
    // pages and the final reader buffer intact for reversals and interrupts.
    auto& frame=slide.softwareFrame;
    HDC src=slide.strip.dc;
    int left=offset;
    if(frame.dc){
        FillRect(frame.dc,Rect(0,0,w,h),panel().ToCOLORREF());
        auto paint=[&](int x,int width){
            BYTE alpha=(BYTE)px(255*ShelfComposer::pageAlpha((float)width/w));
            return !alpha||AlphaBlend(frame.dc,x,0,width,h,src,offset+x,0,width,h,{AC_SRC_OVER,0,alpha,0});
        };
        if(paint(0,w-offset)&&paint(w-offset,offset)){
            src=frame.dc;
            left=0;
        }
    }
    if(!BitBlt(out,0,0,w,h,src,left,0,SRCCOPY))return false;
    slide.offset=offset;
    return true;
}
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
        bool accelerate=warmed();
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
