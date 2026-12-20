bool RefreshHomeThumbnail(const char* path) {
    bool visible=false;
    for(auto win:gWindows){
        if(!win->IsCurrentTabAbout() || win->IsCurrentTabShelf())continue;
        for(auto link:win->staticLinks){
            if(!str::EqI(link->target,path))continue;
            RECT r=ToRECT(link->rect);
            InvalidateRect(win->hwndCanvas,&r,FALSE);
            visible=true;
            break;
        }
    }
    return visible;
}

namespace Mo {
// Read a single batch of visible PNGs off the paint path. Only the UI thread
// sees history entries. A reload or newly rendered thumbnail retires its ticket.
struct HomePreview {
    std::string file, png;
    u32 ticket;
    std::unique_ptr<RenderedBitmap> image;
};
using HomePreviews = std::vector<HomePreview>;
static void finishPreviews(HomePreviews* batch) {
    std::unique_ptr<HomePreviews> owned(batch);
    if(!gFileHistory.states)return;
    for(auto& item:*batch){
        auto fs=gFileHistory.FindByPath(item.file.c_str());
        if(!fs || fs->thumbnailRequest!=item.ticket || fs->thumbnail)continue;
        if(!gGlobalPrefs->rememberOpenedFiles || !gGlobalPrefs->showStartPage){
            fs->thumbnailRequest=0;
            continue;
        }
        // Keep misses marked so an absent or damaged PNG never loops on paint.
        if(!item.image || item.image->GetSize().IsEmpty())continue;
        fs->thumbnailRequest=0;
        if(RefreshHomeThumbnail(fs->filePath))fs->thumbnail=item.image.release();
    }
}
static void readPreviews(HomePreviews* batch) {
    {
        ScopedOle ole;
        for(auto& item:*batch)item.image.reset(LoadRenderedBitmap(item.png.c_str()));
    }
    uitask::Post(MkFunc0<HomePreviews>(finishPreviews,batch),"MoPDF:home-previews");
    AtomicIntDec(&gDangerousThreadCount);
}
static void queuePreviews(HomePreviews& items) {
    if(items.empty())return;
    auto batch=new HomePreviews(std::move(items));
    AtomicIntInc(&gDangerousThreadCount);
    auto thread=StartThread(MkFunc0<HomePreviews>(readPreviews,batch),"MoPDF:home-previews");
    if(thread)CloseHandle(thread);
    else {
        AtomicIntDec(&gDangerousThreadCount);
        for(auto& item:*batch){
            auto fs=gFileHistory.FindByPath(item.file.c_str());
            if(fs && fs->thumbnailRequest==item.ticket)fs->thumbnailRequest=0;
        }
        delete batch;
    }
}
}

// Home layout for MoPDF. The old document history, permissions and activation
// paths are reused; no PDF contents are sent to a web service.
void DrawHomePage(MainWindow* win,HDC dc) {
    using namespace Mo;
    DeleteVecMembers(win->staticLinks);
    HWND hwnd=win->hwndCanvas;
    auto rc=ClientRect(hwnd);
    bool cn=str::Eq(trans::GetCurrentLangCode(),"cn");
    bool dark=!IsLightColor(ThemeControlBackgroundColor());
    bool disk=CanAccessDisk();
    bool history=disk && HasPermission(Perm::SavePreferences) && gGlobalPrefs->rememberOpenedFiles;
    bool show=history && gGlobalPrefs->showStartPage;
    bool freq=gGlobalPrefs->homePageSortByFrequentlyRead;
    Vec<FileState*> files;
    bool shelf=win->IsCurrentTabShelf();
    if(show&&!shelf){
        if(freq)gFileHistory.GetFrequencyOrder(files);
        else gFileHistory.GetRecentlyOpenedOrder(files);
    }
    const int count=files.Size();
    float dpi=DpiGetForHwnd(hwnd)/96.f;
    float W=rc.dx/dpi,H=rc.dy/dpi;
    FillRect(dc,rc,ink(colors().panel).ToCOLORREF());
    G g(dc);g.SetPageUnit(gp::UnitPixel);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(gp::TextRenderingHintClearTypeGridFit);g.SetTextContrast(3);
    g.ScaleTransform(dpi,dpi);
    C card=ink(colors().tile);
    C main=ink(colors().fg),dim=ink(colors().low),accent=ink(colors().accent);
    C border=ink(colors().fg,dark?32:22);
    if(W<120||H<90)return;
    const float width=std::min(936.f,W-(W>680?104.f:40.f));
    const float x=(W-width)*.5f;
    // The regular layout needs 442 units above the first recent document,
    // 67 for its card and 12 for the bottom margin.
    bool compact=H<522;
    float y=compact?12.f:std::max(22.f,std::min((H-(count?620.f:510.f))*.34f,90.f));
    double now=Mo::frameTime();
    bool starting=!win->moIntroTime;
    if(starting)win->moIntroTime=now;
    // Finish the startup flock before presenting the home page as a still.
    if(win->homeSlide)win->moIntroTime=std::min(win->moIntroTime,now-610.);
    float intro=Mo::motion()?ease((now-win->moIntroTime)/610.0):1.f;
    if(intro<1&&!shelf){
        if(!GetPropW(hwnd,L"Mo.HomeTick")){
            if(Mo::animate(hwnd,0x4d50))SetPropW(hwnd,L"Mo.HomeTick",(HANDLE)1);
        }
    }else if(RemovePropW(hwnd,L"Mo.HomeTick"))Mo::stop(hwnd,0x4d50);
    auto link=[&](float l,float t,float w,float h,const char* dest,const char* tip=nullptr){
        int index=win->staticLinks.Size();
        Rect rect((int)(l*dpi+.5f),(int)(t*dpi+.5f),(int)(w*dpi+.5f),(int)(h*dpi+.5f));
        auto item=new StaticLink(rect,dest,tip);
        if(index==win->moHovered)item->tint.move(1,true);
        win->staticLinks.Append(item);
        return item;
    };
    if(shelf){
        Shelf::paint(win,g,W,H,dpi,link);
        return;
    }
    auto chip=[&](float cx,float cy,int glyph,const char* dest,const char* label){
        link(cx-18,cy-18,36,36,dest,label);
        box(g,cx-18,cy-18,36,36,10,card,border);
        symbol(g,glyph,cx,cy,16,main);
    };
    monogram(g,x,y,36);
    text(g,L"MoPDF",x+47,y-1,115,38,24,main,true,false,true);
    win->homeAnchors.chip={};
    if(width>400 && Shelf::allowed()){
        float w=cn?124.f:148.f,l=x+width-90-w;
        auto launch=link(l,y,w,36,"<mo.shelf>",local("Bookshelf   Ctrl + E","书架   Ctrl + E"));
        launch->radius=10;
        win->homeAnchors.chip=launch->rect;
        box(g,l,y,w,36,10,ink(colors().active),ink(colors().accent,44));
        Shelf::books(g,l+19,y+18,accent);
        text(g,ui("Bookshelf","书架"),l+35,y,w-93,36,13,accent,true);
        box(g,l+w-54,y+8,46,20,5,ink(colors().tile,193));
        text(g,L"Ctrl E",l+w-54,y+8,46,20,11.5f,accent,false,true,true);
    }
    if(width>255){
        chip(x+width-63,y+18,dark?0xe706:0xe708,"<mo.theme>",local("Select next theme","切换明暗主题","Toggle light and dark themes"));
        chip(x+width-18,y+18,0xe946,"<mo.about>",local("About MoPDF","关于 MoPDF","About MoPDF"));
    }
    y+=compact?48:62;
    float hh=compact?158.f:std::min(255.f,std::max(205.f,H*.318f));
    float pad=width>580?40.f:24.f;
    if(disk)link(x+pad, y+hh*.5f+20,cn?173.f:184.f,49,kLinkOpenFile);
    hero(hwnd,g,x,y,width,hh,intro,cn,disk,win->liveResize);
    if(starting)win->moIntroTime=Mo::frameTime();
    y+=hh+(compact?14:26);
    // These cards stay available even if file history has been disabled.
    int cols=width<304?1:3;
    float gap=14, cw=(width-(cols-1)*gap)/cols;
    float ch=compact?45.f:((count||cols==1)?54.f:82.f);
    const int glyphs[]={0xe713,0xe8a1,0xe765};
    const char* commands[]={"<mo.settings>","<mo.options>","<mo.keys>"};
    const wchar_t* titles[]={ui("&Settings","设置","Settings"),ui("&Options","阅读设置","Preferences"),
        ui("&Keyboard Shortcuts","快捷键","Keyboard")};
    const wchar_t* subs[]={ui("&Theme","主题配色与明暗模式","Themes and appearance"),
        ui("Default &Layout:","调整布局和缩放","Layout and zoom"),ui("&Help","查看常用操作","Browse shortcuts")};
    for(int j=0;j<3;++j){
        float l=x+(j%cols)*(cw+gap),t=y+(j/cols)*(ch+9);
        if(t+ch>H-3)break;
        link(l,t,cw,ch,commands[j]);
        float top=t;
        box(g,l,top+2,cw,ch,14,ink(0x0b1616,5));
        box(g,l,top,cw,ch,14,card,border);
        unsigned icons[]={colors().accent,blend(colors().accent,colors().fg,80),colors().accent};
        unsigned light[]={colors().accent,blend(colors().accent,colors().fg,80),colors().accent};
        float mid=top+ch/2;
        if(cw<153) {
            text(g,titles[j],l+3,mid-14,cw-6,28,13,ink(dark?light[j]:icons[j]),true,true);
            continue;
        }
        box(g,l+14,mid-17,34,34,10,ink(dark?light[j]:icons[j],dark?29:22));
        symbol(g,glyphs[j],l+31,mid,17,ink(dark?light[j]:icons[j]));
        bool sub=ch>70 && cw>=207;
        text(g,titles[j],l+60,mid-(sub?23:13),cw-80,26,14,main,true);
        if(sub)text(g,subs[j],l+60,mid+2,cw-85,21,12,dim);
        if(cw>205)symbol(g,0xe76c,l+cw-21,mid,11,dim);
    }
    y+=ch*(3/cols)+9*(3/cols-1)+(compact?15.f:31.f);
    if(y+24>H)return;
    text(g,freq?ui("Frequently Read","经常阅读","Most read"):ui("Recently Opened","最近打开","Recent files"),x,y,width/2,26,17,main,true);
    if(history && width>345){
        float right=x+width;
        if(show && count>0){
            link(right-145,y,100,26,"<mo.sort>");
            text(g,freq?ui("Recently Opened","按时间排序","By date"):ui("Frequently Read","按频率排序","By frequency"),right-145,y,100,26,12,accent,false,true);
        }
        chip(right-18,y+13,show?0xed1a:0xe7b3,show?kLinkHideList:kLinkShowList,show?local("Hide frequently read","隐藏列表","Hide list"):local("Show frequently read","显示列表","Show list"));
    }
    y+=42;
    if(y+39>H)return;
    if(count==0){
        float h=std::min(H-y-12,96.f);if(h<35)return;
        box(g,x,y,width,h,14,dark?ink(0xffffff,10):C(0x09000000u));
        if(h>68)symbol(g,show?0xe81c:0xe72e,W/2,y+h/2-14,21,dim);
        text(g,show?ui("Open a document...","打开的文档会显示在这里","Open a document to see it here"):
              ui("Show frequently read",history?"最近打开的文档已隐藏":"未启用阅读记录","Recent files are hidden"),
              x+5,y+h/2+(h>68?0:-13),width-10,26,13,dim,false,true);
        return;
    }
    int nc=width>600?2:1;
    float row=78;
    int rows=std::max(1,(int)((H-y-8)/row));
    float itemW=(width-(nc-1)*gap)/nc;
    int capacity=rows*nc;
    int pageTotal=(count+capacity-1)/capacity;
    win->moPage=std::max(0,std::min(win->moPage,pageTotal-1));
    if(pageTotal>1 && width>408){
        float left=x+width-258;
        if(win->moPage>0)chip(left,y-29,0xe76b,"<mo.page->",local("Previous Page","上一组","Previous"));
        if(win->moPage+1<pageTotal)chip(left+88,y-29,0xe76c,"<mo.page+>",local("Next Page","下一组","Next"));
        wchar_t n[36]{};
        swprintf_s(n,L"%d / %d",win->moPage+1,pageTotal);
        text(g,n,left+18,y-42,52,26,12,dim,false,true,true);
    }
    int maxShown=std::min(count-win->moPage*capacity,capacity);
    // A native thumbnail is blitted after GDI+ releases the backing DC.
    struct Thumb {RenderedBitmap* bmp; Rect dest;};
    Vec<Thumb> thumbs;
    HomePreviews previews;
    auto tabs=win->Tabs();
    for(int i=0;i<maxShown;i++){
        FileState* fs=files.At(i+win->moPage*capacity);
        float l=x+(i%nc)*(itemW+gap),t=y+(i/nc)*row;
        link(l,t,itemW,67,fs->filePath,fs->filePath);
        box(g,l,t,itemW,67,12,card,border);
        auto bmp=fs->thumbnail;
        if(!bmp&&!win->liveResize&&!fs->thumbnailRequest){
            static u32 ticket=0;
            if(auto png=GetThumbnailPathTemp(fs->filePath)){
                fs->thumbnailRequest=++ticket;
                previews.push_back({fs->filePath,png,ticket});
            }
        }
        if(bmp && bmp->GetSize().dx>0 && bmp->GetSize().dy>0){
            auto sz=bmp->GetSize();
            float k=std::min(37.f/sz.dx,45.f/sz.dy);
            float w=sz.dx*k,h=sz.dy*k;
            box(g,l+33-w/2-1,t+33-h/2-1,w+2,h+2,2,dim);
            thumbs.Append({bmp,Rect((int)((l+33-w/2)*dpi),(int)((t+33-h/2)*dpi),(int)(w*dpi),(int)(h*dpi))});
        }else{
            box(g,l+15,t+14,36,39,8,ink(0xfb6666,23));symbol(g,0xe8a5,l+33,t+33,19,ink(0xec5f56));
        }
        text(g,ToWStrTemp(path::GetBaseNameTemp(fs->filePath)),l+64,t+10,itemW-94,24,14,main,true);
        int pageNo=fs->pageNo;
        for (auto tab:tabs) {
            if (tab && tab->ctrl && tab->filePath && str::EqI(tab->filePath,fs->filePath)) {
                pageNo=tab->ctrl->CurrentPageNo();
                break;
            }
        }
        std::wstring page=ui("Page %s","第 %s 页");
        auto pos=page.find(L"%s");
        if(pos!=page.npos)page.replace(pos,2,std::to_wstring(std::max(1,pageNo)));
        else page+=L" "+std::to_wstring(std::max(1,pageNo));
        text(g,page.c_str(),l+64,t+34,itemW-91,22,12,dim);
        if(fs->isPinned)symbol(g,0xe718,l+itemW-21,t+32,13,accent);
    }
    HDC d=g.GetHDC();
    if(d){for(const auto& thumb:thumbs)thumb.bmp->Blit(d,thumb.dest);g.ReleaseHDC(d);}
    queuePreviews(previews);
}

