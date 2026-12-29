// One menu host for the application menu, tree, tabs, document and zoom.
namespace Mo {
static int menuIcon(int cmd,int group){
    if(group>=0){
        if(cmd==CmdFileAssociations)return 0xe71b;
        const int ic[]={0xe8a5,0xe7b3,0xe774,0xe71e,0xe8b3,0xe734,0xe713,0xe897};
        return ic[std::min(group,7)];
    }
    if(cmd>=CmdCreateAnnotFirst&&cmd<=CmdCreateAnnotLast)return annotationGlyph(cmd);
    switch(cmd){
        case CmdEditAnnotations:return 0xe70f;
        case CmdSaveAnnotationsNewFile:return 0xe792;
        case CmdDeleteAnnotation:return 0xe74d;
        case CmdShowAnnotations:case CmdToggleShowAnnotations:return 0xe7b3;
        case CmdHideAnnotations:return 0xed1a;
        case CmdSearchSelectionWithGoogle:case CmdSearchSelectionWithBing:
        case CmdSearchSelectionWithWikipedia:case CmdSearchSelectionWithGoogleScholar:return 0xe721;
        case CmdTranslateSelectionWithGoogle:case CmdTranslateSelectionWithDeepL:return 0xe8c1;
        case CmdSelectAll:return 0xe8b3;
        case CmdCopyLinkTarget:return 0xe71b;
        case CmdCopyComment:return 0xe90a;
        case CmdCopyImage:return 0xe91b;
        case CmdSeamlessContinuous:return 0xe9a6;
        case CmdFavoriteDel:return 0xe735;
        case CmdGoToPage:return 0xe8a5;
        case CmdGoToFirstPage:return 0xe892;
        case CmdGoToLastPage:return 0xe893;
        case CmdNewWindow:return 0xe78b;
        case CmdDuplicateInNewTab:case CmdDuplicateInNewWindow:return 0xe8c8;
        case CmdSinglePageView:return 0xe8a5;
        case CmdOpenFile:return 0xe8e5;
        case CmdPrint:return 0xe749;
        case CmdExit:return 0xe7e8;
        case CmdOptions:return 0xe713;
        case CmdToggleFullscreen:return 0xe740;
        case CmdSaveAs:case CmdSaveAnnotations:return 0xe74e;
        case CmdReloadDocument:return 0xe72c;
        case CmdClose:return 0xe711;
        case CmdFindFirst:return 0xe721;
        case CmdHelpOpenManual:return 0xe8f1;
        case CmdHelpOpenKeyboardShortcuts:return 0xe765;
        case CmdCheckUpdate:return 0xe895;
        case CmdHelpOpenManualOnWebsite:return 0xe736;
        case CmdHelpVisitWebsite:return 0xe774;
        case CmdHelpAbout:case CmdProperties:return 0xe946;
        case CmdGoToNextPage:return 0xe72a;
        case CmdGoToPrevPage:return 0xe72b;
        case CmdFavoriteAdd:return 0xe734;
        case CmdFavoriteToggle:return 0xe728;
        case CmdOpenShelf:return 0xe8f1;
        case CmdCopySelection:case CmdCopyFilePath:return 0xe8c8;
        case CmdDeleteFile:return 0xe74d;
        case CmdCommandPalette:return 0xe713;
        case CmdToggleBookmarks:return 0xe8fd;
        case CmdRotateRight:case CmdRotateLeft:return 0xe7ad;
        default:return cmd>=CmdZoomFirst&&cmd<=CmdZoomLast?0xe71e:0;
    }
}
static std::wstring cleanLabel(std::wstring title){
    for(size_t i=0;i<title.size();){
        if(i+3<title.size()&&title[i]==L'('&&title[i+1]==L'&'&&title[i+3]==L')'){title.erase(i,4);continue;}
        if(title[i]==L'&')title.erase(i,1);
        i++;
    }
    return title;
}
struct MenuEntry{
    Spring tint{0,0,0,125};
    int mixed=-1;
    std::wstring name,hint;int cmd=0,icon=0;
    HMENU sub=nullptr;bool disabled=false,checked=false,divider=false;float y=0,height=0;wchar_t key=0;
    bool hasArrow=false;
};
struct MenuPath{HMENU menu;std::wstring title;};
// A short transition between menu levels. The real HWND already has the new
// hit targets. Only the glass aperture changes size; text stays at native DPI.
struct MenuSlide {
    HWND layer=nullptr;
    Surface oldInk,newInk,glass,frame;
    Rect from,to,area;
    double start=0;
    float direction=1,dpi=1;
    void end(HWND menu){
        if(layer){
            if(auto host=hostFor(menu))host->setOpacity(255);
            if(IsWindow(layer))DestroyWindow(layer);
            layer=nullptr;
        }
        oldInk.reset();newInk.reset();frame.reset();glass.reset();
    }
    bool sample(float t){
        auto curve=[](float v){v=std::clamp(v,0.f,1.f);return 1-(1-v)*(1-v)*(1-v);};
        float p=curve(t),q=curve((t-.09f)/.91f);
        auto mix=[&](int a,int b){return a+px((b-a)*p);};
        POINT dest{mix(from.x,to.x),mix(from.y,to.y)};
        int w=mix(from.dx,to.dx),h=mix(from.dy,to.dy);
        BitBlt(frame.dc,0,0,w,h,glass.dc,dest.x-area.x,dest.y-area.y,SRCCOPY);
        auto draw=[&](Surface& ink,int x,float alpha){
            if(alpha<=0)return;
            int left=std::max(0,-x),right=std::min(ink.w,w-x),height=std::min(ink.h,h);
            if(right<=left||height<1)return;
            BLENDFUNCTION f{AC_SRC_OVER,0,(BYTE)px(alpha*255),AC_SRC_ALPHA};
            AlphaBlend(frame.dc,x+left,0,right-left,height,ink.dc,left,0,right-left,height,f);
        };
        draw(oldInk,px(-direction*28*dpi*p),1-std::min(1.f,t/.48f));
        draw(newInk,px(direction*39*dpi*(1-q)),curve((t-.13f)/.8f));
        GdiFlush();
        auto& mask=frame.mask;
        mask.fit(w,h,16*dpi,glassStroke(dpi));
        mask.paint(frame.bits,frame.w,nullptr,0,0,0,0);
        return mask.upload(layer,frame.dc,frame.bits,frame.w,255,0,0,&dest);
    }
    bool hold(HWND menu,GlassHost& host){
        auto& image=host.frame;
        if(!image.dc||image.w!=from.dx||image.h!=from.dy)return false;
        layer=surfaceWnd(menu,L"MoPDF.MenuSlide",entranceProc,nullptr,from.x,from.y,from.dx,from.dy,
                         WS_EX_TRANSPARENT|WS_EX_LAYERED);
        if(!layer||!host.sheet.mask.upload(layer,image.dc,image.bits,image.w,255))return false;
        // Freeze the outgoing plate before resizing the input window. Avoid
        // exposing a blank backdrop while the new level is being laid out.
        ShowWindow(layer,SW_SHOWNOACTIVATE);
        host.opacity=1;
        return true;
    }
    bool begin(HWND menu,HWND owner,bool back,float scale){
        auto host=hostFor(menu);if(!host||!host->perPixel)return false;
        to=WindowRect(menu);dpi=scale;direction=back?-1.f:1.f;
        area.x=std::min(from.x,to.x);area.y=std::min(from.y,to.y);
        area.dx=std::max(from.x+from.dx,to.x+to.dx)-area.x;
        area.dy=std::max(from.y+from.dy,to.y+to.dy)-area.y;
        if(!frame.init(area.dx,area.dy)||!glass.init(area.dx,area.dy))return false;
        Surface frost;
        frost.frost(owner,area.x,area.y,area.dx,area.dy,dpi);
        if(!frost.bits)return false;
        frost.expand(glass.bits,area.dx,area.dy,area.dx);
        if(!layer||!sample(0))return false;
        start=nowMs();return true;
    }
};
float shelfSortWidth(){
    return cn()||str::Eq(trans::GetCurrentLangCode(),"tw")?158.f:184.f;
}
struct Flyout {
    HWND h=nullptr,owner=nullptr;MainWindow* win=nullptr;
    HWND field=nullptr;
    int fieldWidth=0,fieldHeight=0;
    int mode=0,ax=0,ay=0,x=0,y=0,answer=0,hot=-1,down=-1;bool done=false;
    bool dropdown()const{return mode==3||mode==dockMenu||mode==shelfSortMenu||mode==shelfGroupMenu||mode==shelfItemMenu;}
    float s=1,offset=0,total=0,view=0,drag=-1;
    ScrollInk rail;
    ScrollSpan span()const{return ScrollSpan(view,view,total,offset);}
    void overRail(bool over){
        if(!rail.aim(over,drag>=0))return;
        if(rail.running())animate(h,pulse);
        InvalidateRect(h,nullptr,FALSE);
    }
    std::vector<MenuPath> stack;std::vector<MenuEntry> entries;
    Glide highlight;
    Spring visibility{0,0,0,110};
    MenuSlide slide;
    bool captureInk(Surface& dst){
        auto r=ClientRect(h);
        if((!dst.dc||dst.w!=r.dx||dst.h!=r.dy)&&!dst.init(r.dx,r.dy))return false;
        gp::Bitmap bmp(r.dx,r.dy,r.dx*4,PixelFormat32bppPARGB,(BYTE*)dst.bits);
        G g(&bmp);prep(g,s);g.Clear(ink(0,0));
        content(g,r.dx/s,r.dy/s);
        return true;
    }
    void depart(){
        slide.end(h);
        if(!motion())return;
        auto host=hostFor(h);
        if(!host||!host->perPixel)return;
        host->finish();slide.from=WindowRect(h);
        if(!captureInk(slide.oldInk)||!slide.hold(h,*host))slide.end(h);
    }
    float barHeight=0;
    // Render normal and focused ink once. Blend just the rows changing color.
    std::vector<DWORD> normal,focused,composite;
    std::unique_ptr<gp::Bitmap> rows;
    int savedScheme=-1;
    float savedOffset=0;
    void show(bool initial=false,bool back=false){
        if(stack.empty()){done=true;return;}
        rows.reset();auto menu=stack.back().menu;entries.clear();hot=down=-1;offset=0;drag=-1;
        highlight={};visibility.move(0,true);barHeight=0;rail={};
        bool root=mode==1&&stack.size()==1;
        if(mode==1&&stack.size()==2)UpdateAppMenu(win,menu);
        int count=GetMenuItemCount(menu);total=0;
        for(int i=0;i<count;i++){
            wchar_t value[2048]{};MENUITEMINFOW item{sizeof(item)};
            item.fMask=MIIM_FTYPE|MIIM_ID|MIIM_STRING|MIIM_SUBMENU|MIIM_STATE;item.dwTypeData=value;item.cch=2047;
            if(!GetMenuItemInfoW(menu,i,TRUE,&item))continue;
            MenuEntry e;e.cmd=(int)item.wID;e.sub=item.hSubMenu;e.divider=(item.fType&MFT_SEPARATOR)!=0;
            e.hasArrow=e.sub||(root&&e.cmd==CmdFileAssociations);
            e.checked=item.fState&MFS_CHECKED;e.disabled=(item.fState&MFS_DISABLED)||e.divider;
            if(mode==dockMenu){
                e.icon=dockOptionIcon(e.cmd);
            }else if(mode==shelfGroupMenu){
                e.icon=e.cmd==1?0xe70f:0xe74d;
            }else if(mode==5){
                switch(e.cmd){
                    case WM_UNDO:e.icon=0xe7a7;break;
                    case WM_CUT:e.icon=0xe8c6;break;
                    case WM_COPY:e.icon=0xe8c8;break;
                    case WM_PASTE:e.icon=0xe77f;break;
                    case WM_CLEAR:e.icon=0xe74d;break;
                    case EM_SETSEL:e.icon=0xe8b3;break;
                }
            }else if(mode!=3){
                int command=e.sub&&!root?(int)GetMenuItemID(e.sub,0):e.cmd;
                e.icon=menuIcon(command,root?i:-1);
            }
            std::wstring v(value);size_t ix=v.find(L'\t');if(ix!=v.npos){e.hint=v.substr(ix+1);v.resize(ix);}
            ix=v.find(L'&');if(ix+1<v.size()&&ix!=v.npos)e.key=(wchar_t)towupper(v[ix+1]);
            e.name=cleanLabel(v);if(!e.divider&&e.name.empty())continue;
            e.y=total;e.height=e.divider?10.f:root?39.f:34.f;
            entries.push_back(e);total+=e.height;
        }
        if(entries.empty()){done=true;return;}
        MONITORINFO mi{sizeof(mi)};GetMonitorInfoW(MonitorFromPoint({ax,ay},MONITOR_DEFAULTTONEAREST),&mi);
        RECT work=mi.rcWork;int margin=px(8*s);
        float preferredWidth=root?238.f:315.f;
        if(mode==dockMenu)preferredWidth=cn()?216.f:260.f;
        else if(mode==shelfSortMenu)preferredWidth=shelfSortWidth();
        else if(mode==shelfGroupMenu)preferredWidth=shelfSortWidth()+18;
        else if(mode==2||mode==3||mode==5||mode==penMenu||mode==shelfItemMenu)preferredWidth=224;
        int width=std::min((int)(work.right-work.left)-margin*2,px(preferredWidth*s));
        int height=std::min((int)(work.bottom-work.top)-margin*2,px((total+60)*s));
        if(mode==3){
            if(fieldWidth>0)width=std::min(width,std::max(px(166*s),fieldWidth));
            height=std::min(height,px(335*s));
            int below=work.bottom-margin-ay,above=ay-fieldHeight-2*px(3*s)-work.top-margin;
            if(height>below&&above>below){
                height=std::min(height,above);ay-=height+fieldHeight+2*px(3*s);
            }else height=std::min(height,below);
            height=std::max(height,px(115*s));
        }
        int preferredY=ay;
        if((mode==2||mode==penMenu||mode==dockMenu)&&gGlobalPrefs->floatingToolbar){
            auto main=FindMainWindowByHwnd(owner);
            if(main&&IsWindowVisible(main->hwndReBar)){
                auto bar=WindowRect(main->hwndReBar);
                if(ay>=bar.y&&ay<=bar.y+bar.dy){
                    auto canvas=WindowRect(main->hwndCanvas);
                    int above=bar.y-work.top-2*margin,below=work.bottom-bar.y-bar.dy-2*margin;
                    bool up=bar.y+bar.dy/2>=canvas.y+canvas.dy/2;
                    if(height>(up?above:below))up=above>below;
                    int room=up?above:below;
                    if(room>=px(120*s)){
                        height=std::min(height,room);
                        preferredY=up?bar.y-margin-height:bar.y+bar.dy+margin;
                    }
                }
            }
        }
        view=height/s-60;
        if(field&&total>view){
            for(const auto& e:entries)if(e.checked)offset=std::clamp(e.y+e.height/2-view/2,0.f,total-view);
        }
        x=std::clamp(mode==shelfSortMenu?ax-width:ax,(int)work.left+margin,(int)work.right-margin-width);
        y=std::clamp(preferredY,(int)work.top+margin,(int)work.bottom-margin-height);
        SetWindowPos(h,HWND_TOP,x,y,width,height,SWP_NOACTIVATE);
        mountGlass(h,owner);
        if(auto host=hostFor(h))host->dropdown=dropdown();
        ShowWindow(h,SW_SHOWNOACTIVATE);InvalidateRect(h,nullptr,FALSE);UpdateWindow(h);
        if(!initial&&slide.oldInk.dc){
            if(!captureInk(slide.newInk)||!slide.begin(h,owner,back,s)||!Mo::animate(h,pulse))
                slide.end(h);
        }
    }
    void clearHover(){
        if(hot>=0)entries[hot].tint.move(0,true);
        hot=-1;visibility.move(0,true);highlight={};
    }
    void select(int k,bool keyboard=false){
        if(k>=0&&entries[k].disabled)k=-1;
        if(hot==k)return;
        bool immediate=!motion();
        if(hot>=0)entries[hot].tint.move(0,immediate);
        if(k>=0){
            auto& e=entries[k];
            float prevOffset=offset;
            if(keyboard)offset=std::clamp(offset,std::min(e.y,e.y+e.height-view),e.y);
            highlight.aim(e.y,immediate||visibility.val()<.02f||prevOffset!=offset);
            barHeight=e.height;
            e.tint.move(1,immediate);
        }
        visibility.move(k>=0?1.f:0.f,immediate);
        hot=k;
        if(!immediate)Mo::animate(h,pulse);
        InvalidateRect(h,nullptr,FALSE);
    }
    bool animating()const{
        if(highlight.moving||visibility.running()||rail.running())return true;
        for(auto& e:entries)if(e.tint.running())return true;
        return false;
    }
    void back(){if(stack.size()<=1)done=true;else{depart();stack.pop_back();show(false,true);}}
    void activate(int k,bool keyboard=false){
        if(k==-2){back();return;}
        if(k==-3){done=true;return;}
        if(k<0||k>=(int)entries.size()||entries[k].disabled)return;
        auto& e=entries[k];
        if(mode==dockMenu){
            applyDockOption(e.cmd);
            for(auto& row:entries)row.checked=dockChecked(row.cmd);
            rows.reset();
            InvalidateRect(h,nullptr,FALSE);
            return;
        }
        if(e.sub){
            depart();stack.push_back({e.sub,e.name});show();
            if(keyboard&&!done)key(VK_DOWN);
        }else{answer=e.cmd;done=true;}
    }
    int hit(float u,float v){
        auto r=ClientRect(h);if(u<0||v<0||u>=r.dx/s||v>=r.dy/s)return -4;
        if(v<48)return u>r.dx/s-45?-3:stack.size()>1?-2:-1;
        if(v>=51&&v<view+51)for(size_t i=0;i<entries.size();i++){
            auto& e=entries[i];float y0=e.y+51-offset;
            if(v>=y0&&v<y0+e.height&&!e.disabled)return (int)i;
        }
        return -1;
    }
    void key(int code){
        switch(code){
            case VK_ESCAPE:case VK_LEFT:case VK_BACK:back();break;
            case VK_RETURN:case VK_SPACE:activate(hot,true);break;
            case VK_RIGHT:if(hot>=0&&entries[hot].hasArrow)activate(hot,true);break;
            case VK_UP:case VK_DOWN:case VK_HOME:case VK_END:{
                int n=(int)entries.size(),step=(code==VK_UP||code==VK_END)?-1:1;
                int k=hot;if(code==VK_HOME||code==VK_END||k<0)k=step<0?0:-1;
                for(int j=0;j<n;j++){k=(k+step+n)%n;if(!entries[k].disabled){select(k,true);break;}}
                break;
            }
            default:for(int i=0;i<(int)entries.size();i++)if(entries[i].key==code){activate(i,true);break;}
        }
    }
    void drawRows(G& g,float W,bool root,bool lit){
        for(int i=0;i<(int)entries.size();i++){
            auto& e=entries[i];float mid=e.y+e.height/2;
            if(e.y+e.height<offset||e.y>offset+view)continue;
            if(e.divider){stroke(g,17,mid,W-17,mid,rule());continue;}
            bool on=lit&&!e.disabled;
            C c=e.disabled?low(137):on?violet():fg();
            bool swatch=field&&annotationColor(GetDlgCtrlID(field));
            bool option=mode==penMenu&&drawPenOption(g,e.cmd,W,mid,e.checked,c);
            if(mode==dockMenu){
                C color=on||e.checked?violet():low();
                if(e.cmd==dockCapture)captureGlyph(g,26,mid,color,6.5f);
                else symbol(g,e.icon,26,mid,14,color);
                if(e.checked)symbol(g,0xe73e,W-26,mid,13,violet());
            }else if(option){
                if(e.checked)symbol(g,0xe73e,W-26,mid,13,violet());
            }else if(swatch){
                colorSwatch(g,field,e.cmd-1,26,mid);
                if(e.checked)symbol(g,0xe73e,W-26,mid,13,violet());
            }else if(root){
                box(g,16,mid-13,26,26,8,ink(on?colors().button:colors().active,on?255:210));
                symbol(g,e.icon,29,mid,14,on?ink(0xffffff):violet());
            }else if(mode==1&&!e.checked&&e.cmd==CmdFloatingToolbar)floatingGlyph(g,26,mid,on?violet():low());
            else if(mode==1&&e.cmd==CmdCaptureRegion)captureGlyph(g,26,mid,on?violet():e.disabled?low(125):low(),6.5f);
            else if(e.checked||e.icon)symbol(g,e.checked?0xe73e:e.icon,26,mid,14,e.checked||on?violet():e.disabled?low(125):low());
            else box(g,24,mid-2,4,4,2,on?violet():low(90));
            float tail=swatch||option||mode==dockMenu?43.f:20.f;
            if(e.hasArrow)tail=42;
            else if(!e.hint.empty()){
                float tw=std::min(W*.4f,13+7.f*(float)e.hint.size());tail=tw+24;
                box(g,W-tw-16,mid-10,tw,20,6,ink(colors().fg,14),rule());
                text(g,e.hint.c_str(),W-tw-16,e.y,tw,e.height,11,low(e.disabled?140:255),false,true,true);
            }
            float start=root?53.f:43.f;
            text(g,e.name.c_str(),start,e.y,W-tail-start,e.height,root?13.5f:13,c,root&&on);
        }
    }
    void cacheRows(int width,int height,float W,bool root){
        rows.reset();
        if(width<=0||height<=0)return;
        size_t n=(size_t)width*height;
        auto draw=[&](std::vector<DWORD>& buffer,bool lit){
            buffer.assign(n,0);
            gp::Bitmap image(width,height,width*4,PixelFormat32bppPARGB,(BYTE*)buffer.data());
            if(image.GetLastStatus()!=gp::Ok)return false;
            G layer(&image);prep(layer,s);
            layer.TranslateTransform(0.f,-offset);drawRows(layer,W,root,lit);
            return true;
        };
        if(!draw(normal,false)||!draw(focused,true))return;
        composite=normal;
        rows.reset(new gp::Bitmap(width,height,width*4,PixelFormat32bppPARGB,(BYTE*)composite.data()));
        if(rows->GetLastStatus()!=gp::Ok){rows.reset();return;}
        savedOffset=offset;savedScheme=schemeIndex();
        for(auto& e:entries)e.mixed=0;
    }
    static DWORD mixInk(DWORD a,DWORD b,int t){
        // Interpolate premultiplied BGRA, including antialiased glyph edges.
        constexpr DWORD mask=0x00ff00ff;
        DWORD rb=(((a&mask)*(256-t)+(b&mask)*t+0x00800080)>>8)&mask;
        DWORD ga=(((a>>8)&mask)*(256-t)+((b>>8)&mask)*t+0x00800080)&0xff00ff00;
        return rb|ga;
    }
    void mixRow(MenuEntry& e,int width,int height,int t,bool root){
        if(e.mixed==t)return;
        int top=std::clamp(px((e.y-offset)*s),0,height);
        int bottom=std::clamp(px((e.y+e.height-offset)*s),top,height);
        if(t==0||t==256){
            auto& source=t?focused:normal;
            std::copy(source.begin()+top*width,source.begin()+bottom*width,composite.begin()+top*width);
        }else{
            // Wipe glyph and tile together so dark-on-light never fades into
            // light-on-dark across the entire icon at the same instant.
            float cx=29*s,cy=(e.y-offset+e.height*.5f)*s,radius=(19*t/256.f-1.f)*s;
            for(int y=top;y<bottom;y++)for(int x=0;x<width;x++){
                int j=y*width+x;
                auto a=normal[j],b=focused[j];
                if(a==b)continue;
                int amount=t;
                if(root&&x<45*s){
                    float u=x+.5f-cx,v=y+.5f-cy;
                    amount=px(256*std::clamp(.5f+(radius-sqrtf(u*u+v*v))/(1.6f*s),0.f,1.f));
                }
                composite[j]=mixInk(a,b,amount);
            }
        }
        e.mixed=t;
    }
    void paint(G& g,float W,float H){
        paintGlass(h,g,W,H);
        content(g,W,H);
    }
    void content(G& g,float W,float H){
        bool root=mode==1&&stack.size()==1;
        if(root)monogram(g,16,12,25);
          else{
              int id=field?GetDlgCtrlID(field):0;
              int glyph=stack.size()>1?0xe72b:mode==dockMenu?0xe713:field&&GetPropW(field,L"Mo.PrintField")?0xe749:annotationColor(id)?0xe790:
                        (id>=annAlign&&id<=annOpacity)||mode==5||mode==penMenu?0xe70f:id==IDC_DEFAULT_LAYOUT?0xe8a5:
                        mode==shelfGroupMenu?0xe8b7:mode==shelfSortMenu?0xe8cb:mode==2||mode==3?0xe71e:mode==4?0xe737:0xe8a5;
              box(g,14,11,28,28,9,active());symbol(g,glyph,28,25,14,violet());
          }
        text(g,stack.back().title.c_str(),51,0,W-96,49,root?17.f:14.f,fg(),true,false,root);
        symbol(g,0xe711,W-25,24,12,low());stroke(g,14,47,W-14,47,rule());
        auto old=g.Save();g.SetClip(gp::RectF(0,51,W,view));g.TranslateTransform(0.f,51-offset);
        highlight.advance(nowMs());
        float alpha=visibility.val();
        if(alpha>0&&barHeight>0){
            float stretch=std::min(1.f,fabsf(highlight.speed)/800.f);
            float inset=8+5*(1-alpha)+stretch;
            float extra=1.6f*stretch-2*(1-alpha);
            box(g,inset,highlight.value+1-extra,W-2*inset,barHeight-2+2*extra,10,active(px(255*alpha)));
        }
        const int width=px(W*s),height=px(view*s);
        if(!rows||savedScheme!=schemeIndex()||savedOffset!=offset||rows->GetWidth()!=width||rows->GetHeight()!=height)
            cacheRows(width,height,W,root);
        for(auto& e:entries){
            if(e.divider||e.y+e.height<offset||e.y>offset+view)continue;
            float t=e.tint.val();
            if(rows)mixRow(e,width,height,px(256*t),root);
            if(e.hasArrow){
                float cx=W-25+3.5f*t,cy=e.y+e.height*.5f;
                C color=ink(blend(colors().low,colors().accent,px(255*t)),e.disabled?130:255);
                chevron(g,cx,cy,color,.9f+.25f*t);
            }
        }
        if(rows){
            g.ResetTransform();
            g.DrawImage(rows.get(),0,px(51*s),width,height);
        }else drawRows(g,W,root,false);
        g.Restore(old);
        if(total>view)rail.draw(g,span(),W-5,51,1,true,true);
    }
};
static LRESULT CALLBACK flyoutProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto f=(Flyout*)GetWindowLongPtrW(h,GWLP_USERDATA);if(!f)return DefWindowProcW(h,m,w,l);
    switch(m){
        case WM_ERASEBKGND:return TRUE;
        case WM_PAINT:case WM_PRINTCLIENT:return render(h,m,w,[&](G& g,float W,float H,float s){f->paint(g,W,H);});
        case WM_TIMER:{
            if(w!=pulse)break;
            if(f->slide.layer){
                float t=float((nowMs()-f->slide.start)/215.);
                if(t<1&&f->animating())f->captureInk(f->slide.newInk);
                if(t<1&&f->slide.sample(t))return 0;
                InvalidateRect(h,nullptr,FALSE);UpdateWindow(h);
                f->slide.end(h);
            }
            if(!f->animating())Mo::stop(h,pulse);
            InvalidateRect(h,nullptr,FALSE);
            return 0;
        }
        case WM_MOUSEWHEEL:
            f->offset=std::clamp(f->offset-GET_WHEEL_DELTA_WPARAM(w)*.7f,0.f,std::max(0.f,f->total-f->view));
            f->clearHover();InvalidateRect(h,nullptr,FALSE);return 0;
        case WM_CLOSE:case WM_CANCELMODE:case WM_CAPTURECHANGED:case WM_DESTROY:f->done=true;return 0;
        case WM_KEYDOWN:f->key((int)w);return 0;
        case WM_MOUSEMOVE:case WM_LBUTTONDOWN:case WM_LBUTTONUP:case WM_RBUTTONDOWN:case WM_RBUTTONUP:{
            float u=GET_X_LPARAM(l)/f->s,v=GET_Y_LPARAM(l)/f->s;
            float width=ClientRect(h).dx/f->s;
            bool bar=f->total>f->view&&v>=51&&v<51+f->view&&u>=width-11&&u<width;
            if(m==WM_LBUTTONDOWN&&bar){
                f->drag=f->span().grip(v-51);
                f->clearHover();f->down=-1;
            }
            if(f->drag>=0){
                f->offset=(float)(f->span().fraction(v-51,f->drag)*(f->total-f->view));
                if(m==WM_LBUTTONUP)f->drag=-1;
                f->overRail(bar);
                InvalidateRect(h,nullptr,FALSE);return 0;
            }
            f->overRail(bar);
            if(bar){f->select(-1);SetCursor(LoadCursorW(nullptr,IDC_ARROW));return 0;}
            int k=f->hit(u,v);
            if(m==WM_MOUSEMOVE){f->select(k);SetCursor(LoadCursorW(nullptr,k==-4||k==-1?IDC_ARROW:IDC_HAND));}
            else if(m==WM_LBUTTONDOWN||m==WM_RBUTTONDOWN){f->down=k;if(k==-4)f->done=true;}
            else if(k==f->down)f->activate(k);
            return 0;
        }
    }
    return DefWindowProcW(h,m,w,l);
}
static int runFlyout(MainWindow* win,HWND owner,HMENU menu,int x,int y,int mode,const wchar_t* title,wchar_t mnemonic=0,int fw=0,int fh=0,HWND field=nullptr){
    if(!menu||!IsMenu(menu))return 0;
    Flyout f;f.owner=owner;f.win=win;f.mode=mode;f.ax=x;f.ay=y;f.s=scale(f.owner);
    f.fieldWidth=fw;f.fieldHeight=fh;f.field=field;
    if(mode==4)title=ui("&Window","窗口","Window");
    f.stack.push_back({menu,title?title:mode==1?L"MoPDF":mode==2?(ui("Zoom","缩放","Zoom")):(ui("&Options","快捷操作","Actions"))});
    f.h=surfaceWnd(f.owner,L"MoPDF.Menu",flyoutProc,&f,x,y,1,1,WS_EX_LAYERED);
    if(!f.h)return TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON|(mode==shelfSortMenu?TPM_RIGHTALIGN:0),x,y,0,f.owner,nullptr);
    f.show(true);SetCapture(f.h);
    if(mnemonic&&!f.done)f.key((int)towupper(mnemonic));
    MSG msg{};
    while(!f.done&&IsWindow(f.owner)){
        int ok=GetMessageW(&msg,nullptr,0,0);
        if(ok<=0){if(!ok)PostQuitMessage((int)msg.wParam);break;}
        if(msg.message==WM_KEYDOWN&&msg.wParam==VK_F10){f.done=true;continue;}
        if(msg.message==WM_KEYDOWN){f.key((int)msg.wParam);continue;}
        if(msg.message==WM_SYSKEYDOWN){f.done=true;continue;}
        if(msg.message==WM_MOUSEWHEEL)msg.hwnd=f.h;
        if(msg.hwnd==f.owner&&(msg.message==WM_CLOSE||msg.message==WM_COMMAND)){
            PostMessageW(f.owner,msg.message,msg.wParam,msg.lParam);break;
        }
        if(msg.message==WM_KEYUP||msg.message==WM_CHAR)continue;
        TranslateMessage(&msg);DispatchMessageW(&msg);
    }
    f.slide.end(f.h);
    if(GetCapture()==f.h)ReleaseCapture();
    if(IsWindow(f.h)){
        if(!f.dropdown()&&(f.answer==CmdOptions||f.answer==CmdCommandPalette||f.answer==CmdZoomCustom||f.answer==CmdFileAssociations)){
            fromButton(owner,ClientRect(f.h).dx/f.s-22,32,8);
            if(auto d=depthOf(owner))d->holdUntil=nowMs()+750;
        }
        DestroyWindow(f.h);
    }
    return f.answer;
}
int popup(MainWindow* win,HMENU menu,int x,int y,int mode,wchar_t accelerator,const wchar_t* title){
    return runFlyout(win,win->hwndFrame,menu,x,y,mode,title,accelerator);
}
// Hand editing back to the original HWND. This preserves the control's
// undo buffer, validation, input method and password restrictions.
static bool editMenu(HWND field,LPARAM point){
    if(!IsWindowEnabled(field))return false;
    auto owner=GetAncestor(field,GA_ROOT);
    if(!owner)return false;
    HMENU menu=CreatePopupMenu();
    if(!menu)return false;
    SetFocus(field);
    auto style=GetWindowLongW(field,GWL_STYLE);
    bool editable=!(style&ES_READONLY);
    bool secret=(style&ES_PASSWORD)||SendMessageW(field,EM_GETPASSWORDCHAR,0,0);
    DWORD start=0,end=0;
    SendMessageW(field,EM_GETSEL,(WPARAM)&start,(LPARAM)&end);
    bool selected=end!=start;
    auto add=[&](int cmd,const wchar_t* name,const wchar_t* key,bool enabled){
        auto title=std::wstring(name)+L"\t"+key;
        AppendMenuW(menu,MF_STRING|(enabled?0:MF_GRAYED),cmd,title.c_str());
    };
    add(WM_UNDO,ui("Undo","撤销","Undo"),L"Ctrl+Z",editable&&SendMessageW(field,EM_CANUNDO,0,0));
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(WM_CUT,ui("Cut","剪切","Cut"),L"Ctrl+X",editable&&selected&&!secret);
    add(WM_COPY,ui("Copy","复制","Copy"),L"Ctrl+C",selected&&!secret);
    add(WM_PASTE,ui("Paste","粘贴","Paste"),L"Ctrl+V",editable&&IsClipboardFormatAvailable(CF_UNICODETEXT));
    add(WM_CLEAR,ui("Delete","删除","Delete"),L"Del",editable&&selected);
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    add(EM_SETSEL,ui("Select &All","全选","Select all"),L"Ctrl+A",GetWindowTextLengthW(field)>0);
    POINT pt{GET_X_LPARAM(point),GET_Y_LPARAM(point)};
    if(pt.x==-1&&pt.y==-1){
        GetCaretPos(&pt);pt.y+=DpiScale(field,18);
        ClientToScreen(field,&pt);
    }
    int cmd=runFlyout(nullptr,owner,menu,pt.x,pt.y,5,ui("Edit","编辑文本","Edit text"));
    DestroyMenu(menu);
    if(cmd&&IsWindow(field)&&GetAncestor(field,GA_ROOT)==owner){
        if(cmd==EM_SETSEL)SendMessageW(field,EM_SETSEL,0,-1);
        else SendMessageW(field,cmd,0,0);
    }
    return true;
}
static void pickCombo(HWND combo){
    int n=(int)SendMessageW(combo,CB_GETCOUNT,0,0);if(n<=0)return;
    int control=GetDlgCtrlID(combo);
    bool property=control>=annAlign&&control<=annOpacity;
    int selected=(int)SendMessageW(combo,CB_GETCURSEL,0,0);
    HMENU menu=CreatePopupMenu();if(!menu)return;
    for(int i=0;i<n;i++){
        int len=(int)SendMessageW(combo,CB_GETLBTEXTLEN,i,0);
        if(len<=0||len>4096)continue;
        std::vector<wchar_t> tmp(len+1);
        SendMessageW(combo,CB_GETLBTEXT,i,(LPARAM)tmp.data());
        if(!lstrcmpW(tmp.data(),L"-"))AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        else AppendMenuW(menu,MF_STRING|(i==selected?MF_CHECKED:0),i+1,property?annotationOption(tmp.data()):tmp.data());
    }
    auto r=WindowRect(combo);HWND parent=GetParent(combo);
    bool zoom=GetDlgCtrlID(combo)==IDC_DEFAULT_ZOOM && GetDlgItem(parent,IDC_DEFAULT_LAYOUT);
    if(zoom){
        InsertMenuW(menu,3,MF_BYPOSITION|MF_STRING,n+1,ui("Custom &Zoom...","自定义缩放…","Custom zoom…"));
    }
    const wchar_t* title=GetDlgCtrlID(combo)==IDC_DEFAULT_LAYOUT?(ui("Default &Layout:","页面布局","Layout")):(ui("Zoom","缩放比例","Zoom"));
    if(control==IDC_PDF_RENDERER)title=ui("PDF renderer","PDF 渲染引擎");
    if(auto printField=GetPropW(combo,L"Mo.PrintField"))title=(const wchar_t*)printField;
    if(control==annFilter)title=ui("Annotations","筛选标注","Filter annotations");
    std::wstring label;
    if(property){
        wchar_t caption[256]{};
        GetWindowTextW(GetDlgItem(parent,control-1),caption,dimof(caption));
        label=annotationLabel(cleanLabel(caption));
        title=label.c_str();
    }
    int id=runFlyout(nullptr,parent,menu,r.x,r.y+r.dy+DpiScale(combo,3),3,title,0,r.dx,r.dy,combo);
    DestroyMenu(menu);
    if(zoom&&id==n+1&&IsWindow(combo)){chooseZoom(combo);return;}
    if(id>0&&id<=n&&id-1!=selected&&IsWindow(combo)){
        SendMessageW(combo,CB_SETCURSEL,id-1,0);
        SendMessageW(parent,WM_COMMAND,MAKEWPARAM(GetDlgCtrlID(combo),CBN_SELCHANGE),(LPARAM)combo);
        InvalidateRect(combo,nullptr,FALSE);
    }
}
}
