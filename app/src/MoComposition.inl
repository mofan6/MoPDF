// Native composition: the transition runs on the Windows compositor's clock.
// The UI thread uploads two snapshots once, and never clips the window per frame.
#include <d3d11.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <wrl/client.h>
#pragma comment(lib,"dwmapi.lib")
namespace Mo {
using Microsoft::WRL::ComPtr;
// Resolve on the warm-up thread. Keep the modules alive for the lifetime
// of the cached entry points and the COM objects created through them.
template <typename Fn>
static Fn compositionProc(const wchar_t* library,const char* name){
    HMODULE module=LoadLibraryExW(library,nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module)return nullptr;
    auto fn=reinterpret_cast<Fn>(GetProcAddress(module,name));
    if(!fn)FreeLibrary(module);
    return fn;
}
struct Compositor {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDCompositionDevice> comp;
    void reset(){comp.Reset();context.Reset();device.Reset();}
    bool ready()const{
        BOOL ok=FALSE;
        return comp&&SUCCEEDED(comp->CheckDeviceState(&ok))&&ok;
    }
    bool create(){
        reset();
        static const auto createComp=compositionProc<decltype(&DCompositionCreateDevice)>(
            L"dcomp.dll","DCompositionCreateDevice");
        if(!createComp)return false;
        static const auto createD3D=compositionProc<decltype(&D3D11CreateDevice)>(
            L"d3d11.dll","D3D11CreateDevice");
        if(!createD3D)return false;
        ComPtr<IDXGIDevice> dx;
        if(FAILED(createD3D(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
               nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context))||FAILED(device.As(&dx)))return false;
        return SUCCEEDED(createComp(dx.Get(),IID_PPV_ARGS(&comp)));
    }
    bool upload(Surface& frame,bool transparent,ComPtr<IDCompositionSurface>& image){
        if(FAILED(comp->CreateSurface(frame.w,frame.h,DXGI_FORMAT_B8G8R8A8_UNORM,transparent?DXGI_ALPHA_MODE_PREMULTIPLIED:DXGI_ALPHA_MODE_IGNORE,&image)))return false;
        ComPtr<IDXGISurface> dx;
        POINT origin{};
        if(FAILED(image->BeginDraw(nullptr,IID_PPV_ARGS(&dx),&origin)))return false;
        ComPtr<ID3D11Texture2D> tex;
        bool good=SUCCEEDED(dx.As(&tex));
        if(good){
            GdiFlush();
            D3D11_BOX area{(UINT)origin.x,(UINT)origin.y,0,(UINT)origin.x+frame.w,(UINT)origin.y+frame.h,1};
            context->UpdateSubresource(tex.Get(),0,&area,frame.bits,frame.w*4,0);
        }
        return SUCCEEDED(image->EndDraw())&&good;
    }
    bool photo(IDCompositionVisual* visual,Surface& frame,bool transparent=false){
        ComPtr<IDCompositionSurface> image;
        return upload(frame,transparent,image)&&SUCCEEDED(visual->SetContent(image.Get()));
    }
};
// Never mutate a device used by a live visual from the warm-up thread.
// Hand the completed device to the UI only after a non-blocking signal check.
static Compositor compositor,stagingDevice;
static HANDLE warmThread=nullptr;
static double retryDeviceAfter=0;
static void warmComposition(){
    // Windows 7 has no DirectComposition. Never schedule a GPU retry there.
    static const bool supported=IsWindows8OrGreater();
    if(!supported)return;
    if(!warmThread&&nowMs()>=retryDeviceAfter&&motion()&&!compositor.ready()){
        warmThread=CreateThread(nullptr,0,[](void*)->DWORD{
            // Avoid device-driver initialization competing with the startup frame.
            Sleep(50);
            if(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))){
                if(!stagingDevice.create())stagingDevice.reset();
                CoUninitialize();
            }
            return 0;
        },nullptr,0,nullptr);
        if(!warmThread)retryDeviceAfter=nowMs()+30000;
    }
}
static bool warmed(bool wait=false){
    if(warmThread){
        if(WaitForSingleObject(warmThread,wait?INFINITE:0)!=WAIT_OBJECT_0)return false;
        CloseHandle(warmThread);warmThread=nullptr;
        if(!wait&&stagingDevice.ready()){
            compositor=std::move(stagingDevice);
            retryDeviceAfter=0;
            return true;
        }
        stagingDevice.reset();
        retryDeviceAfter=nowMs()+30000;
    }
    // On unsupported drivers (or remote sessions) do not synchronously retry
    // D3D11CreateDevice each time a popup opens or closes. Retry off the UI thread.
    if(wait)return false; // shutdown only
    if(compositor.ready())return true;
    warmComposition();
    return false;
}
// Both snapshots must fit *inside* the live window's rounded client boundary.
// DWM owns the outer border and shadow. PrintWindow includes invisible resize
// margins and returns black pixels there, so don't paint those over the live frame.
struct FrameMask {
    RECT rect{};
    int radius=0;
    void init(HWND h,const Rect& window){
        rect={0,0,window.dx,window.dy};
        RECT visible{};
        if(SUCCEEDED(DwmGetWindowAttribute(h,DWMWA_EXTENDED_FRAME_BOUNDS,&visible,sizeof(visible)))){
            OffsetRect(&visible,-window.x,-window.y);
            RECT bounded{};
            if(IntersectRect(&bounded,&visible,&rect))rect=bounded;
        }
        if(IsZoomed(h)||!(GetWindowLongW(h,GWL_STYLE)&(WS_THICKFRAME|WS_CAPTION)))return;
        DWORD pref=0,border=0;
        bool hasCorners=SUCCEEDED(DwmGetWindowAttribute(h,33,&pref,sizeof(pref))); // WINDOW_CORNER_PREFERENCE
        if(SUCCEEDED(DwmGetWindowAttribute(h,37,&border,sizeof(border))))hasCorners=true;
        RECT client{};GetClientRect(h,&client);MapWindowPoints(h,nullptr,(POINT*)&client,2);
        OffsetRect(&client,-window.x,-window.y);
        int edge=std::clamp((int)(client.left-rect.left),0,DpiScale(h,4));
        int trim=std::max(edge,std::min((int)border,DpiScale(h,3)));
        if(rect.right-rect.left<trim*2+4||rect.bottom-rect.top<trim*2+4)return;
        rect.left+=trim;rect.right-=trim;rect.bottom-=trim;
        if(trim)rect.top+=std::max(1,trim/2);
        if(hasCorners&&pref!=1){
            int nominal=DpiScale(h,pref==3?4:8);
            radius=std::max(1,nominal-trim+1);
        }
    }
    HRGN region()const{
        if(!radius)return CreateRectRgnIndirect(&rect);
        return CreateRoundRectRgn(rect.left,rect.top,rect.right+1,rect.bottom+1,2*radius,2*radius);
    }
    bool apply(IDCompositionVisual* layer)const{
        ComPtr<IDCompositionRectangleClip> mask;
        if(FAILED(compositor.comp->CreateRectangleClip(&mask)))return false;
        float r=(float)radius;
        return SUCCEEDED(mask->SetLeft((float)rect.left))&&SUCCEEDED(mask->SetTop((float)rect.top))&&
               SUCCEEDED(mask->SetRight((float)rect.right))&&SUCCEEDED(mask->SetBottom((float)rect.bottom))&&
               SUCCEEDED(mask->SetTopLeftRadiusX(r))&&SUCCEEDED(mask->SetTopLeftRadiusY(r))&&
               SUCCEEDED(mask->SetTopRightRadiusX(r))&&SUCCEEDED(mask->SetTopRightRadiusY(r))&&
               SUCCEEDED(mask->SetBottomLeftRadiusX(r))&&SUCCEEDED(mask->SetBottomLeftRadiusY(r))&&
               SUCCEEDED(mask->SetBottomRightRadiusX(r))&&SUCCEEDED(mask->SetBottomRightRadiusY(r))&&
               SUCCEEDED(layer->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT))&&SUCCEEDED(layer->SetClip(mask.Get()));
    }
};
struct ThemeScene {
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> oldFrame;
    bool attached=false,playing=false;
    void detach(){
        if(target){target->SetRoot(nullptr);if(compositor.comp)compositor.comp->Commit();}
        oldFrame.Reset();target.Reset();attached=false;playing=false;
    }
    ~ThemeScene(){detach();}
    bool cover(HWND h,Surface& before,const FrameMask& mask,bool commit=true){
        auto& device=compositor.comp;
        if(FAILED(device->CreateTargetForHwnd(h,TRUE,&target))||
           FAILED(device->CreateVisual(&oldFrame))||!compositor.photo(oldFrame.Get(),before)||!mask.apply(oldFrame.Get())||
           FAILED(target->SetRoot(oldFrame.Get()))||(commit&&FAILED(device->Commit())))return false;
        attached=true;return true;
    }
    static constexpr double duration=.735,fadeTime=.275;
    static bool curve(float base,float extent,ComPtr<IDCompositionAnimation>& v){
        // Start with a nonzero radial speed. The old cubic ease-in spent the
        // first 150ms changing only a few pixels under the icon.
        float c=extent/(float)duration,b=c/(float)duration,d=b/(float)duration;
        return SUCCEEDED(compositor.comp->CreateAnimation(&v))&&
               SUCCEEDED(v->AddCubic(0,base,1.14f*c,.72f*b,-.86f*d))&&
               SUCCEEDED(v->End(duration,base+extent));
    }
    bool dissolve(){
        ComPtr<IDCompositionEffectGroup> effect;
        ComPtr<IDCompositionAnimation> alpha;
        float v=1.f/(float)fadeTime;
        playing=SUCCEEDED(compositor.comp->CreateEffectGroup(&effect))&&
                SUCCEEDED(compositor.comp->CreateAnimation(&alpha))&&
                SUCCEEDED(alpha->AddCubic(0,1,-.5f*v,-2.f*v*v,1.5f*v*v*v))&&
                SUCCEEDED(alpha->End(fadeTime,0))&&SUCCEEDED(effect->SetOpacity(alpha.Get()))&&
                SUCCEEDED(oldFrame->SetEffect(effect.Get()));
        return playing;
    }
    bool play(HWND owner,POINT pt,float farthest){
        Surface captured;
        Surface* after=retainedFrame(owner);
        if(!after){
            if(!captured.snapshot(owner))return false;
            after=&captured;
        }
        auto& device=compositor.comp;
        ComPtr<IDCompositionVisual> fresh;
        ComPtr<IDCompositionRectangleClip> aperture;
        ComPtr<IDCompositionAnimation> l,r,t,b,radius;
        if(FAILED(device->CreateVisual(&fresh))||!compositor.photo(fresh.Get(),*after)||
           FAILED(device->CreateRectangleClip(&aperture))||
           !curve((float)pt.x,-farthest,l)||!curve((float)pt.x,farthest,r)||
           !curve((float)pt.y,-farthest,t)||!curve((float)pt.y,farthest,b)||!curve(0,farthest,radius))return false;
        auto a=radius.Get();
        if(FAILED(aperture->SetLeft(l.Get()))||FAILED(aperture->SetRight(r.Get()))||
           FAILED(aperture->SetTop(t.Get()))||FAILED(aperture->SetBottom(b.Get()))||
           FAILED(aperture->SetTopLeftRadiusX(a))||FAILED(aperture->SetTopLeftRadiusY(a))||
           FAILED(aperture->SetTopRightRadiusX(a))||FAILED(aperture->SetTopRightRadiusY(a))||
           FAILED(aperture->SetBottomLeftRadiusX(a))||FAILED(aperture->SetBottomLeftRadiusY(a))||
           FAILED(aperture->SetBottomRightRadiusX(a))||FAILED(aperture->SetBottomRightRadiusY(a))||
           FAILED(fresh->SetClip(aperture.Get()))||
           FAILED(fresh->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT))||
           FAILED(oldFrame->AddVisual(fresh.Get(),TRUE,nullptr)))return false;
        playing=true;return true;
    }
};
}
