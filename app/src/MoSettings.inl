// MoPDF settings: one owned, non-modal window. The owner keeps its native
// scrolling, tab switching and document controls. All changes are immediate.
namespace Mo {
static HWND preferences=nullptr;
static std::unique_ptr<gp::Bitmap> swatch[16];
static void releaseSwatches(){
    for(auto& item:swatch)item.reset();
}
static bool seamlessActive(MainWindow* win){
    return gGlobalPrefs->seamlessContinuous&&(!win->AsFixed()||win->ctrl->GetDisplayMode()==DisplayMode::Continuous);
}
struct Appearance {
    static constexpr float W=704,H=588;
    static constexpr int closeButton=14,more=15;
    MainWindow* win=nullptr;
    HWND h=nullptr;
    int hot=-1,down=-1,focus=-1,theme=-1;
    bool keyboard=false;
    HoverItems<more+1> over,pressed;
    Spring scroll,restore,seamless,floating;
    void updateMotion(){
        if(over.running()||pressed.running()||scroll.running()||restore.running()||seamless.running()||floating.running())animate(h,pulse);
        else stop(h,pulse);
        InvalidateRect(h,nullptr,FALSE);
    }
    void pressItem(int k){
        if(down==k)return;
        pressed.change(down,k);down=k;updateMotion();
    }
    float ratio()const{return (float)ClientRect(h).dx/W;}
    static void buildSwatch(int index,float w,float height,float s){
        int ww=px(w*s),hh=px(height*s);
        auto& pic=swatch[index];
        if(!pic||pic->GetWidth()!=ww||pic->GetHeight()!=hh){
            pic.reset(new gp::Bitmap(ww,hh,PixelFormat32bppPARGB));
            G a(pic.get());prep(a,s);a.Clear(ink(0,0));
            gp::GraphicsPath edge;shape(edge,0,0,w,height,7);a.SetClip(&edge);
            landscape(a,w,height,index,false);
        }
    }
    void sample(G& g,int index,float x,float y,float w,float height,float s){
        buildSwatch(index,w,height,s);
        int ww=px(w*s),hh=px(height*s);auto& pic=swatch[index];
        auto state=g.Save();g.ResetTransform();
        g.DrawImage(pic.get(),px(s*x),px(s*y),ww,hh);g.Restore(state);
    }
    int hit(float x,float y){
        if(y<56&&x>=W-57&&x<W-12)return closeButton;
        if(y>=68&&y<104&&x>=W-194&&x<W-24)return x<W-109?8:9;
        if(y>=120&&y<366&&x>=24&&x<W-24){
            int col=(int)((x-24)/167),row=(int)((y-120)/128);
            if(x<24+col*167+155&&y<120+row*128+116)return row*4+col;
        }
        if(y>=418&&y<518&&x>=24&&x<W-24){
            int row=y>=472,col=x>=358;
            if(y<464+54*row&&x<346+334*col)return 10+row*2+col;
        }
        if(y>=528&&y<=566&&x>=24&&x<W-24)return more;
        return -1;
    }
    void draw(G& g,float s){
        theme=schemeIndex();
        g.ResetTransform();g.ScaleTransform(s,s);
        float height=ClientRect(h).dy/s;
        paintGlass(h,g,W,height);
        bool zh=cn(),night=dark();
        auto tint=[&](int id){return over.tint(id);};
        auto edgeTint=[&](unsigned accent,float t){
            return ink(blend(colors().fg,accent,px(t*255)),rule().GetA()+px(140*t));
        };
        auto marked=[&](int id){return keyboard&&focus==id;};
        symbol(g,0xe713,35,32,19,violet());
        text(g,ui("&Settings","设置","Settings"),55,9,260,44,20,fg());
        box(g,W-53,16,32,32,10,violet(px(32*tint(closeButton))),marked(closeButton)?violet():ink(0,0));
        symbol(g,0xe711,W-37,32,13,ink(blend(colors().low,colors().accent,px(255*tint(closeButton)))));
        stroke(g,24,61,W-24,61,rule(),.8f);
        text(g,ui("&Theme","主题配色","Color theme"),25,70,205,34,15,fg());
        box(g,W-195,69,171,35,11,ink(colors().fg,night?24:14));
        for(int i=0;i<2;i++){
            bool select=i==(int)night;
            float x=W-192+i*82.5f;
            float t=tint(8+i),p=pressed.tint(8+i);
            box(g,x+p,72+p,82.5f-2*p,29-2*p,9,select?tile():violet(px(26*t)),
                marked(i+8)?violet():select?edgeTint(colors().accent,.42f*t):ink(0,0));
            C c=select?violet():ink(blend(colors().low,colors().accent,px(6*t)*32));
            symbol(g,i?0xe708:0xe706,x+20,86.5f,14,c);
            text(g,i?(ui("Dark","深色","Dark")):(ui("Light","浅色","Light")),x+33,72,47,29,13,c);
        }
        for(int i=0;i<8;i++){
            int idx=2*i+(int)night;
            const Scheme& c=schemes[idx];bool current=idx==theme;
            float x=24+(i%4)*167.f,y=120+(i/4)*128.f;
            float t=tint(i),push=pressed.tint(i);
            float lift=1.35f*t-2.3f*push;
            C edge=marked(i)?fg():current?ink(c.accent,230):edgeTint(c.accent,t);
            if(t>0)box(g,x-2*t,y-t,155+4*t,116+5*t,13,ink(c.accent,px(20*t)));
            box(g,x-lift,y-lift,155+2*lift,116+2*lift,12,
                ink(blend(current?c.active:colors().tile,c.accent,px(t*16))),edge);
            // Keep the cached art and the text on their original pixel grid.
            sample(g,idx,x+6,y+6,143,70,s);
            float mid=y+95,rad=5+1.25f*t-push;
            if(t>0)box(g,x+9,mid-9,18,18,9,ink(c.accent,px(32*t)));
            box(g,x+18-rad,mid-rad,2*rad,2*rad,rad,ink(c.accent));
            text(g,zh?c.name:str::Eq(trans::GetCurrentLangCode(),"tw")?ui("&Theme",ToUtf8Temp(c.name)):c.english,x+31,mid-15,100,30,13,current?violet():fg());
            if(current){
                box(g,x+125,mid-9,18,18,9,ink(c.button));
                symbol(g,0xe73e,x+134,mid,10,ink(0xffffff));
            }
        }
        stroke(g,24,383,W-24,383,rule(),.8f);
        text(g,ui("&Options","阅读偏好","Reading preferences"),25,387,250,31,15,fg());
        auto choice=[&](int id,const wchar_t* name,Spring& k,int icon){
            float x=24+334.f*(id%2),y=418+54.f*((id-10)/2);
            float v=k.val(),t=tint(id),p=pressed.tint(id);
            box(g,x+p,y+p,322-2*p,46-2*p,11,ink(blend(colors().tile,colors().active,px(122*t))),
                marked(id)?violet():edgeTint(colors().accent,t*.66f));
            if(icon)symbol(g,icon,x+23,y+23,15,violet());
            else floatingGlyph(g,x+23,y+23,violet());
            text(g,name,x+42,y,216,46,13,fg());
            switchPill(g,x+270,y+23,v,true,false,tint(id));
        };
        choice(10,ui("Smooth scrolling","平滑滚动","Smooth scrolling"),scroll,0xe8cb);
        choice(11,ui("Restore session on startup","启动时恢复上次会话","Restore session on startup"),restore,0xe81c);
        choice(12,ui("Seamless single page","无缝单页连续"),seamless,0xe9a6);
        choice(13,ui("Floating toolbar","底部浮动工具栏"),floating,0);
        box(g,24,528,W-48,38,9,violet(px(25*tint(more))),marked(more)?violet():ink(0,0));
        text(g,ui("Advanced Settings...","更多阅读设置","More reading settings"),36,528,206,38,13,violet());
        text(g,ui("View","布局、缩放与阅读记录","Layout, zoom and history"),zh?151.f:251.f,528,300,38,12,low());
        symbol(g,0xe76c,W-46+3.5f*tint(more),547,12,violet());
    }
    void activate(int k){
        if(k<0||k>more)return;
        if(k==closeButton||k==more){
            HWND frame=win->hwndFrame;
            if(k==more){
                if(auto d=depthOf(frame))d->holdUntil=nowMs()+750;
                fromButton(frame,W-48,38,9);
            }
            DestroyWindow(h);
            if(k==more&&IsWindow(frame))PostMessageW(frame,WM_COMMAND,CmdOptions,0);
            return;
        }
        if(k<10){
            int old=schemeIndex();
            int next=k<8?k*2+(old&1):(old&~1)+(k-8);
            if(next==old){InvalidateRect(h,nullptr,FALSE);return;}
            int x=k<8?101+(k%4)*167:k==8?553:636;
            int y=k<8?178+(k/4)*128:86;
            reveal(win,schemes[next].key,h,px(x*ratio()),px(y*ratio()));
        }else if(k==10){
            auto& on=gGlobalPrefs->smoothScroll;on=!on;scroll.move(on?1.f:0.f);
        }else if(k==11){
            auto& on=gGlobalPrefs->restoreSession;on=!on;restore.move(on?1.f:0.f);
        }else{
            toggleReadingOption(win,k==12?CmdSeamlessContinuous:CmdFloatingToolbar);
            return;
        }
        if(k>=10&&HasPermission(Perm::SavePreferences))SaveSettings();
        updateMotion();
    }
};
void toggleReadingOption(MainWindow* win,int cmd){
    if(cmd==CmdSeamlessContinuous){
        setSeamlessContinuous(win,!seamlessActive(win));
    }else if(cmd==CmdFloatingToolbar){
        gGlobalPrefs->floatingToolbar=!gGlobalPrefs->floatingToolbar;
        gGlobalPrefs->showToolbar=true;
        for(MainWindow* frame:gWindows){
            ShowOrHideToolbar(frame);
            layoutDock(frame);
        }
    }else return;
    if(preferences){
        auto a=(Appearance*)GetWindowLongPtrW(preferences,GWLP_USERDATA);
        if(a){
            a->seamless.move(seamlessActive(a->win)?1.f:0.f);
            a->floating.move(gGlobalPrefs->floatingToolbar?1.f:0.f);
            a->updateMotion();
        }
    }
    if(HasPermission(Perm::SavePreferences))SaveSettings();
}
static bool warmSwatch(float ratio){
    if(preferences)return false;
    for(int j=0;j<8;j++){
        int i=j*2+int(dark());
        if(!swatch[i]){
            Appearance::buildSwatch(i,143,70,ratio);
            return true;
        }
    }
    return false;
}
static LRESULT CALLBACK settingsProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE){
        auto a=(Appearance*)((CREATESTRUCTW*)l)->lpCreateParams;
        a->h=h;SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)a);
    }
    auto a=(Appearance*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(!a)return DefWindowProcW(h,m,w,l);
    switch(m){
        case WM_ERASEBKGND:return TRUE;
        case WM_PAINT:case WM_PRINTCLIENT:
            return render(h,m,w,[&](G& g,float,float,float){a->draw(g,a->ratio());});
        case WM_TIMER:
            if(w==pulse+17){
                for(int i=0;i<schemeCount;i++)if(!swatch[i]){
                    a->buildSwatch(i,143,70,a->ratio());return 0;
                }
                KillTimer(h,w);return 0;
            }
            if(w==pulse){a->updateMotion();return 0;}
            break;
        case WM_MOUSEMOVE:case WM_MOUSELEAVE:case WM_LBUTTONDOWN:case WM_LBUTTONUP:{
            float s=a->ratio(),x=GET_X_LPARAM(l)/s,y=GET_Y_LPARAM(l)/s;
            int k=m==WM_MOUSELEAVE?-1:a->hit(x,y);
            if(m==WM_MOUSEMOVE)leave(h);
            if(k!=a->hot){
                a->over.change(a->hot,k);a->hot=k;a->updateMotion();
            }
            if(k>=0)SetCursor(LoadCursorW(nullptr,IDC_HAND));
            if(m==WM_LBUTTONDOWN){
                a->keyboard=false;
                if(k<0&&y<58){POINT pos{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(h,&pos);
                    return SendMessageW(h,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(pos.x,pos.y));}
                a->pressItem(k);a->focus=k;if(k>=0)SetCapture(h);
                if(k>=0&&k<10)prepareTheme(a->win->hwndFrame);
            }
            if(m==WM_LBUTTONUP){
                int was=a->down;a->pressItem(-1);
                if(GetCapture()==h)ReleaseCapture();
                if(was==k&&k>=0)a->activate(k);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:a->pressItem(-1);return 0;
        case WM_KEYDOWN:{
            if(w==VK_ESCAPE||(w=='K'&&(GetKeyState(VK_CONTROL)&0x8000))){DestroyWindow(h);return 0;}
            int& k=a->focus;a->keyboard=true;
            if(k<0)k=schemeIndex()/2;
            if(w==VK_TAB)k=(k+((GetKeyState(VK_SHIFT)&0x8000)?Appearance::more:1))%(Appearance::more+1);
            else if(w==VK_RETURN||w==VK_SPACE){a->activate(k);return 0;}
            else if(w>='1'&&w<='8'){k=(int)w-'1';a->activate(k);return 0;}
            else if(w==VK_LEFT||w==VK_RIGHT||w==VK_UP||w==VK_DOWN){
                if(k<8)k=(k+(w==VK_LEFT?7:w==VK_RIGHT?1:4))%8;
                else if(k>=10&&k<14&&(w==VK_UP||w==VK_DOWN))k=10+((k-10)^2);
                else if(k<14)k^=1;
            }
            InvalidateRect(h,nullptr,FALSE);return 0;
        }
        case WM_CLOSE:DestroyWindow(h);return 0;
        case WM_NCDESTROY:
            if(preferences==h)preferences=nullptr;
            SetWindowLongPtrW(h,GWLP_USERDATA,0);delete a;break;
    }
    return DefWindowProcW(h,m,w,l);
}
// Shared lifetime, monitor sizing and glass treatment for owned preference sheets.
template<class Sheet> static HWND showPreferenceSheet(HWND& current,HWND owner,const wchar_t* cls,
        const wchar_t* title,WNDPROC proc,Sheet* sheet){
    if(current){
        if(GetWindow(current,GW_OWNER)==owner){delete sheet;SetForegroundWindow(current);return nullptr;}
        DestroyWindow(current);
    }
    WNDCLASSEXW wc{sizeof(wc)};wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpfnWndProc=proc;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=cls;
    RegisterClassExW(&wc);
    MONITORINFO mi{sizeof(mi)};GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&mi);
    auto work=mi.rcWork;auto b=WindowRect(owner);
    float ratio=std::min(scale(owner),std::min((work.right-work.left-32)/Sheet::W,(work.bottom-work.top-32)/Sheet::H));
    int width=px(Sheet::W*ratio),height=px(Sheet::H*ratio);
    int x=std::clamp(b.x+(b.dx-width)/2,(int)work.left+8,(int)work.right-width-8);
    int y=std::clamp(b.y+(b.dy-height)/2,(int)work.top+8,(int)work.bottom-height-8);
    HWND h=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_LAYERED,cls,title,WS_POPUP,x,y,width,height,owner,nullptr,wc.hInstance,sheet);
    if(!h)return nullptr;
    current=h;
    mountGlass(h,owner,16,ratio);
    ShowWindow(h,SW_SHOW);UpdateWindow(h);SetFocus(h);
    return h;
}
void settings(MainWindow* win){
    auto a=new Appearance;a->win=win;
    a->scroll.move(gGlobalPrefs->smoothScroll?1.f:0.f,true);
    a->restore.move(gGlobalPrefs->restoreSession?1.f:0.f,true);
    a->seamless.move(seamlessActive(win)?1.f:0.f,true);
    a->floating.move(gGlobalPrefs->floatingToolbar?1.f:0.f,true);
    HWND h=showPreferenceSheet(preferences,win->hwndFrame,L"MoPDF.Settings",
        ui("&Settings","MoPDF 设置","MoPDF Settings"),settingsProc,a);
    if(h)SetTimer(h,pulse+17,22,nullptr);
}
}
