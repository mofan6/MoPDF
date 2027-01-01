// PDF tools use the dock's hit testing, transitions and flyout. Only the
// current gesture is transient. Completed strokes are native PDF annotations.
namespace Mo {
using PaperTools = WindowTab::PaperTools;
static PaperTools::Brush penStyle(bool marker){
    const auto& a=gGlobalPrefs->annotations;
    int rgb=marker?a.markerColor:a.penColor;
    int width=marker?a.markerWidth:a.penWidth;
    int opacity=marker?a.markerOpacity:a.penOpacity;
    return {static_cast<unsigned>(rgb)&0xffffffu,std::clamp(width,1,20),std::clamp(opacity,1,255)};
}
static PaperTools::Shape defaultShape(){
    int shape=gGlobalPrefs->annotations.toolShape;
    return shape>=PaperTools::Arrow&&shape<=PaperTools::Note?(PaperTools::Shape)shape:PaperTools::Arrow;
}
static ParsedColor penColor(const PaperTools::Brush& brush){
    ParsedColor color{};
    color.wasParsed=color.parsedOk=true;
    color.pdfCol=(static_cast<PdfColor>(brush.opacity)<<24)|brush.rgb;
    return color;
}
bool handToolActive(MainWindow* win){
    auto tab=win->CurrentTab();
    return tab&&tab->tools.mode==handCell&&canMark(win);
}
// The dock and the open-hand cursor share the same palm outline.
static void handGlyph(G& g,float x,float y,C color,bool cursor=false){
    auto state=g.Save();
    g.TranslateTransform(x,y);
    g.RotateTransform(-13.f);
    if(!cursor)g.ScaleTransform(.93f,.93f);
    gp::GraphicsPath path;
    path.AddLine(-4.1f,.8f,-4.45f,-5.65f);
    path.AddBezier(-4.45f,-5.65f,-4.55f,-7.75f,-1.55f,-7.8f,-1.5f,-5.75f);
    path.AddLine(-1.5f,-5.75f,-1.5f,-7.2f);
    path.AddBezier(-1.5f,-7.2f,-1.5f,-9.26f,1.55f,-9.26f,1.55f,-7.2f);
    path.AddLine(1.55f,-7.2f,1.55f,-5.8f);
    path.AddBezier(1.55f,-5.8f,1.7f,-7.8f,4.65f,-7.5f,4.5f,-5.5f);
    path.AddLine(4.5f,-5.5f,4.35f,-3.5f);
    path.AddBezier(4.35f,-3.5f,4.6f,-5.45f,7.45f,-5.f,7.15f,-3.1f);
    path.AddLine(7.15f,-3.1f,6.45f,2.4f);
    path.AddBezier(6.45f,2.4f,5.96f,6.1f,3.84f,8.f,.3f,8.f);
    path.AddBezier(.3f,8.f,-2.15f,8.f,-3.5f,7.1f,-5.f,5.02f);
    path.AddLine(-5.f,5.02f,-8.1f,.6f);
    path.AddBezier(-8.1f,.6f,-9.2f,-1.12f,-7.05f,-2.5f,-5.7f,-1.f);
    path.CloseFigure();
    gp::Pen outline(color,cursor?1.22f:1.12f);
    outline.SetLineJoin(gp::LineJoinRound);
    outline.SetLineCap(gp::LineCapRound,gp::LineCapRound,gp::DashCapRound);
    if(cursor){
        gp::SolidBrush fill(ink(0xffffff));
        g.FillPath(&fill,&path);
    }
    g.DrawPath(&outline,&path);
    g.DrawLine(&outline,-1.5f,-5.8f,-1.4f,-1.65f);
    g.DrawLine(&outline,1.55f,-5.8f,1.4f,-1.8f);
    g.DrawLine(&outline,4.35f,-3.5f,4.18f,-1.15f);
    g.Restore(state);
}
HCURSOR handCursor(HWND canvas){
    static struct Palm {
        int size=0;
        HCURSOR cursor=nullptr;
        ~Palm(){if(cursor)DestroyCursor(cursor);}
    } palm;
    int n=DpiScale(canvas,26);
    if(n!=palm.size){
        gp::Bitmap image(n,n,PixelFormat32bppPARGB);
        {
            G g(&image);prep(g,n/22.f);
            g.Clear(ink(0,0));
            handGlyph(g,11,11,ink(0x23232b),true);
        }
        HICON icon=nullptr;
        ICONINFO info{};
        if(image.GetHICON(&icon)==gp::Ok){
            if(GetIconInfo(icon,&info)){
                info.fIcon=FALSE;
                info.xHotspot=info.yHotspot=n/2;
                if(auto next=CreateIconIndirect(&info)){
                    if(palm.cursor)DestroyCursor(palm.cursor);
                    palm.cursor=next;
                }
                DeleteObject(info.hbmColor);
                DeleteObject(info.hbmMask);
            }
            DestroyIcon(icon);
        }
        palm.size=n;
    }
    return palm.cursor?palm.cursor:LoadCursorW(nullptr,IDC_HAND);
}
static void shapeGlyph(G& g,int shape,float x,float y,C col){
    if(shape==PaperTools::Note){symbol(g,0xe90a,x,y,15,col);return;}
    gp::Pen p(col,1.25f);
    p.SetLineJoin(gp::LineJoinRound);
    p.SetLineCap(gp::LineCapRound,gp::LineCapRound,gp::DashCapRound);
    if(shape==PaperTools::Rectangle)g.DrawRectangle(&p,x-7,y-5,14.f,10.f);
    else if(shape==PaperTools::Ellipse)g.DrawEllipse(&p,x-7,y-5.5f,14.f,11.f);
    else{
        g.DrawLine(&p,x-6,y+6,x+6,y-6);
        if(shape==PaperTools::Arrow){
            P head[]={{x-1,y-6},{x+6,y-6},{x+6,y+1}};
            g.DrawLines(&p,head,3);
        }
    }
}
// The dock, its overflow menu and the selection bar all use this order.
static constexpr AnnotationType textMarks[]={AnnotationType::Highlight,AnnotationType::Underline,
    AnnotationType::Squiggly,AnnotationType::StrikeOut};
static_assert(dimofi(textMarks)==undoCell-firstMarkCell);
static const wchar_t* textMarkLabel(int index){
    switch(textMarks[index]){
        case AnnotationType::Underline:return ui("&Underline","下划线","Underline");
        case AnnotationType::Squiggly:return ui("S&quiggly","波浪线","Squiggly");
        case AnnotationType::StrikeOut:return ui("&Strike Out","删除线","Strikeout");
        default:return ui("&Highlight","荧光笔","Highlighter");
    }
}
static void textMarkGlyph(G& g,int index,float x,float y,C c,float hover=0){
    switch(textMarks[index]){
        case AnnotationType::Underline:symbol(g,0xe8dc,x,y,16,c);break;
        case AnnotationType::Squiggly:{
            text(g,L"A",x-10,y-14,20,24,14,c,true,true,true);
            P wave[]={{x-7,y+9},{x-4,y+7},{x-1,y+9},{x+2,y+7},{x+5,y+9},{x+7,y+7}};
            gp::Pen p(c,1.2f);g.DrawLines(&p,wave,6);
        }break;
        case AnnotationType::StrikeOut:
            text(g,L"S",x-10,y-12,20,24,14,c,true,true,true);
            stroke(g,x-7,y,x+7,y,c,1.3f);break;
        default:{
            C color=ink(penStyle(true).rgb);
            gp::Pen outline(c,1.2f);
            outline.SetLineJoin(gp::LineJoinRound);
            box(g,x-6,y-7,12,5,1,color);
            P points[]={{x-6.5f,y-8},{x-6.5f,y-1},{x-3.5f,y+2},{x-3.5f,y+5},{x+3.5f,y+3},
                        {x+3.5f,y+2},{x+6.5f,y-1},{x+6.5f,y-8}};
            g.DrawLines(&outline,points,8);stroke(g,x-6,y-2,x+6,y-2,c);
            stroke(g,x-6-hover,y+8,x+6+hover,y+8,color,2.6f);
        }break;
    }
}
static void annotationLibraryGlyph(G& g,float x,float y,C color){
    auto state=g.Save();
    g.TranslateTransform(x,y);
    gp::Pen pen(color,1.2f);
    pen.SetLineJoin(gp::LineJoinRound);
    pen.SetLineCap(gp::LineCapRound,gp::LineCapRound,gp::DashCapRound);
    // Leave the page open around the pencil so both stay legible at 16 DIP.
    gp::GraphicsPath icon;
    icon.AddLine(5.f,-3.25f,5.f,-5.5f);
    icon.AddArc(1.f,-7.5f,4.f,4.f,0.f,-90.f);
    icon.AddArc(-7.f,-7.5f,4.f,4.f,270.f,-90.f);
    icon.AddArc(-7.f,3.5f,4.f,4.f,180.f,-90.f);
    icon.AddLine(-5.f,7.5f,-2.8f,7.5f);
    icon.StartFigure();
    icon.AddLine(-4.f,-4.f,2.f,-4.f);
    icon.StartFigure();
    icon.AddLine(-4.f,-.6f,-.25f,-.6f);
    icon.StartFigure();
    icon.AddLine(-.25f,7.5f,.3f,4.85f);
    icon.AddBezier(5.5f,-.35f,6.9f,-1.75f,9.f,.35f,7.6f,1.75f);
    icon.AddLine(7.6f,1.75f,2.4f,6.95f);
    icon.CloseFigure();
    g.DrawPath(&pen,&icon);
    g.Restore(state);
}
static void drawTool(G& g,PaperTools& tools,int cmd,float x,float y,float width,C c,float hover){
    if(cmd==handCell){handGlyph(g,x,y,c);return;}
    if(cmd==undoCell){symbol(g,0xe7a7,x,y,16,c);return;}
    if(cmd==redoCell){symbol(g,0xe7a6,x,y,16,c);return;}
    if(cmd==libraryCell){annotationLibraryGlyph(g,x,y,c);return;}
    if(cmd==shapeCell){shapeGlyph(g,tools.mode==shapeCell?tools.shape:defaultShape(),x,y,c);return;}
    if(cmd==markerCell){textMarkGlyph(g,tools.textMark,x,y,c,hover);return;}
    if(directMark(cmd)){textMarkGlyph(g,cmd-firstMarkCell,x,y,c,hover);return;}
    if(cmd==markerOptions||cmd==penOptions){symbol(g,0xe70d,x,y,10,c);return;}
    if(cmd==toolsCell){
        if(width<40){symbol(g,0xe712,x,y,15,c);return;}
        if(tools.mode==handCell)handGlyph(g,x-6,y,c);
        else if(tools.mode==shapeCell)shapeGlyph(g,tools.shape,x-6,y,c);
        else if(tools.mode==markerCell)textMarkGlyph(g,tools.textMark,x-6,y,c,hover);
        else symbol(g,tools.mode==eraserCell?0xe75c:tools.mode==writeCell?0xe8d2:0xe70f,x-6,y,16,c);
        symbol(g,0xe70d,x+11,y+1,9,c);return;
    }
    if(cmd==writeCell){
        box(g,x-8,y-7,16,14,3,ink(0,0),c);
        stroke(g,x-3.5f,y-3.5f,x+3.5f,y-3.5f,c,1.35f);
        stroke(g,x,y-3,x,y+4,c,1.35f);
        stroke(g,x-1.6f,y+4,x+1.6f,y+4,c,1.25f);return;
    }
    if(cmd==eraserCell){
        auto st=g.Save();g.TranslateTransform(x,y);g.RotateTransform(41.f);
        box(g,-5,-8,10,16,2,ink(0,0),c);stroke(g,-5,1,5,1,c,1.2f);
        box(g,-4,2,8,5,1,ink(colors().accent,62));g.Restore(st);
        stroke(g,x-2,y+8,x+8,y+8,c,1.2f);return;
    }
    C color=ink(penStyle(false).rgb);
    gp::Pen outline(c,1.2f);
    outline.SetLineJoin(gp::LineJoinRound);
    P points[]={{x-6,y-8},{x-5,y-3},{x-2,y+2},{x-1,y+5},{x+1,y+5},{x+2,y+2},{x+5,y-3},{x+6,y-8}};
    g.DrawLines(&outline,points,8);stroke(g,x-5.5f,y-5,x+5.5f,y-5,c);
    stroke(g,x,y+1,x,y+4,color,1.8f);
    stroke(g,x-6-hover,y+8,x+6+hover,y+8,color,2.6f);
}

struct PenTone {unsigned rgb;const char* name;const char* zh;};
static constexpr PenTone markerTones[]={{0xffe24e,"Yellow","明黄"},{0x7de796,"Green","薄荷绿"},{0x6ad8ff,"Blue","天蓝"},
    {0xff94ba,"Pink","樱粉"},{0xffae52,"Orange","杏橙"},{0xc9a0ff,"Purple","藤紫"}};
static constexpr PenTone penTones[]={{0x252732,"Black","墨黑"},{0x2964dc,"Blue","靛蓝"},{0xdc4243,"Red","朱红"},
    {0x158762,"Green","竹绿"},{0x8355be,"Purple","紫藤"},{0xef8825,"Orange","橙黄"}};
static constexpr int markerSizes[]={6,10,14,20},penSizes[]={1,3,5,8};
// Keep the original highlighter opacity (108/255) as a selectable preset.
static constexpr int penAlphas[]={26,64,108,128,191,255};
static constexpr int markerColorId=7100,penColorId=7110,markerSizeId=7120,penSizeId=7130,toolId=7200,shapeId=7300;
static constexpr int markerAlphaId=7140,penAlphaId=7150,opacityMenuId=7160;
static constexpr int markerStyleId=7161,textMarkId=7170;
static bool isTextMark(int id){return id>=textMarkId&&id<textMarkId+dimofi(textMarks);}

static bool drawPenOption(G& g,int id,float W,float y,bool checked,C c){
    if(isTextMark(id)){textMarkGlyph(g,id-textMarkId,26,y,c);return true;}
    if(id==markerStyleId){symbol(g,0xe790,26,y,15,c);return true;}
    if(id>=markerColorId&&id<penSizeId+4){
        int index=id%10;
        if(id<markerSizeId&&index<6){
            auto& tone=(id<penColorId?markerTones:penTones)[index];
            box(g,18,y-8,16,16,8,ink(tone.rgb),fg(50));
        }else if(index<4){
            float w=1.3f+index*1.4f;
            stroke(g,19,y,33,y,c,w);
            stroke(g,W-89,y,W-53,y,checked?violet():low(162),w);
        }
        return true;
    }
    if(id>=shapeId&&id<=shapeId+PaperTools::Note){
        shapeGlyph(g,id-shapeId,26,y,c);return true;
    }
    if(id==opacityMenuId){
        gp::SolidBrush fill(c);
        g.FillPie(&fill,19.f,y-7,14.f,14.f,90.f,180.f);
        gp::Pen rim(c,1.2f);
        g.DrawEllipse(&rim,19.f,y-7,14.f,14.f);
        return true;
    }
    if(id>=markerAlphaId&&id<penAlphaId+dimofi(penAlphas)){
        bool marker=id<penAlphaId;
        int i=id-(marker?markerAlphaId:penAlphaId);
        if(i>=dimofi(penAlphas))return false;
        C sample=ink(penStyle(marker).rgb,penAlphas[i]);
        box(g,18,y-8,16,16,8,sample,fg(50));
        stroke(g,W-89,y,W-53,y,sample,5);
        return true;
    }
    if(id==toolId+handCell-undoCell){handGlyph(g,26,y,c);return true;}
    if(id==toolId+libraryCell-undoCell){annotationLibraryGlyph(g,26,y,c);return true;}
    if(id>=toolId&&id<toolId+libraryCell-undoCell){
        static constexpr int icons[]={0xe7a7,0xe7e6,0xe790,0xe70f,0xe790,0xe75c,0xe8d2,0xe7a6,0xe7a8};
        static_assert(dimofi(icons)==libraryCell-undoCell);
        symbol(g,icons[id-toolId],26,y,15,c);return true;
    }
    return false;
}
static HMENU addPenGroup(HMENU parent,int id,const wchar_t* name){
    auto sub=CreatePopupMenu();
    if(!sub)return nullptr;
    MENUITEMINFOW item{sizeof(item)};
    item.fMask=MIIM_ID|MIIM_STRING|MIIM_SUBMENU;
    item.wID=id;
    item.dwTypeData=const_cast<wchar_t*>(name);
    item.hSubMenu=sub;
    if(InsertMenuItemW(parent,GetMenuItemCount(parent),TRUE,&item))return sub;
    DestroyMenu(sub);
    return nullptr;
}
static int pickPenOption(MainWindow* win,int cmd,POINT pt){
    auto tab=win->CurrentTab();
    auto& t=tab->tools;
    auto root=CreatePopupMenu();
    if(!root)return 0;
    auto menu=root;
    auto add=[&](int id,const wchar_t* name,bool checked=false,bool enabled=true){
        AppendMenuW(menu,MF_STRING|(checked?MF_CHECKED:0)|(enabled?0:MF_GRAYED),id,name);
    };
    const wchar_t* title=ui("Annotations","标注工具","Annotation tools");
    if(cmd==toolsCell){
        add(toolId,ui("Undo","撤销标注","Undo"),false,CanUndoAnnotation(tab->GetEngine()));
        add(toolId+redoCell-undoCell,ui("Redo","重做标注","Redo"),false,CanRedoAnnotation(tab->GetEngine()));
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        add(toolId+handCell-undoCell,ui("Hand tool","手形工具","Hand tool"),t.mode==handCell);
        add(textMarkId+t.textMark,textMarkLabel(t.textMark),t.mode==markerCell);
        add(toolId+2,ui("Text markup","文字标记与样式","Text markup & style"));
        add(toolId+3,ui("Draw","绘制","Draw"),t.mode==penCell);
        add(toolId+4,ui("Pen color","画笔样式","Pen options"));
        add(toolId+5,ui("Eraser","橡皮擦","Eraser"),t.mode==eraserCell);
        add(toolId+6,ui("&Free Text","添加文字","Add text"),t.mode==writeCell);
        add(toolId+shapeCell-undoCell,ui("Shapes","图形与便笺","Shapes and notes"),t.mode==shapeCell);
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        add(toolId+libraryCell-undoCell,ui("Annotations","管理标注","Manage annotations"));
    }else if(cmd==shapeCell){
        title=ui("Shapes","图形与便笺","Shapes and notes");
        const wchar_t* labels[]={ui("Arrow","箭头","Arrow"),ui("Line","直线","Line"),
            ui("Square","矩形","Rectangle"),ui("Circle","椭圆","Ellipse"),ui("&Text","便笺","Note")};
        auto selected=t.mode==shapeCell?t.shape:defaultShape();
        for(int i=0;i<dimof(labels);i++)add(shapeId+i,labels[i],selected==i);
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        add(toolId+penOptions-undoCell,ui("Pen color","线条样式","Line style"));
    }else if(cmd==markerOptions){
        title=ui("Text markup","文字标记与样式","Text markup & style");
        for(int i=0;i<dimofi(textMarks);i++)
            add(textMarkId+i,textMarkLabel(i),t.textMark==i,i==0||HasPermission(Perm::CopySelection));
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        menu=addPenGroup(menu,markerStyleId,ui("Highlight color","荧光笔样式","Highlighter options"));
    }else title=ui("Draw","绘制","Draw");
    if(menu&&(cmd==markerOptions||cmd==penOptions)){
        bool marker=cmd==markerOptions;
        auto brush=penStyle(marker);
        const auto& tones=marker?markerTones:penTones;
        const auto& sizes=marker?markerSizes:penSizes;
        for(int i=0;i<dimofi(tones);i++){
            auto& tone=tones[i];
            add((marker?markerColorId:penColorId)+i,ui(tone.name,tone.zh,tone.name),tone.rgb==brush.rgb);
        }
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        for(int i=0;i<dimofi(sizes);i++){
            auto label=std::to_wstring(sizes[i])+L" pt";
            add((marker?markerSizeId:penSizeId)+i,label.c_str(),sizes[i]==brush.width);
        }
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        auto percent=[](int alpha){return std::to_wstring((alpha*100+127)/255)+L"%";};
        std::wstring label=ui("Opacity","不透明度");
        label+=L"  "+percent(brush.opacity);
        if(auto opacity=addPenGroup(menu,opacityMenuId,label.c_str())){
            for(int i=0;i<dimofi(penAlphas);i++){
                int alpha=penAlphas[i];
                AppendMenuW(opacity,MF_STRING|(alpha==brush.opacity?MF_CHECKED:0),
                            (marker?markerAlphaId:penAlphaId)+i,percent(alpha).c_str());
            }
        }
    }
    int result=runFlyout(nullptr,win->hwndFrame,root,pt.x,pt.y,penMenu,title);
    DestroyMenu(root);
    // The nested menu loop can close the tab or reload its document.
    return result&&IsMainWindowValid(win)&&tab==win->CurrentTab()&&canMark(win)?result:0;
}

static void refreshMarks(WindowTab* tab,Annotation* restored=nullptr){
    auto win=tab->win;
    win->annotationUnderCursor=nullptr;
    if(tab->editAnnotsWindow){
        bool keepFocus=restored&&restored==tab->selectedAnnotation;
        UpdateAnnotationsList(tab->editAnnotsWindow);
        SetSelectedAnnotation(tab,restored,false,keepFocus?EditAnnotFocus::Preserve:EditAnnotFocus::List);
    }else tab->selectedAnnotation=nullptr;
    RefreshAnnotationPages(tab);
}
static void endGesture(MainWindow* win){
    auto& t=win->CurrentTab()->tools;
    if(t.mode==handCell&&win->mouseAction==MouseAction::Dragging)CancelDrag(win);
    bool selection=t.selecting;
    bool captured=selection||t.page;
    t.selecting=false;t.page=0;t.eraseBatch=0;t.stroke.Clear();
    if(selection){
        OnSelectionStop(win,0,0,true);
        win->mouseAction=MouseAction::None;
    }
    if(captured&&GetCapture()==win->hwndCanvas)ReleaseCapture();
    if(captured)InvalidateRect(win->hwndCanvas,nullptr,FALSE);
}
bool exitPen(MainWindow* win){
    auto tab=win->CurrentTab();
    if(!tab||!tab->tools.mode)return false;
    endGesture(win);
    if(tab->tools.mode==handCell&&tab->selectedAnnotation&&!tab->editAnnotsWindow)
        SetSelectedAnnotation(tab,nullptr);
    tab->tools.mode=0;
    InvalidateRect(win->hwndToolbar,nullptr,FALSE);
    return true;
}
bool replayMark(MainWindow* win,bool redo){
    if(!canMark(win))return false;
    if(win->annotationBeingDragged){CancelDrag(win);return true;}
    auto tab=win->CurrentTab();
    if(tab->tools.page||tab->tools.selecting){endGesture(win);return true;}
    Annotation* restored=nullptr;
    if(!ReplayAnnotation(tab->GetEngine(),redo,&restored))return false;
    refreshMarks(tab,restored);
    return true;
}
static Annotation* markSelection(WindowTab* tab,int index,const PaperTools::Brush& brush){
    if(!tab->win->showSelection||!tab->selectionOnPage)return nullptr;
    // Only the highlighter can mark an arbitrary rectangular selection.
    if(index&&(!HasPermission(Perm::CopySelection)||!tab->AsFixed()->textSelection->result.len))return nullptr;
    AnnotCreateArgs args{textMarks[index]};
    if(index==0)args.col=penColor(brush);
    else SetAnnotCreateArgs(args,nullptr);
    return MakeAnnotationsFromSelection(tab,&args);
}
static void rememberPenOption(int& field,int value){
    if(field==value)return;
    field=value;
    bool markerChanged=&field==&gGlobalPrefs->annotations.markerColor;
    ScheduleSaveSettings();
    for(auto win:gWindows){
        if(win->hwndToolbar)InvalidateRect(win->hwndToolbar,nullptr,FALSE);
        if(markerChanged&&win->showSelection)tickSelectionTools(win);
    }
}
static void choosePen(MainWindow* win,int cmd,POINT pt){
    if(!canMark(win))return;
    auto tab=win->CurrentTab();
    auto& t=tab->tools;
    if(cmd==toolsCell){
        int item=pickPenOption(win,cmd,pt);
        if(isTextMark(item))item=toolId+markerCell-undoCell;
        if(item<toolId||item>toolId+handCell-undoCell)return;
        cmd=undoCell+item-toolId;
    }
    if(cmd==undoCell||cmd==redoCell){replayMark(win,cmd==redoCell);return;}
    if(cmd==handCell&&t.mode==handCell){exitPen(win);return;}
    if(cmd==libraryCell){
        auto selected=tab->selectedAnnotation;
        exitPen(win);
        ShowEditAnnotationsWindow(tab,selected,EditAnnotFocus::List);return;
    }
    bool shape=cmd==shapeCell;
    if(shape){
        int item=pickPenOption(win,cmd,pt);
        if(!item)return;
        if(item==toolId+penOptions-undoCell){
            cmd=penOptions;
            if(t.mode!=shapeCell)t.shape=defaultShape();
        }else if(item>=shapeId&&item<=shapeId+PaperTools::Note){
            t.shape=(PaperTools::Shape)(item-shapeId);
            rememberPenOption(gGlobalPrefs->annotations.toolShape,t.shape);
        }else return;
    }
    bool choices=shape||cmd==markerOptions||cmd==penOptions;
    if(directMark(cmd)){
        int mark=cmd-firstMarkCell;
        choices=mark!=t.textMark;
        t.textMark=mark;
        cmd=markerCell;
    }
    if(cmd==markerOptions||cmd==penOptions){
        int item=pickPenOption(win,cmd,pt);
        if(!item)return;
        auto& a=gGlobalPrefs->annotations;
        bool marker=cmd==markerOptions;
        int color=item-(marker?markerColorId:penColorId);
        int size=item-(marker?markerSizeId:penSizeId);
        int alpha=item-(marker?markerAlphaId:penAlphaId);
        if(color>=0&&color<dimofi(markerTones))
            rememberPenOption(marker?a.markerColor:a.penColor,(marker?markerTones:penTones)[color].rgb);
        else if(size>=0&&size<dimofi(markerSizes))
            rememberPenOption(marker?a.markerWidth:a.penWidth,(marker?markerSizes:penSizes)[size]);
        else if(alpha>=0&&alpha<dimofi(penAlphas))
            rememberPenOption(marker?a.markerOpacity:a.penOpacity,penAlphas[alpha]);
        else if(!marker||!isTextMark(item))return;
        if(marker)t.textMark=isTextMark(item)?item-textMarkId:0;
        cmd=marker?markerCell:shape?shapeCell:penCell;
    }
    endGesture(win);
    SetFocus(win->hwndFrame);
    if(tab->hideAnnotations)SendMessageW(win->hwndFrame,WM_COMMAND,CmdShowAnnotations,0);
    if(cmd==markerCell&&markSelection(tab,t.textMark,penStyle(true))){
        t.mode=0;
    }else{
        t.mode=(!choices&&t.mode==cmd)?0:cmd;
        if(t.mode==handCell){
            win->annotationUnderCursor=nullptr;
            win->DeleteToolTip();
            RemoveNotificationsForGroup(win->hwndCanvas,kNotifAnnotation);
        }
        if(t.mode&&win->showSelection)DeleteOldSelectionInfo(win,true);
        if(t.mode&&tab->selectedAnnotation)SetSelectedAnnotation(tab,nullptr);
    }
    InvalidateRect(win->hwndToolbar,nullptr,FALSE);
    InvalidateRect(win->hwndCanvas,nullptr,FALSE);
}

static void eraseAlong(WindowTab* tab,Point to){
    auto& t=tab->tools;
    // Mouse-up at the same spot must not erase the mark underneath a single click.
    if(t.eraseBatch&&to.x==t.last.x&&to.y==t.last.y)return;
    auto dm=tab->AsFixed();
    auto engine=tab->GetEngine();
    if(!t.eraseBatch)t.eraseBatch=NextAnnotationBatch(engine);
    float dx=(float)(to.x-t.last.x),dy=(float)(to.y-t.last.y);
    int samples=std::max(1,(int)ceilf(sqrtf(dx*dx+dy*dy)/4.f));
    bool changed=false;
    for(int i=1;i<=samples;i++){
        Point pt{t.last.x+px(dx*i/samples),t.last.y+px(dy*i/samples)};
        int page=dm->GetPageNoByPoint(pt);
        if(!dm->ValidPageNo(page))continue;
        auto center=dm->CvtFromScreen(pt,page);
        float radius=DpiScale(tab->win->hwndCanvas,5)/std::max(.01f,dm->GetZoomReal(page));
        auto hit=FindErasableAnnotation(engine,page,center,radius);
        if(!hit)continue;
        changed|=DeleteAnnotation(hit,t.eraseBatch);
    }
    t.last=to;
    if(changed)refreshMarks(tab);
}

static void addPoint(WindowTab* tab,Point pt){
    auto& t=tab->tools;
    auto dm=tab->AsFixed();
    auto bounds=dm->GetPageInfo(t.page)->pageOnScreen;
    if(bounds.dx<=0||bounds.dy<=0)return;
    pt.x=std::clamp(pt.x,bounds.x,bounds.x+bounds.dx-1);
    pt.y=std::clamp(pt.y,bounds.y,bounds.y+bounds.dy-1);
    if(t.stroke.Size()&&pt.x==t.last.x&&pt.y==t.last.y)return;
    if(t.mode==shapeCell&&!t.stroke.empty()){
        PointF start=t.stroke[0];
        if(t.stroke.Size()<2)t.stroke.Append(start);
        t.stroke[1]=PointF{(float)pt.x,(float)pt.y};
        int pad=px((9+t.brush.width*5)*dm->GetZoomReal(t.page))+3;
        RECT dirty{std::min({(int)start.x,t.last.x,pt.x})-pad,std::min({(int)start.y,t.last.y,pt.y})-pad,
                   std::max({(int)start.x,t.last.x,pt.x})+pad,std::max({(int)start.y,t.last.y,pt.y})+pad};
        t.last=pt;
        InvalidateRect(tab->win->hwndCanvas,&dirty,FALSE);
        return;
    }
    t.stroke.Append(PointF{(float)pt.x,(float)pt.y});
    int pad=3+px(t.brush.width*dm->GetZoomReal(t.page)/2);
    RECT dirty{std::min(t.last.x,pt.x)-pad,std::min(t.last.y,pt.y)-pad,
               std::max(t.last.x,pt.x)+pad,std::max(t.last.y,pt.y)+pad};
    t.last=pt;
    InvalidateRect(tab->win->hwndCanvas,&dirty,FALSE);
}
}
#include "MoSelectionTools.inl"
namespace Mo {
void paintStroke(MainWindow* win,HDC dc,const RECT& dirty){
    auto tab=win->CurrentTab();
    if(!tab||tab->tools.stroke.empty())return;
    auto& t=tab->tools;
    auto dm=tab->AsFixed();
    if(!dm||!dm->ValidPageNo(t.page))return;
    auto bounds=dm->GetPageInfo(t.page)->pageOnScreen;
    G g(dc);prep(g,1);
    g.SetClip(gp::Rect(dirty.left,dirty.top,dirty.right-dirty.left,dirty.bottom-dirty.top));
    g.SetClip(gp::Rect(bounds.x,bounds.y,bounds.dx,bounds.dy),gp::CombineModeIntersect);
    auto color=ink(t.brush.rgb,t.brush.opacity);
    float size=std::max(.5f,t.brush.width*dm->GetZoomReal(t.page));
    gp::Pen pen(color,size);
    pen.SetLineCap(gp::LineCapRound,gp::LineCapRound,gp::DashCapRound);
    pen.SetLineJoin(gp::LineJoinRound);
    if(t.mode==shapeCell){
        if(t.stroke.Size()<2)return;
        auto a=t.stroke[0],b=t.stroke[1];
        float x=std::min(a.x,b.x),y=std::min(a.y,b.y),dx=b.x-a.x,dy=b.y-a.y;
        if(t.shape==PaperTools::Rectangle)g.DrawRectangle(&pen,x,y,fabsf(dx),fabsf(dy));
        else if(t.shape==PaperTools::Ellipse)g.DrawEllipse(&pen,x,y,fabsf(dx),fabsf(dy));
        else {
            g.DrawLine(&pen,a.x,a.y,b.x,b.y);
            if(t.shape==PaperTools::Arrow){
                float length=std::max(.1f,hypotf(dx,dy));
                float k=std::min(length*.5f,std::max(6.f,4*size))/length;
                P ends[]={{b.x-k*(dx+dy*.55f),b.y-k*(dy-dx*.55f)},{b.x,b.y},
                          {b.x-k*(dx-dy*.55f),b.y-k*(dy+dx*.55f)}};
                g.DrawLines(&pen,ends,3);
            }
        }
        return;
    }
    std::vector<P> points;
    points.reserve(t.stroke.Size()+1);
    for(auto pt:t.stroke)points.emplace_back(pt.x,pt.y);
    if(points.size()==1)points.emplace_back(points[0].X+.06f,points[0].Y);
    g.DrawLines(&pen,points.data(),(int)points.size());
}
static void finishStroke(WindowTab* tab){
    auto& t=tab->tools;
    auto dm=tab->AsFixed();
    int page=t.page;
    if(!dm->ValidPageNo(page)||t.stroke.empty()){endGesture(tab->win);return;}
    if(t.mode==shapeCell){
        float dx=t.last.x-t.stroke[0].x,dy=t.last.y-t.stroke[0].y;
        bool line=t.shape==PaperTools::Line||t.shape==PaperTools::Arrow;
        float threshold=3*scale(tab->win->hwndCanvas);
        if(t.stroke.Size()<2||(line?hypotf(dx,dy):std::min(fabsf(dx),fabsf(dy)))<threshold){
            endGesture(tab->win);return;
        }
    }
    for(auto& pt:t.stroke)pt=dm->CvtFromScreen(Point{px(pt.x),px(pt.y)},page);
    if(t.stroke.Size()==1)t.stroke.Append(PointF{t.stroke[0].x+.06f,t.stroke[0].y});
    AnnotCreateArgs args{AnnotationType::Ink};
    if(t.mode==shapeCell){
        args.annotType=t.shape==PaperTools::Rectangle?AnnotationType::Square:
            t.shape==PaperTools::Ellipse?AnnotationType::Circle:AnnotationType::Line;
        args.arrow=t.shape==PaperTools::Arrow;
        args.endPoint=&t.stroke[1];
    }else{
        args.stroke=t.stroke.LendData();
        args.strokeSize=t.stroke.Size();
    }
    args.borderWidth=t.brush.width;
    args.col=penColor(t.brush);
    auto created=EngineMupdfCreateAnnotation(tab->GetEngine(),page,t.stroke[0],&args);
    endGesture(tab->win);
    if(created)refreshMarks(tab);
}
static void writeAt(WindowTab* tab,int page,Point pt,bool note){
    auto dm=tab->AsFixed();
    auto pos=dm->CvtFromScreen(pt,page);
    auto bounds=dm->GetPageInfo(page)->page;
    pos.x=std::clamp(pos.x,bounds.x,bounds.x+std::max(0.f,bounds.dx-(note?20:200)));
    pos.y=std::clamp(pos.y,bounds.y,bounds.y+std::max(0.f,bounds.dy-(note?20:40)));
    AnnotCreateArgs args{note?AnnotationType::Text:AnnotationType::FreeText};
    SetAnnotCreateArgs(args,nullptr);
    args.borderWidth=0;
    if(!note)args.content=(TempStr)local("Type here","在此输入文字","Type here");
    auto a=EngineMupdfCreateAnnotation(tab->GetEngine(),page,pos,&args);
    if(!a)return;
    refreshMarks(tab);
    exitPen(tab->win);
    ShowEditAnnotationsWindow(tab,a,EditAnnotFocus::Edit);
}
bool penInput(MainWindow* win,UINT msg,WPARAM wp,LPARAM lp){
    auto tab=win->CurrentTab();
    if(tab&&quickInput(tab,msg,wp,lp))return true;
    if(!tab||!tab->tools.mode||tab->tools.mode==handCell)return false;
    auto& t=tab->tools;
    auto dm=win->AsFixed();
    if(!dm)return false;
    if(msg==WM_CANCELMODE||msg==WM_CAPTURECHANGED){
        if(t.page||t.selecting)endGesture(win);
        return false;
    }
    if(!canMark(win))return false;
    if(msg==WM_SETCURSOR&&LOWORD(lp)==HTCLIENT){
        if(t.mode==markerCell&&t.textMark)return false;
        SetCursor(LoadCursorW(nullptr,t.mode==writeCell?IDC_IBEAM:IDC_CROSS));
        return true;
    }
    if(t.page&&(msg==WM_MOUSEWHEEL||msg==WM_MOUSEHWHEEL))return true;
    Point pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    if(msg==WM_LBUTTONDOWN||msg==WM_LBUTTONDBLCLK){
        if(win->mouseAction!=MouseAction::None||IsShiftPressed())return false;
        int page=dm->GetPageNoByPoint(pt);
        if(!dm->ValidPageNo(page))return false;
        if(tab->hideAnnotations)return false;
        SetFocus(win->hwndFrame);
        win->annotationUnderCursor=nullptr;
        bool note=t.mode==shapeCell&&t.shape==PaperTools::Note;
        if(t.mode==writeCell||note){writeAt(tab,page,pt,note);return true;}
        t.brush=penStyle(t.mode==markerCell);
        if(t.mode==markerCell&&HasPermission(Perm::CopySelection)&&dm->IsOverText(pt)&&!IsCtrlPressed()){
            win->dragStartPending=false;
            win->dragStart=pt;
            t.selecting=true;
            OnSelectionStart(win,pt.x,pt.y,wp);
            return true;
        }
        // Leave blank-page panning and Ctrl+drag to the canvas for text-only tools.
        if(t.mode==markerCell&&t.textMark)return false;
        t.page=page;t.last=pt;
        SetCapture(win->hwndCanvas);
        if(t.mode==eraserCell)eraseAlong(tab,pt);else addPoint(tab,pt);
        return true;
    }
    if(t.selecting&&msg==WM_LBUTTONUP){
        t.selecting=false;
        OnSelectionStop(win,pt.x,pt.y,false);
        win->mouseAction=MouseAction::None;
        markSelection(tab,t.textMark,t.brush);
        return true;
    }
    if(!t.page)return false;
    if(msg==WM_MOUSEMOVE||msg==WM_LBUTTONUP){
        if(t.mode==eraserCell)eraseAlong(tab,pt);else addPoint(tab,pt);
        if(msg==WM_LBUTTONUP){
            if(t.mode==eraserCell)endGesture(win);
            else finishStroke(tab);
        }
        return true;
    }
    return false;
}
}
