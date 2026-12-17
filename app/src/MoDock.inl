// Adaptive reading dock. Original edit HWNDs retain the search and navigation machinery.
namespace Mo {
constexpr UINT_PTR pulse=0x5072;
constexpr int pageCell=-1,totalCell=-2,findCell=-3;
enum PenCell {undoCell=-20,markerCell=-19,markerOptions=-18,penCell=-17,penOptions=-16,
               eraserCell=-15,writeCell=-14,redoCell=-13,shapeCell=-12,libraryCell=-11,handCell=-10,toolsCell=-9};
static bool penCellId(int id){return id>=undoCell&&id<=toolsCell;}
static bool canMark(MainWindow* win){
    auto dm=win->AsFixed();
    return dm&&win->CurrentTab()&&!win->presentation&&!win->isFullScreen&&CanAccessDisk()&&
           EngineSupportsAnnotations(dm->GetEngine());
}
static void choosePen(MainWindow*,int,POINT);
static void drawTool(G&,WindowTab::PaperTools&,int,float,float,float,C,float);
constexpr int penMenu=6;
static bool drawPenOption(G&,int,float,float,bool,C);
struct Cell{int cmd,icon;float x,w;const wchar_t* tip;int band;};
struct DockBand {
    HoverTrack left;
    Glide width;
    bool dirty=false;
    void show(const Cell& c){
        bool snap=left.opacity.val()<.02f;
        left.show(c.x,snap);
        width.aim(c.w,snap||!left.position.moving);
    }
    bool tick(double now){
        left.position.advance(now);width.advance(now);
        return left.running()||width.moving;
    }
};
struct Hint {
    std::wstring title;
};
static LRESULT CALLBACK hintProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE)SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto a=(Hint*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(a){
        if(m==WM_NCHITTEST)return HTTRANSPARENT;
        if(m==WM_ERASEBKGND)return TRUE;
        if(m==WM_PAINT||m==WM_PRINTCLIENT)return render(h,m,w,[&](G& g,float W,float H,float s){
            paintGlass(h,g,W,H);
            text(g,a->title.c_str(),4,0,W-8,H,12,fg(),false,true);
        });
        if(m==WM_NCDESTROY){SetWindowLongPtrW(h,GWLP_USERDATA,0);delete a;}
    }
    return DefWindowProcW(h,m,w,l);
}
// Keep the native editor, caret, IME and selection when the user is typing.
// The resting single-line fields share the same rasterizer as surrounding labels.
enum FieldKind {findField,pageField};
static bool editMenu(HWND field,LPARAM point);
static LRESULT CALLBACK cueProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR field){
    if(m==WM_NCDESTROY)RemoveWindowSubclass(h,cueProc,id);
    if(m==WM_CONTEXTMENU&&editMenu(h,l))return 0;
    if((m==WM_PAINT||m==WM_PRINTCLIENT)&&GetFocus()!=h&&
       !(GetWindowLongW(h,GWL_STYLE)&(ES_MULTILINE|ES_PASSWORD))&&!SendMessageW(h,EM_GETPASSWORDCHAR,0,0)){
        return render(h,m,w,[&](G& g,float W,float H,float s){
            wchar_t label[1024]{};GetWindowTextW(h,label,1024);
            g.Clear(tile());
            if(field==findField&&!*label)
                text(g,ui("Find",W>126?"搜索文档   Ctrl + F":"搜索文档","Find   Ctrl + F"),1,0,W-1,H,12,low(201));
            else if(*label){
                float inset=1.f;
                text(g,label,inset,0,W-inset*2,H,13.f,IsWindowEnabled(h)?fg():low(),false,field==pageField);
            }
        });
    }
    auto result=DefSubclassProc(h,m,w,l);
    if(m==WM_KILLFOCUS||m==WM_SETFOCUS||m==WM_SETTEXT||m==WM_ENABLE)InvalidateRect(h,nullptr,FALSE);
    return result;
}
static bool warmSwatch(float ratio);
struct Dock {
    MainWindow* win=nullptr;
    Surface scratch;
    static constexpr int capacity=36;
    Cell cells[capacity]{};int n=0,hot=0,down=0;
    Spring progress;
    HoverItems<capacity> hover,pressed;
    DockBand bands[capacity]{};
    int index(int cmd){
        auto c=get(cmd);
        return c?(int)(c-cells):-1;
    }
    // A moving highlight can cross every cell of its own button group.
    // Invalidate that group (including spring overshoot), not the whole dock.
    void invalidateBand(int i){
        if(i<0)return;
        int first=cells[i].band,last=i;
        while(last+1<n&&cells[last+1].band==first)++last;
        bands[first].dirty=true;
        HWND h=win->hwndToolbar;
        float s=scale(h);
        RECT r{px((cells[first].x-12)*s),0,px((cells[last].x+cells[last].w+12)*s),ClientRect(h).dy};
        InvalidateRect(h,&r,FALSE);
    }
    void updateCells(int old,int next){
        invalidateBand(old);
        if(next>=0&&(old<0||cells[old].band!=cells[next].band))invalidateBand(next);
        Mo::animate(win->hwndToolbar,pulse);
    }
    void setHot(int cmd){
        int old=index(hot),next=index(cmd);
        hover.change(old,next);
        if(old>=0)bands[cells[old].band].left.hide();
        if(next>=0&&cmd!=pageCell&&cmd!=findCell&&cmd!=CmdOpenFile)bands[cells[next].band].show(cells[next]);
        hot=cmd;
        updateCells(old,next);
    }
    void pressCell(int cmd){
        if(cmd==down)return;
        int old=index(down),next=index(cmd);
        pressed.change(old,next);down=cmd;
        updateCells(old,next);
    }
    bool progressMoving=false;
    bool tick(HWND h){
        bool active=false;
        double now=nowMs();
        for(int i=0;i<n;i++)if(bands[i].dirty){
            auto& band=bands[i];
            invalidateBand(i);
            band.dirty=band.tick(now);
            for(int j=i;j<n&&cells[j].band==i;j++)
                band.dirty|=hover.items[j].running()||pressed.items[j].running();
            active|=band.dirty;
        }
        if(progressMoving){
            RECT strip{};GetClientRect(h,&strip);
            strip.top=std::max(0L,strip.bottom-DpiScale(h,3));
            InvalidateRect(h,&strip,FALSE);
            progressMoving=progress.running();
        }
        return active||progressMoving;
    }
    float start[8]{},end[8]{};int groups=0;
    HWND tip=nullptr;HFONT font=nullptr;float prevW=0;
    int fontDpi=0,editHeight=0;
    void updateFont(HWND h,int dpi){
        if(font&&fontDpi==dpi)return;
        int size=MulDiv(13,dpi,96);
        HFONT next=CreateFontW(-size,0,0,0,FW_MEDIUM,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,uiFace);
        if(!next){if(!font)editHeight=size+3;return;}
        HDC dc=GetDC(h);
        auto old=SelectObject(dc,next);
        TEXTMETRICW tm{};
        editHeight=GetTextMetricsW(dc,&tm)?tm.tmHeight+1:size+3;
        SelectObject(dc,old);ReleaseDC(h,dc);
        for(HWND edit:{win->hwndPageEdit,win->hwndFindEdit})
            SendMessageW(edit,WM_SETFONT,(WPARAM)next,TRUE);
        if(font)DeleteObject(font);
        font=next;fontDpi=dpi;
    }
    void cancelTip(){
        KillTimer(win->hwndToolbar,pulse+2);KillTimer(win->hwndToolbar,pulse+1);if(tip&&IsWindow(tip))DestroyWindow(tip);tip=nullptr;
    }
    void showTip(){
        auto c=get(hot);if(!c||!c->tip[0]||down||transitioning())return;
        HWND h=win->hwndToolbar;POINT mouse{};GetCursorPos(&mouse);
        if(WindowFromPoint(mouse)!=h)return;
        float s=scale(h);auto r=WindowRect(h),frame=WindowRect(win->hwndFrame);
        auto a=new Hint;a->title=c->tip;
        int width=px(24*s)+HwndMeasureText(h,ToUtf8Temp(c->tip),font).dx,height=px(32*s);
        int x=std::max(frame.x+12,std::min(r.x+px((c->x+c->w*.5f)*s)-width/2,frame.x+frame.dx-width-12)),y=r.y+r.dy+4;
        tip=surfaceWnd(win->hwndFrame,L"MoPDF.Hint",hintProc,a,x,y,width,height,WS_EX_LAYERED|WS_EX_TRANSPARENT);
        if(tip){
            mountGlass(tip,win->hwndFrame,9);ShowWindow(tip,SW_SHOWNOACTIVATE);
            SetTimer(h,pulse+2,3500,nullptr);
        }
    }
    Cell* get(int cmd){for(int i=0;i<n;i++)if(cells[i].cmd==cmd)return cells+i;return nullptr;}
    bool enabled(int cmd){
        if(cmd==undoCell)return canMark(win)&&CanUndoAnnotation(win->AsFixed()->GetEngine());
        if(cmd==redoCell)return canMark(win)&&CanRedoAnnotation(win->AsFixed()->GetEngine());
        if(cmd==CmdSaveAnnotations)return GetWindowTextLengthW(win->hwndTbWarningMsg)>0;
        if(cmd<=0||cmd==CmdFindFirst||cmd==CmdZoomCustom||cmd==CmdCommandPalette||cmd==CmdSelectNextTheme)return true;
        LRESULT state=SendMessageW(win->hwndToolbar,TB_GETSTATE,cmd,0);
        return state==-1||((state&TBSTATE_ENABLED)&&!(state&TBSTATE_HIDDEN));
    }
    int hit(float x,float y,float h){
        if(fabsf(y-h*.5f)>19)return 0;
        for(int i=0;i<n;i++){auto& c=cells[i];if(x>=c.x&&x<c.x+c.w&&enabled(c.cmd))return c.cmd;}
        return 0;
    }
    void layout(){
        HWND hwnd=win->hwndToolbar;
        if(!hwnd||!win->hwndPageEdit||!win->hwndFindEdit)return;
        int dpi=DpiGet(hwnd);
        float s=dpi/96.f;Rect r=ClientRect(hwnd);float W=r.dx/s;
        if(W<20)return;
        bool changed=fontDpi!=dpi;
        updateFont(hwnd,dpi);
        int prevCount=n;n=groups=0;
        bool dirty=GetWindowTextLengthW(win->hwndTbWarningMsg)>0,tools=canMark(win);
        bool wide=W>925,slim=tools&&W<850;
        float x=W>680?(slim?10.f:14.f):6.f;
        float gap=W>760&&!slim?10.f:5.f;
        auto add=[&](int id,int ico,const wchar_t* title,float w=34.f){
            // A single moving highlight for adjacent actions. Never travel
            // through the page editor, search field or another button group.
            int band=n;
            if(n&&cells[n-1].x+cells[n-1].w==x&&((cells[n-1].cmd>0&&id>0)||
               (penCellId(cells[n-1].cmd)&&penCellId(id))))band=cells[n-1].band;
            changed|=cells[n].cmd!=id||cells[n].x!=x||cells[n].w!=w;
            cells[n++]={id,ico,x,w,title,band};x+=w;
        };
        auto begin=[&](){start[groups]=x;x+=3;};
        auto finish=[&](){x+=3;end[groups++]=x;x+=gap;};
        if(W>530){
            add(CmdOpenFile,0xe8b7,ui("Open","打开文件   Ctrl + O","Open   Ctrl + O"),wide?78.f:38.f);x+=slim?6.f:8.f;
        }
        if(W>316){
            add(CmdToggleBookmarks,0xe8fd,ui("Bookmarks","文档目录   F12","Outline   F12"));
            if(W>1070)add(CmdPrint,0xe749,ui("Print","打印   Ctrl + P","Print   Ctrl + P"));
            x+=slim?6.f:8.f;
        }
        int count=win->ctrl?win->ctrl->PageCount():0;
        if(W>208){
            begin();add(CmdGoToPrevPage,0xe76b,ui("Previous Page","上一页","Previous page"),slim?25.f:30.f);
            int digits=1;
            for(int value=count;value>=10;value/=10)++digits;
            add(pageCell,0,L"",std::max(slim?33.f:38.f,10.f+9.f*digits));
            add(totalCell,0,ui("Go to page","跳转到页   Ctrl + G","Go to page   Ctrl + G"),
                std::max(slim?34.f:37.f,15.f+9.f*digits));
            add(CmdGoToNextPage,0xe76c,ui("Next Page","下一页","Next page"),slim?25.f:30.f);finish();
        }
        if(W>(count>999?436:415)){
            begin();add(CmdZoomOut,0xe738,ui("Zoom Out","缩小   Ctrl + −","Zoom out   Ctrl + −"));
            add(CmdZoomCustom,0,ui("Zoom","缩放与适配","Zoom & fit"),slim?60.f:73.f);
            add(CmdZoomIn,0xe710,ui("Zoom In","放大   Ctrl + +","Zoom in   Ctrl + +"));finish();
        }else add(CmdZoomCustom,0,ui("Zoom","缩放","Zoom"),69);
        if(W>(tools?866:677)&&!win->AsChm()){
            begin();
            add(CmdZoomFitWidthAndContinuous,0xe9a6,ui("Fit Width","适合宽度，连续阅读","Fit width"));
            add(CmdZoomFitPageAndSinglePage,0xe9a7,ui("Fit Page","整页阅读","Fit page"));
            if(W>(tools?944:785)){
                if(W>1010)add(CmdRotateLeft,0xe7ad,ui("Rotate Left","向左旋转","Rotate left"));
                add(CmdRotateRight,0xe7ad,ui("Rotate Right","向右旋转","Rotate right"));
            }
            finish();
        }
        if((dirty||tools)&&W>535){add(CmdSaveAnnotations,0xe74e,ui("Save...","保存标注   Ctrl + Shift + S","Save annotations   Ctrl + Shift + S"),W<850?30.f:34.f);x+=6;}
        float right=W-12-36-(W>500?36:0);
        bool gear=right-x>=43;
        if(gear)right-=36;
        bool search=NeedsFindUI(win);
        if(tools&&right-x>51){
            // Budget full-size targets first. Both pen chevrons together take
            // one slot. Overflow keeps the same commands, shortcuts and state.
            float room=right-x-(search?47:0)-6-gap;
            int slots=std::clamp((int)(room/31.f),0,11);
            auto handTip=ui("Hand tool","手形工具 · 拖动页面，双击笔迹或图形进行调整","Hand tool · Pan or double-click a drawing to edit");
            if(slots>=2){
                float width=std::min(35.f,room/slots);
                begin();
                if(slots>=6)add(undoCell,0xe7a7,ui("Undo","撤销标注   Ctrl + Z","Undo annotation   Ctrl + Z"),width);
                if(slots>=10)add(redoCell,0xe7a6,ui("Redo","重做标注   Ctrl + Shift + Z","Redo annotation   Ctrl + Shift + Z"),width);
                add(handCell,0,handTip,width);
                if(slots>=4)add(markerCell,0xe7e6,ui("&Highlight","荧光笔","Highlighter"),width);
                if(slots>=5)add(markerOptions,0xe70d,ui("Highlight color","荧光笔颜色与粗细","Highlighter options"),width*.5f);
                if(slots>=3)add(penCell,0xe70f,ui("Draw","绘制","Draw"),slots==11?2*width:width);
                if(slots>=5)add(penOptions,0xe70d,ui("Pen color","画笔颜色与粗细","Pen options"),width*.5f);
                if(slots>=7)add(eraserCell,0xe75c,ui("Eraser","橡皮擦 · 笔迹、高亮、图形和便笺","Erase ink, highlights, shapes and notes"),width);
                if(slots>=8)add(writeCell,0xe8d2,ui("&Free Text","添加文字","Add text"),width);
                if(slots>=10)add(shapeCell,0xe7a8,ui("Shapes","图形与便笺","Shapes and notes"),width);
                if(slots>=9)add(libraryCell,0xe8fd,ui("Annotations","管理标注","Manage annotations"),width);
                if(slots<10)add(toolsCell,0xe712,ui("Annotations","更多标注工具","More tools"),width);
                finish();
            }else{
                add(toolsCell,0xe70f,ui("Annotations","标注工具","Annotation tools"),40);
                x+=6;
            }
        }
        float space=right-x-12;
        if(search&&space>104){
            float size=std::min(294.f,space);x=right-size-8;begin();
            bool aa=size>218,arrows=size>175;
            add(findCell,0xe721,ui("Find","查找   Ctrl + F","Find   Ctrl + F"),size-6-(aa?34:0)-(arrows?54:0));
            if(aa)add(CmdFindToggleMatchCase,0,ui("&Match case","区分大小写","Match case"));
            if(arrows){add(CmdFindPrev,0xe70e,ui("Find Previous","上一项","Previous match"),27);add(CmdFindNext,0xe70d,ui("Find Next","下一项","Next match"),27);}
            finish();
        }else if(search&&space>31){x=right-40;add(CmdFindFirst,0xe721,L"Ctrl + F");}
        x=std::max(x-3,right);
        if(gear)add(CmdCommandPalette,0xe713,ui("&Settings","设置   Ctrl + K","Settings   Ctrl + K"),36);
        add(CmdSelectNextTheme,dark()?0xe706:0xe708,ui("Select next theme","切换明暗主题","Switch theme"),36);
        if(W>500)add(CmdToggleFullscreen,0xe740,ui("Toggle Fullscreen","全屏   F11","Fullscreen   F11"),36);
        if(changed||prevCount!=n){
            for(auto& b:bands)b={};
            hover={};pressed={};hot=down=0;cancelTip();
            if(GetCapture()==hwnd)ReleaseCapture();
        }
        auto position=[&](int id,HWND edit){
            Cell* c=get(id);
            if(c){
                int dx=id==pageCell?3:32;
                int eh=editHeight;
                int X=px((c->x+dx)*s),Y=(r.dy-eh)/2,cw=px((c->w-dx-3)*s);
                RECT er{};GetWindowRect(edit,&er);MapWindowPoints(nullptr,hwnd,(POINT*)&er,2);
                if(er.left!=X||er.top!=Y||er.right-er.left!=cw||er.bottom-er.top!=eh)
                    SetWindowPos(edit,nullptr,X,Y,cw,eh,SWP_NOACTIVATE|SWP_NOZORDER);
            }
            if(!!(GetWindowLongW(edit,GWL_STYLE)&WS_VISIBLE)!=!!c)ShowWindow(edit,c?SW_SHOWNA:SW_HIDE);
        };
        position(pageCell,win->hwndPageEdit);position(findCell,win->hwndFindEdit);
        float target=count?win->ctrl->CurrentPageNo()/(float)count:0;
        progress.move(target,prevW==0);prevW=W;
        progressMoving=progress.running();
        if(progressMoving)Mo::animate(hwnd,pulse);
        InvalidateRect(hwnd,nullptr,FALSE);
    }
    void paintProgress(G& g,float W,float H){
        stroke(g,0,H-.5f,W,H-.5f,rule());
        float p=progress.val();
        if(p>0)stroke(g,0,H-1,W*p,H-1,violet(165),1.6f);
    }
    void paint(G& g,float W,float H,float s,const RECT* dirty){
        float mid=H/2;g.Clear(panel());
        if(dirty&&dirty->top>=px((H-3)*s)){paintProgress(g,W,H);return;}
        auto visible=[&](float x,float w){return !dirty||((x+w+3)*s>dirty->left&&(x-3)*s<dirty->right);};
        for(int i=0;i<groups;i++){
            float x=start[i],w=end[i]-x;
            if(!visible(x,w))continue;
            bool focus=false;
            for(int id:{pageCell,findCell}){
                Cell* c=get(id);
                if(c&&c->x>=x&&c->x<end[i]&&GetFocus()==(id==findCell?win->hwndFindEdit:win->hwndPageEdit))focus=true;
            }
            box(g,x,mid-16,w,36,12,ink(0x000000,dark()?38:10));
            box(g,x,mid-18,w,36,12,tile(),focus?violet(175):rule());
        }
        for(int i=0;i<n;i++){
            if(cells[i].band!=i)continue;
            auto& band=bands[i];float a=band.left.opacity.val();
            if(a<=0||!visible(band.left.position.value,band.width.value))continue;
            auto& x=band.left.position;
            float stretch=std::min(1.f,fabsf(x.speed)/1150.f);
            float inset=1+(1-a)*2-stretch;
            box(g,x.value+inset,mid-15+stretch,band.width.value-2*inset,30-2*stretch,9,violet(px(32*a)));
        }
        for(int i=0;i<n;i++){
            auto& c=cells[i];int cmd=c.cmd;float cx=c.x+c.w*.5f;
            if(!visible(c.x,c.w))continue;
            bool on=cmd==CmdToggleBookmarks?win->tocVisible:
             (cmd==CmdFindToggleMatchCase||cmd==CmdZoomFitWidthAndContinuous||cmd==CmdZoomFitPageAndSinglePage)&&
             SendMessageW(win->hwndToolbar,TB_ISBUTTONCHECKED,cmd,0);
            if(penCellId(cmd)&&win->CurrentTab()){
                int current=win->CurrentTab()->tools.mode;
                on=cmd==current||(cmd==toolsCell&&current!=0&&!get(current));
            }
            bool ok=enabled(cmd);
            float t=hover.tint(i),push=pressed.tint(i),inset=1.6f*push;
            int tone=px(t*8)*255/8;
            C col=!ok?low(105):on?violet():ink(blend(colors().fg,colors().accent,tone),224+tone*31/255);
            if(cmd==CmdOpenFile){
                box(g,c.x+inset,mid-18+inset,c.w-2*inset,36-2*inset,12,
                    ink(ok?blend(colors().button,0xffffff,px(t*24)):colors().low));
                col=ink(0xffffff);
                if(c.w>60&&wcslen(ui("Open","打开","Open"))<=5){cx=c.x+21;text(g,ui("Open","打开","Open"),c.x+31,mid-16,c.w-36,32,13,col,true,true);}
            }else if(cmd!=pageCell&&cmd!=findCell){
                if(on||push>0)box(g,c.x+1+inset,mid-15+inset,c.w-2-2*inset,30-2*inset,9,
                    on?ink(blend(colors().active,colors().accent,px(20*t+12*push))):violet(px(26*push)));
            }
            if(cmd==pageCell)continue;
            if(cmd==totalCell){
                wchar_t total[48];swprintf_s(total,L"/ %d",win->ctrl?win->ctrl->PageCount():0);
                text(g,total,c.x,mid-15,c.w,30,13,low(),false,true,true);continue;
            }
            if(cmd==CmdZoomCustom){
                float z=win->ctrl?win->ctrl->GetZoomVirtual(true):100;
                wchar_t label[32];swprintf_s(label,L"%d%%",px(z));
                text(g,label,c.x,mid-15,c.w-15,30,13,col,true,true,true);
                symbol(g,0xe70d,c.x+c.w-10,mid+1.8f*t,10,ink(blend(colors().low,colors().accent,tone)));continue;
            }
            if(cmd==findCell){symbol(g,0xe721,c.x+15,mid,15,GetFocus()==win->hwndFindEdit?violet():low());continue;}
            if(cmd==CmdFindToggleMatchCase){text(g,L"Aa",c.x,mid-15,c.w,30,14,col,true,true,true);continue;}
            if(cmd==CmdSaveAnnotations&&ok){box(g,c.x,mid-16,c.w,32,9,ink(0xffa934,64));col=ink(0xf19426);}
            if(penCellId(cmd)&&win->CurrentTab()){
                drawTool(g,win->CurrentTab()->tools,cmd,cx,mid,c.w,col,t);
                if(on)box(g,c.x+4,mid+13,c.w-8,2,1,violet());
                continue;
            }
            if(cmd==CmdZoomFitWidthAndContinuous||cmd==CmdZoomFitPageAndSinglePage){
                bool width=cmd==CmdZoomFitWidthAndContinuous;float a=width?8.f:6.f,b=width?6.f:8.f;
                box(g,cx-a,mid-b,a*2,b*2,2,ink(0,0),col);
                if(width){stroke(g,cx-5,mid,cx+5,mid,col);for(int j:{-1,1})for(int k:{-1,1})stroke(g,cx+5*j,mid,cx+3*j,mid+k*2,col);}
                else {stroke(g,cx-3,mid-2,cx+3,mid-2,col);stroke(g,cx-3,mid+1,cx+1,mid+1,col);}
                continue;
            }
            if(cmd==CmdOpenFile){
                cx+=1.4f*t-inset;
                gp::Pen pen(col,1.25f);pen.SetLineJoin(gp::LineJoinRound);
                P folder[]={{cx-8,mid+6},{cx-8,mid-6},{cx-2,mid-6},{cx,mid-4},{cx+7,mid-4},{cx+7,mid+6},{cx-8,mid+6}};
                g.DrawLines(&pen,folder,7);stroke(g,cx-8,mid-1,cx+7,mid-1,col,1.2f);continue;
            }
            if(cmd==CmdSelectNextTheme)c.icon=dark()?0xe706:0xe708;
            auto state=g.Save();
            if(cmd==CmdRotateLeft){g.TranslateTransform(cx*2,0);g.ScaleTransform(-1,1);}
            bool page=cmd==CmdGoToNextPage||cmd==CmdGoToPrevPage,find=cmd==CmdFindPrev||cmd==CmdFindNext;
            float offset=(cmd==CmdGoToPrevPage||cmd==CmdFindPrev?-1.9f:1.9f)*t;
            symbol(g,c.icon,cx+(page?offset:0),mid+(find?offset:0),(page||find?12.f:16.f)-px(push*3)*.5f,col);
            g.Restore(state);
        }
        paintProgress(g,W,H);
    }
};
static Dock* dock(HWND h){return (Dock*)GetPropW(h,L"Mo.Dock");}
static POINT themeOrigin(MainWindow* win){
    HWND h=win->hwndToolbar;auto d=dock(h);Cell* c=d?d->get(CmdSelectNextTheme):nullptr;
    POINT pt={c?px((c->x+c->w/2)*scale(h)):0,ClientRect(h).dy/2};ClientToScreen(h,&pt);return pt;
}
static void doCell(Dock* d,int cmd){
    auto win=d->win;HWND h=win->hwndToolbar;auto c=d->get(cmd);if(!c)return;
    if(penCellId(cmd)){
        POINT pt{px((c->x+c->w/2-95)*scale(h)),ClientRect(h).dy-3};ClientToScreen(h,&pt);
        choosePen(win,cmd,pt);return;
    }
    if(cmd==pageCell||cmd==findCell){
        HWND e=cmd==pageCell?win->hwndPageEdit:win->hwndFindEdit;
        SetFocus(e);SendMessageW(e,EM_SETSEL,0,-1);return;
    }
    if(cmd==totalCell)cmd=CmdGoToPage;
    if(cmd==CmdZoomCustom){
        POINT pt{px((c->x-36)*scale(h)),ClientRect(h).dy-4};ClientToScreen(h,&pt);
        HMENU menu=CreatePopupMenu();
        auto add=[&](int id,const wchar_t* title){AppendMenuW(menu,MF_STRING,id,title);};
        add(CmdZoomFitPage,ui("Fit Page","适合整页","Fit page"));add(CmdZoomFitWidth,ui("Fit Width","适合宽度","Fit width"));
        add(CmdZoomFitContent,ui("Fit Content","适合内容","Fit content"));AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        add(CmdZoom50,L"50%");add(CmdZoom100,L"100%");add(CmdZoom125,L"125%");add(CmdZoom150,L"150%");add(CmdZoom200,L"200%");add(CmdZoom400,L"400%");
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);add(CmdZoomCustom,ui("Custom &Zoom...","自定义缩放…","Custom zoom…"));
        cmd=popup(win,menu,pt.x,pt.y,2);DestroyMenu(menu);
        if(!cmd||dock(h)!=d||!IsMainWindowValid(win))return;
    }
    if(cmd==CmdCommandPalette||cmd==CmdGoToPage)fromButton(win->hwndFrame,c->w-2,30,9);
    if(cmd>0)PostMessageW(win->hwndFrame,WM_COMMAND,cmd,(LPARAM)h);
}
static LRESULT CALLBACK dockProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR data){
    auto d=(Dock*)data;
    switch(m){
        case WM_ERASEBKGND:return TRUE;
        case WM_PAINT:case WM_PRINTCLIENT:{
            RECT dirty{};
            bool partial=m==WM_PAINT&&GetUpdateRect(h,&dirty,FALSE);
            return render(h,m,w,[&](G& g,float W,float H,float s){d->paint(g,W,H,s,partial?&dirty:nullptr);},&d->scratch);
        }
        case WM_SIZE:case WM_DPICHANGED_AFTERPARENT:{
            auto v=DefSubclassProc(h,m,w,l);if(dock(h)==d)d->layout();return v;
        }
        case WM_CTLCOLOREDIT:{
            HDC dc=(HDC)w;SetBkColor(dc,tile().ToCOLORREF());SetDCBrushColor(dc,tile().ToCOLORREF());
            SetTextColor(dc,fg().ToCOLORREF());return (LRESULT)GetStockObject(DC_BRUSH);
        }
        case WM_COMMAND:InvalidateRect(h,nullptr,FALSE);break;
        case WM_SHOWWINDOW:if(!w){d->cancelTip();if(d->hot)d->setHot(0);}break;
        case WM_TIMER:
        if(w==pulse+6){if(!warmSwatch(scale(h)))KillTimer(h,w);return 0;}
        if(w==pulse+1){KillTimer(h,w);d->showTip();return 0;}
        if(w==pulse+2){KillTimer(h,w);d->cancelTip();return 0;}
        if(w==pulse){
            if(!d->tick(h))Mo::stop(h,pulse);return 0;
        }break;
        case WM_CAPTURECHANGED:d->pressCell(0);return 0;
        case WM_MOUSEMOVE:case WM_MOUSELEAVE:case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:case WM_LBUTTONUP:{
            float s=scale(h);int cmd=m==WM_MOUSELEAVE?0:d->hit(GET_X_LPARAM(l)/s,GET_Y_LPARAM(l)/s,ClientRect(h).dy/s);
            if(d->hot!=cmd){
                d->setHot(cmd);if(cmd)leave(h);
                d->cancelTip();if(cmd)SetTimer(h,pulse+1,480,nullptr);
            }
            if(cmd)SetCursor(LoadCursorW(nullptr,IDC_HAND));
            if(m==WM_LBUTTONDOWN||m==WM_LBUTTONDBLCLK){d->cancelTip();d->pressCell(cmd);if(cmd)SetCapture(h);
                if(cmd==CmdSelectNextTheme||cmd==CmdCommandPalette)prepareTheme(d->win->hwndFrame);
            }
            if(m==WM_LBUTTONUP){
                int prev=d->down;d->pressCell(0);if(GetCapture()==h)ReleaseCapture();
                InvalidateRect(h,nullptr,FALSE);if(cmd&&cmd==prev)doCell(d,cmd);
            }
            return 0;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(h,dockProc,id);RemovePropW(h,L"Mo.Dock");
            if(d->tip)DestroyWindow(d->tip);DeleteObject(d->font);delete d;break;
    }
    return DefSubclassProc(h,m,w,l);
}
void layoutDock(MainWindow* win){if(auto d=dock(win->hwndToolbar))d->layout();}
void mountDock(MainWindow* win){
    HWND h=win->hwndToolbar;
    if(!h||dock(h))return;
    auto d=new Dock;d->win=win;
    if(!SetPropW(h,L"Mo.Dock",d)||!SetWindowSubclass(h,dockProc,1,(DWORD_PTR)d)){
        RemovePropW(h,L"Mo.Dock");delete d;return;
    }
    for(HWND v:{win->hwndFindLabel,win->hwndPageLabel,win->hwndPageTotal,win->hwndPageBg,win->hwndFindBg,win->hwndTbWarningMsg})ShowWindow(v,SW_HIDE);
    SetWindowSubclass(win->hwndFindEdit,cueProc,42,findField);
    SetWindowSubclass(win->hwndPageEdit,cueProc,42,pageField);
    d->layout();SetTimer(h,pulse+6,45,nullptr);
}
}
