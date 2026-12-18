// A frozen document surface, independent of the desktop, floating dock and edit overlays.
// The selection is always in native canvas pixels; only its controls use DIPs.
namespace Mo {
bool canCaptureRegion(MainWindow* win){
    return win&&win->IsDocLoaded()&&win->AsFixed()&&HasPermission(Perm::CopySelection)&&
        win->presentation!=PM_BLACK_SCREEN&&win->presentation!=PM_WHITE_SCREEN;
}
namespace {
struct RegionCapture {
    enum Hit {None=0,Left=1,Right=2,Top=4,Bottom=8,Move=16,New=17,Copy=18,Save,Cancel,Bar};
    HWND h=nullptr,canvas=nullptr;
    Surface image,shade,frame;
    RECT crop{},original{},bar{},keys[3]{};
    POINT anchor{};
    float s=1;
    int drag=None,down=None,hover=None,failed=None;
    bool saving=false;
    HoverItems<3> over;
    int width()const{return crop.right-crop.left;}
    int height()const{return crop.bottom-crop.top;}
    bool selected()const{return width()>=2&&height()>=2;}
    int d(float x)const{return px(x*s);}
    bool prepare(MainWindow* win){
        canvas=win->hwndCanvas;
        Rect view=win->AsFixed()->GetViewPort();
        Rect client=ClientRect(canvas);
        int w=std::min(view.dx,client.dx),v=std::min(view.dy,client.dy);
        if(w<100||v<60||!image.init(w,v)||!shade.init(w,v)||!frame.init(w,v))return false;
        s=std::min({scale(canvas),w/258.f,v/92.f});
        if(!DrawCaptureSnapshot(win,image.dc,{0,0,w,v}))return false;
        BitBlt(shade.dc,0,0,w,v,image.dc,0,0,SRCCOPY);
        G g(shade.dc);
        gp::SolidBrush dim(ink(0x111221,dark()?102:92));
        g.FillRectangle(&dim,0,0,w,v);
        return true;
    }
    void layout(){
        bar={};
        for(auto& rect:keys)rect={};
        if(drag)return;
        if(!selected()){
            int w=std::min(image.w-d(12),d(316)),x=(image.w-w)/2;
            bar={x,d(12),x+w,d(50)};
            keys[2]={bar.right-d(37),bar.top+d(4),bar.right-d(5),bar.bottom-d(4)};
            return;
        }
        int w=d(CanAccessDisk()?216:128),v=d(42),gap=d(12);
        int x=std::clamp(int(crop.right)-w,d(6),image.w-w-d(6));
        int y=crop.bottom+gap;
        if(y+v+d(6)>image.h)y=crop.top-v-gap;
        if(y<d(6))y=image.h-v-d(6);
        bar={x,y,x+w,y+v};
        int start=x+d(5);
        for(int k=0;k<3;++k){
            if(k==1&&!CanAccessDisk())continue;
            int right=k==2?int(bar.right)-d(5):start+d(80);
            keys[k]={start,y+d(5),right,y+v-d(5)};
            start=right+d(5);
        }
    }
    int hit(POINT p)const{
        for(int i=0;i<3;i++)if(PtInRect(&keys[i],p))return Copy+i;
        if(PtInRect(&bar,p))return Bar;
        if(!selected())return New;
        RECT b=crop;int pad=std::max(3,d(6));
        InflateRect(&b,pad,pad);
        if(!PtInRect(&b,p))return New;
        int edges=0;
        if(abs(p.x-crop.left)<=pad||abs(p.x-crop.right)<=pad)edges=p.x<(crop.left+crop.right)/2?Left:Right;
        if(abs(p.y-crop.top)<=pad||abs(p.y-crop.bottom)<=pad)edges|=p.y<(crop.top+crop.bottom)/2?Top:Bottom;
        return edges?edges:Move;
    }
    void cursor(int target){
        LPCWSTR id=IDC_CROSS;
        switch(target){
            case Copy:case Save:case Cancel:id=IDC_HAND;break;
            case Bar:id=IDC_ARROW;break;
            case Move:id=IDC_SIZEALL;break;
            case Left:case Right:id=IDC_SIZEWE;break;
            case Top:case Bottom:id=IDC_SIZENS;break;
            case Left|Top:case Right|Bottom:id=IDC_SIZENWSE;break;
            case Right|Top:case Left|Bottom:id=IDC_SIZENESW;break;
        }
        SetCursor(LoadCursorW(nullptr,id));
    }
    void moveBy(int dx,int dy){
        OffsetRect(&crop,std::clamp(dx,-int(crop.left),image.w-int(crop.right)),
                         std::clamp(dy,-int(crop.top),image.h-int(crop.bottom)));
    }
    void update(POINT p){
        p.x=std::clamp(p.x,0L,(LONG)image.w);
        p.y=std::clamp(p.y,0L,(LONG)image.h);
        crop=original;
        if(drag==New){
            crop={std::min(p.x,anchor.x),std::min(p.y,anchor.y),std::max(p.x,anchor.x),std::max(p.y,anchor.y)};
        }else if(drag==Move)moveBy(p.x-anchor.x,p.y-anchor.y);
        else{
            if(drag&Left)crop.left=std::min(p.x,crop.right-2);
            if(drag&Right)crop.right=std::max(p.x,crop.left+2);
            if(drag&Top)crop.top=std::min(p.y,crop.bottom-2);
            if(drag&Bottom)crop.bottom=std::max(p.y,crop.top+2);
        }
        InvalidateRect(h,nullptr,FALSE);
    }
    void draw(G& g){
        if(selected()){
            float x=crop.left/s,y=crop.top/s,w=width()/s,v=height()/s;
            gp::Pen outer(ink(0xffffff,210),3.f),inner(ink(colors().button),1.6f);
            g.DrawRectangle(&outer,x,y,w,v);g.DrawRectangle(&inner,x,y,w,v);
            for(int i=0;i<3;i++)for(int j=0;j<3;j++){
                if((i==1&&(j==1||w<32))||(j==1&&v<32))continue;
                box(g,x+i*w/2-3.5f,y+j*v/2-3.5f,7,7,3,ink(0xffffff),ink(colors().button));
            }
            wchar_t dims[48];
            swprintf_s(dims,L"%d × %d px",width(),height());
            const wchar_t* msg=dims;
            if(failed==Copy)msg=ui("Clipboard busy, try again","剪贴板正忙，请重试");
            if(failed==Save)msg=ui("Try another .png path","保存失败，请更换 .png 保存位置");
            float tw=failed?std::min(252.f,image.w/s-8):123.f;
            float tx=std::clamp(x,4.f,image.w/s-tw-4),ty=y>36?y-33:y+9;
            if(!drag&&ty+27>bar.top/s&&ty<bar.bottom/s+3&&tx+tw>bar.left/s&&tx<bar.right/s){
                ty=bar.top/s>34?bar.top/s-30:bar.bottom/s+6;
            }
            box(g,tx,ty,tw,24,7,ink(0x191a27,229));
            text(g,msg,tx,ty,tw,24,12,ink(0xffffff),false,true,true);
        }
        if(drag)return;
        float x=bar.left/s,y=bar.top/s,w=(bar.right-bar.left)/s,v=(bar.bottom-bar.top)/s;
        box(g,x-1,y+2,w+2,v+2,14,ink(0,35));
        box(g,x,y,w,v,13,panel(),rule());
        if(!selected()){
            captureGlyph(g,x+21,y+v/2,violet());
            text(g,ui("Drag to capture     Esc to cancel","拖动框选区域     Esc 取消"),x+36,y,w-72,v,13,fg(),false,true);
        }
        const int icons[]={0xe8c8,0xe74e,0xe711};
        for(int i=0;i<3;i++){
            auto& r=keys[i];if(IsRectEmpty(&r))continue;
            float l=r.left/s,t=r.top/s,bw=(r.right-r.left)/s,bh=(r.bottom-r.top)/s;
            float u=over.tint(i),p=down==i+Copy?1.f:0.f;
            C col=i==0?ink(0xffffff):i==2?low():fg();
            box(g,l+p,t+p,bw-2*p,bh-2*p,9,i==0?ink(blend(colors().button,0,px(22*u+15*p))):violet(px(28*u+15*p)));
            symbol(g,icons[i],l+(i==2?bw/2:18),t+bh/2,14,col);
            if(i!=2)text(g,i==0?ui("Copy","复制"):ui("Save","保存"),l+30,t,bw-34,bh,13,col,false,true);
        }
    }
    void paint(){
        PAINTSTRUCT ps{};HDC out=BeginPaint(h,&ps);
        auto r=ps.rcPaint;
        int w=r.right-r.left,v=r.bottom-r.top;
        int old=SaveDC(frame.dc);
        IntersectClipRect(frame.dc,r.left,r.top,r.right,r.bottom);
        BitBlt(frame.dc,r.left,r.top,w,v,shade.dc,r.left,r.top,SRCCOPY);
        if(selected())BitBlt(frame.dc,crop.left,crop.top,width(),height(),image.dc,crop.left,crop.top,SRCCOPY);
        {G g(frame.dc);prep(g,s);draw(g);}
        RestoreDC(frame.dc,old);
        BitBlt(out,r.left,r.top,w,v,frame.dc,r.left,r.top,SRCCOPY);
        EndPaint(h,&ps);
    }
    bool copy(){
        // CF_DIB accepts a completely owned buffer, even after this popup is gone.
        const size_t stride=width()*sizeof(DWORD),size=stride*height();
        HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,sizeof(BITMAPINFOHEADER)+size);
        if(!data)return false;
        auto hdr=(BITMAPINFOHEADER*)GlobalLock(data);
        if(!hdr){GlobalFree(data);return false;}
        hdr->biSize=sizeof(*hdr);hdr->biWidth=width();hdr->biHeight=height();
        hdr->biPlanes=1;hdr->biBitCount=32;hdr->biSizeImage=(DWORD)size;
        auto dst=(DWORD*)(hdr+1);
        GdiFlush();
        for(int y=crop.bottom-1;y>=crop.top;--y){
            const DWORD* src=image.bits+y*image.w+crop.left;
            for(int col=0;col<width();++col)*dst++=src[col]|0xff000000u;
        }
        GlobalUnlock(data);
        bool ok=false;
        if(OpenClipboard(h)){
            ok=EmptyClipboard()&&SetClipboardData(CF_DIB,data);
            CloseClipboard();
        }
        if(!ok)GlobalFree(data);
        return ok;
    }
    void action(int target){
        if(target==Cancel){DestroyWindow(h);return;}
        if(!selected()||!HasPermission(Perm::CopySelection))return;
        bool ok=false;
        if(failed){failed=None;InvalidateRect(h,nullptr,FALSE);}
        if(target==Copy)ok=copy();
        else if(target==Save&&CanAccessDisk()){
            SYSTEMTIME t;GetLocalTime(&t);
            WCHAR name[4096]{};
            swprintf_s(name,L"MoPDF-%04d%02d%02d-%02d%02d%02d.png",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
            OPENFILENAMEW file{sizeof(file)};
            HWND self=h;
            file.hwndOwner=h;file.lpstrFile=name;file.nMaxFile=ARRAYSIZE(name);file.lpstrDefExt=L"png";
            file.lpstrFilter=L"PNG (*.png)\0*.png\0";
            file.lpstrTitle=ui("Save screenshot","保存截图");
            file.Flags=OFN_OVERWRITEPROMPT|OFN_PATHMUSTEXIST|OFN_EXPLORER|OFN_NOCHANGEDIR;
            saving=true;
            BOOL accept=GetSaveFileNameW(&file);
            DWORD err=accept?0:CommDlgExtendedError();
            // The native save dialog can dispatch destruction of the owner.
            if(!IsWindow(self)||GetWindowLongPtrW(self,GWLP_USERDATA)!=(LONG_PTR)this)return;
            saving=false;
            if(!accept&&!err)return;
            if(accept&&wcslen(name)>4&&!_wcsicmp(name+wcslen(name)-4,L".png")){
                GdiFlush();
                auto bits=(BYTE*)(image.bits+crop.top*image.w+crop.left);
                gp::Bitmap png(width(),height(),4*image.w,PixelFormat32bppRGB,bits);
                auto encoder=GetEncoderClsid(L"image/png");
                ok=png.Save(name,&encoder,nullptr)==gp::Ok;
            }
        }else return;
        if(ok){
            HWND parent=canvas;
            DestroyWindow(h);
            if(IsWindow(parent))ShowTemporaryNotification(parent,target==Copy?
                local("Screenshot copied","截图已复制"):local("Screenshot saved","截图已保存"),1500);
        }else{
            // Keep focus and the selection so the user can immediately retry.
            failed=target;InvalidateRect(h,nullptr,FALSE);
        }
    }
    void point(int k){
        if(hover==k)return;
        over.change(hover-Copy,k-Copy);
        hover=k;
        if(over.running())animate(h,pulse);
        InvalidateRect(h,&bar,FALSE);
    }
    void key(WPARAM vk){
        if(vk==VK_ESCAPE){DestroyWindow(h);return;}
        if(drag||down||saving)return;
        bool ctrl=GetKeyState(VK_CONTROL)<0;
        if(ctrl&&vk=='A')crop={0,0,image.w,image.h};
        else if(vk==VK_RETURN||(ctrl&&vk=='C')){action(Copy);return;}
        else if(ctrl&&vk=='S'){action(Save);return;}
        else if(selected()&&vk>=VK_LEFT&&vk<=VK_DOWN){
            int step=GetKeyState(VK_SHIFT)<0?10:1;
            moveBy(vk==VK_LEFT?-step:vk==VK_RIGHT?step:0,vk==VK_UP?-step:vk==VK_DOWN?step:0);
        }else return;
        failed=None;layout();InvalidateRect(h,nullptr,FALSE);
    }
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){
        auto a=(RegionCapture*)GetWindowLongPtrW(h,GWLP_USERDATA);
        if(!a)return DefWindowProcW(h,m,w,l);
        POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        switch(m){
            case WM_ERASEBKGND:return TRUE;
            case WM_PAINT:a->paint();return 0;
            case WM_TIMER:
                if(w!=pulse)break;
                if(!a->over.running())stop(h,pulse);
                InvalidateRect(h,&a->bar,FALSE);return 0;
            case WM_SETCURSOR:
                GetCursorPos(&p);ScreenToClient(h,&p);
                a->cursor(a->drag?a->drag:a->hit(p));return TRUE;
            case WM_MOUSEMOVE:
                if(a->drag)a->update(p);
                else{leave(h);a->point(a->hit(p));}
                return 0;
            case WM_MOUSELEAVE:a->point(None);return 0;
            case WM_LBUTTONDBLCLK:
                if(a->hit(p)==Move){a->action(Copy);return 0;}
                [[fallthrough]];
            case WM_LBUTTONDOWN:{
                int at=a->hit(p);
                if(at==Bar)return 0;
                if(at>=Copy)a->down=at;
                else{
                    a->failed=None;a->anchor=p;a->original=a->crop;a->drag=at;
                    a->point(None);a->layout();a->update(p);
                }
                SetCapture(h);InvalidateRect(h,nullptr,FALSE);return 0;
            }
            case WM_LBUTTONUP:{
                int target=a->down;
                if(a->drag)a->update(p);
                a->down=a->drag=None;
                if(GetCapture()==h)ReleaseCapture();
                a->layout();InvalidateRect(h,nullptr,FALSE);
                if(target&&target==a->hit(p))a->action(target);
                return 0;
            }
            case WM_CAPTURECHANGED:
                if(a->drag||a->down){
                    if(a->drag)a->crop=a->original;
                    a->drag=a->down=None;a->layout();InvalidateRect(h,nullptr,FALSE);
                }
                return 0;
            case WM_KEYDOWN:a->key(w);return 0;
            case WM_ACTIVATE:
                if(LOWORD(w)==WA_INACTIVE&&!a->saving)PostMessageW(h,WM_CLOSE,0,0);
                break;
            case WM_RBUTTONUP:case WM_DPICHANGED:case WM_CLOSE:DestroyWindow(h);return 0;
            case WM_NCDESTROY:
                stop(h,pulse);SetWindowLongPtrW(h,GWLP_USERDATA,0);delete a;break;
        }
        return DefWindowProcW(h,m,w,l);
    }
};
} // namespace
void captureRegion(MainWindow* win){
    if(!canCaptureRegion(win))return;
    CancelCanvasInteraction(win);
    auto capture=std::make_unique<RegionCapture>();
    if(!capture->prepare(win)){
        ShowWarningNotification(win->hwndCanvas,local("Wait for the page to finish rendering",
            "页面尚未就绪，请稍后再截图"),2000);
        return;
    }
    POINT pt{};ClientToScreen(win->hwndCanvas,&pt);
    WNDCLASSEXW wc{sizeof(wc)};wc.hInstance=GetModuleHandleW(nullptr);wc.style=CS_DBLCLKS;
    wc.lpszClassName=L"MoPDF.Capture";wc.lpfnWndProc=RegionCapture::proc;
    RegisterClassExW(&wc);
    HWND h=CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,L"MoPDF",WS_POPUP,
        pt.x,pt.y,capture->image.w,capture->image.h,win->hwndFrame,nullptr,wc.hInstance,nullptr);
    if(!h)return;
    capture->h=h;capture->layout();
    SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)capture.release());
    ownWindowRim(h);ShowWindow(h,SW_SHOW);SetFocus(h);UpdateWindow(h);
}
} // namespace Mo
