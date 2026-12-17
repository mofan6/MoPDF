// Language selection uses the existing translation table and retains its native
// listbox selection for OK, double-click, focus navigation and accessibility.
namespace Mo {
constexpr int languageSearch=4090;
struct Languages {
    HWND dialog=nullptr,list=nullptr,search=nullptr;
    int current=0,hover=-1,first=0,selected=0,wheel=0;
    float grab=-1;
    ScrollInk rail;
    void overRail(bool over){
        if(!rail.aim(over,grab>=0))return;
        if(rail.running())animate(list,pulse);
        InvalidateRect(list,nullptr,FALSE);
    }
    HoverTrack highlight;
    Glide selection;
    void point(int i,bool reset=false){
        if(i<0||i>=count())i=-1;
        if(i==hover&&!reset)return;
        hover=i;
        if(i<0)highlight.hide(reset);
        else highlight.show((i-first)*line()/scale(list));
        if(highlight.running())animate(list,pulse);
        InvalidateRect(list,nullptr,FALSE);
    }
    struct Row {
        std::wstring name,code;
        Spring tint{0,0,0,125};
    };
    std::vector<Row> rows;
    std::vector<int> shown;
    int count()const{return (int)shown.size();}
    int rowHeight=1;
    int line()const{return rowHeight;}
    int visible()const{return std::max(1,ClientRect(list).dy/line());}
    int beyond()const{return std::max(0,count()-visible());}
    ScrollSpan span()const{return ScrollSpan((float)ClientRect(list).dy,visible(),count(),first,scale(list));}
    void dragTo(int y){scroll(px((float)(span().fraction((float)y,grab)*beyond())));}
    void scroll(int pos,bool glide=false){
        int next=std::clamp(pos,0,beyond());
        if(next!=first){point(-1,true);glide=false;}
        first=next;
        // As in the menu, retarget the live glide only within the same viewport.
        if(selected>=0)selection.aim((selected-first)*line()/scale(list),!glide);
        InvalidateRect(list,nullptr,FALSE);
    }
    void choose(int i,bool center=false){
        if(i<0||i>=count())return;
        if(!center&&i==selected&&i>=first&&i<first+visible())return;
        bool instant=center||!motion();
        bool glide=!instant&&selected>=first&&selected<first+visible();
        if(selected>=0)rows[shown[selected]].tint.move(0,instant);
        selected=i;
        rows[shown[i]].tint.move(1,instant);
        // The footer only depends on the filter. Selection changes belong to the list.
        if(SendMessageW(list,LB_GETCURSEL,0,0)!=shown[i])
            SendMessageW(list,LB_SETCURSEL,shown[i],0);
        scroll(center?i-visible()/2:std::clamp(first,i-visible()+1,i),glide);
        if(!instant)animate(list,pulse);
    }
    void filter(){
        wchar_t query[160]{};
        GetWindowTextW(search,query,160);
        auto contains=[&](const std::wstring& value){
            return !query[0]||FindNLSStringEx(LOCALE_NAME_INVARIANT,FIND_FROMSTART|NORM_IGNORECASE|
                NORM_IGNORENONSPACE,value.c_str(),-1,query,-1,nullptr,nullptr,nullptr,0)>=0;
        };
        int keep=selected>=0&&selected<count()?shown[selected]:current;
        int next=0;
        // The native model keeps its original language indices. Search only
        // changes the visible rows, never the identity submitted on OK.
        shown.clear();point(-1,true);first=0;selection={};
        for(int i=0;i<(int)rows.size();i++){
            auto& row=rows[i];
            row.tint.move(0,true);
            if(!contains(row.name)&&!contains(row.code))continue;
            if(i==keep)next=(int)shown.size();
            shown.push_back(i);
        }
        selected=-1;
        if(count())choose(next,true);
        else SendMessageW(list,LB_SETCURSEL,(WPARAM)-1,0);
        EnableWindow(GetDlgItem(dialog,IDOK),count()>0);
        InvalidateRect(dialog,nullptr,FALSE);InvalidateRect(list,nullptr,FALSE);
    }
    void layout(){
        float s=scale(dialog);auto r=ClientRect(dialog);int pad=px(20*s);
        int top=px(115*s),end=r.dy-px(84*s);
        int lines=std::max(1,px(float(end-top)/DpiScale(dialog,38)));
        rowHeight=std::max(1,(end-top)/lines);
        SendMessageW(list,LB_SETITEMHEIGHT,0,rowHeight);
        point(-1,true);
        MoveWindow(search,px(55*s),px(73*s),r.dx-px(90*s),px(20*s),TRUE);
        MoveWindow(list,pad,top+(end-top-lines*line())/2,r.dx-2*pad,lines*line(),TRUE);
        MoveWindow(GetDlgItem(dialog,IDOK),r.dx-px(212*s),r.dy-px(57*s),px(92*s),px(37*s),TRUE);
        MoveWindow(GetDlgItem(dialog,IDCANCEL),r.dx-px(112*s),r.dy-px(57*s),px(92*s),px(37*s),TRUE);
        if(count())scroll(std::clamp(first,selected-visible()+1,selected));
    }
    void decor(G& g,float W,float H,float s){
        box(g,20,65,W-40,36,10,tile(),GetFocus()==search?violet(185):rule());
        symbol(g,0xe721,38,83,14,low());
        stroke(g,20,H-72,W-20,H-72,rule(),.8f);
        wchar_t buf[80]{};
        swprintf_s(buf,L"%d %s",count(),ui("Languages","种语言","languages"));
        text(g,buf,23,H-57,W-245,37,12,low());
    }
    void paint(G& g,float W,float H,float s){
        auto r=MapRectToWindow(WindowRect(list),HWND_DESKTOP,dialog);
        auto d=ClientRect(dialog);
        auto old=g.Save();g.TranslateTransform(-r.x/s,-r.y/s);
        paintGlass(dialog,g,d.dx/s,d.dy/s);g.Restore(old);
        if(!count()){
            symbol(g,0xe721,W/2,H/2-26,22,low());
            text(g,ui("No matches were found","没有找到匹配的语言","No matching languages"),0,H/2,W,24,13,low(),false,true);
            return;
        }
        float step=line()/s;
        double now=nowMs();
        highlight.position.advance(now);
        selection.advance(now);
        float t=highlight.opacity.val();
        if(t>0)box(g,1,highlight.position.value+1,W-11,step-2,10,violet(px(24*t)));
        int n=std::min(visible(),count()-first);
        if(selected>=first&&selected<first+n){
            float y=std::clamp(selection.value,0.f,(n-1)*step);
            float stretch=std::min(1.f,fabsf(selection.speed)/800.f);
            box(g,1+stretch,y+1-.5f*stretch,W-11-2*stretch,step-2+stretch,10,active(),
                GetFocus()==list?violet(115):ink(0,0));
            symbol(g,0xe73e,W-29,y+step*.5f,15,violet());
        }
        for(int k=0;k<n;k++){
            auto& row=rows[shown[first+k]];
            float y=k*step,cy=y+step*.5f,amount=row.tint.val();
            auto badge=[&](bool on){
                box(g,11,cy-11,42,22,7,on?ink(colors().button):ink(colors().tile,192),on?ink(0,0):rule());
                text(g,row.code.c_str(),11,cy-11,42,22,row.code.size()>4?10.f:11.f,on?ink(0xffffff):low(),false,true);
            };
            // Reveal the glyph and its background together to preserve contrast.
            if(amount<=0||amount>=1)badge(amount>=1);
            else{
                badge(false);
                auto clip=g.Save();
                g.SetClip(gp::RectF(10,cy-12,44*amount,24),gp::CombineModeIntersect);
                badge(true);
                g.Restore(clip);
            }
            text(g,row.name.c_str(),65,y,W-115,step,13,ink(blend(colors().fg,colors().accent,px(255*amount))));
        }
        if(beyond())rail.draw(g,ScrollSpan(H,visible(),count(),first),W-5,0,1,true,true);
    }
    static LRESULT CALLBACK queryProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
        if(m==WM_CONTEXTMENU&&editMenu(h,l))return 0;
        auto a=(Languages*)data;
        if(m==WM_KEYDOWN&&(w==VK_DOWN||w==VK_UP||w==VK_NEXT||w==VK_PRIOR))
            return SendMessageW(a->list,m,w,l);
        if(m==WM_KEYDOWN&&w==VK_ESCAPE&&GetWindowTextLengthW(h)){SetWindowTextW(h,L"");return 0;}
        if((m==WM_PAINT||m==WM_PRINTCLIENT)&&!GetWindowTextLengthW(h)&&GetFocus()!=h)
            return render(h,m,w,[&](G& g,float W,float H,float){
                g.Clear(tile());text(g,ui("Find","搜索语言或代码","Search languages or codes"),1,0,W-2,H,12.5f,low(203));
            });
        if(m==WM_NCDESTROY)RemoveWindowSubclass(h,queryProc,id);
        return DefSubclassProc(h,m,w,l);
    }
    static LRESULT CALLBACK listProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
        auto a=(Languages*)data;
        switch(m){
            case WM_ERASEBKGND:return TRUE;
            case WM_NCCALCSIZE:case WM_NCPAINT:return 0;
            case WM_GETDLGCODE:return DLGC_WANTARROWS|DLGC_WANTCHARS;
            case WM_PAINT:case WM_PRINTCLIENT:
                return render(h,m,w,[&](G& g,float W,float H,float s){a->paint(g,W,H,s);});
            case LB_SETCURSEL:case WM_SETFOCUS:case WM_KILLFOCUS:{
                // LISTBOX can paint its unfiltered rows directly, outside WM_PAINT.
                // Keep its selection and focus notifications, then paint our buffer once.
                DefSubclassProc(h,WM_SETREDRAW,FALSE,0);
                LRESULT result=DefSubclassProc(h,m,w,l);
                DefSubclassProc(h,WM_SETREDRAW,TRUE,0);
                InvalidateRect(h,nullptr,FALSE);
                return result;
            }
            case WM_KEYDOWN:{
                int index=a->selected;
                if(w==VK_UP)--index;
                else if(w==VK_DOWN)++index;
                else if(w==VK_HOME)index=0;
                else if(w==VK_END)index=a->count()-1;
                else if(w==VK_NEXT)index+=a->visible();
                else if(w==VK_PRIOR)index-=a->visible();
                else if(w==VK_RETURN){PostMessageW(a->dialog,WM_COMMAND,IDOK,0);return 0;}
                else break;
                if(a->count())a->choose(std::clamp(index,0,a->count()-1));
                return 0;
            }
            case WM_CHAR:
                if(w>=32&&w!=127){SetFocus(a->search);SendMessageW(a->search,m,w,l);}
                return 0;
            case WM_MOUSEWHEEL:
                a->wheel+=GET_WHEEL_DELTA_WPARAM(w);
                a->scroll(a->first-3*(a->wheel/WHEEL_DELTA));a->wheel%=WHEEL_DELTA;
                return 0;
            case WM_LBUTTONUP:case WM_CAPTURECHANGED:case WM_CANCELMODE:
                if(a->grab>=0){
                    if(m==WM_LBUTTONUP)a->dragTo(GET_Y_LPARAM(l));
                    a->grab=-1;
                    a->overRail(m==WM_LBUTTONUP&&GET_X_LPARAM(l)>=ClientRect(h).dx-DpiScale(h,11)&&
                                GET_X_LPARAM(l)<ClientRect(h).dx&&GET_Y_LPARAM(l)>=0&&GET_Y_LPARAM(l)<ClientRect(h).dy);
                    if(GetCapture()==h)ReleaseCapture();
                }
                return 0;
            case WM_MOUSELEAVE:a->point(-1);a->overRail(false);return 0;
            case WM_TIMER:
                if(w==pulse){
                    double now=nowMs();
                    a->highlight.position.advance(now);
                    a->selection.advance(now);
                    if(!a->highlight.running()&&!a->selection.moving&&!a->rail.running()&&
                       (a->selected<0||!a->rows[a->shown[a->selected]].tint.running()))stop(h,pulse);
                    InvalidateRect(h,nullptr,FALSE);return 0;
                }
                break;
            case WM_MOUSEMOVE:case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:{
                int x=GET_X_LPARAM(l),y=GET_Y_LPARAM(l);
                if(m==WM_MOUSEMOVE&&a->grab>=0){
                    a->dragTo(y);return 0;
                }
                bool bar=x>=ClientRect(h).dx-DpiScale(h,11)&&a->beyond();
                a->overRail(bar);
                int k=bar?-1:y/a->line()+a->first;
                if(m==WM_MOUSEMOVE){
                    leave(h);SetCursor(LoadCursorW(nullptr,bar?IDC_ARROW:IDC_HAND));
                    a->point(k);return 0;
                }
                SetFocus(h);
                if(bar){
                    a->point(-1,true);
                    a->grab=a->span().grip((float)y);a->overRail(true);
                    SetCapture(h);a->dragTo(y);return 0;
                }
                if(k>=0&&k<a->count()){
                    a->choose(k);
                    if(m==WM_LBUTTONDBLCLK)PostMessageW(a->dialog,WM_COMMAND,IDOK,0);
                }
                return 0;
            }
            case WM_NCDESTROY:RemoveWindowSubclass(h,listProc,id);break;
        }
        return DefSubclassProc(h,m,w,l);
    }
    void init(HWND h,HFONT font){
        dialog=h;list=GetDlgItem(h,IDC_CHANGE_LANG_LANG_LIST);
        current=(int)SendMessageW(list,LB_GETCURSEL,0,0);
        for(int i=0;i<trans::GetLangsCount();i++){
            Row row;row.name=ToWStrTemp(trans::GetLangNameByIdx(i));
            row.code=ToWStrTemp(trans::GetLangCodeByIdx(i));
            if(row.code==L"cn")row.code=L"zh-CN";
            if(row.code==L"tw")row.code=L"zh-TW";
            rows.push_back(std::move(row));
        }
        SetWindowSubclass(list,listProc,63,(DWORD_PTR)this);
        SetWindowTheme(list,L"",L"");
        ShowScrollBar(list,SB_BOTH,FALSE);
        SetWindowLongW(list,GWL_STYLE,(GetWindowLongW(list,GWL_STYLE)&~(WS_BORDER|WS_VSCROLL|WS_HSCROLL))|LBS_NOINTEGRALHEIGHT);
        SetWindowLongW(list,GWL_EXSTYLE,GetWindowLongW(list,GWL_EXSTYLE)&~WS_EX_CLIENTEDGE);
        SetWindowPos(list,nullptr,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOZORDER|SWP_FRAMECHANGED);
        search=CreateWindowExW(0,L"Edit",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,0,0,1,1,h,
            (HMENU)(INT_PTR)languageSearch,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(search,WM_SETFONT,(WPARAM)font,FALSE);
        SendMessageW(search,EM_SETLIMITTEXT,150,0);
        SetWindowSubclass(search,queryProc,63,(DWORD_PTR)this);
        layout();filter();
    }
};
}
