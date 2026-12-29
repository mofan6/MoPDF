// Shared MoPDF popup host. Coordinates, lookup, blur and motion are independent
// of the menu, dialog or document tool using the surface.
namespace Mo {
struct MotionPoint {float time,value;};
// Moect globals.css, centered-dialog[data-dialog-trigger-shape].
constexpr MotionPoint popupSpring[]={{0,0},{.04f,.062f},{.08f,.204f},{.12f,.374f},{.16f,.541f},
    {.20f,.688f},{.25f,.831f},{.30f,.929f},{.36f,.997f},{.40f,1.020f},{.43f,1.029f},
    {.47f,1.033f},{.53f,1.030f},{.57f,1.025f},{.62f,1.018f},{.68f,1.010f},{.74f,1.003f},{.80f,1},{1,1}};
constexpr MotionPoint popupText[]={{0,0},{.14f,.05f},{.27f,.39f},{.40f,.78f},{.56f,1},{1,1}};
constexpr MotionPoint popupFade[]={{0,.78f},{.025f,.85f},{.05f,.92f},{.1f,.977f},{.18f,.998f},{.25f,1},{1,1}};
constexpr MotionPoint popupRadius[]={{0,0},{.04f,.0842f},{.08f,.2495f},{.12f,.4219f},{.16f,.572f},{.20f,.6916f},
    {.25f,.8009f},{.30f,.8744f},{.36f,.9293f},{.40f,.9523f},{.45f,.9712f},{.47f,.9765f},{.51f,.9844f},
    {.56f,.9908f},{.62f,.9951f},{.70f,.998f},{.76f,.999f},{.90f,.9998f},{1,1}};
constexpr MotionPoint menuSpring[]={{0,0},{.04f,.079f},{.08f,.262f},{.12f,.482f},{.16f,.693f},{.2f,.868f},
    {.24f,.995f},{.28f,1.074f},{.32f,1.112f},{.36f,1.119f},{.4f,1.106f},{.46f,1.069f},
    {.52f,1.032f},{.58f,1.010f},{.66f,1},{1,1}};
constexpr MotionPoint menuFade[]={{0,0},{.05f,.19f},{.1f,.4f},{.2f,.71f},{.32f,.89f},{.46f,.98f},{.54f,1},{1,1}};

// Match the CSS samples. Monotone Hermite segments keep velocity continuous
// at every sample, including zero velocity at the turning point of the spring.
template<size_t N>static float slope(const MotionPoint (&f)[N],size_t i){
    if(!i||i+1==N)return 0;
    float a=(f[i].value-f[i-1].value)/(f[i].time-f[i-1].time);
    float b=(f[i+1].value-f[i].value)/(f[i+1].time-f[i].time);
    return a*b<=0?0:2*a*b/(a+b);
}
template<size_t N>static float sampleCurve(const MotionPoint (&f)[N],float t){
    if(t<=0)return f[0].value;
    for(size_t i=0;i+1<N;i++){
        auto p=f[i],q=f[i+1];
        if(t>q.time)continue;
        float dt=q.time-p.time,u=(t-p.time)/dt,a=slope(f,i)*dt,b=slope(f,i+1)*dt;
        return p.value+(q.value-p.value)*u*u*(3-2*u)+u*(1-u)*(a*(1-u)-b*u);
    }
    return f[N-1].value;
}
template<size_t N>
static bool track(const MotionPoint (&f)[N],double seconds,float base,float delta,ComPtr<IDCompositionAnimation>& out){
    if(FAILED(compositor.comp->CreateAnimation(&out)))return false;
    for(size_t i=0;i+1<N;i++){
        auto p=f[i],q=f[i+1];
        float dt=float(seconds*(q.time-p.time)),v=delta*(q.value-p.value)/dt;
        float a=delta*slope(f,i)/(float)seconds,b=delta*slope(f,i+1)/(float)seconds;
        if(FAILED(out->AddCubic(seconds*p.time,base+delta*p.value,a,(3*v-2*a-b)/dt,(a+b-2*v)/(dt*dt))))return false;
    }
    return SUCCEEDED(out->End(seconds,base+delta*f[N-1].value));
}
static bool opacityTrack(IDCompositionVisual* layer,IDCompositionAnimation* alpha){
    ComPtr<IDCompositionEffectGroup> effect;
    return SUCCEEDED(compositor.comp->CreateEffectGroup(&effect))&&SUCCEEDED(effect->SetOpacity(alpha))&&
           SUCCEEDED(layer->SetEffect(effect.Get()));
}
// Stage the reader during the physical press. The captured DIB never leaves
// the process and is discarded even when the user cancels the click.
struct PressSnapshot {
    Surface frame;
    HWND owner=nullptr;
    Rect bounds{};
    int scheme=-1;
    double time=0;
    UINT_PTR timer=0;
    std::unique_ptr<Surface> reduced;
    PTP_WORK blur=nullptr;
    RECT area{};
    float sigma=0;
    // Keep HWND/DC work on the UI thread. Only filter our private DIB pixels
    // in parallel with native control creation. A cancelled press owns no UI.
    static void CALLBACK filter(PTP_CALLBACK_INSTANCE,void* context,PTP_WORK){
        auto& job=*static_cast<PressSnapshot*>(context);
        job.reduced->blurQuarter(job.sigma);
    }
    void prepareBlur(){
        if(!frame.dc)return;
        FrameMask clip;
        clip.init(owner,bounds);
        area=clip.rect;
        sigma=8*scale(owner);
        reduced=std::make_unique<Surface>();
        if(!reduced->sampleQuarter(frame,area)||!(blur=CreateThreadpoolWork(filter,this,nullptr))){
            reduced.reset();return;
        }
        SubmitThreadpoolWork(blur);
    }
    void finishBlur(bool cancel){
        if(!blur)return;
        WaitForThreadpoolWorkCallbacks(blur,cancel);
        CloseThreadpoolWork(blur);blur=nullptr;
    }
    void discard(){
        finishBlur(true);
        reduced.reset();
        if(timer)KillTimer(nullptr,timer);
        timer=0;owner=nullptr;frame.reset();
    }
    bool valid(HWND h,Rect r){
        return owner==h&&scheme==schemeIndex()&&nowMs()-time<550&&frame.dc&&
            !memcmp(&bounds,&r,sizeof(r));
    }
};
static PressSnapshot press;
#include "MoDepth.inl"
static LRESULT CALLBACK entranceProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCHITTEST)return HTTRANSPARENT;
    if(m==WM_ERASEBKGND)return TRUE;
    return DefWindowProcW(h,m,w,l);
}
static constexpr UINT showSheet=WM_APP+0x634;
static constexpr UINT_PTR sheetClock=0x4d4772;
// Trigger bounds are in DIPs. Retain one press only for its owning window.
struct ButtonShape {float w=36,h=32,r=9;};
struct DialogSource {HWND owner=nullptr;ButtonShape shape;double time=0;};
static DialogSource sourceButton;
static void fromButton(HWND h,float w,float height,float r){
    sourceButton={h,{w,height,r},nowMs()};
}
struct SheetPose {
    float x=1,y=1,group=1,alpha=1,text=1,rx=0,ry=0;
};
struct GlassHost {
    HWND h=nullptr,parent=nullptr,layer=nullptr;
    Surface sheet,frame,last;
    bool dismissed=false,compact=false,perPixel=false,dropdown=false;
    BYTE opacity=255;
    Surface fallback;
    SoftSheet software;
    // A normal redirected HWND needs an inclusive region. Single-surface
    // popups are clipped by their own alpha channel, never by a binary HRGN.
    void resizeMask(){
        if(framed)return;
        auto r=ClientRect(h);
        if(r.dx<1||r.dy<1)return;
        sheet.mask.fit(r.dx,r.dy,radius*dpi,glassStroke(dpi));
        if(!perPixel){
            auto shape=sheet.mask.region();
            if(shape&&!SetWindowRgn(h,shape,TRUE))DeleteObject(shape);
        }
    }
    bool present(){
        if(!perPixel||!frame.bits)return false;
        auto& mask=sheet.mask;
        if(mask.w!=frame.w||mask.h!=frame.h)return false;
        bool success=mask.upload(h,frame.dc,frame.bits,frame.w,opacity);
        if(!success){
            perPixel=false;resizeMask();
            SetLayeredWindowAttributes(h,0,opacity,LWA_ALPHA);
            InvalidateRect(h,nullptr,FALSE);
        }
        return success;
    }
    void setOpacity(BYTE value){
        opacity=value;
        if(perPixel){present();return;}
        SetLayeredWindowAttributes(h,0,value,LWA_ALPHA);
    }
    ButtonShape trigger;
    ComPtr<IDCompositionVisual> plate,inkLayer;
    ComPtr<IDCompositionSurface> printPlate;
    double closeTime()const{return compact?205.:350.;}
    SheetPose origin()const{
        float r=radius*dpi;
        if(compact)return {.945f,.945f,.98f,0,0,r,r};
        float x=std::clamp(trigger.w*dpi/std::max(1,bounds.dx),.025f,.85f);
        float y=std::clamp(trigger.h*dpi/std::max(1,bounds.dy),.025f,.85f);
        return {x,y,.91f,.78f,0,std::min(bounds.dx*.5f,trigger.r*dpi/x),std::min(bounds.dy*.5f,trigger.r*dpi/y)};
    }
    SheetPose pose(float t)const{
        SheetPose a=origin();
        float p=compact?sampleCurve(menuSpring,t):sampleCurve(popupSpring,t);
        float rad=sampleCurve(popupRadius,t);
        auto approach=[](float a,float b,float t){return a+(b-a)*t;};
        return {approach(a.x,1,p),approach(a.y,1,p),approach(a.group,1,p),
            compact?sampleCurve(menuFade,t):sampleCurve(popupFade,t),
            compact?sampleCurve(menuFade,t):sampleCurve(popupText,t),
            approach(a.rx,radius*dpi,rad),approach(a.ry,radius*dpi,rad)};
    }
    ThemeScene scene;
    int theme=-1,radius=16;
    bool pending=true,opening=false,framed=false,child=false;
    double start=0,duration=480;
    Rect bounds;
    float dpi=1;
    void prepare(){
        printPlate.Reset();
        Rect r=WindowRect(h);
        if(framed) r=MapRectToWindow(ClientRect(h),h,HWND_DESKTOP);
        // Toasts live inside the document canvas. Sampling it while zooming
        // can capture an unpainted page buffer.
        if(!child)sheet.frost(parent,r.x,r.y,r.dx,r.dy,dpi);
        else sheet.reset();
        fallback.reset();
        theme=schemeIndex();
    }
    void draw(G& g,float w,float height){
        if(theme!=schemeIndex())prepare();
        if(!perPixel&&!framed&&!child){
            Rect r=WindowRect(h);
            auto bg=depthOf(parent);
            if(bg&&!bg->inputOnly&&bg->anchor==h){
                sheet.glass(g,w,height,(float)radius,bg->quarter.get(),r.x-bg->bounds.x,r.y-bg->bounds.y,true);
                return;
            }
            if(!pending&&!opening&&parent&&(fallback.dc||fallback.snapshot(parent))){
                Rect pr=WindowRect(parent);
                sheet.glass(g,w,height,(float)radius,&fallback,r.x-pr.x,r.y-pr.y);
                return;
            }
        }
        sheet.glass(g,w,height,framed?0.f:(float)radius);
    }
    void finish(){
        if(!opening&&!pending)return;
        pending=opening=false;
        stop(h,sheetClock);
        if(!dismissed){
            if(!perPixel&&!child&&!framed)RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_NOERASE|RDW_ALLCHILDREN|RDW_UPDATENOW);
            setOpacity(255);
        }
        software.image.reset();
        inkLayer.Reset();plate.Reset();
        if(GetPropW(h,L"Mo.PrintPreview"))last.reset();
        if(layer){
            scene.detach();
            if(IsWindow(layer))DestroyWindow(layer);
            layer=nullptr;
        }
    }
    // Compare against the exact backing DIB to separate the controls, including
    // their antialiased edge pixels. The surface and foreground can now move
    // independently without enlarging the type with the glass.
    bool buildLayers(Surface& content,bool reverse){
        auto r=bounds;
        auto& device=compositor.comp;
        // Paper and controls change while the preview is open, the frosted
        // plate does not. Reuse its texture and fade the current face over it.
        if(reverse&&printPlate&&content.w==r.dx&&content.h==r.dy){
            return SUCCEEDED(device->CreateVisual(&plate))&&SUCCEEDED(plate->SetContent(printPlate.Get()))&&
                   SUCCEEDED(device->CreateVisual(&inkLayer))&&compositor.photo(inkLayer.Get(),content);
        }
        Surface plane,controls;
        if(!plane.init(r.dx,r.dy)||!controls.init(r.dx,r.dy)||content.w!=r.dx||content.h!=r.dy)return false;
        {G g(plane.dc);prep(g,dpi);draw(g,r.dx/dpi,r.dy/dpi);}
        GdiFlush();
        for(int i=0;i<r.dx*r.dy;i++){
            DWORD c=content.bits[i];
            controls.bits[i]=((c^plane.bits[i])&0xffffff)?(c|0xff000000):0;
        }
        // Clear only the physical rim. A square cutout of radius x radius
        // also erases the inside corner of the menu icon during the reveal.
        if(!framed){
            auto& mask=sheet.mask;
            mask.fit(r.dx,r.dy,radius*dpi,glassStroke(dpi));
            mask.eachCorner([&](int x,int y,const GlassMask::Sample& p){
                if(p.alpha<255||p.line)controls.bits[y*r.dx+x]=0;
            });
            int pad=std::min({px(ceilf(glassStroke(dpi))),r.dx/2,r.dy/2});
            for(int y=0;y<r.dy;y++){
                DWORD* line=controls.bits+y*r.dx;
                if(y<pad||y>=r.dy-pad)std::fill_n(line,r.dx,0);
                else{std::fill_n(line,pad,0);std::fill_n(line+r.dx-pad,pad,0);}
            }
        }
        // Extend the plate into the overshoot margin, leaving the sampled
        // page stationary. The outline is painted by a second concentric clip.
        int dx=px(.025f*r.dx)+2,dy=px(.025f*r.dy)+2;
        Surface padded;
        if(!padded.init(r.dx+dx*2,r.dy+dy*2))return false;
        if(sheet.bits&&sheet.w*4>=r.dx&&sheet.h*4>=r.dy)sheet.expand(plane.bits,r.dx,r.dy,r.dx);
        for(int y=0;y<padded.h;y++){
            auto source=plane.bits+std::clamp(y-dy,0,r.dy-1)*r.dx;
            auto out=padded.bits+y*padded.w;
            std::fill_n(out,dx,source[0]);memcpy(out+dx,source,r.dx*4);
            std::fill_n(out+dx+r.dx,dx,source[r.dx-1]);
        }
        if(FAILED(device->CreateVisual(&plate)))return false;
        if(!reverse&&GetPropW(h,L"Mo.PrintPreview")){
            if(!compositor.upload(padded,false,printPlate)||FAILED(plate->SetContent(printPlate.Get()))){
                printPlate.Reset();return false;
            }
        }else if(!compositor.photo(plate.Get(),padded))return false;
        return SUCCEEDED(device->CreateVisual(&inkLayer))&&compositor.photo(inkLayer.Get(),controls,true);
    }
    bool compose(ThemeScene& tree,HWND target,Surface& content,bool reverse){
        auto r=bounds;
        auto& device=compositor.comp;
        bool reuse=reverse&&opening&&layer&&plate&&inkLayer;
        if(!reuse&&!buildLayers(content,reverse))return false;
        if(FAILED(device->CreateTargetForHwnd(target,TRUE,&tree.target)))return false;
        if(reuse){
            // Reparent the live visual tree in one transaction. Never reveal
            // the full-size input window between an interrupted enter and exit.
            if(FAILED(scene.target->SetRoot(nullptr)))return false;
            tree.oldFrame=scene.oldFrame;
        }else{
            if(FAILED(device->CreateVisual(&tree.oldFrame)))return false;
            auto container=tree.oldFrame.Get();
            FrameMask mask;mask.rect={0,0,r.dx,r.dy};mask.radius=px(radius*dpi);
            if(framed)mask.init(h,r);
            int dx=px(.025f*r.dx)+2,dy=px(.025f*r.dy)+2;
            Surface pixel;ComPtr<IDCompositionVisual> rim;
            ComPtr<IDCompositionScaleTransform> fill;
            if(!pixel.init(1,1))return false;
            pixel.bits[0]=glassLine();
            if(FAILED(device->CreateVisual(&rim))||!compositor.photo(rim.Get(),pixel)||
               FAILED(device->CreateScaleTransform(&fill))||FAILED(fill->SetScaleX(float(r.dx+2*dx)))||
               FAILED(fill->SetScaleY(float(r.dy+2*dy)))||FAILED(rim->SetTransform(fill.Get()))||
               FAILED(rim->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD))||
               FAILED(container->AddVisual(rim.Get(),TRUE,nullptr))||
               FAILED(container->AddVisual(plate.Get(),TRUE,rim.Get()))||
               FAILED(container->AddVisual(inkLayer.Get(),TRUE,plate.Get()))||
               !mask.apply(inkLayer.Get())||FAILED(inkLayer->SetOffsetX(float(dx)))||
               FAILED(inkLayer->SetOffsetY(float(dy))))return false;
        }
        auto root=tree.oldFrame.Get();
        if(FAILED(tree.target->SetRoot(root)))return false;
        tree.attached=true;
        double secs=(reverse?closeTime():duration)/1000.;
        auto seed=origin();
        auto at=pose(reverse?(opening?float((nowMs()-start)/duration):1.f):0.f);
        using Anim=ComPtr<IDCompositionAnimation>;
        Anim group,alpha,foreground;
        if(reverse){
            if(!track(retreat,secs,at.group,.985f-at.group,group)||!track(planeOut,secs,0,at.alpha,alpha)||
               !track(textOut,secs,0,at.text,foreground))return false;
        }else if(compact){
            if(!track(menuSpring,secs,at.group,1-at.group,group)||!track(menuFade,secs,0,1,alpha)||
               !track(menuFade,secs,0,1,foreground))return false;
        }else if(!track(popupSpring,secs,at.group,1-at.group,group)||!track(popupFade,secs,0,1,alpha)||
                  !track(popupText,secs,0,1,foreground))return false;
        ComPtr<IDCompositionScaleTransform> tr;
        if(FAILED(device->CreateScaleTransform(&tr))||FAILED(tr->SetCenterX(r.dx*.5f))||
           FAILED(tr->SetCenterY(r.dy*.5f))||FAILED(tr->SetScaleX(group.Get()))||FAILED(tr->SetScaleY(group.Get()))||
           FAILED(inkLayer->SetTransform(tr.Get()))||!opacityTrack(root,alpha.Get())||
           !opacityTrack(inkLayer.Get(),foreground.Get()))return false;

        // CSS applies the group and plate transforms successively. Compute their
        // product once, then animate both concentric masks on the same DWM clock.
        MotionPoint width[51],height[51],radiusX[51],radiusY[51];
        for(int i=0;i<=50;i++){
            float t=i*.02f;
            SheetPose p=pose(t);
            if(reverse){
                auto mix=[&](float v,float end){return v+(end-v)*sampleCurve(retreat,t);};
                p.x=mix(at.x,compact?.972f:seed.x);p.y=mix(at.y,compact?.972f:seed.y);
                p.group=mix(at.group,.985f);p.rx=mix(at.rx,seed.rx);p.ry=mix(at.ry,seed.ry);
            }
            width[i]={t,p.x*p.group};height[i]={t,p.y*p.group};
            radiusX[i]={t,p.rx*p.x*p.group};radiusY[i]={t,p.ry*p.y*p.group};
        }
        float midX=r.dx*.5f+px(.025f*r.dx)+2,midY=r.dy*.5f+px(.025f*r.dy)+2;
        auto aperture=[&](IDCompositionVisual* visual,float inset){
            Anim left,right,top,bottom,rx,ry;
            ComPtr<IDCompositionRectangleClip> bound;
            return track(width,secs,midX+inset,-.5f*r.dx,left)&&track(width,secs,midX-inset,.5f*r.dx,right)&&
                   track(height,secs,midY+inset,-.5f*r.dy,top)&&track(height,secs,midY-inset,.5f*r.dy,bottom)&&
                   track(radiusX,secs,-inset,1,rx)&&track(radiusY,secs,-inset,1,ry)&&
                   SUCCEEDED(device->CreateRectangleClip(&bound))&&SUCCEEDED(bound->SetLeft(left.Get()))&&
                   SUCCEEDED(bound->SetRight(right.Get()))&&SUCCEEDED(bound->SetTop(top.Get()))&&
                   SUCCEEDED(bound->SetBottom(bottom.Get()))&&SUCCEEDED(bound->SetTopLeftRadiusX(rx.Get()))&&
                   SUCCEEDED(bound->SetTopRightRadiusX(rx.Get()))&&SUCCEEDED(bound->SetBottomLeftRadiusX(rx.Get()))&&
                   SUCCEEDED(bound->SetBottomRightRadiusX(rx.Get()))&&SUCCEEDED(bound->SetTopLeftRadiusY(ry.Get()))&&
                   SUCCEEDED(bound->SetTopRightRadiusY(ry.Get()))&&SUCCEEDED(bound->SetBottomLeftRadiusY(ry.Get()))&&
                   SUCCEEDED(bound->SetBottomRightRadiusY(ry.Get()))&&SUCCEEDED(visual->SetClip(bound.Get()))&&
                   SUCCEEDED(visual->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT));
        };
        if(!aperture(root,0.f)||!aperture(plate.Get(),glassStroke(dpi)))return false;
        if(auto d=depthOf(parent))if(d->anchor==h){
            if(reverse)d->leave();else d->begin();
        }
        if(FAILED(device->Commit()))return false;
        ShowWindow(target,SW_SHOWNOACTIVATE);
        return true;
    }
    HWND makeLayer(HWND owner,bool reverse,void* obj,bool gpu=true){
        int x=gpu?px(.025f*bounds.dx)+2:0,y=gpu?px(.025f*bounds.dy)+2:0;
        return surfaceWnd(owner,reverse?L"MoPDF.Departure":L"MoPDF.Entrance",
            reverse?exitProc:entranceProc,obj,bounds.x-x,bounds.y-y,bounds.dx+2*x,bounds.dy+2*y,
            WS_EX_TRANSPARENT|(gpu?WS_EX_NOREDIRECTIONBITMAP:WS_EX_LAYERED));
    }
    bool openLayer(bool gpu){
        if(child)return false;
        auto content=retainedFrame(h);
        if(!content){
            if(!last.snapshot(h))return false;
            content=&last;
        }
        if(!gpu)return false;
        layer=makeLayer(h,false,nullptr);
        return layer&&compose(scene,layer,*content,false);
    }
    void dismiss(){
        if(dismissed)return;
        dismissed=true;
        bool visible=!pending&&IsWindowVisible(parent)&&!IsIconic(parent)&&motion();
        auto depth=depthOf(parent);
        if(depth&&depth->anchor!=h)depth=nullptr;
        if(visible&&!child){
            bounds=WindowRect(h);
            auto content=retainedFrame(h);
            Surface fresh;
            if(!content){
                if(opening&&layer&&last.dc)content=&last;
                else if(IsWindowVisible(h)&&fresh.snapshot(h))content=&fresh;
                else if(last.dc&&last.w==bounds.dx&&last.h==bounds.dy)content=&last;
            }
            if(content){
                removeExit(parent);
                bool gpu=warmed();
                auto out=new Departure;out->owner=parent;out->parentRect=WindowRect(parent);
                out->duration=closeTime();
                HWND ghost=makeLayer(parent,true,out,gpu);
                if(!ghost)delete out;
                else{
                    bool ok=false;
                    if(gpu)ok=compose(out->scene,ghost,*content,true);
                    else if(out->software.init(bounds.dx,bounds.dy)){
                        BitBlt(out->software.dc,0,0,bounds.dx,bounds.dy,content->dc,0,0,SRCCOPY);
                        out->soft.defocus(out->software,4.6f*dpi,{0,0,bounds.dx,bounds.dy});
                        auto p=pose(opening?float((nowMs()-start)/duration):1.f);
                        out->fraction=std::min(1.f,p.x*p.group);out->opacity=p.alpha;
                        out->shrink=std::max(0.f,out->fraction-(compact?.957f:origin().x*.985f));
                        out->radius=radius*dpi;out->dpi=dpi;
                        ok=out->display(ghost,0);
                        if(ok)ShowWindow(ghost,SW_SHOWNOACTIVATE);
                    }
                    out->start=nowMs();
                    if(!ok||!SetPropW(parent,L"Mo.Exit",ghost)||
                        !(gpu?SetTimer(ghost,1,16,nullptr)!=0:animate(ghost,sheetClock)))DestroyWindow(ghost);
                }
            }
        }
        if(depth&&depthOf(parent)==depth&&depth->anchor==h)depth->leave();
        if(layer)finish();
    }
    void show(){
        if(!IsWindowVisible(h)||dismissed)return;
        if(!pending){
            if(!opening&&!child&&!compact&&radius>=14&&!depthOf(parent))
                startDepth(h,parent,false,false,true);
            return;
        }
        bounds=WindowRect(h);opening=true;pending=false;
        // WM_PRINT renders the whole editor into the entrance layer. Let
        // Windows paint the live controls normally once the layer is up.
        if(!annotationEditor(h))UpdateWindow(h);
        if(parent&&radius>=14)removeExit(parent);
        bool gpu=!child&&warmed();
        // A dropdown keeps its own glass and spring but leaves the owner sharp.
        if(!child&&!framed&&radius>=14&&!(compact&&(dropdown||GetPropW(parent,L"Mo.Glass"))))
            startDepth(h,parent,compact,gpu);
        else if(framed&&!compact)startDepth(h,parent,false,false,true);
        if(!openLayer(gpu)){
            scene.detach();if(layer)DestroyWindow(layer);layer=nullptr;
            plate.Reset();inkLayer.Reset();
            if(!framed&&!child&&(frame.dc||last.dc))layer=makeLayer(h,false,nullptr,false);
            if(auto d=depthOf(parent))if(d->anchor==h){
                d->begin();if(d->scene.attached)compositor.comp->Commit();
            }
        }
        start=nowMs();
        if(!animate(h,sheetClock))finish();
    }
    void tick(){
        auto r=WindowRect(h);double t=(nowMs()-start)/duration;
        if(!opening||t>=.83||!IsWindowVisible(h)||memcmp(&r,&bounds,sizeof(r))){finish();return;}
        if(scene.attached)return;
        auto current=pose(float(t));
        if(layer){
            Surface& src=frame.dc?frame:last;
            if(software.show(layer,src,nullptr,0,current.x*current.group,current.y*current.group,
                radius*dpi,dpi,current.alpha)){
                if(!IsWindowVisible(layer))ShowWindow(layer,SW_SHOWNOACTIVATE);
                return;
            }
            DestroyWindow(layer);layer=nullptr;
        }
        setOpacity((BYTE)px(255*current.alpha));
    }
};
static std::vector<GlassHost*> hosts;
static GlassHost* hostFor(HWND h){return (GlassHost*)GetPropW(h,L"Mo.Glass");}
// Modal windows with live content must capture it before EndDialog hides
// their children. The entrance snapshot may still contain a loading screen.
void dismissGlass(HWND h){
    if(auto host=hostFor(h))host->dismiss();
}
static Surface* retainedFrame(HWND h){
    if(auto d=depthOf(h))if(!d->exiting&&!d->inputOnly&&d->valid())return d->backdrop();
    auto a=hostFor(h);
    if(!a||!a->frame.dc||a->framed||a->child||GetWindow(h,GW_CHILD))return nullptr;
    auto r=ClientRect(h);
    return a->frame.w==r.dx&&a->frame.h==r.dy?&a->frame:nullptr;
}
// For single-surface popups draw into the same DIB used by the compositor.
// Window capture of native child controls is still delegated to Windows.
template<class F>static LRESULT render(HWND h,UINT m,WPARAM w,F fn,Surface* scratch=nullptr){
    PAINTSTRUCT ps{};HDC out=m==WM_PAINT?BeginPaint(h,&ps):(HDC)w;
    Rect r=ClientRect(h);
    if(out&&r.dx>0&&r.dy>0){
        auto a=hostFor(h);
        float s=scale(h);
        // The reader's toolbar and outline paint repeatedly during a drag.
        // Retain a 32-bit surface for each, with slack along its long axis.
        if(scratch&&(!scratch->dc||scratch->w<r.dx||scratch->h<r.dy||
                     scratch->w>r.dx+512||scratch->h>r.dy+512)){
            bool horizontal=r.dx>=r.dy;
            int width=horizontal?((r.dx+255)&~255):r.dx;
            int height=horizontal?r.dy:((r.dy+255)&~255);
            scratch->init(width,height);
        }
        if(scratch&&scratch->dc){
            {G g(scratch->dc);prep(g,s);fn(g,r.dx/s,r.dy/s,s);}
            BitBlt(out,0,0,r.dx,r.dy,scratch->dc,0,0,SRCCOPY);
        }else if(a&&!a->framed&&!GetWindow(h,GW_CHILD)&&
           ((a->frame.dc&&a->frame.w==r.dx&&a->frame.h==r.dy)||a->frame.init(r.dx,r.dy))){
            {G g(a->frame.dc);prep(g,s);fn(g,r.dx/s,r.dy/s,s);}
            if(m!=WM_PAINT||!a->present())
                BitBlt(out,0,0,r.dx,r.dy,a->frame.dc,0,0,SRCCOPY);
        }else{
            DoubleBuffer b(h,r);
            {G g(b.GetDC());prep(g,s);fn(g,r.dx/s,r.dy/s,s);}
            b.Flush(out);
        }
    }
    if(m==WM_PAINT)EndPaint(h,&ps);
    return 0;
}
static LRESULT CALLBACK glassProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
    auto a=(GlassHost*)data;
    if(m==WM_NCDESTROY){
        a->finish();
        RemovePropW(h,L"Mo.Glass");
        hosts.erase(std::remove(hosts.begin(),hosts.end(),a),hosts.end());
        RemoveWindowSubclass(h,glassProc,id);delete a;
        return DefSubclassProc(h,m,w,l);
    }
    if(m==showSheet){a->show();return 0;}
    if(m==WM_DESTROY||(m==WM_WINDOWPOSCHANGING&&(((WINDOWPOS*)l)->flags&SWP_HIDEWINDOW)))
        a->dismiss();
    if(m==WM_TIMER&&w==sheetClock){a->tick();return 0;}
    if(m==WM_SIZE&&w!=SIZE_MINIMIZED&&!a->framed){
        a->theme=-1;a->resizeMask();
        InvalidateRect(h,nullptr,FALSE);
    }
    if((m==WM_SHOWWINDOW&&w)||(m==WM_WINDOWPOSCHANGED&&(((WINDOWPOS*)l)->flags&SWP_SHOWWINDOW)))
        PostMessageW(h,showSheet,0,0);
    if(a->opening&&(m==WM_NCLBUTTONDOWN||m==WM_MOUSEWHEEL||m==WM_ENTERSIZEMOVE||
       (m==WM_KEYDOWN&&w!=VK_ESCAPE&&w!=VK_RETURN&&w!=VK_SPACE&&w!='K')))a->finish();
    if(m==WM_EXITSIZEMOVE){
        a->prepare();
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }
    return DefSubclassProc(h,m,w,l);
}
static void mountGlass(HWND h,HWND parent,int radius=16,float dpi=0,bool framed=false,bool single=true){
    auto a=hostFor(h);
    if(a){a->finish();a->prepare();a->resizeMask();return;}
    a=new GlassHost;a->h=h;a->parent=parent;a->dpi=dpi?dpi:scale(h);a->framed=framed;
    a->radius=radius;a->child=(GetWindowLongW(h,GWL_STYLE)&WS_CHILD)!=0;
    if(!SetPropW(h,L"Mo.Glass",(HANDLE)a)||!SetWindowSubclass(h,glassProc,sheetClock,(DWORD_PTR)a)){
        RemovePropW(h,L"Mo.Glass");delete a;return;
    }
    hosts.push_back(a);
    a->perPixel=single&&!framed&&!GetWindow(h,GW_CHILD);
    if(!framed){ownWindowRim(h);a->resizeMask();}
    a->compact=(GetWindowLongW(h,GWL_EXSTYLE)&WS_EX_NOACTIVATE)!=0||radius<14;
    if(!a->compact&&sourceButton.owner==parent){
        if(nowMs()-sourceButton.time<1000)a->trigger=sourceButton.shape;
        sourceButton={};
    }
    BOOL disable=TRUE;DwmSetWindowAttribute(h,DWMWA_TRANSITIONS_FORCEDISABLED,&disable,sizeof(disable));
    a->prepare();a->duration=a->compact?(radius<12?220:320):480;
    SetWindowLongW(h,GWL_EXSTYLE,GetWindowLongW(h,GWL_EXSTYLE)|WS_EX_LAYERED);
    a->pending=motion();
    a->setOpacity(a->pending?1:255);
    if(IsWindowVisible(h))PostMessageW(h,showSheet,0,0);
}
static void paintGlass(HWND h,G& g,float width,float height){
    if(auto a=hostFor(h))a->draw(g,width,height);else g.Clear(panel());
}
}
