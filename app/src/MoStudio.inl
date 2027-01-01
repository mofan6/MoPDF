// MoPDF 2026, GPLv3. Compiled with MoPDF.cpp.
#include <string>
#include <dwmapi.h>
#include <vector>
#include "MoMotion.h"
#include "MoAnnotations.h"
#include "MoLabels.inl"
#include "MoDraw.inl"
#include "MoLandscape.inl"
namespace Mo {void releaseType();void freeHero();}
void MoReleaseFaces(){
    Mo::freeHero();
    for(auto& f:Mo::fontCache){delete f.font;f.font=nullptr;}
    Mo::releaseType();
}
namespace Mo {
static bool dark(){return !IsLightColor(ThemeControlBackgroundColor());}
static bool cn(){return str::Eq(trans::GetCurrentLangCode(),"cn");}
static float scale(HWND h){return DpiScale(h,96)/96.f;}
static int px(float v){return (int)floorf(v+.5f);}
static double nowMs(){
    static const double unit=[](){LARGE_INTEGER f{};QueryPerformanceFrequency(&f);return 1000.0/f.QuadPart;}();
    LARGE_INTEGER tick{};QueryPerformanceCounter(&tick);return tick.QuadPart*unit;
}
void captionMark(HDC dc,int x,int y,int edge,bool hot){
    G g(dc);g.SetPageUnit(gp::UnitPixel);g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    if(hot){
        float pad=edge*.23f;
        box(g,x-pad,y-pad,edge+2*pad,edge+2*pad,edge*.45f,ink(colors().accent,38));
    }
    monogram(g,(float)x,(float)y,(float)edge);
}
static C fg(int a=255){return ink(colors().fg,a);}
static C low(int a=255){return ink(colors().low,a);}
static C violet(int a=255){return ink(colors().accent,a);}
static C panel(){return ink(colors().panel);}
static C tile(){return ink(colors().tile);}
static C rule(){return ink(colors().fg,dark()?30:24);}
static C active(int a=255){return ink(colors().active,a);}
static void prep(G& g,float s){
    g.SetPageUnit(gp::UnitPixel);g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(gp::TextRenderingHintClearTypeGridFit);g.SetTextContrast(3);g.ScaleTransform(s,s);
}
static void stroke(G& g,float x,float y,float u,float v,C c,float w=1){
    gp::Pen p(c,w);p.SetLineCap(gp::LineCapRound,gp::LineCapRound,gp::DashCapRound);g.DrawLine(&p,x,y,u,v);
}
static void ownWindowRim(HWND h){
    // The popup owns one outline. Prevent DWM from adding a second non-client border.
    if(!(GetWindowLongW(h,GWL_STYLE)&WS_CHILD)){
        DWORD noBorder=0xfffffffeu, square=1;
        DwmSetWindowAttribute(h,34,&noBorder,sizeof(noBorder));
        DwmSetWindowAttribute(h,33,&square,sizeof(square));
    }
}
static void roundWindow(HWND h,int radius){
    ownWindowRim(h);
    Rect r=WindowRect(h);int d=DpiScale(h,radius*2);
    HRGN region=CreateRoundRectRgn(0,0,r.dx+1,r.dy+1,d,d);
    if(!SetWindowRgn(h,region,TRUE))DeleteObject(region);
}
static void leave(HWND h){TRACKMOUSEEVENT e{sizeof(e),TME_LEAVE,h,0};TrackMouseEvent(&e);}
// Use the same outer contour and concentric inner contour in the compositor
// and in the resting surface. All quantities below are physical pixels.
static float glassStroke(float dpi){return std::clamp(.72f*dpi,1.f,1.75f);}
static unsigned glassLine(){return blend(colors().panel,colors().fg,dark()?48:39);}
static DWORD mixSample(DWORD a,DWORD b,int t){
    DWORD rb=((a&0xff00ff)*(8-t)+(b&0xff00ff)*t+0x40004)>>3;
    DWORD g=((a&0xff00)*(8-t)+(b&0xff00)*t+0x400)>>3;
    return 0xff000000|(rb&0xff00ff)|(g&0xff00);
}
// Sample the same two linear passes as Surface::expand, but only at the
// translucent corners. A hardware-composited backdrop stays at quarter scale.
static DWORD quarterPixel(const DWORD* src,int w,int h,int x,int y){
    int ix=(x+2)/4,iy=(y+2)/4;
    int ty=2*((y+2)%4)+1;
    auto top=src+std::max(iy-1,0)*w,bottom=src+std::min(iy,h-1)*w;
    auto column=[&](int i){return mixSample(top[i],bottom[i],ty);};
    return mixSample(column(std::max(ix-1,0)),column(std::min(ix,w-1)),2*((x+2)%4)+1);
}
struct GlassMask {
    struct Sample {int x,y;BYTE alpha,line;};
    std::vector<Sample> corners;
    std::vector<int> cut;
    std::vector<DWORD> saved;
    int w=0,h=0,n=0;
    float radius=0,stroke=0;
    // Exact horizontal coverage, integrated vertically only where the circle
    // actually intersects this pixel. Axis-aligned portions need no sampling.
    static float area(int x,int y,float r,float inset){
        float rr=r-inset;
        if(rr<=0||x+1<=inset||y+1<=inset)return 0;
        float dx=std::max(0.f,r-x),dy=std::max(0.f,r-y);
        if(dx*dx+dy*dy<=rr*rr)return 1;
        float u=std::max(0.f,dx-1),v=std::max(0.f,dy-1);
        if(u*u+v*v>=rr*rr)return 0;
        float top=std::max(float(y),inset),step=(y+1-top)/16,sum=0;
        for(int j=0;j<16;j++){
            float a=std::max(0.f,r-top-step*(j+.5f));
            float left=r-sqrtf(std::max(0.f,rr*rr-a*a));
            sum+=std::clamp(x+1-left,0.f,1.f);
        }
        return sum*step;
    }
    void fit(int width,int height,float rad,float line){
        rad=std::min({rad,width*.5f,height*.5f});
        if(width==w&&height==h&&radius==rad&&stroke==line)return;
        w=width;h=height;radius=rad;stroke=line;
        n=std::min({(int)ceilf(rad),w/2,h/2});corners.clear();
        cut.assign(n,0);
        for(int y=0;y<n;y++)for(int x=0;x<n;x++){
            float outer=area(x,y,rad,0),inner=area(x,y,rad,line);
            if(inner>=1)continue;
            int rim=outer>0?px(255*std::clamp(1-inner/outer,0.f,1.f)):255;
            BYTE coverage=(BYTE)px(255*outer);
            if(!coverage)cut[y]=x+1;
            corners.push_back({x,y,coverage,(BYTE)rim});
        }
    }
    template<class F>void eachCorner(F fn)const{
        for(const auto& p:corners){
            fn(p.x,p.y,p);fn(w-1-p.x,p.y,p);
            fn(p.x,h-1-p.y,p);fn(w-1-p.x,h-1-p.y,p);
        }
    }
    void paint(DWORD* bits,int pitch,const DWORD* backdrop,int bw,int bh,int ox,int oy,bool quarter=false)const{
        DWORD line=glassLine();
        auto rim=[&](int x,int y,int a){
            auto& c=bits[y*pitch+x];c=0xff000000|blend(c,line,a);
        };
        for(int k=0;k<stroke&&k<n;k++){
            int amount=px(std::min(1.f,stroke-k)*255);
            for(int x=n;x<w-n;x++){rim(x,k,amount);rim(x,h-1-k,amount);}
            for(int y=n;y<h-n;y++){rim(k,y,amount);rim(w-1-k,y,amount);}
        }
        int scale=quarter?4:1;
        eachCorner([&](int x,int y,const Sample& p){
            rim(x,y,p.line);
            int u=x+ox,v=y+oy;
            if(backdrop&&p.alpha<255&&(unsigned)u<(unsigned)(bw*scale)&&(unsigned)v<(unsigned)(bh*scale)){
                auto& c=bits[y*pitch+x];
                DWORD bg=quarter?quarterPixel(backdrop,bw,bh,u,v):backdrop[v*bw+u];
                c=0xff000000|blend(bg,c,p.alpha);
            }
        });
    }
    // A live native edit, IME or listbox requires normal Windows redirection.
    // Preserve *every* partially covered pixel blended against its backdrop.
    HRGN region()const{
        HRGN result=CreateRectRgn(0,0,w,h);
        HRGN row=CreateRectRgn(0,0,0,0);
        for(int i=0;i<n&&cut[i];i++)for(int y:{i,h-1-i}){
            SetRectRgn(row,0,y,cut[i],y+1);CombineRgn(result,result,row,RGN_DIFF);
            SetRectRgn(row,w-cut[i],y,w,y+1);CombineRgn(result,result,row,RGN_DIFF);
        }
        DeleteObject(row);return result;
    }
    // GDI never guarantees the high byte of a DIB. Only the edge samples
    // need premultiplication. Restore straight RGB for subsequent transitions.
    bool upload(HWND window,HDC dc,DWORD* bits,int pitch,BYTE opacity,int dx=0,int dy=0,POINT* dest=nullptr){
        GdiFlush();
        DWORD* src=bits+dy*pitch+dx;
        for(int y=0;y<h;y++){
            auto line=src+y*pitch;
            for(int x=0;x<w;x++)line[x]|=0xff000000;
        }
        saved.clear();
        eachCorner([&](int x,int y,const Sample& p){
            if(p.alpha==255)return;
            auto& c=src[y*pitch+x];saved.push_back(c);
            c=(DWORD(p.alpha)<<24)|blend(0,c,p.alpha);
        });
        POINT origin{};SIZE size{dest?w:pitch,dest?h:h+2*dy};
        BLENDFUNCTION fn{AC_SRC_OVER,0,opacity,AC_SRC_ALPHA};
        bool ok=UpdateLayeredWindow(window,nullptr,dest,&size,dc,&origin,0,&fn,ULW_ALPHA)!=FALSE;
        int i=0;
        eachCorner([&](int x,int y,const Sample& p){
            if(p.alpha<255)src[y*pitch+x]=saved[i++];
        });
        return ok;
    }
};
// One device-pixel capsule for both dialog check boxes and settings cards.
// Coverage uses signed distance. Each pixel is composited once, avoiding the
// jagged double rim left by stacking two filled GDI+ paths at fractional DPI.
static void switchPill(G& g,float x,float cy,float v,bool enabled,bool focus,float hover){
    gp::Matrix matrix;float m[6];g.GetTransform(&matrix);matrix.GetElements(m);
    float s=m[0];if(s<=0)return;
    float R=9.5f*s,L=9.f*s;
    int pad=px(3*s)+2,w=px(37*s)+2*pad,h=px(19*s)+2*pad;
    std::vector<DWORD> pixels(w*h);
    unsigned base=blend(colors().tile,colors().low,dark()?100:122);
    unsigned fill=blend(base,colors().button,px(255*v));
    fill=blend(fill,colors().accent,px(hover*23));
    auto mix=[](float t){return std::clamp(t,0.f,1.f);};
    for(int j=0;j<h;j++)for(int i=0;i<w;i++){
        float u=i+.5f-w*.5f,y=j+.5f-h*.5f;
        float d=std::max(0.f,fabsf(u)-L);
        float dist=sqrtf(d*d+y*y)-R;
        float cover=mix(.5f-dist);
        float knobX=u-(2*v-1)*L;
        float shadowY=y-.72f*s;
        float penumbra=mix((9.f*s-sqrtf(knobX*knobX+shadowY*shadowY))/(2.7f*s));
        unsigned rgb=blend(fill,0x061219,px(54*penumbra));
        float knob=mix(7.f*s+.5f-sqrtf(knobX*knobX+y*y));
        rgb=blend(rgb,0xffffff,px(255*knob));
        if(focus&&dist>.5f){cover=.8f*mix(s*.61f+.5f-fabsf(dist-1.85f*s));rgb=colors().accent;}
        int alpha=px(cover*(enabled?255:119));
        pixels[j*w+i]=(alpha<<24)|rgb;
    }
    gp::Bitmap raster(w,h,w*4,PixelFormat32bppARGB,(BYTE*)pixels.data());
    auto state=g.Save();g.ResetTransform();
    g.DrawImage(&raster,px(x*s+m[4])-pad,px(cy*s+m[5]-h*.5f),w,h);g.Restore(state);
}
float Spring::val()const{
    return start?from+(to-from)*ease((nowMs()-start)/(double)duration):to;
}
bool Spring::running()const{return start&&nowMs()-start<duration;}
void Spring::move(float x,bool instant){
    if(to==x&&!instant)return;
    from=val();to=x;
    start=instant||from==to||!motion()?0:nowMs();
    if(!start)from=x;
}
bool SegmentMotion::advance(float next, double now, Track track, bool snap) {
    if (snap) {
        value = from = target = next;
        start = -1;
        return false;
    }
    if (next != target) {
        from = value; // redirect from the last displayed frame
        target = next;
        start = now;
    }
    const int duration = track == Indicator ? 320 : 180;
    if (start < 0 || from == target || now - start >= duration) {
        value = target;
        start = -1;
        return false;
    }
    double t = (now - start) / duration;
    float p = track == Ink ? cubicEase(t, .25, .1, .25, 1) : cubicEase(t, .2, .86, .24, 1.16);
    float distance = target - from;
    // Crossing several documents should rebound no farther than a single step.
    if (track == Indicator && p > 1) distance = std::clamp(distance, -1.f, 1.f);
    value = target + distance * (p - 1);
    return true;
}
void Glide::advance(double now){
    if(!moving)return;
    float t=(float)((now-stamp)*.001);
    if(t<=0)return;
    stamp=now;
    float d=value-target,c=cosf(30*t),q=sinf(30*t),decay=expf(-40*t);
    value=target+decay*(d*c+(speed+40*d)*q/30);
    speed=decay*(speed*c-(40*speed+2500*d)*q/30);
    if(fabsf(value-target)<.025f&&fabsf(speed)<2.f){value=target;speed=0;moving=false;}
}
void Glide::aim(float next,bool snap){
    double now=nowMs();advance(now);stamp=now;
    target=next;
    if(snap){value=next;speed=0;moving=false;return;}
    if((next-value)*speed<0)speed=0;
    speed=std::clamp(speed,-1300.f,1300.f);
    moving=true;
}
void HoverTrack::show(float next,bool snap){
    bool instant=!motion();
    position.aim(next,snap||instant||opacity.val()<.02f);
    opacity.move(1,instant);
}
void HoverTrack::hide(bool instant){
    opacity.move(0,instant);
    if(instant)position={};
}
template<size_t N>struct HoverItems {
    Spring items[N]{};
    void change(int oldIndex,int newIndex){
        if(oldIndex>=0&&oldIndex<N)items[oldIndex].move(0);
        if(newIndex>=0&&newIndex<N)items[newIndex].move(1);
    }
    float tint(int i)const{return items[i].val();}
    bool running()const{
        for(auto& a:items)if(a.running())return true;
        return false;
    }
    HoverItems(){for(auto& a:items)a.duration=135;}
};
BookmarkBar::Span BookmarkBar::at(double now)const{
    if(!running(now))return {target,target};
    // FlClash v0.8.99 sidebar timing: reach in 60%, release after 35%.
    double t=(now-start)/duration;
    float lead=cubicEase(t/.60,.215,.61,.355,1);
    float trail=cubicEase((t-.35)/.65,.645,.045,.355,1);
    // On a reversal inside the stretched span both ends can retract immediately.
    return {from.top+(target-from.top)*(target>from.bottom?trail:lead),
            from.bottom+(target-from.bottom)*(target<from.top?trail:lead)};
}
static bool annotationEditor(HWND h){
    wchar_t cls[64]{};
    return GetClassNameW(h,cls,dimof(cls))&&!lstrcmpW(cls,annotationClass);
}
struct Surface {
    HDC dc=nullptr;HBITMAP bmp=nullptr;HGDIOBJ prev=nullptr;DWORD* bits=nullptr;int w=0,h=0;
    gp::Bitmap* baked=nullptr;
    GlassMask mask;
    const DWORD* blendedWith=nullptr;
    int blendedX=0,blendedY=0;
    ~Surface(){reset();}
    void reset(){
        delete baked;baked=nullptr;
        if(dc){SelectObject(dc,prev);DeleteDC(dc);} if(bmp)DeleteObject(bmp);
        bmp=nullptr;dc=nullptr;bits=nullptr;prev=nullptr;blendedWith=nullptr;
    }
    bool init(int width,int height){
        reset(); w=width;h=height;
        if(w<=0||h<=0||(INT64)w*h>36000000)return false;
        BITMAPINFO b{};auto& i=b.bmiHeader;i.biSize=sizeof(i);i.biWidth=w;i.biHeight=-h;
        i.biPlanes=1;i.biBitCount=32;
        dc=CreateCompatibleDC(nullptr);bmp=CreateDIBSection(dc,&b,DIB_RGB_COLORS,(void**)&bits,nullptr,0);
        if(!dc||!bmp||!bits){reset();return false;}
        prev=SelectObject(dc,bmp);
        if(!prev){reset();return false;}
        return true;
    }
    bool snapshot(HWND owner){
        if(!owner||IsIconic(owner)||!IsWindowVisible(owner))return false;
        auto r=WindowRect(owner);
        if(!init(r.dx,r.dy))return false;
        // These borderless windows can supply their entire client area,
        // including the native child controls, without a DWM round trip.
        if(GetPropW(owner,L"Mo.PrintPreview")||annotationEditor(owner))
            SendMessageW(owner,WM_PRINT,(WPARAM)dc,PRF_CLIENT|PRF_CHILDREN);
        else if(!PrintWindow(owner,dc,2)){reset();return false;}
        GdiFlush();return true;
    }
    void gaussian(int rad){
        std::vector<DWORD> tmp(w*h);
        for(int pass=0;pass<3;pass++)for(int axis=0;axis<2;axis++){
            int n=axis?h:w,lines=axis?w:h,stride=axis?w:1;
            for(int j=0;j<lines;j++){
                int off=axis?j:j*w,r=0,g=0,b=0;
                auto add=[&](int k,int m){
                    auto v=bits[off+stride*std::clamp(k,0,n-1)];
                    r+=m*((v>>16)&255);g+=m*((v>>8)&255);b+=m*(v&255);
                };
                for(int k=-rad;k<=rad;k++)add(k,1);
                for(int i=0;i<n;i++){
                    int d=2*rad+1;tmp[off+i*stride]=RGB(b/d,g/d,r/d);
                    add(i-rad,-1);add(i+rad+1,1);
                }
            }
            memcpy(bits,tmp.data(),w*h*4);
        }
    }
    // One soft frame per source. Duplicate the edge pixels rather than blending
    // the invisible resize margins into the image. Each pixel stays in sRGB.
    bool sampleQuarter(Surface& src,RECT area){
        if(!src.bits||!init((src.w+3)/4,(src.h+3)/4))return false;
        GdiFlush();
        int x0=std::clamp((int)area.left,0,src.w-1),x1=std::clamp((int)area.right-1,x0,src.w-1);
        int y0=std::clamp((int)area.top,0,src.h-1),y1=std::clamp((int)area.bottom-1,y0,src.h-1);
        for(int y=0;y<h;y++){
            auto a=src.bits+std::clamp(y*4+1,y0,y1)*src.w,b=src.bits+std::clamp(y*4+3,y0,y1)*src.w;
            for(int x=0;x<w;x++){
                int u=std::clamp(x*4+1,x0,x1),v=std::clamp(x*4+3,x0,x1);
                auto mean=[](DWORD a,DWORD b){return (a&b)+(((a^b)&0xfefefe)>>1);};
                bits[y*w+x]=mean(mean(a[u],a[v]),mean(b[u],b[v]));
            }
        }
        return true;
    }
    void blurQuarter(float sigma){gaussian(std::max(1,px(.25f*sigma-.4f)));}
    bool defocusQuarter(Surface& src,float sigma,RECT area){
        if(!sampleQuarter(src,area))return false;
        blurQuarter(sigma);
        return true;
    }
    bool defocus(Surface& src,float sigma,RECT area){
        Surface quarter;
        if(!quarter.defocusQuarter(src,sigma,area)||!init(src.w,src.h))return false;
        quarter.expand(bits,w,h,w);
        return true;
    }
    // Four output pixels per sample, separable bilinear interpolation with
    // replicated boundaries. This runs once before composition, never per frame.
    void expand(DWORD* dest,int width,int height,int stride){
        std::vector<DWORD> row(w);
        for(int y=0;y<height;y++){
            int iy=(y+2)/4;
            auto prev=bits+std::max(iy-1,0)*w,next=bits+std::min(iy,h-1)*w;
            for(int x=0;x<w;x++)row[x]=mixSample(prev[x],next[x],2*((y+2)%4)+1);
            auto out=dest+y*stride;
            out[0]=row[0];if(width>1)out[1]=row[0];
            for(int x=2,i=0;x<width;x+=4,i++){
                auto a=row[i],b=row[std::min(i+1,w-1)];
                out[x]=mixSample(a,b,1);
                if(x+1<width)out[x+1]=mixSample(a,b,3);
                if(x+2<width)out[x+2]=mixSample(a,b,5);
                if(x+3<width)out[x+3]=mixSample(a,b,7);
            }
        }
    }
    // Repeated separable box filters at quarter resolution approximate a Gaussian.
    void frost(HWND owner,int x,int y,int width,int height,float dpi){
        Surface base; reset();
        if(!owner||!IsWindow(owner)||!init((width+3)/4,(height+3)/4))return;
        auto* win=FindMainWindowByHwnd(owner);
        if(win&&win->hwndFrame==owner&&win->buffer&&win->buffer->hdcBuffer){
            // Use the document surface already rendered by the reader. Avoid recursive
            // PrintWindow() calls and avoid touching other applications' pixels.
            RECT all{0,0,w,h};SetDCBrushColor(dc,panel().ToCOLORREF());
            FillRect(dc,&all,(HBRUSH)GetStockObject(DC_BRUSH));
            POINT origin{};ClientToScreen(win->hwndCanvas,&origin);
            int left=std::max(x,(int)origin.x),top=std::max(y,(int)origin.y);
            int right=std::min(x+width,(int)origin.x+win->buffer->rect.dx);
            int bottom=std::min(y+height,(int)origin.y+win->buffer->rect.dy);
            if(right>left&&bottom>top){
                SetStretchBltMode(dc,COLORONCOLOR);
                StretchBlt(dc,(left-x)/4,(top-y)/4,(right-left+3)/4,(bottom-top+3)/4,
                    win->buffer->hdcBuffer,left-origin.x,top-origin.y,right-left,bottom-top,SRCCOPY);
            }
            GdiFlush();
        }else{
            if(!base.snapshot(owner)){reset();return;}
            auto wr=WindowRect(owner); x-=wr.x;y-=wr.y;
            for(int j=0;j<h;j++)for(int i=0;i<w;i++){
                int sx=std::clamp(x+i*4,0,base.w-1),sy=std::clamp(y+j*4,0,base.h-1);
                bits[j*w+i]=base.bits[sy*base.w+sx];
            }
            base.reset();
        }
        gaussian(std::max(2,px(3.5f*dpi)));
        // Apply the color wash in the blur buffer, before upsampling. A slider
        // or hover repaint can then reuse one opaque surface.
        bool night=dark();
        for(int i=0;i<w*h;i++){
            DWORD v=bits[i];int l=((v&255)+((v>>8)&255)*2+((v>>16)&255))/4;
            auto sat=[l](int c){return std::clamp(c+(c-l)/5,0,255);};
            unsigned glass=RGB(sat(v&255),sat((v>>8)&255),sat((v>>16)&255));
            int t=(205*(i/w))/h+(50*(i%w))/w;
            unsigned wash=blend(colors().tile,colors().panel,t);
            int density=(night?178:158)+t*(night?19:25)/255;
            bits[i]=blend(glass,wash,density);
        }
    }
    void glass(G& g,float W,float H,float radius=16,const Surface* bg=nullptr,int ox=0,int oy=0,bool quarter=false){
        gp::Matrix t;float m[6];g.GetTransform(&t);t.GetElements(m);
        int w0=px(W*m[0]),h0=px(H*m[3]);
        auto background=bg?bg->bits:nullptr;
        if(!baked||blendedWith!=background||ox!=blendedX||oy!=blendedY||
           baked->GetWidth()!=w0||baked->GetHeight()!=h0){
            blendedWith=background;blendedX=ox;blendedY=oy;
            delete baked;baked=new gp::Bitmap(w0,h0,PixelFormat32bppPARGB);
            if(baked->GetLastStatus()!=gp::Ok){delete baked;baked=nullptr;g.Clear(panel());return;}
            gp::BitmapData lock{};
            gp::Rect image(0,0,w0,h0);
            if(baked->LockBits(&image,gp::ImageLockModeWrite,PixelFormat32bppPARGB,&lock)!=gp::Ok){
                delete baked;baked=nullptr;g.Clear(panel());return;
            }
            auto pixels=(DWORD*)lock.Scan0;int pitch=lock.Stride/4;
            if(bits&&w*4>=w0&&h*4>=h0)expand(pixels,w0,h0,pitch);
            else for(int y=0;y<h0;y++)std::fill_n(pixels+y*pitch,w0,0xff000000|colors().tile);
            if(radius>1){
                mask.fit(w0,h0,radius*m[0],glassStroke(m[0]));
                mask.paint(pixels,pitch,background,bg?bg->w:0,bg?bg->h:0,ox,oy,quarter);
            }
            baked->UnlockBits(&lock);
        }
        auto state=g.Save();g.ResetTransform();
        int dx=px(m[4]),dy=px(m[5]);
        g.SetCompositingMode(gp::CompositingModeSourceCopy);
        g.DrawImage(baked,dx,dy,w0,h0);g.Restore(state);
    }
};
// Prepare only the closing tab, once. The title bar can then crossfade
// the original pixels and this soft copy without filtering a whole frame.
gp::Bitmap* softTab(gp::Bitmap& image,float sigma){
    int w=image.GetWidth(),h=image.GetHeight();
    Surface src,quarter;
    if(!src.init(w,h))return nullptr;
    {
        G g(src.dc);
        if(g.DrawImage(&image,0,0,w,h)!=gp::Ok)return nullptr;
    }
    if(!quarter.defocusQuarter(src,sigma,{0,0,w,h}))return nullptr;
    auto result=std::make_unique<gp::Bitmap>(w,h,PixelFormat32bppPARGB);
    gp::Rect bounds(0,0,w,h);
    gp::BitmapData pixels{};
    if(result->LockBits(&bounds,gp::ImageLockModeWrite,PixelFormat32bppPARGB,&pixels)!=gp::Ok)return nullptr;
    quarter.expand((DWORD*)pixels.Scan0,w,h,pixels.Stride/4);
    result->UnlockBits(&pixels);
    return result.release();
}
// Home hover painting runs synchronously on the UI thread. Share the
// temporary DIB across links and windows without holding any window DC.
HDC homeTile(int width,int height){
    static Surface tile;
    if(!tile.dc||tile.w<width||tile.h<height){
        if(!tile.init(std::max(width,tile.w),std::max(height,tile.h)))return nullptr;
    }
    return tile.dc;
}
static HWND surfaceWnd(HWND owner,const wchar_t* type,WNDPROC p,void* arg,int x,int y,int w,int h,DWORD ex){
    WNDCLASSEXW wc{sizeof(wc)};wc.hInstance=GetModuleHandleW(nullptr);
    wc.style=0;wc.lpfnWndProc=p;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=type;
    RegisterClassExW(&wc);
    HWND window=CreateWindowExW(ex|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,type,L"",WS_POPUP,x,y,w,h,owner,nullptr,wc.hInstance,arg);
    BOOL custom=TRUE;
    if(window)DwmSetWindowAttribute(window,DWMWA_TRANSITIONS_FORCEDISABLED,&custom,sizeof(custom));
    return window;
}
}
namespace Mo {static Surface* retainedFrame(HWND);}
#include "MoComposition.inl"
#include "MoPopup.inl"
#include "MoTransition.inl"
#include "MoScroll.inl"
#include "MoDock.inl"
#include "MoAnnot.inl"
#include "MoPanels.inl"
#include "MoPen.inl"
#include "MoSidebarDrag.inl"
#include "MoGlass.inl"
#include "MoSettings.inl"
#include "MoCapture.inl"
#include "MoAssociationPanel.inl"

#include "MoType.inl"
#include "MoFrames.inl"
