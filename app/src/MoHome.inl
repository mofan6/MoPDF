#include "MoDraw.inl"
#include "MoLandscape.inl"
namespace Mo {
HDC homeTile(int width,int height);
namespace Shelf { static bool tickRail(MainWindow*,HDC); static bool tickCovers(MainWindow*,HDC); }
// The reader buffer is the clean home plate. Hover never recreates the
// link list, orders the history or re-rasterizes the whole landscape.
void presentHome(MainWindow* win,HDC dc){
    auto h=win->hwndCanvas;
    if(!win->buffer||!win->buffer->hdcBuffer){win->homeSlide.reset();stop(h,0x4d51);return;}
    float s=DpiGetForHwnd(h)/96.f;
    HDC out=dc?dc:GetDC(h);
    bool full=dc!=nullptr;
    if(win->homeSlide){
        if(drawHomeSlide(win,out,full)){
            if(!dc&&out)ReleaseDC(h,out);
            return;
        }
        // Restore the exact page and any hover that arrived during the slide.
        full=true;
    }
    if(full){
        win->buffer->Flush(out);
        if(win->homeSlide){
            GdiFlush();
            win->homeSlide.reset();
        }
    }
    bool ticking=win->IsCurrentTabShelf()&&Shelf::tickRail(win,dc?nullptr:out);
    if(win->IsCurrentTabShelf())ticking|=Shelf::tickCovers(win,dc?nullptr:out);
    for(auto link:win->staticLinks){
        if(link->shelfRow)continue; // painted together with the moving selection
        if(!link->dirty&&(!full||!link->tint.to))continue;
        float a=link->tint.val();
        link->dirty=link->tint.running();
        ticking|=link->dirty;
        Rect r=link->rect;
        if(!out||r.dx<1||r.dy<1)continue;
        if(a<=0){
            BitBlt(out,r.x,r.y,r.dx,r.dy,win->buffer->hdcBuffer,r.x,r.y,SRCCOPY);
            continue;
        }
        HDC tile=homeTile(r.dx,r.dy);
        if(!tile)continue;
        BitBlt(tile,0,0,r.dx,r.dy,win->buffer->hdcBuffer,r.x,r.y,SRCCOPY);
        {
            G g(tile);g.SetPageUnit(gp::UnitPixel);g.ScaleTransform(s,s);
            g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
            float w=r.dx/s,ht=r.dy/s;
            bool open=str::Eq(link->target,kLinkOpenFile),sort=str::Eq(link->target,"<mo.sort>");
            bool chip=w<42,action=str::Eq(link->target,"<mo.settings>")||
                str::Eq(link->target,"<mo.options>")||str::Eq(link->target,"<mo.keys>");
            unsigned accent=colors().accent;
            if(open){
                box(g,.6f,4.6f,w-1.2f,40.8f,10.5f,ink(0xffffff,int(24*a)),ink(0xffffff,int(100*a)));
                box(g,w-63,14,52,22,5,ink(0xffffff,int(34*a)));
            }else{
                float radius=link->radius>0?link->radius:chip?10.f:sort?8.f:action?14.f:12.f;
                box(g,.65f,.65f,w-1.3f,ht-1.3f,radius-.65f,ink(accent,int((chip?43:17)*a)),
                    ink(accent,int((sort?49:148)*a)));
                if(action&&w>=153){
                    float d=1.6f*a;
                    box(g,14-d,ht*.5f-17-d,34+2*d,34+2*d,10+d,ink(accent,int(33*a)));
                }
                if(action&&w>205){
                    // Cover just the original chevron and glide its replacement.
                    box(g,w-31,ht*.5f-10,22,20,3,ink(blend(colors().tile,accent,int(17*a))));
                    symbol(g,0xe76c,w-21+3.4f*a,ht*.5f,11,ink(blend(colors().low,accent,int(a*255))));
                }
            }
        }
        BitBlt(out,r.x,r.y,r.dx,r.dy,tile,0,0,SRCCOPY);
    }
    if(!dc&&out)ReleaseDC(h,out);
    if(!ticking)stop(h,0x4d51);
}
void hoverHome(MainWindow* win,int index){
    bool immediate=!motion();
    int old=win->moHovered;
    if(old>=0&&old<win->staticLinks.Size()){
        auto link=win->staticLinks.At(old);link->dirty=true;link->tint.move(0,immediate);
    }
    win->moHovered=index;
    if(index>=0&&index<win->staticLinks.Size()){
        auto link=win->staticLinks.At(index);link->dirty=true;
        link->tint.move(1,immediate);
        if(link->tint.start)link->tint.start-=12;
    }
    if(!immediate)animate(win->hwndCanvas,0x4d51);
    if(!win->homeSlide)presentHome(win);
}
static void pages(G& g,float x,float y,float ratio,float intro){
    int id=schemeIndex();const auto& c=colors();
    geese(g,x+(1-intro)*35*ratio,y+(1-intro)*12*ratio,8*ratio,
        ink((id&1)?c.sun:c.fg, (int)(intro*195)),sinf(intro*8.f));
}
static gp::Bitmap* heroCache=nullptr;
static gp::Bitmap* birdLayer=nullptr;
static HBITMAP resizeLandscape=nullptr;
struct FanRegion {
    HWND canvas=nullptr;
    int left=0,top=0,x=0,y=0,w=0,h=0;
    float dpi=1,ratio=1,cx=0,cy=0;
};
static FanRegion fan;
static bool paintFan(float intro){
    // Keep links, thumbnails, text and the hero background intact. Only the
    // flock of birds moves across the sky.
    if(!birdLayer||birdLayer->GetWidth()!=fan.w||birdLayer->GetHeight()!=fan.h){
        delete birdLayer;
        birdLayer=new gp::Bitmap(fan.w,fan.h,PixelFormat32bppPARGB);
        if(birdLayer->GetLastStatus()!=gp::Ok){delete birdLayer;birdLayer=nullptr;return false;}
    }
    {
        G layer(birdLayer);layer.SetPageUnit(gp::UnitPixel);
        layer.SetCompositingMode(gp::CompositingModeSourceCopy);
        if(layer.DrawImage(heroCache,gp::Rect(0,0,fan.w,fan.h),fan.x,fan.y,fan.w,fan.h,gp::UnitPixel)!=gp::Ok)return false;
        layer.SetCompositingMode(gp::CompositingModeSourceOver);
        layer.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        layer.TranslateTransform(-(float)fan.x,-(float)fan.y);
        layer.ScaleTransform(fan.dpi,fan.dpi);
        pages(layer,fan.cx,fan.cy,fan.ratio,intro);
    }
    return true;
}
bool tickFan(MainWindow* win){
    if(win->IsCurrentTabShelf())return false;
    double now=frameTime();
    float intro=ease((now-win->moIntroTime)/610.);
    HWND hwnd=win->hwndCanvas;
    if(fan.canvas!=hwnd||!heroCache||intro>=1||!motion()||
       !win->buffer||GetUpdateRect(hwnd,nullptr,FALSE)||!paintFan(intro))return false;
    int x=fan.left+fan.x,y=fan.top+fan.y;
    HDC dst=win->buffer->GetDC();
    {G g(dst);g.SetPageUnit(gp::UnitPixel);g.DrawImage(birdLayer,x,y,fan.w,fan.h);}
    auto out=GetDC(hwnd);BitBlt(out,x,y,fan.w,fan.h,dst,x,y,SRCCOPY);ReleaseDC(hwnd,out);
    return true;
}
void freeHero(){
    delete birdLayer;birdLayer=nullptr;
    delete heroCache;heroCache=nullptr;
    if(resizeLandscape){DeleteObject(resizeLandscape);resizeLandscape=nullptr;}
    fan.canvas=nullptr;
}
static void hero(HWND hwnd,G& g,float x,float y,float w,float h,float progress,bool cn,bool allowOpen,bool resizing){
    auto saved=g.Save();g.TranslateTransform(x,y);
    float cx=w*.545f,cy=h*.262f;
    gp::Matrix mat;float tr[6];g.GetTransform(&mat);mat.GetElements(tr);
    float dpi=tr[0];int dx=(int)ceilf(w*dpi),dy=(int)ceilf(h*dpi);
    static int lastTheme=-1;
    if(lastTheme!=schemeIndex()){freeHero();lastTheme=schemeIndex();}
    static float lastDpi=0;
    // Resize the original landscape only. Birds, type and controls stay at
    // native resolution. The settled paint builds the exact-size landscape.
    bool changed=heroCache&&(heroCache->GetWidth()!=dx||heroCache->GetHeight()!=dy);
    bool preview=resizing&&changed&&lastDpi==dpi;
    if(!resizing&&resizeLandscape){DeleteObject(resizeLandscape);resizeLandscape=nullptr;}
    if(!heroCache||lastDpi!=dpi||(changed&&!preview)){
        freeHero();lastDpi=dpi;
        heroCache=new gp::Bitmap(dx,dy,PixelFormat32bppPARGB);
        G canvas(heroCache);canvas.SetPageUnit(gp::UnitPixel);
        canvas.SetSmoothingMode(gp::SmoothingModeAntiAlias);canvas.ScaleTransform(dpi,dpi);
        gp::GraphicsPath p;shape(p,0,0,w,h,22);
        canvas.SetClip(&p);
        landscape(canvas,w,h,schemeIndex(),true);
    }
    fan.canvas=nullptr;
    if(!preview&&w>=510){
        float ratio=std::min(h/237.f,w/750.f);
        int l=(int)floorf((cx-26*ratio)*dpi);
        int t=(int)floorf((cy-23*ratio)*dpi);
        int r=std::min(dx,(int)ceilf((cx+72*ratio)*dpi));
        int b=std::min(dy,(int)ceilf((cy+42*ratio)*dpi));
        fan={hwnd,(int)roundf(tr[4]),(int)roundf(tr[5]),l,t,r-l,b-t,dpi,ratio,cx,cy};
    }
    auto layer=g.Save();g.ResetTransform();
    int leftPx=(int)roundf(tr[4]),topPx=(int)roundf(tr[5]);
    bool drawn=false;
    if(preview){
        // Flatten the transparent corners onto the panel once. GDI can then
        // stretch a plain bitmap without resampling the alpha channel.
        if(!resizeLandscape)heroCache->GetHBITMAP(ink(colors().panel),&resizeLandscape);
        if(resizeLandscape){
            HDC out=g.GetHDC();
            if(out){
                HDC src=CreateCompatibleDC(out);
                if(src){
                    auto old=SelectObject(src,resizeLandscape);
                    int mode=SetStretchBltMode(out,COLORONCOLOR);
                    drawn=StretchBlt(out,leftPx,topPx,dx,dy,src,0,0,heroCache->GetWidth(),heroCache->GetHeight(),SRCCOPY);
                    SetStretchBltMode(out,mode);
                    SelectObject(src,old);
                    DeleteDC(src);
                }
                g.ReleaseHDC(out);
            }
        }
    }
    if(!drawn)g.DrawImage(heroCache,leftPx,topPx,dx,dy);
    // Composite the settled pose on the same small tile as moving frames.
    // Keep the full-size landscape clean for reuse during live resize.
    bool settled=fan.canvas&&progress>=1&&paintFan(1)&&
        g.DrawImage(birdLayer,leftPx+fan.x,topPx+fan.y,fan.w,fan.h)==gp::Ok;
    g.Restore(layer);
    if(w>=510&&!settled){
        gp::GraphicsPath clip;shape(clip,0,0,w,h,22);g.SetClip(&clip);
        pages(g,cx,cy,std::min(h/237.f,w/750.f),progress);
    }
    float left=w>580?40.f:24.f;
    float top=h*.5f-70.f;
    text(g,ui("Start reading","开始阅读"),left,top-2,w-left*2,46,cn?32.f:34.f,ink(colors().fg),true);
    text(g,!allowOpen?ui("Open","文件访问受限","File access restricted"):
        ui("Drop a document here",w<610?"拖放文档或选择文件":"将文档拖到这里，或从电脑中选择文件",
           w<610?"Drop a document here":"Drop a document here or browse your files"),
        left,top+48,w-left*2,24,14,ink(colors().low));
    if(allowOpen){
        float by=top+94;
        float bw=cn?173.f:184.f;
        box(g,left,by+3,bw,42,11,ink(0x000000,24));
        box(g,left,by,bw,42,11,ink(colors().button));
        symbol(g,0xe8e5,left+24,by+21,17,ink(0xffffff));
        text(g,ui("Open","打开文件","Open file"),left+41,by,bw-108,42,14,ink(0xffffff),true);
        box(g,left+bw-63,by+10,52,22,5,ink(0xffffff,35));
        text(g,L"Ctrl O",left+bw-63,by+10,52,22,12,ink(0xffffff),false,true,true);
    }
    g.Restore(saved);
}
} // namespace Mo

