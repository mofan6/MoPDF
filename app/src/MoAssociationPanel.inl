// MoPDF file association picker. Checking a tile is reversible until Apply or OK.
namespace Mo {
static HWND associationWindow=nullptr;

struct AssociationPanel {
    using Mask=Assoc::Selection;
    static constexpr float W=754,H=536;
    enum { firstFile=Assoc::Groups, selectAll=firstFile+Assoc::count, clearAll, toggleGroup,
           systemDefaults, applyChanges, accept, cancel, closeButton, items };
    HWND h=nullptr;
    Assoc::State saved=Assoc::readState();
    Mask selected=saved.registered, available=Assoc::available(IsEnginePsAvailable())|selected;
    Mask groups[Assoc::Groups]{};
    gp::RectF rects[items]{};
    std::unique_ptr<gp::Bitmap> icons[Assoc::count];
    int group=0,hot=-1,down=-1,focus=-1;
    bool keyboard=false,refresh=false;
    enum Notice { Hint, Applying, Applied, Confirm, Locked, Cancelled, Failed, LaunchFailed } notice=Hint;
    struct Submission {
        HWND owner;
        Mask selection;
        bool close;
        DWORD result{};
        Assoc::State state{};
    };
    Submission* pending=nullptr; // Owned by the worker until its UI completion runs.
    HoverItems<items> over,pressed;
    BookmarkBar bar;
    Spring checks[Assoc::count];

    static int total(Mask set){
        int n=0;
        for(;set;set&=set-1)++n;
        return n;
    }
    AssociationPanel(){
        for(int i=0;i<Assoc::count;++i){
            groups[Assoc::types[i].group]|=available&Assoc::bit(i);
            checks[i].duration=145;
            checks[i].move((selected&Assoc::bit(i))?1.f:0.f,true);
        }
        for(int i=0;i<Assoc::Groups;++i)rects[i]={22,104.f+i*52,168,44};
        rects[selectAll]={W-238,16,78,32};rects[clearAll]={W-154,16,78,32};
        rects[closeButton]={W-53,16,32,32};
        rects[toggleGroup]={W-155,66,131,32};
        rects[systemDefaults]={21,H-61,212,38};
        rects[applyChanges]={W-330,H-61,110,38};
        rects[accept]={W-210,H-61,88,38};rects[cancel]={W-112,H-61,88,38};
        layout();
    }
    float ratio()const{return float(ClientRect(h).dx)/W;}
    Mask unconfirmed()const{return saved.registered&~saved.defaults;}
    void layout(){
        const int n=total(groups[group]);
        const int rows=std::max(1,(n+2)/3);
        const float dy=312.f/rows;
        int remaining=n,row=0,col=0;
        for(int i=0;i<Assoc::count;++i){
            auto& r=rects[firstFile+i];
            r={};
            if(!(groups[group]&Assoc::bit(i)))continue;
            // Split a short final row across the available width. Seven
            // formats, for example, form three rows of 3, 2 and 2.
            const int rowsLeft=rows-row;
            const int columns=(remaining+rowsLeft-1)/rowsLeft;
            const float dx=526.f/columns;
            r={214+col*dx,104+row*dy,dx-10,dy-10};
            if(++col==columns){remaining-=columns;col=0;++row;}
        }
    }
    int hit(float x,float y)const{
        for(int k=0;k<items;++k)if(rects[k].Contains(x,y))return k;
        return -1;
    }
    void updateMotion(){
        bool running=bar.running(nowMs())||over.running()||pressed.running();
        for(auto& step:checks)if(step.running()){running=true;break;}
        if(running)animate(h,pulse);else stop(h,pulse);
        InvalidateRect(h,nullptr,FALSE);
    }
    void choose(Mask next){
        for(int i=0;i<Assoc::count;++i)if((selected^next)&Assoc::bit(i))
            checks[i].move((next&Assoc::bit(i))?1.f:0.f);
        selected=next;
        if(notice!=Failed)notice=Hint;
        updateMotion();
    }
    void changeGroup(int k){
        if(k==group)return;
        group=k;layout();bar.move(float(group*52),motion(),nowMs());updateMotion();
    }
    void launchDefaults(){
        refresh=true;
        if(!Assoc::openDefaults()){refresh=false;notice=LaunchFailed;}
        InvalidateRect(h,nullptr,FALSE);
    }
    static void complete(Submission* job){
        std::unique_ptr<Submission> release(job);
        if(associationWindow!=job->owner)return;
        auto a=(AssociationPanel*)GetWindowLongPtrW(job->owner,GWLP_USERDATA);
        if(!a||a->pending!=job)return;
        a->pending=nullptr;
        if(job->result==ERROR_CANCELLED)a->notice=Cancelled;
        else{
            a->saved=job->state;
            if(job->result==ERROR_BUSY)a->notice=Locked;
            else if(job->result!=ERROR_SUCCESS||a->saved.registered!=job->selection)a->notice=Failed;
            else a->notice=a->unconfirmed()?Confirm:Applied;
        }
        if(job->close&&a->notice==Applied)DestroyWindow(a->h);
        else InvalidateRect(a->h,nullptr,FALSE);
    }
    static void submit(Submission* job){
        ScopedOle shell;
        job->result=Assoc::request(job->owner,job->selection);
        if(job->result!=ERROR_CANCELLED)job->state=Assoc::readState();
        uitask::Post(MkFunc0(complete,job),"FileAssociations");
    }
    void save(bool close){
        if(pending)return;
        // An unchanged OK after Apply must never prompt for consent twice.
        if(selected==saved.registered&&notice!=Failed&&
           (!unconfirmed()||notice==Applied||notice==Confirm)){
            if(close)DestroyWindow(h);
            else{notice=unconfirmed()?Confirm:Applied;InvalidateRect(h,nullptr,FALSE);}
            return;
        }
        refresh=false;
        notice=Applying;
        pending=new Submission{h,selected,close};
        HANDLE worker=StartThread(MkFunc0(submit,pending),"MoPDFFileAssociations");
        if(worker)CloseHandle(worker);
        else{delete pending;pending=nullptr;notice=Failed;}
        InvalidateRect(h,nullptr,FALSE);
    }
    void activate(int k){
        if(k<0)return;
        if(k<firstFile){changeGroup(k);return;}
        if(k<selectAll){choose(selected^Assoc::bit(k-firstFile));return;}
        switch(k){
            case selectAll:choose(available);break;
            case clearAll:choose(0);break;
            case toggleGroup:choose((selected&groups[group])==groups[group]?selected&~groups[group]:selected|groups[group]);break;
            case applyChanges:case accept:save(k==accept);break;
            case systemDefaults:launchDefaults();break;
            case cancel:case closeButton:DestroyWindow(h);break;
        }
    }
    void key(WPARAM vk){
        if(vk==VK_ESCAPE){DestroyWindow(h);return;}
        if((vk=='A')&&(GetKeyState(VK_CONTROL)&0x8000)){choose(available);return;}
        if(vk==VK_RETURN||vk==VK_SPACE){
            if(focus>=0&&(keyboard||vk==VK_SPACE))activate(focus);
            else if(vk==VK_RETURN)activate(accept);
            return;
        }
        keyboard=true;
        if(vk==VK_TAB){
            int dir=GetKeyState(VK_SHIFT)&0x8000?-1:1;
            if(focus<0)focus=dir>0?-1:0;
            do{focus=(focus+items+dir)%items;}while(rects[focus].Width==0);
        }else if(vk>=VK_LEFT&&vk<=VK_DOWN){
            if(focus<0)focus=group;
            if(focus<firstFile){
                if(vk==VK_UP||vk==VK_DOWN){
                    focus=(focus+firstFile+(vk==VK_UP?-1:1))%firstFile;
                    changeGroup(focus);
                }else if(vk==VK_RIGHT){
                    for(int k=firstFile;k<selectAll;++k)if(rects[k].Width){focus=k;break;}
                }
            }else if(focus<selectAll){
                const auto& r=rects[focus];
                int next=hit(r.X+r.Width/2+(vk==VK_LEFT?-1:vk==VK_RIGHT?1:0)*(r.Width+10),
                             r.Y+r.Height/2+(vk==VK_UP?-1:vk==VK_DOWN?1:0)*(r.Height+10));
                if(next>=firstFile&&next<selectAll)focus=next;
                else if(vk==VK_LEFT)focus=group;
            }else if(focus>=applyChanges&&focus<=cancel&&(vk==VK_LEFT||vk==VK_RIGHT)){
                focus=applyChanges+(focus-applyChanges+(vk==VK_LEFT?2:1))%3;
            }
        }
        InvalidateRect(h,nullptr,FALSE);
    }
    // Read the PNG frame from the same multiresolution icon Explorer uses.
    // Decode once per visible format and preserve the straight alpha channel.
    gp::Bitmap* icon(int i,int size){
        auto& image=icons[i];
        if(image)return image.get();
        HMODULE module=GetModuleHandleW(nullptr);
        HRSRC dir=FindResourceW(module,MAKEINTRESOURCEW(Assoc::types[i].icon),RT_GROUP_ICON);
        auto data=dir?(BYTE*)LockResource(LoadResource(module,dir)):nullptr;
        if(!data)return nullptr;
        int id=LookupIconIdFromDirectoryEx(data,TRUE,size,size,LR_DEFAULTCOLOR);
        HRSRC frame=FindResourceW(module,MAKEINTRESOURCEW(id),RT_ICON);
        auto bytes=frame?(u8*)LockResource(LoadResource(module,frame)):nullptr;
        if(bytes)image.reset(BitmapFromDataWin({bytes,SizeofResource(module,frame)}));
        return image.get();
    }
    bool marked(int k)const{return keyboard&&focus==k;}
    void button(G& g,int k,const wchar_t* label,bool link=false){
        const auto& r=rects[k];
        float t=over.tint(k),p=pressed.tint(k);
        bool main=k==accept;
        C fill=link?violet(px(26*t+14*p)):main?
            ink(blend(colors().button,colors().fg,px(25*t+12*p))):
            ink(blend(colors().tile,colors().active,px(160*t+48*p)));
        C edge=marked(k)?(main?fg():violet()):main||link?ink(0,0):violet(px(36+80*t));
        box(g,r.X+p,r.Y+p,r.Width-p*2,r.Height-p*2,10,fill,edge);
        text(g,label,r.X,r.Y,r.Width,r.Height,13,link?violet():main?ink(0xffffff):fg(),false,true);
    }
    void drawFile(G& g,int i,float s){
        const int k=firstFile+i;
        const auto& r=rects[k];
        const auto& file=Assoc::types[i];
        float t=over.tint(k),p=pressed.tint(k),v=checks[i].val();
        float mid=r.Y+r.Height/2,cx=r.GetRight()-23,lift=t-p*2;
        bool isDefault=(saved.defaults&Assoc::bit(i))!=0;
        bool needsConfirm=(unconfirmed()&selected&Assoc::bit(i))!=0;
        box(g,r.X-lift,r.Y-lift,r.Width+lift*2,r.Height+lift*2,11,
            ink(blend(colors().tile,colors().active,px(170*v+60*t))),
            marked(k)?violet():ink(blend(colors().fg,colors().accent,px(255*std::max(t,v))),px(25+75*v+38*t)));
        float side=r.Height>120?60.f:r.Height>=72?42.f:34.f;
        int sz=px(side*s);
        if(auto image=icon(i,sz)){
            auto state=g.Save();g.ResetTransform();
            g.DrawImage(image,px((r.X+10)*s),px((mid-side/2)*s),sz,sz);
            g.Restore(state);
        }
        wchar_t tag[12]{};
        wcscpy_s(tag,file.ext+1);CharUpperBuffW(tag,(DWORD)wcslen(tag));
        float x=r.X+side+18;
        text(g,tag,x,mid-(isDefault||needsConfirm?23:14),cx-x-11,28,14,fg(),false,false,true);
        if(isDefault)text(g,ui("Default","已默认","Default"),x,mid+2,cx-x-11,19,11,violet());
        else if(needsConfirm)text(g,ui("Pending","待确认","Pending"),x,mid+2,cx-x-11,19,11,low());
        float d=8.3f+.55f*t-.9f*p;
        box(g,cx-d,mid-d,d*2,d*2,5,ink(colors().button,px(255*v)),
            ink(blend(colors().low,colors().button,px(255*v)),px(135+105*v)));
        if(v>.01f)symbol(g,0xe73e,cx,mid,10,ink(0xffffff,px(255*v)));
    }
    void draw(G& g){
        float s=ratio();
        g.ResetTransform();g.ScaleTransform(s,s);
        paintGlass(h,g,W,ClientRect(h).dy/s);
        symbol(g,0xe71b,35,32,19,violet());
        text(g,ui("File associations","文件关联","File associations"),55,10,210,44,20,fg());
        const std::wstring summary=std::wstring(ui("Selected","已选","Selected"))+L" "+std::to_wstring(total(selected))+
            L" / "+std::to_wstring(total(available))+L"    ·    "+ui("Default","已默认","Default")+L" "+std::to_wstring(total(saved.defaults));
        bool chinese=cn()||str::Eq(trans::GetCurrentLangCode(),"tw");
        text(g,summary.c_str(),chinese?155.f:242.f,12,chinese?336.f:268.f,42,13,low());
        button(g,selectAll,ui("Select all","全选","Select all"));
        button(g,clearAll,ui("Clear all","清空","Clear all"));
        box(g,W-53,16,32,32,10,violet(px(30*over.tint(closeButton))),marked(closeButton)?violet():ink(0,0));
        symbol(g,0xe711,W-37,32,13,low());
        stroke(g,24,61,W-24,61,rule(),.8f);
        const wchar_t* labels[]={ui("Documents","文档","Documents"),ui("Ebooks","电子书","Ebooks"),
            ui("Comics","漫画","Comics"),ui("Images","图片","Images"),
            ui("Advanced images","专业图像","Pro images"),ui("Text & web","文本与网页","Text & web")};
        const int glyphs[]={0xe8a5,0xe82d,0xe8f1,0xeb9f,0xe722,0xe8d2};
        text(g,ui("Categories","文件类型","Categories"),32,66,155,32,13,low());
        for(int i=0;i<Assoc::Groups;++i){
            const auto& r=rects[i];
            bool current=i==group;
            float t=over.tint(i);
            box(g,r.X,r.Y,r.Width,r.Height,10,current?active():violet(px(25*t)),marked(i)?violet():ink(0,0));
            symbol(g,glyphs[i],r.X+21,r.Y+22,16,current?violet():low());
            text(g,labels[i],r.X+38,r.Y,90,r.Height,13,current?violet():fg());
            std::wstring num=std::to_wstring(total(groups[i]&selected))+L"/"+std::to_wstring(total(groups[i]));
            text(g,num.c_str(),r.GetRight()-47,r.Y,44,r.Height,11,current?violet():low(),false,true,true);
        }
        auto span=bar.at(nowMs());
        box(g,22,115+span.top,3,22+span.bottom-span.top,1.5f,violet());
        text(g,labels[group],215,65,280,34,15,fg());
        button(g,toggleGroup,(selected&groups[group])==groups[group]?
            ui("Clear category","取消本组全选","Clear category"):ui("Select category","本组全选","Select category"),true);
        for(int i=0;i<Assoc::count;++i)if(groups[group]&Assoc::bit(i))drawFile(g,i,s);
        stroke(g,24,423,W-24,423,rule(),.8f);
        const wchar_t* status=nullptr;
        std::wstring details;
        switch(notice){
            case Hint:status=ui("Applying requests administrator approval. Windows may ask you to confirm existing defaults.",
                "应用时会请求管理员权限。已有默认应用的格式可能仍需在 Windows 中确认。");break;
            case Applying:status=ui("Requesting administrator approval and applying file associations…",
                "正在请求管理员权限并应用文件关联…");break;
            case Cancelled:status=ui("Approval cancelled. File associations have not changed.",
                "已取消授权，文件关联未更改。");break;
            case Applied:status=ui("File associations applied.","文件关联已应用。");break;
            case Confirm:{
                details=ui("Registered. Confirm in Windows Default Apps — ","已注册，请在「Windows 默认应用」中确认  ");
                Mask left=unconfirmed();
                for(int i=0,n=0;i<Assoc::count&&n<5;++i)if(left&Assoc::bit(i)){
                    if(n++)details+=L" · ";
                    std::wstring ext(Assoc::types[i].ext+1);
                    CharUpperBuffW(ext.data(),(DWORD)ext.size());
                    details+=ext;left&=~Assoc::bit(i);
                }
                if(left)details+=L"  +"+std::to_wstring(total(left));
                status=details.c_str();break;
            }
            case Locked:status=ui("Change the default app in Windows first, then apply again.",
                "部分格式仍默认用 MoPDF 打开，请先在 Windows 中更换默认应用，再点「立即应用」。");break;
            case Failed:status=ui("Some changes failed. Check your permissions and try again.",
                "部分格式未能应用，请检查当前用户权限后重试。");break;
            case LaunchFailed:status=ui("Open Windows Settings > Apps > Default apps to continue.",
                "请打开 Windows 设置中的「应用」→「默认应用」，选择 MoPDF。");break;
        }
        symbol(g,notice==Applied?0xe73e:0xe946,34,449,15,violet());
        text(g,status,51,431,W-76,36,13,notice==Hint?low():fg());
        const auto& link=rects[systemDefaults];
        box(g,link.X,link.Y,link.Width,link.Height,10,violet(px(25*over.tint(systemDefaults))),marked(systemDefaults)?violet():ink(0,0));
        symbol(g,0xe8a7,34,link.Y+19,15,violet());
        text(g,ui("Windows Default Apps","Windows 默认应用","Windows Default Apps"),51,link.Y,182,38,14,violet());
        button(g,applyChanges,pending?ui("Applying…","应用中…","Applying…"):ui("Apply","立即应用","Apply"));
        button(g,accept,notice==Confirm?ui("Done","完成","Done"):ui("OK","确定","OK"));
        button(g,cancel,ui("Cancel","取消","Cancel"));
    }
};

static LRESULT CALLBACK associationProc(HWND h,UINT m,WPARAM w,LPARAM l){
    if(m==WM_NCCREATE){
        auto a=(AssociationPanel*)((CREATESTRUCTW*)l)->lpCreateParams;
        a->h=h;SetWindowLongPtrW(h,GWLP_USERDATA,(LONG_PTR)a);
    }
    auto a=(AssociationPanel*)GetWindowLongPtrW(h,GWLP_USERDATA);
    if(!a)return DefWindowProcW(h,m,w,l);
    if(a->pending&&(m==WM_LBUTTONDOWN||m==WM_LBUTTONUP||m==WM_KEYDOWN||m==WM_CLOSE))return 0;
    switch(m){
        case WM_ERASEBKGND:return TRUE;
        case WM_PAINT:case WM_PRINTCLIENT:
            return render(h,m,w,[&](G& g,float,float,float){a->draw(g);});
        case WM_TIMER:if(w==pulse){a->updateMotion();return 0;}break;
        case WM_ACTIVATE:
            if(LOWORD(w)!=WA_INACTIVE&&a->refresh){
                a->refresh=false;
                a->saved=Assoc::readState();
                if(a->selected==a->saved.registered)
                    a->notice=a->unconfirmed()?AssociationPanel::Confirm:AssociationPanel::Applied;
                else a->notice=AssociationPanel::Hint;
                InvalidateRect(h,nullptr,FALSE);
            }
            break;
        case WM_MOUSEMOVE:case WM_MOUSELEAVE:case WM_LBUTTONDOWN:case WM_LBUTTONUP:{
            float s=a->ratio(),x=GET_X_LPARAM(l)/s,y=GET_Y_LPARAM(l)/s;
            int k=m==WM_MOUSELEAVE?-1:a->hit(x,y);
            if(m==WM_MOUSEMOVE)leave(h);
            if(k!=a->hot){a->over.change(a->hot,k);a->hot=k;a->updateMotion();}
            if(k>=0)SetCursor(LoadCursorW(nullptr,IDC_HAND));
            if(m==WM_LBUTTONDOWN){
                a->keyboard=false;a->focus=k;
                if(k<0&&y<58){
                    POINT pos{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ClientToScreen(h,&pos);
                    return SendMessageW(h,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(pos.x,pos.y));
                }
                if(k>=0){
                    a->pressed.change(a->down,k);a->down=k;SetCapture(h);
                    a->updateMotion();
                }
            }
            if(m==WM_LBUTTONUP){
                int was=a->down;
                if(GetCapture()==h)ReleaseCapture();
                if(was==k&&k>=0)a->activate(k);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            a->pressed.change(a->down,-1);a->down=-1;a->updateMotion();return 0;
        case WM_KEYDOWN:if(!(l&(1L<<30))||(w>=VK_LEFT&&w<=VK_DOWN))a->key(w);return 0;
        case WM_CLOSE:DestroyWindow(h);return 0;
        case WM_NCDESTROY:
            if(associationWindow==h)associationWindow=nullptr;
            stop(h,pulse);
            SetWindowLongPtrW(h,GWLP_USERDATA,0);delete a;break;
    }
    return DefWindowProcW(h,m,w,l);
}
void fileAssociations(MainWindow* win){
    showPreferenceSheet(associationWindow,win->hwndFrame,L"MoPDF.Associations",
        ui("File associations","文件关联","File associations"),associationProc,new AssociationPanel);
}
}
