#include "MoLanguage.inl"
// Glass treatment for application-owned secondary windows and child controls.
namespace Mo {
void paletteRow(HWND h,HDC dc,const RECT& rc,const wchar_t* label,const wchar_t* keys,bool command,bool selected,const RECT* matches,int count){
    int width=rc.right-rc.left,height=rc.bottom-rc.top;
    if(width<=0||height<=0)return;
    float s=scale(h),W=width/s,H=height/s;
    // Use one row-sized buffer to avoid a visible erase between list updates.
    DoubleBuffer buffer(h,Rect(0,0,width,height));
    {
        G g(buffer.GetDC());prep(g,s);g.Clear(sys(ThemeWindowControlBackgroundColor()));
        if(selected)box(g,2,1,W-4,H-2,8,active());
        symbol(g,command?0xe945:0xe8a5,17,H*.5f,13,selected?violet():low());
        float end=W-14;
        if(keys&&*keys){
            float kw=std::min(W*.42f,16.f+7.f*wcslen(keys));
            box(g,end-kw,5,kw,H-10,6,violet(selected?30:16),rule());
            text(g,keys,end-kw,0,kw,H,11,selected?violet():low(),false,true);
            end-=kw+12;
        }
        if(count>0&&!selected){
            TEXTMETRICW metric{};GetTextMetricsW(dc,&metric);
            float ratio=13.f/std::max(1L,metric.tmHeight-metric.tmInternalLeading);
            for(int i=0;i<count;i++){
                float left=34+matches[i].left*ratio-1.5f;
                float right=std::min(end,34+matches[i].right*ratio+1.5f);
                if(left<right)box(g,left,5,right-left,H-10,4,violet(dark()?64:44));
            }
        }
        text(g,label,34,0,end-34,H,13,selected?violet():fg());
    }
    BitBlt(dc,rc.left,rc.top,width,height,buffer.GetDC(),0,0,SRCCOPY);
}
// Replace only the native EDIT caret bitmap. Windows still owns its position,
// blinking, selection and IME handling; it releases the caret on focus loss.
static void shelfCaret(HWND edit,HBITMAP image){
    GUITHREADINFO info{sizeof(info)};
    POINT pos{};
    if(GetFocus()!=edit||!GetGUIThreadInfo(GetCurrentThreadId(),&info)||info.hwndCaret!=edit||
       !GetCaretPos(&pos)||!CreateCaret(edit,image,0,0))return;
    SetCaretPos(pos.x,pos.y);
    ShowCaret(edit);
}
static LRESULT CALLBACK shelfCaretProc(HWND edit,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
    if(m==WM_NCDESTROY)RemoveWindowSubclass(edit,shelfCaretProc,id);
    auto result=DefSubclassProc(edit,m,w,l);
    if(m==WM_SETFOCUS)shelfCaret(edit,(HBITMAP)data);
    if(m==WM_NCDESTROY)DeleteObject((HBITMAP)data);
    return result;
}
static void styleShelfCaret(HWND edit,int line,float s){
    HIGHCONTRASTW hc{sizeof(hc)};
    UINT systemWidth=1;
    if(!SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0)||(hc.dwFlags&HCF_HIGHCONTRASTON)||
       !SystemParametersInfoW(SPI_GETCARETWIDTH,0,&systemWidth,0)||systemWidth>20)return;
    int width=std::max((int)systemWidth,px(1.45f*s)),pad=std::max(1,px(1.5f*s));
    if(line<=2*pad)return;
    // Win32 XORs the bitmap with the edit background. Transparent ends keep
    // the stroke centered in the text line without shifting the IME anchor.
    std::vector<DWORD> pixels(width*line);
    const auto& c=colors();
    for(int y=pad;y<line-pad;y++){
        unsigned color=blend(c.tile,c.accent,(y==pad||y==line-pad-1)?145:255);
        std::fill_n(pixels.data()+y*width,width,color^c.tile);
    }
    HBITMAP image=CreateBitmap(width,line,1,32,pixels.data());
    if(!image)return;
    if(!SetWindowSubclass(edit,shelfCaretProc,79,(DWORD_PTR)image)){DeleteObject(image);return;}
    shelfCaret(edit,image);
}
// Preserve native editing, selection, composition and the insertion point.
static LRESULT CALLBACK fieldProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR palette){
    bool note=GetDlgCtrlID(h)==annContents;
    bool search=GetDlgCtrlID(h)==annSearch;
    if(m==WM_CONTEXTMENU&&editMenu(h,l))return 0;
    if(m==WM_NCDESTROY)RemoveWindowSubclass(h,fieldProc,id);
    if(!palette&&!note){
        if(m==WM_NCPAINT)return 0;
        if(m==WM_PRINT)l&=~PRF_NONCLIENT;
    }
    // Draw the empty field and its hint in the same paint. Drawing the hint
    // through GetDC after the edit's EndPaint exposes a blank frame first.
    if((note||search)&&GetFocus()!=h&&(m==WM_PAINT||m==WM_PRINTCLIENT||m==WM_ERASEBKGND)&&!GetWindowTextLengthW(h)){
        if(m==WM_ERASEBKGND)return TRUE;
        return render(h,m,w,[&](G& g,float W,float H,float){
            g.Clear(tile());
            if(search)text(g,ui("Find","搜索标注","Search notes"),1,0,W-2,H,12.5f,low(192));
            else text(g,ui("Add a note","写下你的想法","Add a note"),2,0,W-4,20,13,low(190));
        });
    }
    auto result=DefSubclassProc(h,m,w,l);
    if(palette&&(m==WM_PAINT||m==WM_PRINTCLIENT)&&!GetWindowTextLengthW(h)){
        HDC dc=m==WM_PAINT?GetDC(h):(HDC)w;
        if(dc){
            auto r=ClientRect(h);float s=scale(h);
            G g(dc);prep(g,s);
            text(g,ui("Find","搜索命令、文件和标签页","Search commands, files and tabs"),4,0,r.dx/s-5,r.dy/s,13,low(224));
        }
        if(m==WM_PAINT&&dc)ReleaseDC(h,dc);
    }
    if((palette||note||search)&&(m==WM_SETTEXT||m==WM_SETFOCUS||m==WM_KILLFOCUS||
       m==WM_CLEAR||m==WM_CHAR||m==WM_CUT||m==WM_PASTE||m==WM_KEYUP||m==WM_IME_ENDCOMPOSITION))
        InvalidateRect(h,nullptr,FALSE);
    return result;
}
struct PropertyScroll {
    ScrollInk rail;
    int top=0,bottom=0,total=0,offset=0;
    float drag=-1;
    int page() const {return bottom-top;}
    ScrollSpan span(HWND h) const {return ScrollSpan((float)page(),page(),total,offset,scale(h));}
    bool handle(HWND h,UINT m,WPARAM w,LPARAM l){
        if(total<=page()||page()<=0)return false;
        int next=offset;
        switch(m){
            case WM_MOUSEWHEEL:next-=MulDiv(GET_WHEEL_DELTA_WPARAM(w),DpiScale(h,74),WHEEL_DELTA);break;
            case WM_KEYDOWN:
                switch(w){
                    case VK_UP:next-=DpiScale(h,28);break;
                    case VK_DOWN:next+=DpiScale(h,28);break;
                    case VK_PRIOR:next-=page();break;
                    case VK_NEXT:next+=page();break;
                    case VK_HOME:next=0;break;
                    case VK_END:next=total;break;
                    default:return false;
                }
                break;
            case WM_CAPTURECHANGED:case WM_MOUSELEAVE:case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN:case WM_LBUTTONUP:{
                float pos=(float)(GET_Y_LPARAM(l)-top);
                bool over=m!=WM_MOUSELEAVE&&m!=WM_CAPTURECHANGED&&pos>=0&&pos<page()&&
                          GET_X_LPARAM(l)>=ClientRect(h).dx-DpiScale(h,18);
                if(m==WM_MOUSEMOVE)leave(h);
                if(m==WM_LBUTTONDOWN&&over){drag=span(h).grip(pos);SetCapture(h);}
                if(m==WM_CAPTURECHANGED)drag=-1;
                if(drag>=0&&m!=WM_MOUSELEAVE)next=px((float)(span(h).fraction(pos,drag)*(total-page())));
                if(m==WM_LBUTTONUP&&drag>=0){drag=-1;ReleaseCapture();}
                if(rail.aim(over,drag>=0)){
                    if(rail.running())animate(h,scrollPulse);
                    InvalidateRect(h,nullptr,FALSE);
                }
                if(next==offset)return false;
                break;
            }
            case WM_TIMER:
                if(w!=scrollPulse)return false;
                if(!rail.running())stop(h,scrollPulse);
                InvalidateRect(h,nullptr,FALSE);return true;
            default:return false;
        }
        next=std::clamp(next,0,total-page());
        if(next!=offset){offset=next;InvalidateRect(h,nullptr,FALSE);}
        return true;
    }
};
struct DialogSkin {
    HWND h=nullptr;bool modal=false,custom=false,hover=false,palette=false,language=false;
    HWND shelfEdit=nullptr;
    Rect shelfBox;
    bool tool=false,about=false,largeText=false,printPreview=false;
    int hotLink=-1;
    HoverTrack links;
    Spring closingTint{0,0,0,115};
    void drawAbout(G& g){
        using L=AboutLinks;
        bool cn=Mo::cn(),tw=str::Eq(trans::GetCurrentLangCode(),"tw");
        C dim=low();
        monogram(g,25,25,48);
        text(g,L"MoPDF",88,18,200,38,24,fg(),true,false,true);
        text(g,CURR_VERSION_STR L"    /    Windows " TEXT(MOPDF_ARCH_STR),89,52,220,22,12,dim,false,false,true);
        text(g,cn?L"文档阅读与批注":tw?L"文件閱讀與註解":L"Read and annotate",25,87,336,24,14,fg(),true);
        const auto& theme=colors();
        wchar_t themeLine[96];
        if(cn||tw)swprintf_s(themeLine,L"%s   ·   %s",theme.name,dark()?L"深色":tw?L"淺色":L"浅色");
        else swprintf_s(themeLine,L"%s   ·   %s",theme.english,dark()?L"Dark":L"Light");
        box(g,25,120,10,10,5,ink(theme.accent));
        box(g,38,120,10,10,5,ink(theme.sun));
        box(g,51,120,10,10,5,ink(theme.sky));
        text(g,themeLine,70,114,282,22,12.5f,dim);
        const wchar_t* labels[3]={ui("&Manual","阅读指南","Guide"),ui("&Keyboard Shortcuts","快捷键","Shortcuts"),
                                  cn?L"开源许可":tw?L"開源授權":L"Licenses"};
        links.position.advance(nowMs());
        for(int i=0;i<3;++i)box(g,(float)L::x(i),L::y,L::w,L::h,9,violet(dark()?37:23));
        float t=links.opacity.val();
        if(t>0)box(g,links.position.value,L::y,L::w,L::h,9,violet(px(27*t)),violet(px(78*t)));
        for(int i=0;i<3;++i)text(g,labels[i],(float)L::x(i),L::y,L::w,L::h,13,violet(),true,true);
        text(g,L"HarmonyOS Sans SC    ·    GPLv3  /  AGPLv3",25,203,338,24,12,dim,false,false,true);
    }
    std::unique_ptr<Languages> languages;
    std::unique_ptr<AnnotationForm> annotations;
    std::unique_ptr<PropertyScroll> properties;
    int glyph=0;
    HFONT font=nullptr;
    ~DialogSkin(){if(font)DeleteObject(font);}
    // All child controls share a single rendering of the stationary form.
    Surface underlay;
    int cachedScheme=-1;
    HWND cachedFocus=nullptr;
    GlassHost* cachedHost=nullptr;
    Depth* cachedDepth=nullptr;
    bool cachedHover=false;
    bool prepareBackground(float s){
        Rect cr=ClientRect(h);
        HWND focus=GetFocus();
        // Buttons and combos paint their own focus. Only an edit border
        // changes the background shared by the print preview controls.
        if(printPreview&&focus){
            wchar_t cls[32]{};
            GetClassNameW(focus,cls,dimof(cls));
            if(GetParent(focus)!=h||lstrcmpiW(cls,L"Edit"))focus=nullptr;
        }
        auto host=hostFor(h);
        auto depth=host?depthOf(host->parent):nullptr;
        if(!underlay.dc||underlay.w!=cr.dx||underlay.h!=cr.dy||cachedScheme!=schemeIndex()||
           cachedFocus!=focus||cachedHover!=hover||cachedHost!=host||cachedDepth!=depth){
            if((!underlay.dc||underlay.w!=cr.dx||underlay.h!=cr.dy)&&!underlay.init(cr.dx,cr.dy))return false;
            cachedHost=host;cachedDepth=depth;
            cachedScheme=schemeIndex();cachedFocus=focus;cachedHover=hover;
            G bg(underlay.dc);prep(bg,s);draw(bg,cr.dx/s,cr.dy/s,s);
        }
        return true;
    }
    void background(G& g,Rect r,float s){
        if(!prepareBackground(s))return;
        auto st=g.Save();g.ResetTransform();
        HDC dest=g.GetHDC();
        BitBlt(dest,0,0,r.dx,r.dy,underlay.dc,r.x,r.y,SRCCOPY);
        g.ReleaseHDC(dest);g.Restore(st);
    }
    void draw(G& g,float W,float H,float s){
        paintGlass(h,g,W,H);
        if(palette){
            box(g,14,12,W-28,38,11,tile(),violet(95));
            symbol(g,0xe721,34,31,16,violet());
            text(g,L"Esc",W-62,12,40,38,11,low(),true,true,true);
        }
        if(custom||tool){
            wchar_t buf[512]{};GetWindowTextW(h,buf,512);
            if(!about&&!annotations){
                if(glyph){
                    box(g,16,13,30,30,10,active());
                    symbol(g,glyph,31,28,16,violet());
                }
                else monogram(g,18,16,25);
                text(g,language?ui("Languages","界面语言","Language"):buf,54,0,W-104,56,(language||largeText)?17.f:15.f,fg(),true);
            }
            float t=closingTint.val();
            box(g,W-44,14,28,28,9,violet(px(30*t)));
            symbol(g,0xe711,W-30,28,12,ink(blend(colors().low,colors().accent,px(255*t))));
            if(about){drawAbout(g);return;}
            if(annotations){annotations->decor(g,W,H,s);return;}
            stroke(g,18,54,W-18,54,rule());
        }
        if(languages){languages->decor(g,W,H,s);return;}
        for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)){
            if(!(GetWindowLongW(c,GWL_STYLE)&WS_VISIBLE)&&!GetPropW(c,L"Mo.Group"))continue;
            wchar_t name[64]{};GetClassNameW(c,name,64);Rect r=MapRectToWindow(WindowRect(c),HWND_DESKTOP,h);
            if(c==shelfEdit){
                bool focus=GetFocus()==c;
                float x=shelfBox.x/s,y=shelfBox.y/s,w=shelfBox.dx/s,height=shelfBox.dy/s;
                if(focus)box(g,x-3,y-3,w+6,height+6,14,violet(dark()?25:18));
                box(g,x,y,w,height,11,tile(),focus?violet(160):fg(43));
            }else if(!palette&&!lstrcmpiW(name,L"Edit")){
                bool focus=GetFocus()==c;
                box(g,r.x/s-5,r.y/s-4,r.dx/s+10,r.dy/s+8,8,tile(),focus?violet(182):rule());
            }
            if(!lstrcmpiW(name,L"Button")&&(GetWindowLongW(c,GWL_STYLE)&BS_TYPEMASK)==BS_GROUPBOX){
                wchar_t label[256];GetWindowTextW(c,label,256);
                box(g,r.x/s,r.y/s+1,r.dx/s,r.dy/s-2,12,ink(colors().tile,132),rule());
                float top=GetDlgItem(h,IDC_DEFAULT_LAYOUT)?7.f:3.f;
                text(g,cleanLabel(label).c_str(),r.x/s+10,r.y/s+top,r.dx/s-20,20,12,violet(),true);
            }
        }
    }
};
struct SmallControl {
    DialogSkin* skin=nullptr;
    Spring hover{0,0,0,135},check,press{0,0,0,95};
    bool button=false,combo=false,group=false,toggle=false,slider=false;
    void draw(HWND h,G& g,float W,float H,float s){
        HWND parent=GetParent(h);Rect r=MapRectToWindow(WindowRect(h),HWND_DESKTOP,parent);
        skin->background(g,r,s);
        if(group)return;
        bool enabled=IsWindowEnabled(h),focus=GetFocus()==h;
        float t=enabled?hover.val():0;
        wchar_t buf[1024]{};GetWindowTextW(h,buf,1024);
        int id=GetDlgCtrlID(h);
        bool message=id==IDC_MO_MESSAGE;
        auto title=message?std::wstring(buf):cleanLabel(buf);
        if(slider){
            // TBM_SETPOS without a native repaint can leave GETTHUMBRECT
            // at the previous annotation. The logical value is already current.
            int lo=(int)SendMessageW(h,TBM_GETRANGEMIN,0,0);
            int hi=(int)SendMessageW(h,TBM_GETRANGEMAX,0,0);
            int pos=(int)SendMessageW(h,TBM_GETPOS,0,0);
            float fraction=hi>lo?std::clamp(float(pos-lo)/(hi-lo),0.f,1.f):0.f;
            float mid=H*.5f,edge=std::min(8.f,W*.5f);
            float x=edge+(W-2*edge)*fraction;
            float radius=6.5f+t+(GetCapture()==h?1.f:0.f);
            box(g,edge,mid-2,W-2*edge,4,2,fg(37));
            if(x>edge)box(g,edge,mid-2,x-edge,4,2,violet());
            if(focus||t>0)box(g,x-10,mid-10,20,20,10,violet(focus?38:px(32*t)));
            box(g,x-radius,mid-radius,2*radius,2*radius,radius,violet());
            box(g,x-3.5f,mid-3.5f,7,7,3.5f,tile());
            return;
        }
        if(combo){
            box(g,.7f,.7f,W-1.4f,H-1.4f,7,ink(blend(colors().tile,colors().active,px(85*t))),
                focus?violet(175):ink(blend(colors().fg,colors().accent,px(255*t)),rule().GetA()+px(85*t)));
            if((GetWindowLongW(h,GWL_STYLE)&3)==CBS_DROPDOWNLIST){
                bool color=annotationColor(id);
                if(color)colorSwatch(g,h,(int)SendMessageW(h,CB_GETCURSEL,0,0),18,H/2);
                float x=color?33.f:10.f;
                text(g,skin->annotations?annotationOption(title.c_str()):title.c_str(),x,0,W-24-x,H,12.5f,enabled?fg():low());
            }
            symbol(g,0xe70d,W-14,H/2,11,violet());return;
        }
        if(toggle){
            bool checked=SendMessageW(h,BM_GETCHECK,0,0)==BST_CHECKED;
            if(check.to!=(checked?1.f:0.f)){check.move(checked?1.f:0.f);Mo::animate(h,pulse);}
            float v=check.val(),mid=H/2;
            switchPill(g,2,mid,v,enabled,focus,t);
            text(g,title.c_str(),48,0,W-49,H,12.5f,enabled?(focus?violet():ink(blend(colors().fg,colors().accent,px(t*8)*255/8))):low(142));return;
        }
        if(button){
            bool primary=id==IDOK||id==annSave||id==annDone;
            bool danger=id==annDelete||id==IDC_MO_DISCARD;
            float pad=1.1f+1.5f*press.val();
            C fill=primary?ink(blend(colors().button,0xffffff,px(20*t))):
                ink(blend(colors().tile,colors().active,px(255*t)));
            auto red=dark()?0xffa197:0xb33e40;
            if(danger)fill=ink(red,18+px(22*t));
            if(!enabled)fill=ink(colors().low,35);
            box(g,pad,pad,W-2*pad,H-2*pad,10,fill,focus?violet(210):primary?ink(0,0):rule());
            C c=!enabled?low(182):danger?ink(red):primary?ink(0xffffff):fg();
            if(id==annUndo||id==annRedo){
                symbol(g,id==annUndo?0xe7a7:0xe7a6,W>60?19:W/2,H/2,14,c);
                if(W>60)text(g,title.c_str(),30,0,W-34,H,12.5f,c,true,true);
                return;
            }
            float size=skin->largeText?14.f:skin->annotations&&id!=annDelete?13.5f:12.5f;
            text(g,title.c_str(),3,0,W-6,H,size,c,true,true);
            return;
        }
        if(skin->annotations){
            bool meta=id>=annRect&&id<=annDate;
            bool heading=id==annContentsLabel;
            text(g,annotationLabel(title).c_str(),0,0,W,H,meta?11.5f:heading?13.f:12.5f,
                 heading?fg():low(),heading);
            return;
        }
        if(skin->palette){
            bool footer=W>ClientRect(parent).dx/s*.6f;
            if(!footer)box(g,3,1,W-6,H-2,8,violet(18+px(23*t)));
            text(g,title.c_str(),0,0,W,H,footer?11.5f:12.f,footer?low():violet(),!footer,!footer);
            return;
        }
        if(message&&GetDlgItem(parent,IDC_MO_SAVE_AS)){
            size_t pos=title.find(L'\n');
            if(pos!=title.npos){
                text(g,title.substr(0,pos).c_str(),1,0,W-2,H*.49f,13,low());
                text(g,title.substr(pos+1).c_str(),1,H*.49f,W-2,H*.51f,15,fg());
                return;
            }
        }
        float size=message?(skin->largeText?15.f:13.f):12.5f;
        textBlock(g,title.c_str(),0,0,W,H,size,message?fg():fg(223),(message||H>30)?TextWrap:0);
    }
};
static LRESULT CALLBACK controlProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR p){
    auto a=(SmallControl*)p;
    if((m==WM_LBUTTONDOWN||(m==WM_KEYDOWN&&w!=VK_ESCAPE))&&GetDlgCtrlID(h)!=IDCANCEL&&GetDlgCtrlID(h)!=IDOK)
        if(auto popup=hostFor(GetParent(h)))popup->finish();
    bool drop=a->combo&&GetDlgCtrlID(h)!=IDC_CMDLINE;
    bool fixed=drop&&(GetWindowLongW(h,GWL_STYLE)&3)==CBS_DROPDOWNLIST;
    if(drop&&(m==WM_LBUTTONDOWN||m==WM_LBUTTONDBLCLK||
        ((m==WM_KEYDOWN||m==WM_SYSKEYDOWN)&&(w==VK_F4||(w==VK_DOWN&&(GetKeyState(VK_MENU)&0x8000))||
        (fixed&&(w==VK_SPACE||w==VK_RETURN)))))){
        SetFocus(h);pickCombo(h);return 0;
    }
    if(fixed&&m==WM_GETDLGCODE&&l){
        auto key=(MSG*)l;
        if(key->message==WM_KEYDOWN&&(key->wParam==VK_RETURN||key->wParam==VK_SPACE||key->wParam==VK_F4))
            return DLGC_WANTMESSAGE|DLGC_WANTARROWS;
    }
    if(fixed&&m==WM_SETCURSOR){SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;}
    if(fixed&&m==WM_LBUTTONUP)return 0;
    if(m==WM_ERASEBKGND)return TRUE;
    if(m==WM_PAINT||m==WM_PRINTCLIENT){
        if(a->group){if(m==WM_PAINT)ValidateRect(h,nullptr);return 0;}
        return render(h,m,w,[&](G& g,float W,float H,float s){a->draw(h,g,W,H,s);});
    }
    if(m==WM_MOUSEMOVE||m==WM_MOUSELEAVE){
        if(m==WM_MOUSEMOVE)leave(h);
        float t=m==WM_MOUSEMOVE?1.f:0.f;
        if((a->button||a->combo||a->slider)&&a->hover.to!=t){
            a->hover.move(t);
            if(a->hover.running())Mo::animate(h,pulse);
            InvalidateRect(h,nullptr,FALSE);
        }
    }
    if(m==WM_TIMER&&w==pulse){
        if(!a->hover.running()&&!a->check.running()&&!a->press.running())Mo::stop(h,pulse);
        InvalidateRect(h,nullptr,FALSE);return 0;
    }
    if(a->button&&!a->toggle&&(m==WM_LBUTTONDOWN||m==WM_CAPTURECHANGED||m==WM_LBUTTONUP||m==BM_SETSTATE)){
        a->press.move(m==WM_LBUTTONDOWN||(m==BM_SETSTATE&&w)?1.f:0.f);
        if(a->press.running())Mo::animate(h,pulse);
    }
    if(m==WM_NCDESTROY){RemoveWindowSubclass(h,controlProc,id);delete a;return DefSubclassProc(h,m,w,l);}
    bool updateSlider=a->slider&&(m==TBM_SETPOS||m==TBM_SETRANGE||m==WM_KEYDOWN||m==WM_MOUSEWHEEL||
                                 (m==WM_MOUSEMOVE&&GetCapture()==h)||m==WM_CAPTURECHANGED);
    // The themed slider is invalidated below. Do not let the native control
    // draw a second thumb synchronously while loading another annotation.
    if(a->slider&&(m==TBM_SETPOS||m==TBM_SETRANGE))w=FALSE;
    auto v=DefSubclassProc(h,m,w,l);
    if(updateSlider||m==BM_SETCHECK||m==BM_SETSTATE||m==WM_KILLFOCUS||m==WM_SETFOCUS||m==WM_ENABLE||
       m==WM_LBUTTONUP||m==WM_LBUTTONDOWN||m==WM_KEYUP||m==CB_SETCURSEL||m==WM_SETTEXT){
        if(IsWindow(h))InvalidateRect(h,nullptr,FALSE);
    }
    return v;
}
static LRESULT CALLBACK dialogProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR p){
    auto a=(DialogSkin*)p;
    if(m==WM_NCDESTROY){
        if(a->palette)RemovePropW(h,L"Mo.Palette");
        RemoveWindowSubclass(h,dialogProc,id);delete a;return DefSubclassProc(h,m,w,l);
    }
    if(auto form=a->annotations.get()){
        auto& slide=form->slide;
        if(m==WM_TIMER&&w==AnnotationSlide::clock){slide.tick(h);return 0;}
        if(m==WM_SIZE||m==WM_DPICHANGED||m==WM_SHOWWINDOW||m==WM_ENTERSIZEMOVE||
           m==WM_DESTROY||m==layoutAnnotations)slide.finish(h);
        if(m==WM_COMMAND&&LOWORD(w)==annList&&HIWORD(w)==LBN_SELCHANGE){
            int next=(int)SendMessageW(form->list,LB_GETCURSEL,0,0);
            bool held=next>=0&&form->editing&&IsWindowVisible(h)&&motion()&&a->prepareBackground(scale(h))&&
                      slide.hold(h,form->editorRect(),a->underlay,next<form->picked?-1:1);
            auto result=DefSubclassProc(h,m,w,l);
            if(!IsWindow(h))return result;
            if(!held||!form->editing||!a->prepareBackground(scale(h))||!slide.play(h,form->editorRect(),a->underlay)){
                slide.finish(h);
                if(held)slide.invalidate(h);
            }
            return result;
        }
        if(slide.start&&(m==WM_PAINT||m==WM_PRINTCLIENT)){
            float s=scale(h);
            if(a->cachedScheme!=schemeIndex()||!a->prepareBackground(s))slide.finish(h);
            else{
                PAINTSTRUCT ps{};
                HDC dc=m==WM_PAINT?BeginPaint(h,&ps):(HDC)w;
                if(dc){
                    BitBlt(dc,0,0,a->underlay.w,a->underlay.h,a->underlay.dc,0,0,SRCCOPY);
                    slide.blit(h,h,dc);
                    G g(dc);prep(g,s);
                    float t=std::clamp(float((nowMs()-slide.start)/AnnotationSlide::duration),0.f,1.f);
                    form->badge(g,4*t*(1-t));
                }
                if(m==WM_PAINT)EndPaint(h,&ps);
                return 0;
            }
        }
    }
    if(a->palette){
        if(m==WM_ERASEBKGND)return TRUE;
        if(m==WM_PAINT||m==WM_PRINTCLIENT)return render(h,m,w,[&](G& g,float W,float H,float s){a->draw(g,W,H,s);});
        if(m==WM_SHOWWINDOW&&w)PostMessageW(h,WM_APP+0x501,0,0);
        if(m==WM_APP+0x501){
            auto r=ClientRect(h);float s=scale(h);int n=0;
            for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)){
                wchar_t name[64]{};GetClassNameW(c,name,64);
                if(!lstrcmpiW(name,L"Edit")){
                    int ht=WindowRect(c).dy;MoveWindow(c,px(52*s),px(31*s)-ht/2,r.dx-px(122*s),ht,TRUE);
                    SetFocus(c);
                }
                if(!lstrcmpiW(name,L"Static")){
                    if(WindowRect(c).y>WindowRect(h).y+r.dy/2)
                        MoveWindow(c,px(21*s),r.dy-px(32*s),r.dx-px(42*s),px(25*s),TRUE);
                    else{
                        int width=(r.dx-px(36*s))/4;MoveWindow(c,px(18*s)+n++*width,px(55*s),width,px(27*s),TRUE);
                    }
                }
                if(!lstrcmpiW(name,L"ListBox")){
                    SendMessageW(c,LB_SETITEMHEIGHT,0,px(32*s));
                    int top=px((n==0&&GetWindow(h,GW_CHILD)==c?58:88)*s);
                    MoveWindow(c,px(16*s),top,r.dx-px(32*s),std::max(50,r.dy-top-px(40*s)),TRUE);
                    roundWindow(c,10);
                }
            }
            RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);return 0;
        }
    }
    if(!a->custom&&!a->tool&&!a->modal&&!a->palette&&m==WM_ERASEBKGND){
        glassBackground(h,(HDC)w);return TRUE;
    }
    if(m==WM_EXITSIZEMOVE||m==WM_SETTEXT||m==WM_SIZE||m==WM_DPICHANGED||m==WM_SHOWWINDOW)a->underlay.reset();
    if(a->custom||a->tool){
        if(a->properties&&a->properties->handle(h,m,w,l))return 0;
        if(a->languages){
            auto lang=a->languages.get();
            if(m==WM_COMMAND&&LOWORD(w)==languageSearch&&HIWORD(w)==EN_CHANGE){lang->filter();return 0;}
            if(m==WM_COMMAND&&LOWORD(w)==IDOK&&lang->count()==0)return 0;
            if(m==WM_MOUSEWHEEL)return SendMessageW(lang->list,m,w,l);
            if(m==WM_SIZE){lang->layout();InvalidateRect(h,nullptr,FALSE);}
        }
        if(a->annotations&&(m==layoutAnnotations||(m==WM_SIZE&&w!=SIZE_MINIMIZED))){
            if(m==layoutAnnotations&&a->annotations->visible(annContents)){
                auto current=WindowRect(h);
                auto work=GetWorkAreaRect(current,h);
                int minHeight=std::min(DpiScale(h,512),work.dy);
                if(!IsIconic(h)&&current.dy<minHeight){
                    current.dy=std::min(DpiScale(h,580),work.dy);
                    auto fit=ShiftRectToWorkArea(current,h,true);
                    SetWindowPos(h,nullptr,fit.x,fit.y,fit.dx,fit.dy,SWP_NOZORDER|SWP_NOACTIVATE);
                }
            }
            auto form=a->annotations.get();
            bool selection=m==layoutAnnotations&&w==annotationSelectionChanged&&form->total>0;
            bool wasEditing=form->editing;
            auto note=form->field(annContents);
            Rect oldBounds=note?WindowRect(note):Rect{};
            form->layout();
            if(!selection||wasEditing!=form->editing||(note&&oldBounds!=WindowRect(note)))a->underlay.reset();
            RECT editor=form->selectionRect();
            RedrawWindow(h,selection?&editor:nullptr,nullptr,RDW_INVALIDATE|RDW_NOERASE|RDW_ALLCHILDREN);
            return 0;
        }
        if(a->annotations&&m==WM_COMMAND&&((LOWORD(w)==annContents&&HIWORD(w)==EN_CHANGE)||
           (annotationColor(LOWORD(w))&&HIWORD(w)==CBN_SELCHANGE))){
            auto form=a->annotations.get();
            int index=(int)SendMessageW(form->list,LB_GETCURSEL,0,0);
            form->rows.erase(index);
            InvalidateRect(form->list,nullptr,FALSE);
        }
        if(a->languages||a->annotations){
            if(m==WM_GETMINMAXINFO){
                auto info=(MINMAXINFO*)l;
                int width=a->annotations?364:355;
                int height=a->annotations?(a->annotations->total?512:342):313;
                info->ptMinTrackSize={DpiScale(h,width),DpiScale(h,height)};
                return 0;
            }
            if(m==WM_NCHITTEST&&!IsZoomed(h)){
                auto rect=WindowRect(h);
                int x=GET_X_LPARAM(l)-rect.x,y=GET_Y_LPARAM(l)-rect.y,pad=DpiScale(h,6);
                bool left=x<pad,right=x>=rect.dx-pad,top=y<pad,bottom=y>=rect.dy-pad;
                if(top)return left?HTTOPLEFT:right?HTTOPRIGHT:HTTOP;
                if(bottom)return left?HTBOTTOMLEFT:right?HTBOTTOMRIGHT:HTBOTTOM;
                if(left||right)return left?HTLEFT:HTRIGHT;
            }
        }
        // The padded area of the group field should be just as clickable as the text.
        if(a->shelfEdit&&(m==WM_LBUTTONDOWN||m==WM_LBUTTONDBLCLK||m==WM_SETCURSOR)){
            POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            if(m==WM_SETCURSOR){GetCursorPos(&pt);ScreenToClient(h,&pt);}
            if(a->shelfBox.Contains(pt.x,pt.y)){
                if(m==WM_SETCURSOR){SetCursor(LoadCursorW(nullptr,IDC_IBEAM));return TRUE;}
                MapWindowPoints(h,a->shelfEdit,&pt,1);
                auto r=ClientRect(a->shelfEdit);
                return SendMessageW(a->shelfEdit,m,w,MAKELPARAM(std::clamp((int)pt.x,0,r.dx-1),r.dy/2));
            }
        }
        auto close=[&](){return GET_X_LPARAM(l)>ClientRect(h).dx-DpiScale(h,46)&&GET_Y_LPARAM(l)<DpiScale(h,50);};
        if(m==WM_MOUSEMOVE||m==WM_MOUSELEAVE){
            bool over=m==WM_MOUSEMOVE&&close();
            if(m==WM_MOUSEMOVE)leave(h);
            int k=-1;
            if(a->about&&m==WM_MOUSEMOVE){
                float s=scale(h);
                k=AboutLinks::hit(GET_X_LPARAM(l)/s,GET_Y_LPARAM(l)/s);
            }
            if(a->hover!=over||a->hotLink!=k){
                a->hover=over;a->closingTint.move(over?1.f:0.f);
                a->hotLink=k;
                if(k<0)a->links.hide();else a->links.show((float)AboutLinks::x(k));
                if(a->links.running()||a->closingTint.running())animate(h,pulse);
                InvalidateRect(h,nullptr,FALSE);
            }
        }
        if(m==WM_TIMER&&w==pulse){
            a->links.position.advance(nowMs());
            if(!a->links.running()&&!a->closingTint.running())stop(h,pulse);
            InvalidateRect(h,nullptr,FALSE);return 0;
        }
        if(m==WM_LBUTTONDOWN&&GET_Y_LPARAM(l)<DpiScale(h,52)){
            if(close()){PostMessageW(h,a->tool?WM_CLOSE:WM_COMMAND,IDCANCEL,0);return 0;}
            POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(h,&pt);
            return SendMessageW(h,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(pt.x,pt.y));
        }
        if(m==WM_ERASEBKGND)return TRUE;
        // The entrance snapshot and the child controls share the exact same
        // backdrop. Avoid drawing the entire form again for WM_PRINTCLIENT.
        if(a->annotations&&m==WM_PRINTCLIENT&&w&&!a->closingTint.running()&&a->prepareBackground(scale(h))){
            BitBlt((HDC)w,0,0,a->underlay.w,a->underlay.h,a->underlay.dc,0,0,SRCCOPY);
            return 0;
        }
        if((!a->tool||a->about||a->annotations)&&(m==WM_PAINT||m==WM_PRINTCLIENT))return render(h,m,w,[&](G& g,float W,float H,float s){a->draw(g,W,H,s);});
        // LBN_SELCHANGE and CBN_SELCHANGE share the same numeric code.
        // The annotation list updates its own row and the editor separately.
        if(m==WM_COMMAND&&!(a->printPreview&&HIWORD(w)==CBN_SELCHANGE)&&
           !(a->annotations&&LOWORD(w)==annList&&HIWORD(w)==LBN_SELCHANGE)&&
           (HIWORD(w)==EN_SETFOCUS||HIWORD(w)==EN_KILLFOCUS||HIWORD(w)==CBN_SELCHANGE)){
            InvalidateRect(h,nullptr,FALSE);
            if(l)InvalidateRect((HWND)l,nullptr,FALSE);
        }
    }
    if((a->modal||a->annotations)&&(m==WM_CTLCOLOREDIT||m==WM_CTLCOLORLISTBOX)){
        HDC dc=(HDC)w;SetBkColor(dc,tile().ToCOLORREF());SetDCBrushColor(dc,tile().ToCOLORREF());
        SetTextColor(dc,fg().ToCOLORREF());return (LRESULT)GetStockObject(DC_BRUSH);
    }
    return DefSubclassProc(h,m,w,l);
}
int propertyViewport(HWND h,HDC dc,int top,int bottom,int height){
    DWORD_PTR skin=0;
    if(!GetWindowSubclass(h,dialogProc,47,&skin)||bottom<=top)return 0;
    auto& state=((DialogSkin*)skin)->properties;
    if(!state)state=std::make_unique<PropertyScroll>();
    state->top=top;state->bottom=bottom;state->total=height;
    state->offset=std::clamp(state->offset,0,std::max(0,height-state->page()));
    float s=scale(h),W=ClientRect(h).dx/s;
    G g(dc);prep(g,s);
    stroke(g,18,bottom/s+7,W-18,bottom/s+7,rule());
    if(height>state->page()){
        g.ResetTransform();
        state->rail.draw(g,state->span(h),(W-10)*s,(float)top,s);
    }
    return state->offset;
}
void propertyRow(HDC dc,HWND h,const char* label,const char* value,RECT k,RECT v,bool path,bool shaded){
    float s=scale(h);G g(dc);prep(g,s);
    float height=(k.bottom-k.top)/s;
    std::wstring title=annotationLabel(ToWStrTemp(label));
    std::wstring body=ToWStrTemp(value);
    if(path&&body.size()>55){
        int capacity=std::max(30,(int)((v.right-v.left)/(s*8.1f)));
        if(body.size()>(size_t)capacity)body=body.substr(0,capacity/3)+L"…"+body.substr(body.size()-capacity*2/3+1);
    }
    if(shaded)box(g,k.left/s-10,k.top/s,(v.right-k.left)/s+20,height,8,ink(colors().tile,dark()?145:175));
    text(g,title.c_str(),k.left/s,k.top/s,(k.right-k.left)/s,height,12.5f,low());
    text(g,body.c_str(),v.left/s,v.top/s,(v.right-v.left)/s,height,13,path?violet():fg());
}
void glassBackground(HWND h,HDC dc){
    Rect rc=ClientRect(h);float s=scale(h);
    DWORD_PTR skin=0;
    auto a=GetWindowSubclass(h,dialogProc,47,&skin)?(DialogSkin*)skin:nullptr;
    if(a&&a->printPreview&&!a->closingTint.running()&&a->prepareBackground(s)){
        BitBlt(dc,0,0,rc.dx,rc.dy,a->underlay.dc,0,0,SRCCOPY);
        return;
    }
    G g(dc);prep(g,s);
    if(a)a->draw(g,rc.dx/s,rc.dy/s,s);
    else paintGlass(h,g,rc.dx/s,rc.dy/s);
}
static void styleInput(DialogSkin* a,HWND c,bool edit,bool combo){
    if(edit&&(a->palette||a->custom||a->annotations))SetWindowSubclass(c,fieldProc,78,(DWORD_PTR)a->palette);
    if(edit&&(GetWindowLongW(c,GWL_STYLE)&ES_MULTILINE))mountScroll(c,ScrollOwner::Edit);
    if(combo){
        COMBOBOXINFO info{sizeof(info)};
        if(GetComboBoxInfo(c,&info))mountScroll(info.hwndList,ScrollOwner::Combo);
    }
}
static void styleControl(DialogSkin* a,HWND c,bool button,bool combo,bool slider,bool group=false,bool toggle=false){
    auto b=new SmallControl;b->skin=a;b->button=button;b->toggle=toggle;b->combo=combo;b->group=group;
    b->slider=slider;
    if(toggle)b->check.move(SendMessageW(c,BM_GETCHECK,0,0)==BST_CHECKED?1.f:0.f,true);
    if(!SetWindowSubclass(c,controlProc,47,(DWORD_PTR)b))delete b;
}
// Both the initial editor and a field first needed after a selection change
// take this path. Attach the slide handler last, above the normal control.
void dressAnnotationField(HWND h,HWND c){
    DWORD_PTR data=0;
    if(!GetWindowSubclass(h,dialogProc,47,&data))return;
    auto a=(DialogSkin*)data;
    int id=GetDlgCtrlID(c);
    bool edit=id==annContents||id==annSearch,combo=annotationCombo(id);
    bool slider=id==annBorder||id==annSize||id==annOpacity;
    if(edit||combo)SendMessageW(c,WM_SETFONT,(WPARAM)a->font,FALSE);
    if(slider){
        auto tip=(HWND)SendMessageW(c,TBM_GETTOOLTIPS,0,0);
        if(tip)SendMessageW(tip,TTM_ACTIVATE,FALSE,0);
    }
    styleInput(a,c,edit,combo);
    if(id==annList)mountScroll(c,ScrollOwner::List);
    else if(!edit)styleControl(a,c,(id>=annSaveFile&&id<=annDone)||id==annUndo||id==annRedo,combo,slider);
    if(id>=annRect&&id<=annDelete)SetWindowSubclass(c,AnnotationForm::editorProc,id,(DWORD_PTR)a->annotations.get());
}
void dress(HWND h,bool modal,HWND host,bool largeText){
    if(!h)return;
    DWORD_PTR old=0;if(GetWindowSubclass(h,dialogProc,47,&old))return;
    auto a=new DialogSkin;a->h=h;a->modal=modal;a->largeText=largeText;
    a->printPreview=GetPropW(h,L"Mo.PrintPreview")!=nullptr;
    LONG style=GetWindowLongW(h,GWL_STYLE);LONG ex=GetWindowLongW(h,GWL_EXSTYLE);
    a->tool=host&&!modal&&!(style&(WS_CAPTION|WS_THICKFRAME));
    if(a->tool){
        wchar_t name[64]{};GetClassNameW(h,name,64);
        a->about=!lstrcmpW(name,L"MOPDF_ABOUT");
        if(!lstrcmpW(name,annotationClass))a->annotations=std::make_unique<AnnotationForm>(h);
    }
    a->language=modal&&GetDlgItem(h,IDC_CHANGE_LANG_LANG_LIST);
    a->custom=a->language||(modal&&!(style&WS_THICKFRAME)&&!IsUIRtl());
    auto shelfEdit=(HWND)RemovePropW(h,L"Mo.ShelfGroup");
    auto pos=WindowRect(h),body=ClientRect(h);float s=scale(h);HWND owner=host?host:GetWindow(h,GW_OWNER);
    if(a->annotations){
        a->font=CreateFontW(-px(14*s),0,0,0,FW_MEDIUM,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,uiFace);
    }
    if(a->language)a->glyph=0xe774;
    else if(GetDlgItem(h,IDC_MO_SAVE_AS))a->glyph=0xe74e;
    else if(GetDlgItem(h,IDC_FIND_EDIT))a->glyph=0xe721;
    else if(GetDlgItem(h,IDC_GOTO_PAGE_EDIT))a->glyph=0xe8a5;
    else if(GetDlgItem(h,IDC_FAV_NAME_EDIT))a->glyph=shelfEdit?0xe8f4:0xe734;
    else if(GetDlgItem(h,IDC_GET_PASSWORD_EDIT))a->glyph=0xe72e;
    else if(GetDlgItem(h,IDC_DEFAULT_LAYOUT))a->glyph=0xe713;
    else if(GetDlgItem(h,IDC_DEFAULT_ZOOM))a->glyph=0xe71e;
    else if(a->tool&&!a->about)a->glyph=GetPropW(h,L"Mo.PrintPreview")?0xe749:0xe946;
    float stretch=1.35f;int pad=px(17*s),top=px(61*s),dx=0;
    if(a->custom){
        int width=std::max(px(316*s),body.dx+pad*2);
        int height=px(body.dy*stretch)+top+pad;
        MONITORINFO mi{sizeof(mi)};GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&mi);
        RECT work=mi.rcWork;
        if(shelfEdit){
            width=px(388*s);
            height=px(208*s);
        }else if(a->language){
            width=std::min(px(450*s),(int)(work.right-work.left-24));
            height=std::min(px(550*s),(int)(work.bottom-work.top-24));
        }
        if(!shelfEdit&&!a->language&&height>work.bottom-work.top-12&&body.dy>0){
            stretch=std::max(1.03f,(work.bottom-work.top-14-top-pad)/(float)body.dy);
            height=px(body.dy*stretch)+top+pad;
        }
        if(height>work.bottom-work.top-10||width>work.right-work.left-10)a->custom=false;
        else{
            dx=(width-body.dx)/2;
            auto anchor=owner?WindowRect(owner):pos;
            int x=std::clamp(anchor.x+(anchor.dx-width)/2,(int)work.left+5,(int)work.right-width-5);
            int y=std::clamp(anchor.y+(anchor.dy-height)/2,(int)work.top+5,(int)work.bottom-height-5);
            SetWindowLongW(h,GWL_STYLE,style&~(WS_CAPTION|WS_DLGFRAME|WS_BORDER|WS_SYSMENU|WS_THICKFRAME));
            if(a->language)ex&=~WS_EX_LAYOUTRTL;
            ex&=~(WS_EX_DLGMODALFRAME|WS_EX_CLIENTEDGE|WS_EX_WINDOWEDGE);
            SetWindowLongW(h,GWL_EXSTYLE,ex);
            SetWindowPos(h,nullptr,x,y,width,height,SWP_NOACTIVATE|SWP_NOZORDER|SWP_FRAMECHANGED);
            pos=WindowRect(h);
            a->font=CreateFontW(-px((shelfEdit?14:13)*s),0,0,0,FW_MEDIUM,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,uiFace);
            if(shelfEdit){
                a->shelfEdit=shelfEdit;
                int inset=px(22*s);
                a->shelfBox=Rect(inset,px(91*s),width-2*inset,px(41*s));
            }
        }
    }
    HWND main=(HWND)GetPropW(h,L"Mo.Palette");
    if(main){a->palette=true;owner=main;}
    if(!a->custom&&!a->tool){
        auto dwm=GetModuleHandleW(L"dwmapi.dll");
        using Attr=HRESULT(WINAPI*)(HWND,DWORD,LPCVOID,DWORD);
        auto set=dwm?(Attr)GetProcAddress(dwm,"DwmSetWindowAttribute"):nullptr;
        if(set){
            DWORD corners=2;COLORREF bg=panel().ToCOLORREF(),tx=fg().ToCOLORREF();BOOL night=dark();
            set(h,20,&night,4);set(h,33,&corners,4);set(h,35,&bg,4);set(h,36,&tx,4);
        }
    }
    // Commit the dialog and its child HWNDs together. A control can otherwise
    // paint its native focus/selection before the skinned WM_PAINT arrives.
    if((a->annotations||a->custom||a->tool)&&GetWindow(h,GW_CHILD)){
        SetWindowLongW(h,GWL_STYLE,GetWindowLongW(h,GWL_STYLE)|WS_CLIPCHILDREN);
        SetWindowLongW(h,GWL_EXSTYLE,GetWindowLongW(h,GWL_EXSTYLE)|WS_EX_COMPOSITED);
    }
    SetWindowSubclass(h,dialogProc,47,(DWORD_PTR)a);
    for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)){
        if(a->annotations){dressAnnotationField(h,c);continue;}
        wchar_t name[64]{};GetClassNameW(c,name,64);
        bool button=!lstrcmpiW(name,L"Button"),combo=!lstrcmpiW(name,L"ComboBox"),edit=!lstrcmpiW(name,L"Edit");
        int type=GetWindowLongW(c,GWL_STYLE)&BS_TYPEMASK;
        bool group=button&&type==BS_GROUPBOX,toggle=button&&(type==BS_AUTOCHECKBOX||type==BS_CHECKBOX);
        styleInput(a,c,edit,combo);
        if(!lstrcmpiW(name,L"ListBox")&&!(a->language&&a->custom))mountScroll(c,ScrollOwner::List);
        if(modal&&!a->custom)SendMessageW(c,WM_SETFONT,(WPARAM)GetAppFont(),TRUE);
        if(a->custom&&!a->language){
            Rect r=MapRectToWindow(WindowRect(c),HWND_DESKTOP,h);
            int ht=px(r.dy*stretch);int cy=top+px(r.y*stretch);
            if(button&&!group&&!toggle)ht=std::max(ht,px(31*s));
            if(toggle){int line=px(25*s);cy-=(line-ht)/2;ht=line;}
            if(edit){
                SetWindowTheme(c,L"",L"");
                SetWindowLongW(c,GWL_EXSTYLE,GetWindowLongW(c,GWL_EXSTYLE)&~WS_EX_CLIENTEDGE);
                SetWindowLongW(c,GWL_STYLE,GetWindowLongW(c,GWL_STYLE)&~WS_BORDER);
                cy+=(ht-px(19*s))/2;ht=px(19*s);
            }
            if(combo){
                ht=px(210*s);
                // Centre the closed field on the corresponding 9-DLU label.
                int id=GetDlgCtrlID(c);
                if(GetDlgItem(h,IDC_DEFAULT_LAYOUT)&&(id==IDC_DEFAULT_LAYOUT||id==IDC_DEFAULT_ZOOM||id==IDC_PDF_RENDERER)){
                    auto rr=MapRectToWindow(WindowRect(GetDlgItem(h,id-1)),HWND_DESKTOP,h);
                    if(rr.y>=top)cy=rr.y+(rr.dy-r.dy)/2;
                }
            }
            int left=r.x+dx;
            if(a->shelfEdit){
                auto field=a->shelfBox;
                left=field.x;r.dx=field.dx;
                if(c==a->shelfEdit){
                    HDC dc=GetDC(c);
                    auto original=SelectObject(dc,a->font);
                    TEXTMETRICW tm{};
                    ht=GetTextMetricsW(dc,&tm)?(int)tm.tmHeight:px(19*s);
                    SelectObject(dc,original);ReleaseDC(c,dc);
                    cy=field.y+(field.dy-ht)/2;
                    int padX=px(13*s);
                    left+=padX;r.dx-=2*padX;
                }else if(button){
                    int slot=GetDlgCtrlID(c)==IDOK?2:1;
                    r.dx=px(84*s);ht=px(36*s);cy=px(152*s);
                    left=field.x+field.dx-slot*r.dx-(slot-1)*px(9*s);
                }else{cy=px(64*s);ht=px(22*s);}
            }
            SetWindowPos(c,nullptr,left,cy,r.dx,ht,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW|(edit?SWP_FRAMECHANGED:0));
            if(combo||edit)SendMessageW(c,WM_SETFONT,(WPARAM)a->font,TRUE);
            if(c==a->shelfEdit){
                SendMessageW(c,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,0);
                styleShelfCaret(c,ht,s);
            }
            if(combo&&(GetWindowLongW(c,GWL_STYLE)&3)==CBS_DROPDOWNLIST){
                int old=WindowRect(c).dy;
                SendMessageW(c,CB_SETITEMHEIGHT,(WPARAM)-1,px(24*s));
                SetWindowPos(c,nullptr,r.x+dx,cy+(old-WindowRect(c).dy)/2,0,0,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOSIZE);
            }
            if(edit&&c!=a->shelfEdit)roundWindow(c,4);
            if(combo&&GetFocus()!=c&&GetParent(GetFocus())!=c)
                SendMessageW(c,CB_SETEDITSEL,0,MAKELPARAM(-1,0));
            if(group&&(GetWindowLongW(c,GWL_STYLE)&WS_VISIBLE)){ShowWindow(c,SW_HIDE);SetPropW(c,L"Mo.Group",(HANDLE)1);continue;}
        }
        if(!a->custom&&!toggle&&(!button||type>BS_DEFPUSHBUTTON)&&
           !(combo&&GetPropW(h,L"Mo.PrintPreview"))&&!(a->palette&&!lstrcmpiW(name,L"Static")))continue;
        if(!button&&!combo&&lstrcmpiW(name,L"Static"))continue;
        styleControl(a,c,button,combo,false,group,toggle);
    }
    if(a->language&&a->custom){
        a->languages=std::make_unique<Languages>();
        a->languages->init(h,a->font);
    }
    if(a->annotations)a->annotations->layout();
    mountGlass(h,owner,16,s,!a->custom&&!a->palette&&!a->tool,!a->tool||a->about);
    RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void toast(HWND h){
    mountGlass(h,GetAncestor(h,GA_ROOT),13);
}
void paintToast(HWND h,HDC dc,const WCHAR* msg,int perc,int closeX,bool noClose,bool highlight){
    render(h,WM_PRINTCLIENT,(WPARAM)dc,[&](G& g,float W,float H,float s){
    paintGlass(h,g,W,H);
    float cy=H/2-(perc<0?0:4),right=noClose?W-10:closeX/s-4;
    box(g,10,cy-10,20,20,7,active());symbol(g,0xe946,20,cy,12,violet());
    text(g,msg,37,cy-14,right-37,28,13,highlight?violet():fg(),true);
    if(!noClose)symbol(g,0xe711,closeX/s+8,H/2,11,low());
    if(perc>=0){box(g,14,H-10,W-28,3,1.5f,rule());box(g,14,H-10,(W-28)*perc/100.f,3,1.5f,violet());}
    });
    if(auto a=hostFor(h))a->present();
}
}
