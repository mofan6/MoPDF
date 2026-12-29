// Moect's SVG filter composites a fixed 8px Gaussian over SourceGraphic.
// The backdrop handles outside clicks without activating the disabled owner.
constexpr MotionPoint veilIn[]={{0,0},{.05f,.028f},{.1f,.071f},{.2f,.209f},{.3f,.41f},
    {.4f,.609f},{.5f,.755f},{.6f,.858f},{.7f,.926f},{.8f,.969f},{.9f,.993f},{1,1}};
constexpr MotionPoint retreat[]={{0,0},{.05f,.008f},{.1f,.034f},{.2f,.135f},{.3f,.283f},
    {.4f,.451f},{.5f,.616f},{.6f,.76f},{.7f,.867f},{.8f,.944f},{.9f,.987f},{1,1}};
constexpr MotionPoint planeOut[]={{0,1},{.105f,1},{.21f,.964f},{.32f,.827f},{.435f,.61f},
    {.55f,.39f},{.68f,.19f},{.8f,.061f},{.92f,.006f},{.953f,0},{1,0}};
constexpr MotionPoint textOut[]={{0,1},{.09f,.92f},{.18f,.716f},{.28f,.406f},{.406f,0},{1,0}};
static bool sameRect(const Rect& a,const Rect& b){
    return a.x==b.x&&a.y==b.y&&a.dx==b.dx&&a.dy==b.dy;
}
constexpr UINT_PTR depthClock=0x4d4782;
struct Depth {
    HWND h=nullptr,parent=nullptr,anchor=nullptr;
    Rect bounds;
    FrameMask clip;
    std::unique_ptr<Surface> quarter;
    Surface soft;
    ComPtr<IDCompositionVisual> image;
    ThemeScene scene;
    float alpha=0,from=0;
    double start=0,duration=300,holdUntil=0;
    bool exiting=false,compact=false,staged=false,inputOnly=false;
    float current(){
        float t=float((nowMs()-start)/duration);
        return exiting?from*(1-sampleCurve(retreat,t)):from+(1-from)*sampleCurve(veilIn,t);
    }
    bool fade(){
        if(!scene.attached)return false;
        ComPtr<IDCompositionAnimation> opacity;
        bool ok=exiting?track(retreat,duration/1000.,from,-from,opacity):track(veilIn,duration/1000.,from,1-from,opacity);
        return ok&&opacityTrack(scene.oldFrame.Get(),opacity.Get());
    }
    void begin(){
        if(!staged)return;
        staged=false;start=nowMs();
        if(scene.attached){
            if(!fade())opacity(1);
        }else if(!animate(h,depthClock))opacity(1);
    }
    // Keep the clip and opacity in native frame coordinates. DWM can upscale
    // the blurred image directly, saving a CPU expansion and 15/16 of the upload.
    bool attach(){
        auto& device=compositor.comp;
        D2D_MATRIX_3X2_F scale4{4.f,0.f,0.f,4.f,0.f,0.f};
        if(FAILED(device->CreateTargetForHwnd(h,TRUE,&scene.target))||
           FAILED(device->CreateVisual(&scene.oldFrame))||!clip.apply(scene.oldFrame.Get())||
           FAILED(device->CreateVisual(&image))||!compositor.photo(image.Get(),*quarter)||
           FAILED(image->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR))||
           FAILED(image->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD))||FAILED(image->SetTransform(scale4))||
           FAILED(scene.oldFrame->AddVisual(image.Get(),TRUE,nullptr))||
           FAILED(scene.target->SetRoot(scene.oldFrame.Get())))return false;
        scene.attached=true;
        return true;
    }
    // Software rendering and theme changes can request a full-size CPU copy.
    Surface* backdrop(){
        if(!soft.dc){
            if(!quarter||!quarter->bits||!soft.init(bounds.dx,bounds.dy))return nullptr;
            quarter->expand(soft.bits,soft.w,soft.h,soft.w);
        }
        return &soft;
    }
    bool refresh(){
        if(inputOnly)return true;
        auto r=WindowRect(parent);
        if(!sameRect(bounds,r))return false;
        Surface src;
        bool cached=staged&&press.valid(parent,r);
        if(!cached&&!src.snapshot(parent))return false;
        float sigma=8*scale(parent);
        bool ready=cached&&press.reduced&&press.sigma==sigma&&EqualRect(&clip.rect,&press.area);
        if(ready){
            press.finishBlur(false);
            quarter=std::move(press.reduced);
        }
        if(!quarter)quarter=std::make_unique<Surface>();
        bool ok=ready||quarter->defocusQuarter(cached?press.frame:src,sigma,clip.rect);
        if(cached)press.discard();
        if(!ok)return false;
        soft.reset();
        if(scene.attached){
            if(!compositor.photo(image.Get(),*quarter)||FAILED(compositor.comp->Commit()))return false;
        }else if(h){
            if(!backdrop())return false;
            InvalidateRect(h,nullptr,FALSE);
        }
        return true;
    }
    bool valid(){
        return IsWindowVisible(parent)&&!IsIconic(parent)&&sameRect(bounds,WindowRect(parent));
    }
    void opacity(float v){
        if(inputOnly)v=1.f/255;
        alpha=std::clamp(v,0.f,1.f);
        if(scene.attached){
            scene.oldFrame->SetEffect(nullptr);
            compositor.comp->Commit();
        }else SetLayeredWindowAttributes(h,0,(BYTE)px(255*alpha),LWA_ALPHA);
    }
    void leave(){
        if(exiting)return;
        if(inputOnly){DestroyWindow(h);return;}
        if(scene.attached)alpha=current();
        if(!valid()||alpha<=0||!motion()){DestroyWindow(h);return;}
        exiting=true;from=alpha;anchor=nullptr;
        duration=compact?205:350;
        double now=nowMs();start=std::max(holdUntil,now);
        if(holdUntil>now){
            stop(h,depthClock);
            if(SetTimer(h,depthClock,(UINT)(holdUntil-now)+1,nullptr))return;
            holdUntil=0;start=nowMs();
        }
        if(scene.attached){
            if(!fade()||FAILED(compositor.comp->Commit())||!SetTimer(h,depthClock,(UINT)duration+18,nullptr))DestroyWindow(h);
        }else if(!animate(h,depthClock))DestroyWindow(h);
    }
    void tick(){
        if(!valid()){DestroyWindow(h);return;}
        if(exiting&&holdUntil>0){
            if(nowMs()<holdUntil)return;
            stop(h,depthClock);holdUntil=0;exiting=false;start=nowMs()-duration;leave();return;
        }
        if(exiting&&nowMs()-start>=duration){DestroyWindow(h);return;}
        if(scene.attached)return;
        opacity(current());
        if(nowMs()-start>=duration)stop(h,depthClock);
    }
};
static Depth* depthOf(HWND owner){
    return owner?(Depth*)GetPropW(owner,L"Mo.Depth"):nullptr;
}
static LRESULT CALLBACK depthProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto a=(Depth*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(!a)return DefWindowProcW(h,m,w,l);
    if(m==WM_NCHITTEST)return a->anchor&&!a->exiting&&!a->compact?HTCLIENT:HTTRANSPARENT;
    if(m==WM_MOUSEACTIVATE)return MA_NOACTIVATE;
    if(m==WM_LBUTTONDOWN||m==WM_RBUTTONDOWN||m==WM_MBUTTONDOWN||m==WM_POINTERDOWN){
        HWND popup=a->anchor;
        if(popup&&!a->exiting&&!a->compact&&IsWindowEnabled(popup)&&IsWindowVisible(popup)){
            // A flyout owns capture until it has closed. Never send that click
            // on to its parent. Closing follows the dialog's regular cancel path.
            HWND capture=GetCapture();
            if(!capture||capture==popup||IsChild(popup,capture))PostMessageW(popup,WM_CLOSE,0,0);
        }
        return 0;
    }
    if(m==WM_ERASEBKGND)return TRUE;
    if(m==WM_PAINT||m==WM_PRINTCLIENT){
        PAINTSTRUCT ps{};HDC out=m==WM_PAINT?BeginPaint(h,&ps):(HDC)w;
        if(a->inputOnly){RECT r{};GetClientRect(h,&r);FillRect(out,&r,(HBRUSH)GetStockObject(BLACK_BRUSH));}
        else if(!a->scene.attached&&a->soft.dc)BitBlt(out,0,0,a->soft.w,a->soft.h,a->soft.dc,0,0,SRCCOPY);
        if(m==WM_PAINT)EndPaint(h,&ps);
        return 0;
    }
    if(m==WM_TIMER&&w==depthClock){a->tick();return 0;}
    if(m==WM_NCDESTROY){
        stop(h,depthClock);
        if(depthOf(a->parent)==a)RemovePropW(a->parent,L"Mo.Depth");
        SetWindowLongPtrW(h,GWLP_USERDATA,0);delete a;
    }
    return DefWindowProcW(h,m,w,l);
}
// No polling while the modal is at rest. A moved or minimized reader invalidates
// the captured page immediately, even when a dialog is pumping its own messages.
static LRESULT CALLBACK depthOwnerProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR){
    if(m==WM_NCDESTROY||m==WM_SIZE||m==WM_MOVE||(m==WM_SHOWWINDOW&&!w)){
        if(auto a=depthOf(h))if(m==WM_NCDESTROY||m==WM_SHOWWINDOW||!a->valid())DestroyWindow(a->h);
        if(m==WM_NCDESTROY)RemoveWindowSubclass(h,depthOwnerProc,id);
    }
    return DefSubclassProc(h,m,w,l);
}
static void startDepth(HWND popup,HWND owner,bool compact,bool gpu,bool inputOnly=false){
    if(!owner||!IsWindowVisible(owner)||IsIconic(owner))return;
    if(auto old=depthOf(owner)){
        if(old->valid()&&old->inputOnly==inputOnly){
            stop(old->h,depthClock);
            old->from=old->holdUntil>0?old->from:(old->scene.attached?old->current():old->alpha);
            old->anchor=popup;old->exiting=false;old->holdUntil=0;old->compact=compact;
            old->duration=compact?195:300;old->staged=true;
            SetWindowPos(old->h,popup,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER);
            return;
        }
        DestroyWindow(old->h);
    }
    auto a=new Depth;a->anchor=popup;a->parent=owner;
    a->compact=compact;a->duration=compact?195:300;a->staged=true;
    auto r=a->bounds=WindowRect(owner);
    a->clip.init(owner,r);
    if(GetPropW(owner,L"Mo.Glass"))a->clip.radius=DpiScale(owner,16);
    a->inputOnly=inputOnly||!a->refresh();
    if(a->inputOnly){gpu=false;a->staged=false;}
    HWND h=surfaceWnd(owner,L"MoPDF.Blur",depthProc,a,r.x,r.y,r.dx,r.dy,gpu?WS_EX_NOREDIRECTIONBITMAP:WS_EX_LAYERED);
    if(!h){delete a;return;}
    a->h=h;
    if(!SetPropW(owner,L"Mo.Depth",(HANDLE)a)||!SetWindowSubclass(owner,depthOwnerProc,depthClock,0)){
        DestroyWindow(h);return;
    }
    // Leave the new visual uncommitted until its foreground is ready.
    if(!gpu||!a->attach()){
        if(gpu){
            a->image.Reset();a->scene.detach();
            SetWindowLongW(h,GWL_EXSTYLE,(GetWindowLongW(h,GWL_EXSTYLE)&~WS_EX_NOREDIRECTIONBITMAP)|WS_EX_LAYERED);
        }
        if(!a->inputOnly&&!a->backdrop()){a->inputOnly=true;a->staged=false;}
        auto clip=a->clip.region();if(!SetWindowRgn(h,clip,FALSE))DeleteObject(clip);
        a->opacity(a->inputOnly?1.f/255:0);
    }
    SetWindowPos(h,popup,0,0,0,0,SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
    UpdateWindow(h);
}
// Exit visuals outlive their input HWND. They cannot retain a pointer to a
// stack-based menu, dialog state, password field, or document object.
// Software-only frames use the same alpha mask as the resting popup.
// Reuse the staging DIB for the short lifetime of the transition.
struct SoftSheet {
    Surface image;
    bool show(HWND h,Surface& source,Surface* blur,float blurAmount,float fx,float fy,
              float radius,float dpi,float opacity){
        int w=source.w,height=source.h;
        if(!source.dc||w<2||height<2)return false;
        if((!image.dc||image.w!=w||image.h!=height)&&!image.init(w,height))return false;
        int x=std::clamp(px((1-fx)*w*.5f),0,(w-2)/2);
        int y=std::clamp(px((1-fy)*height*.5f),0,(height-2)/2);
        int sw=w-2*x,sh=height-2*y;
        if(x||y)std::fill_n(image.bits,w*height,0u);
        if(!blur){
            BitBlt(image.dc,x,y,sw,sh,source.dc,x,y,SRCCOPY);
        }else{
            G g(image.dc);
            gp::Bitmap img(w,height,w*4,PixelFormat32bppRGB,(BYTE*)source.bits);
            g.DrawImage(&img,x,y,sw,sh);
            if(blur->dc&&blurAmount>0){
                gp::Bitmap blurred(w,height,w*4,PixelFormat32bppRGB,(BYTE*)blur->bits);
                gp::ImageAttributes attr;
                gp::ColorMatrix cm={1,0,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0,0,blurAmount,0,0,0,0,0,1};
                attr.SetColorMatrix(&cm);
                g.DrawImage(&blurred,gp::Rect(x,y,sw,sh),0,0,w,height,gp::UnitPixel,&attr);
            }
        }
        GdiFlush();
        auto& mask=image.mask;
        mask.fit(sw,sh,radius,glassStroke(dpi));
        if(x||y)mask.paint(image.bits+y*w+x,w,nullptr,0,0,0,0);
        return mask.upload(h,image.dc,image.bits,w,(BYTE)px(255*opacity),x,y);
    }
};
struct Departure {
    HWND owner=nullptr;
    Rect parentRect{};
    ThemeScene scene;
    Surface software,soft;
    double start=0,duration=350;
    float fraction=1,opacity=1,shrink=.85f,radius=16,dpi=1;
    SoftSheet fallback;
    bool display(HWND h,float t){
        float size=fraction-shrink*sampleCurve(retreat,t);
        return fallback.show(h,software,&soft,1-sampleCurve(textOut,t),size,size,radius,dpi,opacity*sampleCurve(planeOut,t));
    }
};
static LRESULT CALLBACK exitProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto a=(Departure*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(!a)return DefWindowProcW(h,m,w,l);
    if(m==WM_NCHITTEST)return HTTRANSPARENT;
    if(m==WM_ERASEBKGND)return TRUE;
    if(m==WM_TIMER){
        float t=(float)((nowMs()-a->start)/a->duration);
        if(t>=1||!IsWindowVisible(a->owner)||IsIconic(a->owner)||!sameRect(a->parentRect,WindowRect(a->owner))){
            DestroyWindow(h);return 0;
        }
        if(!a->scene.attached&&!a->display(h,t))DestroyWindow(h);
        return 0;
    }
    if(m==WM_NCDESTROY){
        if(GetPropW(a->owner,L"Mo.Exit")==h)RemovePropW(a->owner,L"Mo.Exit");
        SetWindowLongPtrW(h,GWLP_USERDATA,0);delete a;
    }
    return DefWindowProcW(h,m,w,l);
}
static void removeExit(HWND owner){
    if(!owner)return;
    if(HWND layer=(HWND)GetPropW(owner,L"Mo.Exit"))DestroyWindow(layer);
}
