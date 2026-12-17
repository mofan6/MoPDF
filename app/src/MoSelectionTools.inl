// Keep the PDF and selection clean in the canvas buffer. Compose only the
// floating toolbar rectangle when the pointer or its animation changes.
namespace Mo {
using SelectionBar=PaperTools::SelectionBar;
static constexpr float quickHeight=42;
enum {quickClear=6,quickClose,quickCount};
// Keep the same hit targets on a narrow page by dropping just the Copy label.
struct QuickLayout {
    float copy;
    QuickLayout(int available,float s):copy(available<px(331*s)+2*px(9*s)?32.f:71.f){}
    float width(int i)const{return i==0?copy:32.f;}
    float left(int i)const{return i==0?5.f:copy+12+(i-1)*34+(i==quickClose?7:0);}
    float total()const{return left(quickClose)+37;}
};

void drawMarkFrame(HWND canvas,HDC dc,Rect r,bool resize){
    float s=scale(canvas);
    G g(dc);prep(g,s);
    float x=r.x/s,y=r.y/s,w=r.dx/s,h=r.dy/s;
    box(g,x,y,w,h,4,violet(9),violet(190));
    if(!resize)return;
    for(int i=0;i<=2;i++)for(int j=0;j<=2;j++){
        if(i==1&&j==1)continue;
        float cx=x+w*i*.5f,cy=y+h*j*.5f;
        if((i==1&&w<25)||(j==1&&h<25))continue;
        box(g,cx-3,cy-3,6,6,3,tile(),violet());
    }
}
static bool quickVisible(WindowTab* tab){
    auto win=tab->win;
    auto dm=tab->AsFixed();
    return dm&&win->showSelection&&tab->selectionOnPage&&!tab->tools.mode&&!tab->hideAnnotations&&
           !win->presentation&&!win->isFullScreen&&dm->GetViewPort()==tab->tools.quick.viewport;
}
static void invalidateQuick(HWND canvas,SelectionBar& q){
    // Do not consume an already pending document invalidation as a hover.
    if(!GetUpdateRect(canvas,nullptr,FALSE))q.pending=q.presented;
    InvalidateRect(canvas,&q.bounds,FALSE);
}
static bool advanceQuick(SelectionBar& q){
    double now=nowMs();
    q.track.position.advance(now);
    q.width.advance(now);
    return q.track.running()||q.width.moving||q.appear.running();
}
void tickSelectionTools(MainWindow* win){
    auto tab=win->CurrentTab();
    auto canvas=win->hwndCanvas;
    if(!tab||tab->tools.quick.rect.IsEmpty()||!IsWindowVisible(canvas)||IsIconic(win->hwndFrame)){
        stop(canvas,selectionPulse);
        return;
    }
    auto& q=tab->tools.quick;
    if(!advanceQuick(q))stop(canvas,selectionPulse);
    invalidateQuick(canvas,q); // include the final, settled frame
}
bool selectionToolsOnly(MainWindow* win,const RECT& dirty){
    if(!win->showSelection)return false;
    auto tab=win->CurrentTab();
    if(!tab||!tab->tools.quick.pending)return false;
    auto& q=tab->tools.quick;
    q.pending=false;
    return win->buffer->hdcBuffer&&quickVisible(tab)&&EqualRect(&q.bounds,&dirty);
}
void showSelectionTools(MainWindow* win){
    if(!canMark(win)||!win->showSelection||!HasPermission(Perm::CopySelection))return;
    auto tab=win->CurrentTab();
    if(tab->hideAnnotations||tab->tools.mode||!tab->selectionOnPage||tab->selectionOnPage->empty())return;
    auto dm=tab->AsFixed();
    if(!dm->textSelection->result.len)return;
    auto canvas=win->hwndCanvas;
    float s=scale(canvas);
    Rect view=dm->GetViewPort(),first{};
    int w=px(QuickLayout(view.dx,s).total()*s),h=px(quickHeight*s),gap=px(9*s);
    if(view.dx<w+2*gap||view.dy<h+2*gap)return;
    int bottom=0;
    for(auto& line:*tab->selectionOnPage){
        if(!dm->PageVisible(line.pageNo))continue;
        auto r=dm->CvtToScreen(line.pageNo,line.rect);
        if(r.y+r.dy<=0||r.y>=view.dy)continue;
        if(first.IsEmpty()||r.y<first.y)first=r;
        bottom=std::max(bottom,r.y+r.dy);
    }
    if(first.IsEmpty())return;
    int y=first.y-gap-h;
    if(y<gap)y=bottom+gap;
    if(y>view.dy-h-gap)return;
    int center=first.x+first.dx/2;
    auto& q=tab->tools.quick;
    q={};
    q.viewport=view;
    q.rect=Rect(std::clamp(center-w/2,gap,view.dx-w-gap),y,w,h);
    int pad=px(12*s);
    q.bounds={std::max(0,q.rect.x-pad),std::max(0,y-pad),
              std::min(view.dx,q.rect.x+w+pad),std::min(view.dy,y+h+pad)};
    q.appear.move(1);
    if(q.appear.running())animate(canvas,selectionPulse);
    invalidateQuick(canvas,q);
}
static void paintQuick(WindowTab* tab,HDC dc,int originX,int originY){
    auto& q=tab->tools.quick;
    float s=scale(tab->win->hwndCanvas);
    QuickLayout layout(q.viewport.dx,s);
    float quickWidth=layout.total();
    G g(dc);prep(g,s);
    g.TranslateTransform((q.rect.x-originX)/s,(q.rect.y-originY)/s+(1-q.appear.val())*5);
    for(float i=4;i>0;--i)box(g,-i,2-i,quickWidth+2*i,quickHeight+2*i,13+i,ink(0x140d28,6));
    box(g,0,0,quickWidth,quickHeight,13,tile(),rule());
    for(int i:{1,(int)quickClose}){
        float x=layout.left(i)-3.5f;
        stroke(g,x,11,x,31,rule());
    }
    float alpha=q.track.opacity.val();
    if(alpha>0)box(g,q.track.position.value,5,q.width.value,32,9,violet(px(32*alpha)));
    for(int i=0;i<quickCount;i++){
        float left=layout.left(i),x=left+layout.width(i)*.5f,y=21;
        C color=i==q.hot?violet():i==quickClose?low():fg();
        if(q.pressed==i)box(g,left+2,7,layout.width(i)-4,28,8,violet(27));
        if(i==0){
            symbol(g,0xe8c8,layout.copy>32?left+15:x,y,14,color);
            if(layout.copy>32)text(g,ui("&Copy","复制","Copy"),left+27,4,41,34,12.5f,color,true,true);
        }else if(i==1)drawTool(g,tab->tools,markerCell,x,y,32,color,i==q.hot?1.f:0.f);
        else if(i==2)symbol(g,0xe8dc,x,y,16,color);
        else if(i==3){
            text(g,L"A",x-10,7,20,24,14,color,true,true,true);
            P wave[]={{x-7,30},{x-4,28},{x-1,30},{x+2,28},{x+5,30},{x+7,28}};
            gp::Pen p(color,1.2f);g.DrawLines(&p,wave,6);
        }else if(i==4){
            text(g,L"S",x-10,9,20,24,14,color,true,true,true);
            stroke(g,x-7,y,x+7,y,color,1.3f);
        }else if(i==5)symbol(g,0xe90a,x,y,15,color);
        else if(i==quickClear)symbol(g,0xe74d,x,y,15,color);
        else symbol(g,0xe711,x,y,11,color);
    }
}
void flushSelectionTools(MainWindow* win,HDC out,const RECT& dirty){
    auto tab=win->showSelection?win->CurrentTab():nullptr;
    auto buffer=win->buffer;
    if(!tab||tab->tools.quick.rect.IsEmpty()){buffer->Flush(out);return;}
    auto& q=tab->tools.quick;
    if(!quickVisible(tab)){
        stop(win->hwndCanvas,selectionPulse);
        q={};
        buffer->Flush(out);
        return;
    }
    RECT overlap{};
    auto& r=q.bounds;
    if(!IntersectRect(&overlap,&r,&dirty)){buffer->Flush(out);return;}
    // One reusable DIB on the UI thread. Always rebuild from clean pixels,
    // so translucent edges never accumulate across successive hovers.
    static Surface frame;
    int w=r.right-r.left,h=r.bottom-r.top;
    if(!buffer->hdcBuffer||((!frame.dc||frame.w!=w||frame.h!=h)&&!frame.init(w,h))){
        buffer->Flush(out);
        paintQuick(tab,out,0,0);
        return;
    }
    BitBlt(frame.dc,0,0,w,h,buffer->hdcBuffer,r.left,r.top,SRCCOPY);
    paintQuick(tab,frame.dc,r.left,r.top);
    if(!EqualRect(&overlap,&dirty)){
        int saved=SaveDC(out);
        if(saved)ExcludeClipRect(out,r.left,r.top,r.right,r.bottom);
        buffer->Flush(out);
        if(saved)RestoreDC(out,saved);
    }
    BitBlt(out,r.left,r.top,w,h,frame.dc,0,0,SRCCOPY);
    q.presented=true;
}
static bool clearSelectionMarks(WindowTab* tab){
    auto engine=tab->GetEngine();
    auto& lines=*tab->selectionOnPage;
    unsigned batch=NextAnnotationBatch(engine);
    bool changed=false;
    // Text selection gives consecutive runs for each page.
    Vec<RectF> rects;
    for(int i=0;i<lines.Size();){
        int page=lines[i].pageNo;
        rects.Clear();
        do{rects.Append(lines[i++].rect);}while(i<lines.Size()&&lines[i].pageNo==page);
        if(tab->AsFixed()->ValidPageNo(page))changed|=ClearPageTextMarkup(engine,page,rects,batch);
    }
    return changed;
}
static bool quickInput(WindowTab* tab,UINT msg,WPARAM wp,LPARAM lp){
    auto& q=tab->tools.quick;
    auto win=tab->win;
    auto canvas=win->hwndCanvas;
    if(q.rect.IsEmpty())return false;
    auto dismiss=[&]{
        bool pressed=q.pressed>=0;
        RECT r=q.bounds;
        bool restore=q.presented&&win->buffer&&win->buffer->hdcBuffer&&quickVisible(tab);
        q={};stop(canvas,selectionPulse);
        if(pressed&&GetCapture()==canvas)ReleaseCapture();
        // Restore the original selection immediately, before a clipboard
        // operation or PDF edit can occupy the UI thread.
        HDC out=restore?GetDC(canvas):nullptr;
        if(out){
            BitBlt(out,r.left,r.top,r.right-r.left,r.bottom-r.top,win->buffer->hdcBuffer,r.left,r.top,SRCCOPY);
            ReleaseDC(canvas,out);
        }else InvalidateRect(canvas,&r,FALSE);
    };
    if(!win->showSelection||!tab->selectionOnPage||tab->tools.mode||msg==WM_MOUSEWHEEL||msg==WM_MOUSEHWHEEL||
       msg==WM_RBUTTONDOWN||msg==WM_MBUTTONDOWN||msg==WM_CANCELMODE||
       (msg==WM_CAPTURECHANGED&&q.pressed>=0)){dismiss();return false;}
    if(msg!=WM_MOUSEMOVE&&msg!=WM_MOUSELEAVE&&msg!=WM_LBUTTONDOWN&&msg!=WM_LBUTTONUP&&
       msg!=WM_LBUTTONDBLCLK&&msg!=WM_SETCURSOR)return false;
    Point pt=msg==WM_SETCURSOR?HwndGetCursorPos(canvas):Point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    bool inside=msg!=WM_MOUSELEAVE&&q.rect.Contains(pt);
    if(msg==WM_SETCURSOR){
        if(inside)SetCursorCached(IDC_HAND);
        return inside;
    }
    int hot=-1;
    float s=scale(canvas),x=(pt.x-q.rect.x)/s;
    QuickLayout layout(q.viewport.dx,s);
    if(inside)for(int i=0;i<quickCount;i++)if(x>=layout.left(i)&&x<layout.left(i)+layout.width(i)){hot=i;break;}
    if(msg==WM_MOUSEMOVE||msg==WM_MOUSELEAVE){
        if(q.hot!=hot){
            q.hot=hot;
            if(hot<0)q.track.hide();
            else{
                leave(canvas);
                q.track.show(layout.left(hot));
                q.width.aim(layout.width(hot),!q.track.position.moving);
            }
            if(advanceQuick(q))animate(canvas,selectionPulse);
            // Coalesce fast crossings. The frame clock flushes at refresh
            // time, while a button press below gets an immediate paint.
            invalidateQuick(canvas,q);
        }
        return inside||q.pressed>=0;
    }
    if(msg==WM_LBUTTONUP){
        if(q.pressed<0)return false;
        int pressed=q.pressed;q.pressed=-1;
        if(GetCapture()==canvas)ReleaseCapture();
        if(pressed!=hot){invalidateQuick(canvas,q);return true;}
        if(hot==quickClear&&canMark(win)&&quickVisible(tab)){
            if(clearSelectionMarks(tab)){
                dismiss();
                DeleteOldSelectionInfo(win,true);
                refreshMarks(tab);
            }else{
                invalidateQuick(canvas,q);
                ShowTemporaryNotification(canvas,local("No editable markup in selection",
                    "选区内没有可清除的标注","No editable markup in the selection"),1400);
            }
            return true;
        }
        dismiss();
        if(!canMark(win))return true;
        if(hot==0)CopySelectionToClipboard(win);
        else if(hot>0&&hot<quickClear){
            AnnotationType types[]={AnnotationType::Unknown,AnnotationType::Highlight,AnnotationType::Underline,
                AnnotationType::Squiggly,AnnotationType::StrikeOut,AnnotationType::Highlight};
            AnnotCreateArgs args{types[hot]};
            SetAnnotCreateArgs(args,nullptr);
            if(hot==1||hot==5)args.col=penColor(tab->tools.marker,true);
            auto a=MakeAnnotationsFromSelection(tab,&args);
            if(a&&hot==5)ShowEditAnnotationsWindow(tab,a,EditAnnotFocus::Edit);
        }
        return true;
    }
    if(!inside){dismiss();return false;}
    q.pressed=hot>=0?hot:quickCount;SetCapture(canvas);
    invalidateQuick(canvas,q);
    UpdateWindow(canvas);
    return true;
}
}
