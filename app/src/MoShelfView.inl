// Native home canvas: the shelf reuses its DPI grid, animated links and type.
namespace Mo::Shelf {
static void books(G& g, float x, float y, C color) {
    box(g, x-8, y-7, 3.6f, 14, 1, color);
    box(g, x-3, y-5, 3.6f, 12, 1, color);
    auto state = g.Save();
    g.TranslateTransform(x+5, y);
    g.RotateTransform(-16);
    box(g, -2, -7, 4, 14, 1, color);
    g.Restore(state);
}
static void emptyArt(G& g, float x, float y) {
    auto& c = colors();
    auto state = g.Save();
    g.TranslateTransform(x, y);
    gp::SolidBrush disk(ink(c.sky, 122));
    g.FillEllipse(&disk, -47.f, -45.f, 94.f, 94.f);
    gp::SolidBrush sun(ink(c.sun, 211));
    g.FillEllipse(&sun, 24.f, -41.f, 18.f, 18.f);
    spark(g, -53, -11, 6, ink(c.accent, 128));
    spark(g, 55, 6, 4, ink(c.accent, 130));
    box(g, -61, 24, 122, 5, 2.5f, ink(c.accent, 70));
    auto volume = [&](float left, float height, float width, unsigned color, float rotation) {
        auto s = g.Save();
        g.TranslateTransform(left, 24);
        g.RotateTransform(rotation);
        box(g, 0, -height, width, height, 3, ink(color));
        box(g, 3, -height+6, width-6, 2.5f, 1, ink(0xffffff, 180));
        box(g, 3, -9, width-6, 2, 1, ink(0xffffff, 135));
        g.Restore(s);
    };
    volume(-34, 48, 14, c.button, 0);
    volume(-18, 60, 16, blend(c.button, c.sky, 99), 0);
    volume(0, 40, 11, c.sun, 0);
    volume(29, 51, 14, blend(c.button, c.ridge, 142), -19);
    g.Restore(state);
}
static void folderIcon(G& g, float x, float y) {
    const auto& c = colors();
    box(g, x, y+6, 19, 16, 4, ink(c.button));
    box(g, x, y+10, 42, 29, 5, ink(c.button));
    box(g, x+4, y+13, 34, 17, 3, ink(c.tile));
    box(g, x, y+17, 42, 23, 5, ink(blend(c.sky, c.button, 83)));
    box(g, x+7, y+24, 13, 2.5f, 1, ink(0xffffff, 210));
}

// Work in physical pixels so that the preview stays crisp at fractional DPI.
// Keep the page proportions intact, including landscape manuals and spreads.
static void paintCover(G& g, const Rect& r, float dpi, Cover* slot, gp::Bitmap* icon = nullptr) {
    const auto& c = colors();
    auto state = g.Save();
    g.ResetTransform();
    float l=(float)r.x, t=(float)r.y, w=(float)r.dx, h=(float)r.dy;
    float cx=l+w/2, cy=t+h/2;
    auto ground = blend(c.tile,c.accent,(schemeIndex()&1)?24:17);
    gp::SolidBrush clear(ink(c.tile));
    g.FillRectangle(&clear,r.x,r.y,r.dx,r.dy);
    box(g,l,t,w,h,10*dpi,ink(ground));
    // Decoding can finish during a slide, before the first visible fade
    // frame. Retain the placeholder until the cover actually replaces it.
    float a=slot && slot->image ? std::clamp(slot->fade.val(),0.f,1.f) : 0.f;
    if (slot && !icon && a<1) {
        float ph=h*.79f, pw=ph*.70f;
        auto alpha=[&](int strength){return (int)roundf(strength*(1-a));};
        box(g,cx-pw/2,cy-ph/2,pw,ph,3*dpi,ink(c.tile,alpha(176)),ink(c.accent,alpha(30)));
        box(g,cx-pw*.29f,cy-ph*.25f,pw*.58f,2*dpi,dpi,ink(c.accent,alpha(46)));
        box(g,cx-pw*.18f,cy-ph*.14f,pw*.36f,2*dpi,dpi,ink(c.accent,alpha(35)));
    }
    if (!slot) {
        g.TranslateTransform(cx,cy);
        float scale=std::min(1.45f*dpi,h/58);
        g.ScaleTransform(scale,scale);
        folderIcon(g,-21,-23);
    } else if (a>0) {
        auto image = slot->image.get();
        int iw=image->GetWidth(), ih=image->GetHeight();
        float scale=std::min((w-20*dpi)/iw,(h-17*dpi)/ih);
        int dx=std::max(1,int(roundf(iw*scale))), dy=std::max(1,int(roundf(ih*scale)));
        int x=int(roundf(cx-dx*.5f)), y=int(roundf(cy-dy*.5f+(3*(1-a)-.7f)*dpi));
        // Short, diffuse contact shadow. No colored overlay on the page.
        for (int k=4; k>=1; --k) {
            float d=k*dpi;
            box(g,x-d,y-d*.48f,dx+d*2,dy+d*2,2*dpi+d,ink(0x181024,int(a*(k==1?22:8))));
        }
        box(g,x-.65f*dpi,y-.65f*dpi,dx+1.3f*dpi,dy+1.3f*dpi,2*dpi,ink(c.fg,int(35*a)));
        gp::GraphicsPath clip;
        shape(clip,(float)x,(float)y,(float)dx,(float)dy,1.6f*dpi);
        g.SetClip(&clip,gp::CombineModeIntersect);
        g.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        gp::ImageAttributes attr;
        attr.SetWrapMode(gp::WrapModeTileFlipXY);
        if (a<1) {
            gp::ColorMatrix opacity{};
            opacity.m[0][0]=opacity.m[1][1]=opacity.m[2][2]=opacity.m[4][4]=1;
            opacity.m[3][3]=a;
            attr.SetColorMatrix(&opacity);
        }
        g.DrawImage(image,gp::Rect(x,y,dx,dy),0,0,iw,ih,gp::UnitPixel,&attr);
    } else if (icon) {
        int size=(int)roundf(std::min(52*dpi,h*.7f));
        g.SetInterpolationMode(gp::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
        g.DrawImage(icon,int(roundf(cx-size*.5f)),int(roundf(cy-size*.5f)),size,size);
    }
    g.Restore(state);
}

// Reuse the same clock and hover compositing as the group rail. The buffer
// gets only the changing cover rectangles, never a relayout on each frame.
static bool tickCovers(MainWindow* win, HDC out) {
    auto& v = *win->shelf;
    bool more=false;
    for (auto& slot : v.covers) {
        if (!slot || !slot->image || (slot->fade.to && !slot->fade.start) ||
            slot->link<0 || slot->link>=win->staticLinks.Size()) continue;
        if (!out) return animate(win->hwndCanvas,0x4d51);
        if (GetUpdateRect(win->hwndCanvas,nullptr,FALSE)) return true;
        slot->fade.move(1);
        if (!slot->fade.running()) slot->fade.move(1,true);
        else more=true;
        G g(win->buffer->hdcBuffer);
        g.SetPageUnit(gp::UnitPixel);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        paintCover(g,slot->area,v.rail.dpi,slot.get());
        win->staticLinks.At(slot->link)->dirty=true;
    }
    return more;
}
// Advance all layers together. The canvas buffer always contains the final
// composite (including hover), so restoring the previous hover never erases
// the marker or flashes the unselected state.
static void paintRail(MainWindow* win, G& g) {
    auto& a = win->shelf->rail;
    auto& c = colors();
    const float l = a.left, w = a.width, h = a.step-4;
    double now = frameTime();
    a.moving = a.mark.running(now);
    bool fade = a.fading && a.moving;
    if (a.selected >= 0 && !fade)
        box(g,l,a.top+a.pill.val(),w,h,10,ink(c.active));
    for (int j=0; j<(int)a.rows.size(); ++j) {
        auto& r = a.rows[j];
        float t = a.top+j*a.step, cy = t+h/2;
        auto link = win->staticLinks.At(r.link);
        auto hover = [&](StaticLink* target) {
            float value = target->tint.val();
            target->dirty = target->tint.running();
            a.moving |= target->dirty;
            return value;
        };
        float selected = r.tint.val(), hot = hover(link);
        if (fade && selected>0) box(g,l,t,w,h,10,ink(c.active,int(255*selected+.5f)));
        if (hot>0) box(g,l,t,w,h,10,ink(c.accent,int(22*hot*(1-selected))));
        int weight = int(255*selected+.5f);
        auto iconInk = ink(blend(c.low,c.accent,weight));
        if (r.id == -2) books(g,l+20,cy,iconInk);
        else if (r.id == -1) symbol(g,0xe8b7,l+20,cy,15,iconInk);
        else {
            unsigned shades[] = {c.accent,c.sun,0x589e93,0x7295c8,0xba7994};
            float radius = 4+.6f*selected;
            box(g,l+20-radius,cy-radius,radius*2,radius*2,radius,ink(shades[r.id%dimof(shades)]));
            float more = hover(win->staticLinks.At(r.more));
            if (more>0) box(g,l+w-32,cy-15,30,30,8,ink(c.accent,int(38*more)));
            symbol(g,0xe712,l+w-17,cy,14,ink(blend(c.low,c.accent,int(255*more))));
        }
        textBlock(g,ToWStrTemp(link->tooltip),l+36,t,w-(r.id<0?41:69),h,13,
                  ink(blend(c.fg,c.accent,weight)),TextTint);
    }
    if (a.selected >= 0) {
        auto mark = a.mark.at(now);
        box(g,l+1,a.top+mark.top+(h-16)/2,3,16+mark.bottom-mark.top,1.5f,ink(c.accent));
    }
}

// Use the home hover clock and present only the narrow group strip, not all
// the document icons, file names, or hit targets on the shelf.
static bool tickRail(MainWindow* win,HDC out) {
    auto& a = win->shelf->rail;
    if (a.rows.empty() || a.rows.back().link >= win->staticLinks.Size()) return false;
    if (!out) return a.moving;
    if (!a.moving) {
        bool dirty = false;
        for (auto& r : a.rows) {
            if (win->staticLinks.At(r.link)->dirty || (r.more>=0 && win->staticLinks.At(r.more)->dirty)) {
                dirty = true;
                break;
            }
        }
        if (!dirty) return false;
    }
    HWND h = win->hwndCanvas;
    if (GetUpdateRect(h,nullptr,FALSE)) return true;
    float s = a.dpi;
    int x = int(floorf(a.left*s))-1, y = int(floorf(a.top*s))-1;
    int w = int(ceilf((a.left+a.width)*s))-x+1;
    int ht = int(ceilf((a.top+a.rows.size()*a.step-4)*s))-y+1;
    HDC dc = win->buffer->hdcBuffer;
    FillRect(dc, Rect(x,y,w,ht), ink(colors().tile).ToCOLORREF());
    {
        G g(dc);
        g.SetPageUnit(gp::UnitPixel);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.ScaleTransform(s,s);
        paintRail(win,g);
    }
    BitBlt(out,x,y,w,ht,dc,x,y,SRCCOPY);
    return a.moving;
}

template <class Link>
static void paint(MainWindow* win, G& g, float W, float H, float dpi, Link link) {
    auto& v = *win->shelf;
    auto& c = colors();
    auto dim = ink(c.low), main = ink(c.fg), accent = ink(c.accent);
    auto tile = ink(c.tile), edge = ink(c.fg, (schemeIndex() & 1) ? 33 : 21);
    bool narrow = W < 700, tiny = W < 550;
    // Snap the same inset to physical pixels on all four sides, including at 150% DPI.
    float insetPx = roundf(std::clamp(std::min(W*.03f,H*.043f),14.f,32.f)*dpi);
    float x = insetPx/dpi, y = x, right = W-x;
    float rail = tiny ? 116.f : narrow ? 142.f : std::clamp(W*.175f,154.f,205.f);
    float pad = std::min(26.f,x), body = x+rail+pad, available = right-body;
    float top = y + (H < 515 ? 53.f : 66.f), bottom = H-y;
    v.divider = (int)((body-pad*.5f)*dpi);
    auto hit = [&](Action id, int i, float left, float t, float w, float h, float radius, const char* tip = nullptr) {
        auto item = link(left,t,w,h,str::FormatTemp("<s.%d.%d>", int(id), i),tip);
        item->radius = radius;
        return item;
    };
    auto icon = [&](Action id, int i, float l, float t, int glyph, const char* tip, bool fill = false) {
        hit(id,i,l,t,30,30,8,tip);
        if (fill) box(g,l,t,30,30,8,tile,edge);
        symbol(g,glyph,l+15,t+15,14,dim);
    };
    auto pager = [&](bool groups, float mid, float t, int page, int pages) {
        if (pages <= 1) return;
        float span = groups ? 48.f : 62.f;
        if (page) icon(groups ? GroupsPrev : Prev,0,mid-span-15,t,0xe76b,local("Previous page","上一页"),true);
        if (page+1 < pages) icon(groups ? GroupsNext : Next,0,mid+span-15,t,0xe76c,local("Next page","下一页"),true);
        wstring n = std::to_wstring(page+1) + L" / " + std::to_wstring(pages);
        text(g,n.c_str(),mid-span+15,t,2*span-30,30,12,dim,false,true,true);
    };
    auto& anchors=win->homeAnchors;
    auto backTip=win->TabCount()>1 ? local("Back to previous tab","返回上一个标签页") : local("Back to home","返回主页");
    anchors.back=hit(Back,0,x,y,36,36,10,backTip)->rect;
    anchors.rail=Rect((int)insetPx,(int)roundf(top*dpi),(int)roundf(rail*dpi),(int)roundf((bottom-top)*dpi));
    anchors.cards.Clear();
    box(g,x,y,36,36,10,tile,edge);
    symbol(g,0xe72b,x+18,y+18,16,main);
    text(g,ui("Bookshelf","书架"),x+49,y-2,130,40,23,main,true);
    auto add = [&](bool folder, float l, float w) {
        auto caption = folder ? local("Add folders","添加文件夹") : local("Add files","添加文件");
        auto col = folder ? accent : ink(0xffffff);
        hit(folder ? Folders : Files,0,l,y,w,36,10,caption);
        box(g,l,y,w,36,10,folder ? tile : ink(c.button),folder ? edge : ink(0,0));
        symbol(g,folder ? 0xe8b7 : 0xe710,l+(w<50?w/2:20),y+18,15,col);
        if (w>=50) text(g,ToWStrTemp(caption),l+30,y,w-40,36,13,col,true,true);
    };
    float bw = tiny ? 36.f : 112.f, fw = tiny ? 36.f : 126.f;
    add(true,right-bw-10-fw,fw);
    add(false,right-bw,bw);

    // Groups stay visible when paging through long shelves. Keep All pinned.
    const auto& groups = *gGlobalPrefs->shelfGroups;
    float inset = tiny ? 5.f : 8.f;
    box(g,x,top,rail,bottom-top,16,tile,edge);
    text(g,ui("Groups","分组"),x+inset+9,top+10,rail-55,30,13,dim,true);
    icon(NewGroup,0,x+rail-inset-30,top+10,0xe710,local("New group","新建分组"));
    float step = H < 515 ? 38.f : 43.f, first = top+50;
    int slots = std::max(1, (int)((bottom-first-9)/step)-1);
    if (slots < groups.Size()+1) slots = std::max(1,(int)((bottom-first-43)/step)-1);
    v.groupCapacity = slots;
    v.groupPages = (groups.Size()+slots)/slots;
    v.groupPage = std::clamp(v.groupPage,0,v.groupPages-1);
    auto& a = v.rail;
    int firstIndex = v.groupPage*slots-1;
    int count = 1+std::min(slots,groups.Size()-firstIndex);
    bool reset = a.page!=v.groupPage || a.step!=step || a.dpi!=dpi || count!=(int)a.rows.size() ||
                 (count>1 && a.rows[1].id!=firstIndex) || win->liveResize || !motion();
    a.left=x+inset; a.top=first; a.width=rail-2*inset; a.step=step; a.dpi=dpi; a.page=v.groupPage;
    a.rows.resize(count);
    int selected = -1;
    for (int j=0; j<count; ++j) {
        int i = j ? firstIndex+j-1 : -2;
        auto label = i == -2 ? local("All items","全部") : i == -1 ? local("Ungrouped","未分组") : groups.At(i);
        if (v.all ? i == -2 : i == -1 ? v.group.empty() : i >= 0 && str::EqI(label,v.group.c_str())) selected=j;
        float t = first+j*step, h = step-4;
        auto& r = a.rows[j];
        r.id = i;
        r.more = -1;
        // The small ellipsis wins hit testing over the enclosing group row.
        if (i>=0) {
            r.more = win->staticLinks.Size();
            hit(GroupMenu,i,a.left+a.width-32,t+h/2-15,30,30,8,local("Group options","分组选项"))->shelfRow=true;
        }
        r.link = win->staticLinks.Size();
        hit(Group,i,a.left,t,a.width,h,10,label)->shelfRow=true;
    }
    if (reset || a.selected!=selected) {
        bool slide = !reset && a.selected>=0 && selected>=0 && animate(win->hwndCanvas,0x4d51);
        // A neighboring highlight glides. For distant targets only the two
        // real choices fade; the elastic bar still travels the full distance.
        a.fading = slide && (abs(a.selected-selected)>1 || (a.fading && a.mark.running(frameTime())));
        a.pill.move(selected*step,!slide || a.fading);
        a.mark.move(selected*step,slide,frameTime());
        for (int j=0; j<count; ++j) a.rows[j].tint.move(j==selected?1.f:0.f,!slide);
        a.selected = selected;
    }
    paintRail(win,g);
    pager(true,x+rail/2,bottom-40,v.groupPage,v.groupPages);
    auto title = v.all ? ui("All items","全部") : v.group.empty() ? ui("Ungrouped","未分组") : ToWStrTemp(v.group.c_str());
    float labelX = body;
    if (v.inFolder()) {
        icon(Up,0,body,top+2,0xe70e,local("Up one level","返回上一级"),true);
        labelX += 39;
        auto& location = v.trail.back().path;
        auto base = path::GetBaseNameTemp(location.c_str());
        title = ToWStrTemp(*base ? base : location.c_str());
    }
    float sw = available < 430 ? 36.f : shelfSortWidth();
    float sortLeft = right-sw;
    if (v.inFolder()) icon(Refresh,0,sortLeft-39,top+2,0xe72c,local("Refresh","刷新"),true);
    hit(Sort,0,sortLeft,top,sw,34,9,local("Sort by","排序方式"));
    box(g,sortLeft,top,sw,34,9,tile,edge);
    symbol(g,0xe8cb,sortLeft+18,top+17,14,accent);
    if (sw>40) {
        text(g,sortName(v.sort()),sortLeft+34,top,sw-58,34,12.5f,main);
        symbol(g,0xe70d,right-16,top+17,10,dim);
    }
    wstring heading = title;
    if (!v.loading && !v.failed) heading += L"  ·  " + std::to_wstring(v.rows.size());
    text(g,heading.c_str(),labelX,top,sortLeft-labelX-(v.inFolder()?46:9),34,16,main,true);
    float gridY = top+49, gridH = bottom-gridY;
    if (v.rows.empty()) {
        v.covers.clear();
        v.page() = 0;
        anchors.cards.Append(Rect((int)roundf(body*dpi),(int)roundf(gridY*dpi),
                                  (int)roundf(available*dpi),(int)roundf(gridH*dpi)));
        v.pages = 1;
        box(g,body,gridY,available,gridH,16,ink(c.tile,172),edge);
        bool art = gridH>206;
        float cy = gridY+gridH*.48f+(art?44:0);
        if (art) emptyArt(g,body+available/2,cy-67);
        const wchar_t* titleText = v.loading ? ui("Reading folder…","正在读取文件夹…") :
            v.failed ? ui("Folder unavailable","无法访问此文件夹") :
            v.inFolder() ? ui("No supported documents","这里没有可阅读的文件") :
            v.all ? ui("Your bookshelf is empty","书架还是空的") : ui("This group is empty","这个分组还是空的");
        text(g,titleText,body+10,cy-12,available-20,30,17,main,true,true);
        auto hint = v.failed ? ui("Check the path and try refreshing","请检查路径或设备连接后刷新") :
            v.inFolder() ? ui("Only folders and supported files appear here","仅显示文件夹和支持的文档") :
            ui("Drop files or folders here to add links","把文件或文件夹拖到这里，添加本地链接");
        if (!v.loading) textBlock(g,hint,body+14,cy+15,available-28,44,13,dim,TextCenter|TextWrap);
        return;
    }

    float gap = narrow ? 10.f : 14.f;
    int cols = std::max(1,(int)((available+gap)/(158+gap)));
    float minCard = H < 515 ? 142.f : 173.f;
    int rows = std::max(1,(int)((gridH+gap)/(minCard+gap)));
    bool paged = (int)v.rows.size() > cols*rows;
    if (paged) rows = std::max(1,(int)((gridH+gap-42)/(minCard+gap)));
    int capacity = rows*cols;
    v.pages = ((int)v.rows.size()+capacity-1)/capacity;
    v.page() = std::clamp(v.page(),0,v.pages-1);
    float w = (available-(cols-1)*gap)/cols;
    float h = std::min(226.f,(gridH-(paged?42:0)-(rows-1)*gap)/rows);
    int visible = std::min(capacity,(int)v.rows.size()-v.page()*capacity);
    // Preserve previews and in-flight work when a sort, group change or
    // insertion moves a book. Release anything no longer on this page.
    auto previous=std::move(v.covers);
    v.covers.resize(visible);
    for (int j=0; j<visible; ++j) {
        int i = v.page()*capacity+j;
        const auto& item = v.rows[i];
        float l = body+(j%cols)*(w+gap), t = gridY+(j/cols)*(h+gap);
        box(g,l,t+2,w,h,14,ink(c.fg,6));
        box(g,l,t,w,h,14,tile,edge);
        icon(More,i,l+w-38,t+h-44,0xe712,local("More options","更多操作"));
        int index=win->staticLinks.Size();
        anchors.cards.Append(hit(Open,i,l,t,w,h,14,item.path.c_str())->rect);
        auto& slot=v.covers[j];
        Rect stage(int(roundf((l+6)*dpi)),int(roundf((t+6)*dpi)),int(roundf((w-12)*dpi)),int(roundf((h-64)*dpi)));
        gp::Bitmap* fallback=nullptr;
        if (!item.folder()) {
            if (j<(int)previous.size() && previous[j] && previous[j]->path==item.path) {
                slot=std::move(previous[j]);
            } else {
                for (auto& book : previous) {
                    if (book && book->path==item.path) {
                        slot=std::move(book);
                        break;
                    }
                }
            }
            if (!slot) {
                slot=std::make_shared<Cover>();
                slot->path=item.path;
            }
            slot->area=stage;
            slot->link=index;
            if (slot->ready && !slot->image) fallback=v.icons.get(item.format,(int)roundf(52*dpi));
        }
        paintCover(g,stage,dpi,slot.get(),fallback);
        wstring name=item.name;
        size_t dot=name.rfind(L'.');
        wstring format;
        if (!item.folder() && dot!=wstring::npos && dot>0) {
            format=name.substr(dot+1);
            CharUpperBuffW(format.data(),(DWORD)format.size());
            name.resize(dot);
        }
        text(g,name.c_str(),l+13,t+h-55,w-52,25,14,main,true);
        const wchar_t* detail = nullptr;
        if (!v.inFolder() && !item.group.empty()) detail = ToWStrTemp(item.group.c_str());
        else if (item.folder()) detail = ui("Folder","文件夹");
        else {
            auto parent = path::GetDirTemp(item.path.c_str());
            auto leaf = path::GetBaseNameTemp(parent);
            detail = ToWStrTemp(*leaf ? leaf : parent);
        }
        float moreX=l+13;
        if (!format.empty()) {
            float tagW=std::max(31.f,format.size()*7.4f+11);
            box(g,moreX,t+h-26,tagW,16,4,ink(c.accent,24));
            text(g,format.c_str(),moreX,t+h-26,tagW,16,10,accent,true,true,true);
            moreX+=tagW+7;
        }
        text(g,detail,moreX,t+h-29,l+w-40-moreX,21,12,dim);
    }
    queueCovers(win);
    pager(false,body+available/2,bottom-30,v.page(),v.pages);
}
} // namespace Mo::Shelf
