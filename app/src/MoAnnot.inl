// Annotation-specific layout and visuals. Native controls retain their model,
// keyboard navigation, IME, accessibility and PDF editing callbacks.
namespace Mo {
static int annotationGlyph(int command) {
    switch (command) {
        case CmdCreateAnnotText: return 0xe90a; // note
        case CmdCreateAnnotLink: return 0xe71b;
        case CmdCreateAnnotFreeText: return 0xe8d2;
        case CmdCreateAnnotLine: return 0xe738;
        case CmdCreateAnnotSquare: return 0xe739;
        case CmdCreateAnnotCircle: return 0xea3a;
        case CmdCreateAnnotHighlight: return 0xe7e6;
        case CmdCreateAnnotUnderline: return 0xe8dc;
        case CmdCreateAnnotSquiggly: return 0xe7c1;
        case CmdCreateAnnotStrikeOut: return 0xede0;
        case CmdCreateAnnotRedact: return 0xe890;
        case CmdCreateAnnotFileAttachment: return 0xe723;
        case CmdCreateAnnotPopup: return 0xe8bd;
        default: return 0xe70f;
    }
}

static std::wstring annotationLabel(std::wstring s) {
    while (!s.empty() && (s.back()==L':' || s.back()==L'：' || s.back()==L' ')) s.pop_back();
    return s;
}

// Keep the original PDF names and indices untouched, including custom colors.
static const wchar_t* annotationOption(const wchar_t* raw) {
    static const struct {const char* name; const char* label;} names[] = {
        {"Transparent","透明"},{"Aqua","青色"},{"Black","黑色"},{"Blue","蓝色"},{"Fuchsia","品红"},
        {"Gray","灰色"},{"Green","绿色"},{"Lime","亮绿"},{"Maroon","栗色"},{"Navy","藏青"},
        {"Olive","橄榄绿"},{"Orange","橙色"},{"Purple","紫色"},{"Red","红色"},{"Silver","银灰"},
        {"Teal","蓝绿"},{"White","白色"},{"Yellow","黄色"},
        {"Left","左对齐"},{"Center","居中"},{"Right","右对齐"},
        {"None","无"},{"Square","方形"},{"Circle","圆形"},{"Diamond","菱形"},{"OpenArrow","空心箭头"},
        {"ClosedArrow","实心箭头"},{"Butt","垂直短线"},{"ROpenArrow","反向空心箭头"},
        {"RClosedArrow","反向实心箭头"},{"Slash","斜线"},
        {"Comment","评论"},{"Help","帮助"},{"Insert","插入"},{"Key","钥匙"},{"NewParagraph","新段落"},
        {"Note","便笺"},{"Paragraph","段落"},{"Graph","图表"},{"Paperclip","回形针"},{"PushPin","图钉"},
        {"Tag","标签"},{"Speaker","扬声器"},{"Mic","麦克风"},{"Approved","已批准"},{"AsIs","按原样"},
        {"Confidential","机密"},{"Departmental","部门文件"},{"Draft","草稿"},{"Experimental","试验稿"},
        {"Expired","已过期"},{"Final","定稿"},{"ForComment","征求意见"},{"ForPublicRelease","可公开"},
        {"NotApproved","未批准"},{"NotForPublicRelease","禁止公开"},{"Sold","已售出"},{"TopSecret","绝密"}
    };
    if (!cn() && !str::Eq(trans::GetCurrentLangCode(),"tw")) return raw;
    auto value=ToUtf8Temp(raw);
    for (const auto& name:names) if (str::Eq(value,name.name)) return ui(name.name,name.label,name.name);
    return raw;
}
static void colorSwatch(G& g,HWND combo,int index,float x,float y) {
    if (index<0) return;
    DWORD value=(DWORD)SendMessageW(combo,CB_GETITEMDATA,index,0);
    bool empty=(value>>24)==0;
    box(g,x-7,y-7,14,14,7,empty?tile():C(value),fg(55));
    if (empty) stroke(g,x-4.5f,y+4.5f,x+4.5f,y-4.5f,ink(0xd76565),1.4f);
}

// Keep one image of each editor state at native DPI. The live HWNDs already
// have the new values and hit targets. Each paints its part of the same frame
// so a new field can take the place of an old one without a blank paint.
struct AnnotationSlide {
    Surface previous,next,frame,glass;
    Rect area;
    struct Layout {
        Rect note;
        int meta=0;
        bool empty=false;
    } from,to,live;
    Layout measure(HWND h)const{
        auto field=GetDlgItem(h,annContents);
        auto r=MapRectToWindow(WindowRect(field),HWND_DESKTOP,h);
        r.Offset(-area.x,-area.y);
        int meta=area.dy;
        for(int id=annRect;id<=annDate;++id){
            auto c=GetDlgItem(h,id);
            if(GetWindowLongW(c,GWL_STYLE)&WS_VISIBLE)
                meta=std::min(meta,MapRectToWindow(WindowRect(c),HWND_DESKTOP,h).y-area.y);
        }
        return {r,meta,GetWindowTextLengthW(field)==0};
    }
    double start=0;
    int direction=1;
    static constexpr double duration=210;
    static constexpr UINT_PTR clock=0x4d59;
    static bool fits(Rect r){
        // Four 32-bit surfaces. Fall back to live controls above 96 MiB.
        return !r.IsEmpty()&&(INT64)r.dx*r.dy<=6*1024*1024;
    }
    bool fit(Surface& image){
        return (image.dc&&image.w==area.dx&&image.h==area.dy)||image.init(area.dx,area.dy);
    }
    bool compose(HWND h,Surface& dest,Surface& background){
        if(!background.dc||!fit(dest))return false;
        BitBlt(dest.dc,0,0,area.dx,area.dy,background.dc,area.x,area.y,SRCCOPY);
        for(int id=annRect;id<=annDelete;++id){
            auto control=GetDlgItem(h,id);
            if(!(GetWindowLongW(control,GWL_STYLE)&WS_VISIBLE))continue;
            auto r=MapRectToWindow(ClientRect(control),control,h);
            if(r.Intersect(area).IsEmpty())continue;
            int saved=SaveDC(dest.dc);
            SetViewportOrgEx(dest.dc,r.x-area.x,r.y-area.y,nullptr);
            IntersectClipRect(dest.dc,0,0,r.dx,r.dy);
            SendMessageW(control,WM_PRINTCLIENT,(WPARAM)dest.dc,PRF_CLIENT|PRF_ERASEBKGND);
            RestoreDC(dest.dc,saved);
        }
        return true;
    }
    bool hold(HWND h,Rect r,Surface& background,int step){
        if(!fits(r))return false;
        bool retarget=start&&area==r;
        start=0;
        direction=step;
        area=r;
        from=retarget?live:measure(h);
        if(retarget)return fit(previous)&&BitBlt(previous.dc,0,0,r.dx,r.dy,frame.dc,0,0,SRCCOPY)!=0;
        return compose(h,previous,background);
    }
    void invalidate(HWND h){
        auto rc=ToRECT(area);
        RedrawWindow(h,&rc,nullptr,RDW_INVALIDATE|RDW_NOERASE|RDW_ALLCHILDREN);
        RECT badge{DpiScale(h,19),DpiScale(h,13),DpiScale(h,57),DpiScale(h,51)};
        InvalidateRect(h,&badge,FALSE);
    }
    void finish(HWND h){
        if(!start)return;
        start=0;stop(h,clock);
        invalidate(h);
    }
    void sample(HWND h,double elapsed){
        int w=area.dx,height=area.dy;
        float s=scale(h);
        float progress=cubicEase(elapsed/duration,.23,.76,.22,1);
        live=to;
        live.note.dy=px(from.note.dy+(to.note.dy-from.note.dy)*progress);
        live.meta=px(from.meta+(to.meta-from.meta)*progress);
        BitBlt(frame.dc,0,0,w,height,glass.dc,0,0,SRCCOPY);
        // Only the paper changes height. Keep glyphs and controls at 1:1.
        const auto& note=live.note;
        {
            G g(frame.dc);prep(g,s);
            box(g,2/s,note.y/s-8,(w-4)/s,note.dy/s+16,11,tile(),rule());
        }
        auto put=[&](Surface& src,int x,int y,int width,int lines,int dest,float opacity){
            int alpha=px(255*opacity);
            if(alpha<=0||lines<=0||width<=0)return;
            if(alpha==255)BitBlt(frame.dc,x,dest,width,lines,src.dc,x,y,SRCCOPY);
            else AlphaBlend(frame.dc,x,dest,width,lines,src.dc,x,y,width,lines,{AC_SRC_OVER,0,(BYTE)alpha,0});
        };
        // Stagger the handoff. Never draw two sets of text on top of each other.
        auto phase=[&](double handoff,int travel,auto draw){
            bool outgoing=elapsed<handoff;
            float v=outgoing?ease(1-elapsed/handoff):
                    cubicEase((elapsed-handoff)/(duration-handoff),.18,.8,.22,1);
            int dy=(outgoing?-1:1)*direction*px(travel*s*(1-v));
            draw(outgoing?previous:next,outgoing?from:to,dy,v);
        };
        int head=note.y-px(8*s)-1,label=w-px(105*s);
        put(next,label,0,w-label,head,0,1);
        phase(36,5,[&](Surface& src,const Layout&,int dy,float v){
            int y=std::max(0,-dy);
            put(src,0,y,label,head-abs(dy),y+dy,v);
        });
        if(from.empty&&to.empty){
            put(next,note.x,note.y,note.dx,std::min(note.dy,to.note.dy),note.y,1);
        }else phase(52,3,[&](Surface& src,const Layout& layout,int dy,float v){
            auto r=layout.note;
            int cut=std::max(0,-dy);
            put(src,r.x,r.y+cut,r.dx,std::min(r.dy-cut,note.dy-cut-dy),note.y+cut+dy,v);
            live.empty=layout.empty;
        });
        phase(72,4,[&](Surface& src,const Layout& layout,int dy,float v){
            int y=layout.note.y+layout.note.dy+px(9*s);
            int dest=note.y+note.dy+px(9*s)+dy;
            put(src,0,y,w,std::min(layout.meta-y,live.meta-dest),dest,v);
        });
        // Keep the footer readable even while the date and bounds change.
        phase(86,0,[&](Surface& src,const Layout& layout,int,float v){
            int lines=std::min(height-live.meta,src.h-layout.meta);
            put(src,0,src.h-lines,w,lines,height-lines,.55f+.45f*v);
        });
        invalidate(h);
    }
    bool play(HWND h,Rect r,Surface& background){
        if(r.dx!=area.dx||!fits(r))return false;
        area=r;
        to=measure(h);
        if(!fit(frame)||!fit(glass)||!compose(h,next,background)||!animate(h,clock))return false;
        {
            auto cr=ClientRect(h);
            float s=scale(h);
            G g(glass.dc);prep(g,s);
            g.TranslateTransform(-r.x/s,-r.y/s);
            paintGlass(h,g,cr.dx/s,cr.dy/s);
        }
        start=nowMs();
        sample(h,0);
        return true;
    }
    void tick(HWND h){
        if(!start){stop(h,clock);return;}
        double elapsed=nowMs()-start;
        if(elapsed>=duration||!IsWindowVisible(h)||IsIconic(h))finish(h);
        else sample(h,elapsed);
    }
    void blit(HWND h,HWND control,HDC dc)const{
        auto view=control==h?ClientRect(h):MapRectToWindow(ClientRect(control),control,h);
        auto part=view.Intersect(area);
        if(!part.IsEmpty())BitBlt(dc,part.x-view.x,part.y-view.y,part.dx,part.dy,
                                  frame.dc,part.x-area.x,part.y-area.y,SRCCOPY);
    }
};

struct AnnotationForm {
    HWND h=nullptr,list=nullptr;
    int count=0,hot=-1;
    bool editing=false,dirty=false;
    HoverTrack hover;
    Surface listBuffer;
    AnnotationSlide slide;
    Spring selection;
    BookmarkBar selectionBar;
    int picked=-1,firstRow=-1;
    float rowHeight=0;
    void trackSelection(int index,int first,float row,float height,double now){
        if(index==picked&&first==firstRow&&rowHeight==row)return;
        float y=(index-first)*row;
        bool glide=index!=picked&&firstRow==first&&rowHeight==row&&picked>=first&&
                   (picked-first)*row<height&&index>=first&&y<height&&fabsf(y-selection.val())<=5*row;
        selection.move(y,!glide);
        selectionBar.move(y,glide&&selection.running(),now);
        picked=index;firstRow=first;rowHeight=row;
        if(selection.running()||selectionBar.running(now))animate(list,pulse);
    }
    struct Row {
        std::wstring name,page,summary;
        int glyph=0;
        unsigned rgb=0;
    };
    std::map<int,Row> rows;
    const Row& rowAt(int index) {
        auto hit=rows.find(index);
        if(hit!=rows.end())return hit->second;
        // Keep a small working set even when scrolling very long lists.
        if(rows.size()>=128)rows.clear();
        auto& row=rows[index];
        int len=(int)SendMessageW(list,LB_GETTEXTLEN,index,0);
        if(len<0||len>4096)return row;
        row.name.resize(len+1);
        int copied=(int)SendMessageW(list,LB_GETTEXT,index,(LPARAM)row.name.data());
        if(copied==LB_ERR)return row;
        row.name.resize(copied);
        auto sep=row.name.find(L'\t');
        if(sep!=row.name.npos){
            row.page=row.name.substr(sep+1);
            row.name.resize(sep);
            if(cn())row.page=L"第 "+row.page+L" 页";
            else row.page=std::wstring(ui("Page:","第","Page"))+L" "+row.page;
        }
        int type=(int)SendMessageW(list,LB_GETITEMDATA,index,0);
        row.glyph=annotationGlyph(CmdCreateAnnotFirst+type);
        row.rgb=annotationInk(h,index);
        const wchar_t* note=annotationPreview(h,index);
        auto& sample=row.summary;
        for(int i=0;i<130&&note&&note[i];i++){
            if(iswspace(note[i])){
                if(!sample.empty()&&sample.back()!=L' ')sample+=L' ';
            }else sample+=note[i];
        }
        if(!sample.empty()&&IS_HIGH_SURROGATE(sample.back()))sample.pop_back();
        return row;
    }
    float listBottom=0;
    HWND field(int id) const {return GetDlgItem(h,id);}
    bool visible(int id) const {
        auto c=field(id);
        return c&&(GetWindowLongW(c,GWL_STYLE)&WS_VISIBLE)!=0;
    }
    void show(int id,bool on) {
        if (visible(id)!=on) ShowWindow(field(id),on?SW_SHOWNOACTIVATE:SW_HIDE);
    }
    bool split=false;
    int total=0;
    float listWidth=0,editorX=0,editorWidth=0,searchWidth=0;
    static constexpr float listTop=121;
    void layout() {
        if(IsIconic(h))return;
        auto client=ClientRect(h);
        float s=scale(h),W=client.dx/s,H=client.dy/s;
        count=std::max(0,(int)SendMessageW(list,LB_GETCOUNT,0,0));
        total=annotationTotal(h);
        dirty=IsWindowEnabled(field(annSave))!=FALSE;
        editing=count && visible(annContents);
        split=total && W>=644;
        const float margin=20,gap=12,width=W-2*margin;
        listWidth=split?std::clamp(.40f*W,258.f,400.f):width;
        editorX=split?margin+listWidth+32:margin;
        editorWidth=W-margin-editorX;
        bool hasHistory=IsWindowEnabled(field(annUndo))||IsWindowEnabled(field(annRedo));
        show(annSearch,total>0);
        show(annFilter,total>0);
        show(annList,count>0);
        show(annDone,!total&&!dirty);
        show(annSave,total||dirty);
        show(annSaveAs,total||dirty);
        show(annUndo,total||hasHistory);
        show(annRedo,total||hasHistory);
        DeferWinPosHelper moves;
        auto place=[&](int id,float x,float y,float w,float ht,bool combo=false){
            auto control=field(id);
            auto r=MapRectToWindow(WindowRect(control),HWND_DESKTOP,h);
            // SetWindowPos controls the expanded list, not the closed field.
            // Keep the actual height here. A width change can reset the item
            // height, so apply CB_SETITEMHEIGHT after the deferred moves.
            int height=combo?r.dy:px(ht*s);
            bool sameSize=r.dx==px(w*s)&&r.dy==height;
            if(sameSize&&r.x==px(x*s)&&r.y==px(y*s))return;
            UINT flags=SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOREDRAW;
            moves.SetWindowPos(control,nullptr,px(x*s),px(y*s),px(w*s),height,flags|(sameSize?SWP_NOSIZE:0));
        };
        float footer=H-57,back=split?83.f:36.f;
        place(annUndo,margin,footer,back,38);
        place(annRedo,margin+back+6,footer,back,38);
        float left=split?editorX:margin+2*back+gap+6;
        float half=(W-margin-left-gap)/2;
        if(!total&&!dirty){
            float w=std::min(210.f,hasHistory?W-margin-left:width);
            place(annDone,hasHistory?W-margin-w:(W-w)/2,footer,w,38);
        }else{
            place(annSave,left,footer,half,38);
            place(annSaveAs,left+half+gap,footer,half,38);
        }
        if(!total){moves.End();return;}

        searchWidth=listWidth-113;
        place(annSearch,margin+31,82,searchWidth-40,21);
        place(annFilter,margin+searchWidth+9,75,104,0,true);
        bool tight=H<548;
        int properties[(annOpacity-annAlign)/2+1],n=0;
        if(editing)for(int id=annAlign;id<=annOpacity;id+=2)if(visible(id))properties[n++]=id;
        int columns=editorWidth>=530?3:2;
        float bottom=H-83;
        const float step=tight?51.f:61.f;
        if(editing){
            auto meta=[&](int a,int b,float fraction){
                bool first=visible(a),second=visible(b);
                if(!first&&!second)return;
                bottom-=18;
                float firstWidth=second?(editorWidth-gap)*fraction:editorWidth;
                if(first)place(a,editorX,bottom,firstWidth,18);
                if(second)place(b,first?editorX+firstWidth+gap:editorX,bottom,
                                first?editorWidth-gap-firstWidth:editorWidth,18);
            };
            meta(annRect,annPopup,.67f);
            meta(annAuthor,annDate,.39f);
            if(visible(annSaveFile)){
                bottom-=39;
                float w=(editorWidth-gap)/2;
                place(annSaveFile,editorX,bottom,w,33);
                place(annEmbedFile,editorX+w+gap,bottom,w,33);
            }
            float cell=(editorWidth+gap)/columns-gap;
            bottom-=((n+columns-1)/columns)*step+5;
            for(int i=0;i<n;i++){
                int id=properties[i];
                float x=editorX+(i%columns)*(cell+gap),y=bottom+step*(i/columns);
                float w=n==1?editorWidth:cell;
                place(id-1,x+1,y,w-2,19);
                place(id,x,y+20,w,step-24,annotationCombo(id));
            }
        }
        float available=(!split&&editing)?std::clamp(bottom-listTop-111.f,32.f,147.f):H-listTop-94;
        float target=split||!editing?54.f:(tight?32.f:36.f);
        int rows=std::max(1,(int)(available/target));
        if(!split&&editing)rows=std::min(rows,std::max(count,1));
        int itemHeight=px(target*s);
        if(SendMessageW(list,LB_GETITEMHEIGHT,0,0)!=itemHeight)SendMessageW(list,LB_SETITEMHEIGHT,0,itemHeight);
        float listHeight=rows*itemHeight/s;
        place(annList,margin+5,listTop+5,listWidth-10,listHeight);
        listBottom=split||!editing?H-84:listTop+10+listHeight;
        if(editing){
            float head=split?76:listBottom+6;
            place(annContentsLabel,editorX,head,editorWidth-105,30);
            place(annDelete,W-margin-100,head,100,30);
            float top=head+(split?45:34);
            place(annContents,editorX+10,top+8,editorWidth-20,std::max(20.f,bottom-top-26));
        }
        moves.End();
        auto sizeChoice=[&](int id,float height){
            auto combo=field(id);
            int pixels=px(s*height);
            if(SendMessageW(combo,CB_GETITEMHEIGHT,(WPARAM)-1,0)!=pixels)
                SendMessageW(combo,CB_SETITEMHEIGHT,(WPARAM)-1,pixels);
        };
        sizeChoice(annFilter,29);
        for(int i=0;i<n;i++)if(annotationCombo(properties[i]))sizeChoice(properties[i],tight?23.f:27.f);
        int sel=(int)SendMessageW(list,LB_GETCURSEL,0,0),top=(int)SendMessageW(list,LB_GETTOPINDEX,0,0);
        if(sel>=0&&(sel<top||sel>=top+rows))SendMessageW(list,LB_SETTOPINDEX,sel<top?sel:sel-rows+1,0);
    }
    RECT selectionRect() const {
        // The editor is to the right in wide windows and below the list
        // in narrow ones. The search field and type selector never move.
        float s=scale(h);
        RECT area=ClientRECT(h);
        area.left=split?px((editorX-1)*s):0;
        area.top=px((split?72.f:listTop-2)*s);
        area.bottom-=px(72*s);
        return area;
    }
    Rect editorRect()const{
        float s=scale(h);
        int x=px(editorX*s)-2,y=px((split?72.f:listBottom+3)*s);
        return {x,y,px(editorWidth*s)+4,ClientRect(h).dy-px(74*s)-y};
    }
    void badge(G& g,float lift)const{
        box(g,20,14,36,36,11,active(),violet(36));
        if(lift>0)box(g,20,14,36,36,11,violet(px(23*lift)));
        symbol(g,0xe70f,38+1.5f*lift,32-1.5f*lift,18,violet());
    }
    static LRESULT CALLBACK editorProc(HWND c,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
        auto form=(AnnotationForm*)data;
        if(m==WM_NCDESTROY)RemoveWindowSubclass(c,editorProc,id);
        auto& slide=form->slide;
        if(slide.start){
            if(m==WM_PAINT||m==WM_PRINTCLIENT){
                PAINTSTRUCT ps{};
                auto dc=m==WM_PAINT?BeginPaint(c,&ps):(HDC)w;
                if(dc)slide.blit(form->h,c,dc);
                if(m==WM_PAINT)EndPaint(c,&ps);
                return 0;
            }
            if(m==WM_LBUTTONDOWN||m==WM_RBUTTONDOWN||m==WM_SETFOCUS||m==WM_MOUSEWHEEL||
               m==WM_NCLBUTTONDOWN||m==WM_KEYDOWN)slide.finish(form->h);
        }
        return DefSubclassProc(c,m,w,l);
    }
    void empty(G& g,float W,float H) const {
        const float x=W/2,y=(H-8)/2-42;
        auto state=g.Save();
        g.TranslateTransform(x,y);
        g.RotateTransform(-12);
        box(g,-34,-31,53,63,8,violet(28),violet(52));
        g.Restore(state);
        box(g,x-23,y-36,53,64,8,tile(),violet(110));
        box(g,x-15,y-23,22,3,1.5f,violet(185));
        box(g,x-15,y-13,36,9,3,ink(colors().sun,85));
        stroke(g,x-12,y-8,x+17,y-8,violet(170),1.5f);
        for (int i=0;i<2;i++) stroke(g,x-13,y+2+i*8,x+14-i*9,y+2+i*8,low(111),1.6f);
        box(g,x+10,y+6,32,32,16,ink(colors().button));
        symbol(g,0xe70f,x+26,y+22,16,ink(0xffffff));
        text(g,dirty?ui("All annotations deleted","已删除所有标注","All annotations deleted"):
                     ui("No annotations","还没有标注","No annotations yet"),18,y+49,W-36,25,16,fg(),true,true);
        text(g,dirty?ui("Save PDF","保存后，删除操作才会写入 PDF","Save the PDF to apply the changes."):
                     ui("Select text and right-click to annotate","选中文字后，右键选择「创建标注」","Select text and right-click to annotate."),
             12,y+77,W-24,22,12.5f,low(),false,true);
        if (!dirty && H>=342) {
            for (int i=0;i<2;i++) {
                float left=x+(i?9:-101);
                box(g,left,y+111,24,22,6,active(),violet(45));
                text(g,i?L"U":L"A",left,y+111,24,22,12,violet(),true,true,true);
                text(g,i?ui("Underline","下划线","Underline"):ui("Highlight","高亮","Highlight"),
                     left+31,y+111,78,22,12,low());
            }
        }
    }
    void decor(G& g,float W,float H,float s) {
        wchar_t title[1024]{};
        GetWindowTextW(h,title,dimof(title));
        auto file=wcsstr(title,L": ");
        badge(g,0);
        auto heading=std::wstring(ui("Annotations","标注","Annotations"));
        if(total){
            heading+=L"   ";
            if(count!=total)heading+=std::to_wstring(count)+L" / ";
            heading+=std::to_wstring(total);
        }
        float space=W-124;
        if(split){
            space-=114;
            box(g,W-158,21,96,23,11.5f,dirty?violet(27):fg(12));
            text(g,dirty?ui("Unsaved changes","尚未保存","Unsaved"):ui("Saved","已保存","Saved"),
                 W-158,21,96,23,11.5f,dirty?violet():low(),false,true);
        }
        text(g,heading.c_str(),67,10,space,24,17,fg(),true);
        text(g,file?file+2:title,67,33,space,19,12,low());
        stroke(g,20,63,W-20,63,rule());
        if(!total){empty(g,W,H);return;}
        stroke(g,20,H-72,W-20,H-72,rule());
        box(g,20,75,searchWidth,35,10,tile(),GetFocus()==field(annSearch)?violet(150):rule());
        symbol(g,0xe721,36,92,14,low());
        box(g,20,listTop,listWidth,listBottom-listTop,12,tile(),GetFocus()==list?violet(140):rule());
        if(split)stroke(g,editorX-16,76,editorX-16,H-85,rule());
        if(!count){
            float mid=(listTop+listBottom)/2;
            symbol(g,0xe721,20+listWidth/2,mid-30,22,low());
            text(g,ui("No matches","没有匹配的标注","No matching annotations"),26,mid-7,listWidth-12,24,14,fg(),true,true);
            text(g,ui("Clear","按 Esc 清除筛选","Press Esc to clear filters"),26,mid+18,listWidth-12,22,12,low(),false,true);
        }
        if(!editing){
            if(split){
                float x=editorX+editorWidth/2,y=H/2-25;
                box(g,x-23,y-36,46,46,15,active());
                symbol(g,0xe70f,x,y-13,21,violet());
                text(g,ui("Select an annotation to edit","选择一条标注","Select an annotation"),
                     editorX,y+24,editorWidth,25,15,fg(),true,true);
                text(g,ui("Contents:","在这里编辑内容和样式","Edit the note and appearance here"),
                     editorX,y+52,editorWidth,21,12.5f,low(),false,true);
            }
            return;
        }
        auto note=field(annContents);
        auto r=MapRectToWindow(WindowRect(note),HWND_DESKTOP,h);
        box(g,editorX,r.y/s-8,editorWidth,r.dy/s+16,11,tile(),GetFocus()==note?violet(177):rule());
    }
    void drawList(G& g,float W,float H,float s) {
        g.Clear(tile());
        int start=(int)SendMessageW(list,LB_GETTOPINDEX,0,0);
        int selected=(int)SendMessageW(list,LB_GETCURSEL,0,0);
        float row=SendMessageW(list,LB_GETITEMHEIGHT,0,0)/s;
        if (row<=0 || start<0) return;
        double now=nowMs();
        trackSelection(selected,start,row,H,now);
        hover.position.advance(now);
        if (hover.opacity.val()>0)
            box(g,0,hover.position.value+1,W,row-2,8,violet(px(23*hover.opacity.val())));
        float position=selection.val();
        if(selected>=start&&position<H){
            auto span=selectionBar.at(now);
            float length=std::min(16.f,row*.40f);
            box(g,0,position+1,W,row-2,8,active());
            box(g,2,span.top+(row-length)/2,3,length+span.bottom-span.top,1.5f,violet());
        }
        for (int i=start;i<count && (i-start)*row<H-.5f;++i) {
            float y=row*(i-start),mid=y+row/2;
            const auto& [name,page,summary,glyph,rgb]=rowAt(i);
            if(!glyph)continue;
            float amount=selected<start?0.f:std::max(0.f,1-fabsf(position-y)/row);
            int mix=px(255*amount);
            float shift=px(2*amount*s)/s;
            C accent=ink(blend(colors().fg,colors().accent,mix));
            C tint=rgb?ink(rgb&0xffffff):violet();
            if(row>=50)box(g,7+shift,mid-15,30,30,10,ink(blend(colors().active,colors().tile,mix)));
            symbol(g,glyph,22+shift,mid,15,accent);
            if(rgb)box(g,27+shift,mid+5,9,9,4.5f,tint,fg(44));
            if (row>=50 && !summary.empty()) {
                text(g,name.c_str(),40+shift,y+5,W-145,22,13,accent,true);
                text(g,summary.c_str(),40+shift,y+26,W-145,20,12,low());
            } else if (row<50 && !summary.empty() && cn() && W>=305) {
                float length=std::min(66.f,13.f*(float)wcslen(name.c_str())+4);
                text(g,name.c_str(),40+shift,y,length,row,13,accent,true);
                text(g,summary.c_str(),47+length+shift,y,W-148-length,row,12,low());
            } else text(g,name.c_str(),40+shift,y,W-145,row,13,accent,true);
            box(g,W-90,mid-10,80,20,7,fg(11));
            if(mix)box(g,W-90,mid-10,80,20,7,ink(colors().tile,mix));
            text(g,page.c_str(),W-90,mid-10,80,20,11.5f,ink(blend(colors().low,colors().accent,mix)),false,true);
        }
    }
    static LRESULT CALLBACK listProc(HWND list,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data) {
        auto self=(AnnotationForm*)data;
        if(m==LB_RESETCONTENT||m==LB_DELETESTRING||m==LB_INSERTSTRING){
            self->rows.clear();self->picked=-1;self->firstRow=-1;
        }
        if(m==LB_SETITEMDATA)self->rows.erase((int)w);
        if (m==WM_NCDESTROY) RemoveWindowSubclass(list,listProc,id);
        if (m==WM_ERASEBKGND) return TRUE;
        if (m==WM_PAINT || m==WM_PRINTCLIENT)
            return render(list,m,w,[&](G& g,float W,float H,float s){self->drawList(g,W,H,s);},&self->listBuffer);
        if (m==WM_TIMER && w==pulse) {
            double now=nowMs();
            self->hover.position.advance(now);
            if (!self->hover.running()&&!self->selection.running()&&!self->selectionBar.running(now)) stop(list,pulse);
            InvalidateRect(list,nullptr,FALSE);
            return 0;
        }
        if (m==WM_MOUSEMOVE || m==WM_MOUSELEAVE || m==WM_LBUTTONDOWN || m==WM_LBUTTONDBLCLK) {
            int i=-1;
            RECT r{};
            if (m!=WM_MOUSELEAVE) {
                leave(list);
                auto item=SendMessageW(list,LB_ITEMFROMPOINT,0,l);
                if (!HIWORD(item) && SendMessageW(list,LB_GETITEMRECT,LOWORD(item),(LPARAM)&r)!=LB_ERR &&
                    PtInRect(&r,{GET_X_LPARAM(l),GET_Y_LPARAM(l)})) i=LOWORD(item);
            }
            if (i!=self->hot) {
                self->hot=i;
                if (i<0) self->hover.hide(); else self->hover.show(r.top/scale(list));
                if (self->hover.running()) animate(list,pulse);
                InvalidateRect(list,nullptr,FALSE);
            }
            if (m==WM_LBUTTONDOWN || m==WM_LBUTTONDBLCLK) {
                if(GetFocus()!=list)SetFocus(list);
                if (i>=0 && i!=SendMessageW(list,LB_GETCURSEL,0,0)) {
                    SendMessageW(list,LB_SETCURSEL,i,0);
                    SendMessageW(self->h,WM_COMMAND,MAKEWPARAM(annList,LBN_SELCHANGE),(LPARAM)list);
                }
                if(i>=0&&m==WM_LBUTTONDBLCLK&&self->visible(annContents))SetFocus(self->field(annContents));
                return 0;
            }
        }
        if (m==WM_MOUSEWHEEL || m==WM_VSCROLL || m==LB_SETTOPINDEX || m==LB_RESETCONTENT || m==WM_SIZE) {
            self->hot=-1;
            self->hover.hide(true);
        }
        // LISTBOX draws the system highlight directly into its DC on selection
        // changes. Keep selection/scroll semantics but only paint our buffered row.
        bool quiet=(m==LB_SETCURSEL||m==WM_SETFOCUS||m==WM_KILLFOCUS||m==WM_KEYDOWN)&&IsWindowVisible(list);
        if(quiet)DefSubclassProc(list,WM_SETREDRAW,FALSE,0);
        auto result=DefSubclassProc(list,m,w,l);
        if(quiet&&IsWindow(list))DefSubclassProc(list,WM_SETREDRAW,TRUE,0);
        if (m==WM_KEYDOWN || m==WM_SETFOCUS || m==WM_KILLFOCUS || m==LB_SETCURSEL ||
            m==WM_VSCROLL || m==WM_MOUSEWHEEL || m==LB_SETTOPINDEX) {
            if (IsWindow(list)) InvalidateRect(list,nullptr,FALSE);
        }
        return result;
    }
    explicit AnnotationForm(HWND parent):h(parent),list(GetDlgItem(parent,annList)) {
        SetWindowSubclass(list,listProc,annList,(DWORD_PTR)this);
    }
};
}
