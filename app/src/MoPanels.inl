// Native tree model + input, animated document outline and favorites views.
namespace Mo {
// Keep only visible row geometry. The native tree commits immediately, while
// the same opening below the parent drives painting and pointer hit testing.
struct OutlineFold {
    struct Row {HTREEITEM item;RECT bounds;};
    std::vector<Row> closed,children;
    int anchor[2]{},gutter[2]{};
    Spring progress;
    HTREEITEM parent=nullptr;
    void reset(){parent=nullptr;}
    bool running()const{return parent&&progress.running();}
    void measure(HWND h,HTREEITEM node,bool expanded){
        auto& list=expanded?children:closed;
        list.clear();
        RECT p{},r{};
        int bottom=ClientRect(h).dy;
        if(!TreeView_GetItemRect(h,node,&p,TRUE)||p.bottom<=0||p.top>=bottom)return;
        anchor[expanded]=p.bottom;
        RECT rail=outlineGutter(h);
        gutter[expanded]=rail.right-rail.left;
        auto first=expanded?TreeView_GetNextVisible(h,node):TreeView_GetFirstVisible(h);
        for(auto it=first;it;it=TreeView_GetNextVisible(h,it)){
            if(!TreeView_GetItemRect(h,it,&r,TRUE)||r.top>=bottom||(expanded&&r.left<=p.left))break;
            list.push_back({it,r});
        }
    }
    template<class F>void rows(float t,F visit)const{
        int edge=anchor[0]+px((anchor[1]-anchor[0])*t);
        int gap=px((children.back().bounds.bottom-anchor[1])*t);
        for(auto& row:closed){
            RECT r=row.bounds;
            OffsetRect(&r,0,edge-anchor[0]+(r.top>=anchor[0]?gap:0));
            visit(row.item,r,r.bottom,0);
        }
        for(auto& row:children){
            RECT r=row.bounds;
            OffsetRect(&r,0,edge-anchor[1]);
            if(r.top>=edge+gap)break;
            // Let the next two rows soften at the moving edge. No per-row clocks.
            int reveal=edge+gap-r.top;
            int ramp=std::min(2*(r.bottom-r.top),children.back().bounds.bottom-row.bounds.top);
            int wash=px(255.f*std::max(0,ramp-reveal)/std::max(1,ramp));
            visit(row.item,r,std::min(r.bottom,LONG(edge+gap)),wash);
        }
    }
    bool sliding()const{return running()&&!closed.empty()&&!children.empty();}
    HTREEITEM hit(int y)const{
        HTREEITEM found=nullptr;
        rows(progress.val(),[&](HTREEITEM it,RECT r,int end,int){if(y>=r.top&&y<end)found=it;});
        return found;
    }
    void toggle(HWND h,HTREEITEM node,bool toc){
        bool wasOpen=(TreeView_GetItemState(h,node,TVIS_EXPANDED)&TVIS_EXPANDED)!=0;
        bool reverse=parent==node&&running();
        bool slide=toc&&motion();
        if(!reverse)progress.move(float(wasOpen),true);
        reset();
        if(slide)measure(h,node,wasOpen);
        if(toc){
            // Invalidate first so the control cannot scroll old pixels over the transition.
            InvalidateRect(h,nullptr,FALSE);
            TreeView_Expand(h,node,TVE_TOGGLE);
            if(slide)measure(h,node,!wasOpen);
        }
        parent=node;
        int n=std::min(10,(int)children.size());
        // Retarget using the old duration first so rapid reversals never jump.
        progress.move(float(!wasOpen));
        progress.duration=px((178+8*n)*std::max(.4f,fabsf(progress.to-progress.from)));
        if(running())animate(h,pulse);
    }
};
struct Outline {
    Surface scratch;
    bool header=false,toc=false;LabelWithCloseWnd* label=nullptr;HWND tree=nullptr;
    HTREEITEM hot=nullptr,selected=nullptr;Spring cursor,hover,open;
    OutlineFold fold;
    HoverTrack highlight;
    BookmarkBar selectionBar;
    struct RowShade {float y;Spring opacity{0,0,0,140};};
    std::vector<RowShade> shades;
    bool cursorOnly=false;
    float marker(float nativeLeft) const {return toc?nativeLeft+3.5f:std::max(23.f,nativeLeft-8.f);}
    // Leave 6 DIPs between the selection bar and the fully open chevron.
    static float arrowCenter(float base){return std::max(22.f,base);}
    void moveSelection(float y,float row,float height,bool moved,double now){
        // A sliding fill only makes sense between neighbors. On longer jumps
        // cross-fade the actual rows, keeping the elastic marker independent.
        bool glide=moved&&motion();
        if(!toc&&glide&&fabsf(cursor.val()-y)>row*5.f){
            float origin=std::clamp(y+(cursor.val()>y?row:-row),0.f,std::max(0.f,height-row));
            cursor.move(origin,true);
        }
        bool fade=toc&&glide&&(!shades.empty()||fabsf(cursor.to-y)>row+.5f);
        if(fade){
            if(shades.empty())shades.push_back({cursor.val(),{0,1,1,140}});
            bool found=false;
            for(auto& shade:shades){
                bool target=shade.y==y;
                shade.opacity.move(target?1.f:0.f);
                found|=target;
            }
            if(!found){
                shades.push_back({y});
                shades.back().opacity.move(1);
            }
        }else shades.clear();
        cursor.move(y,!glide||fade);
        if(toc)selectionBar.move(y,glide,now);
        if(cursor.running()||selectionBar.running(now))animate(tree,pulse);
    }
    void point(HWND h,HTREEITEM node,bool snap=false){
        if(!snap&&node==hot)return;
        RECT r{};
        if(node&&TreeView_GetItemRect(h,node,&r,FALSE)){
            float y=r.top/scale(h);
            highlight.show(y,snap||fabsf(highlight.position.value-y)>5*37.f);
            hot=node;
        }else{hot=nullptr;highlight.hide(snap);}
        if(highlight.running())animate(h,pulse);
        InvalidateRect(h,nullptr,FALSE);
    }
    void draw(HWND h,G& g,float W,float H,float s,const RECT& dirty,float previewWidth=0){
        g.Clear(ink(outlineBackground()));
        // During a drag, rasterize each title once at a stable width. Move
        // only its clip edge until the final layout restores exact ellipses.
        auto titleText=[&](const wchar_t* value,float x,float y,float w,float height,float em,C color,bool chosen){
            if(w<4)return;
            if(!previewWidth){text(g,value,x,y,w,height,em,color,chosen);return;}
            auto saved=g.Save();
            g.SetClip(gp::RectF(x,y,w,height),gp::CombineModeIntersect);
            float width=std::min(previewWidth,em*(2.f+1.25f*(float)wcslen(value)));
            text(g,value,x,y,width,height,em,color,chosen);
            g.Restore(saved);
        };
        if(header){
            box(g,13,10,28,28,9,active());
            symbol(g,toc?0xe8a4:0xe734,27,24,14,violet());
            wchar_t title[256]{};GetWindowTextW(h,title,256);
            titleText(cn()?(toc?L"文档目录":L"我的收藏"):title,50,0,W-120,H,14,fg(),true);
            int n=TreeView_GetCount(tree);
            if(n>0&&W>180){
                wchar_t count[24];swprintf_s(count,L"%d",n);
                text(g,count,W-86,0,42,H,12,low(),true,true,true);
            }
            if(!previewWidth)label->closeBtnPos=Rect(px((W-40)*s),px(10*s),px(28*s),px(28*s));
            box(g,W-40,10,28,28,9,violet(px(hover.val()*32)));
            symbol(g,0xe711,W-26,H*.5f,12,ink(blend(colors().low,colors().accent,px(255*hover.val()))));
            stroke(g,14,H-.5f,W-14,H-.5f,rule());return;
        }
        auto sel=TreeView_GetSelection(h);RECT r{};float row=TreeView_GetItemHeight(h)/s;
        double now=nowMs();
        highlight.position.advance(now);
        float strength=highlight.opacity.val(),bar=highlight.position.value;
        bool sliding=!previewWidth&&fold.sliding();
        float amount=fold.progress.val();
        if(sliding&&fold.gutter[0]!=fold.gutter[1]){
            W=(ClientRect(h).dx-fold.gutter[0]-px((fold.gutter[1]-fold.gutter[0])*amount))/s;
        }
        auto hoverRow=[&](float y){
            float stretch=std::min(1.f,fabsf(highlight.position.speed)/830.f);
            float inset=8+stretch+3*(1-strength);
            box(g,inset,y+3-1.5f*stretch,W-2*inset,row-6+3*stretch,10,violet(px(27*strength)));
        };
        auto selectRow=[&](float v,BookmarkBar::Span mark){
            if(shades.empty())box(g,8,v+3,W-16,row-6,10,active());
            else{
                for(auto& shade:shades)
                    box(g,8,shade.y+3,W-16,row-6,10,active(px(255*shade.opacity.val())));
                std::erase_if(shades,[](const RowShade& shade){return !shade.opacity.running()&&!shade.opacity.to;});
                if(shades.size()==1&&!shades.front().opacity.running())shades.clear();
            }
            box(g,9,mark.top+row*.25f,3,row*.5f+mark.bottom-mark.top,1.5f,violet());
        };
        if(!sliding&&strength>0)hoverRow(bar);
        if(!sliding&&sel&&TreeView_GetItemRect(h,sel,&r,FALSE)&&r.bottom>0&&r.top<H*s){
            float y=r.top/s;
            if(sel!=selected||cursor.to!=y){
                // Scroll and expansion can move the tree underneath the selection.
                // Stretch only between two rows in the same viewport.
                RECT old{};
                bool moved=selected&&sel!=selected&&cursor.to!=y&&
                           TreeView_GetItemRect(h,selected,&old,FALSE)&&old.top==px(cursor.to*s);
                moveSelection(y,row,H,moved,now);
                selected=sel;
            }
            float v=cursor.val();
            selectRow(v,toc?selectionBar.at(now):BookmarkBar::Span{v,v});
        }else{selected=nullptr;shades.clear();}
        int k=0;float intro=open.val();
        auto paintRow=[&](HTREEITEM node,RECT r,int end,int wash){
            if(end<=dirty.top||r.top>=dirty.bottom){++k;return;}
            float y=r.top/s,cy=y+row*.5f;
            bool chosen=node==sel;
            float t=sliding?(node==hot?strength:0.f):strength*std::max(0.f,1-fabsf(bar-y)/std::max(row,1.f));
            wchar_t title[1024]{};TVITEMW item{};item.hItem=node;item.mask=TVIF_TEXT|TVIF_PARAM|TVIF_STATE|TVIF_CHILDREN;
            item.pszText=title;item.cchTextMax=1024;item.stateMask=TVIS_EXPANDED;
            if(!TreeView_GetItem(h,&item))return;
            gp::GraphicsState clip{};
            if(end<r.bottom){
                clip=g.Save();
                g.SetClip(gp::RectF(0,y,W,(end-r.top)/s),gp::CombineModeIntersect);
            }
            if(sliding&&t>0)hoverRow(y);
            if(sliding&&chosen)selectRow(y,{y,y});
            float dx=(1-intro)*(-12-std::min(k++,8)*1.3f);
            float base=marker(r.left/s),left=base+dx;
            bool top=!TreeView_GetParent(h,node);
            if(item.cChildren){
                auto save=g.Save();
                float turn=node==fold.parent&&fold.running()?amount:float((item.state&TVIS_EXPANDED)!=0);
                g.TranslateTransform(arrowCenter(base)+dx+1.8f*t*(1-turn),cy+1.4f*t*turn);g.RotateTransform(90.f*turn);
                chevron(g,0,0,chosen?violet():low(),.9f+.2f*t);
                g.Restore(save);
            }
            else if(!toc)symbol(g,0xe734,left,cy,12,violet());
            else{
                float rad=2+1.1f*t;
                box(g,left-rad,cy-rad,2*rad,2*rad,rad,chosen?violet():
                    ink(blend(colors().low,colors().accent,px(255*t)),125+px(130*t)));
            }
            int page=toc&&item.lParam?((TocItem*)item.lParam)->pageNo:0;
            float tail=16;
            if(page>0&&W>155){
                wchar_t num[24];swprintf_s(num,L"%d",page);float tw=std::max(24.f,7.5f*wcslen(num)+6);
                tail=tw+20;
                if(t>0)box(g,W-tail+4,cy-9,tw,18,7,violet(px(24*t)));
                text(g,num,W-tail+4,y,tw,row,11.5f,chosen?violet():low(),chosen,true,true);
            }
            // A fitting title doesn't need a new DirectWrite bitmap for each
            // extra pixel of sidebar width. Keep the full clipping width for
            // long titles so the ellipsis still follows the page-number column.
            float em=top?13.f:12.5f;
            float width=std::min(W-base-tail-17, em*(2.f+1.25f*(float)wcslen(title)));
            titleText(title,left+14,y,width,row,em,chosen?violet():fg(top?231:197),chosen);
            if(wash){
                gp::SolidBrush veil(ink(outlineBackground(),wash));
                g.FillRectangle(&veil,0.f,y,W,row);
            }
            if(end<r.bottom)g.Restore(clip);
        };
        if(sliding)fold.rows(amount,paintRow);
        else for(auto node=TreeView_GetFirstVisible(h);node;node=TreeView_GetNextVisible(h,node)){
            if(!TreeView_GetItemRect(h,node,&r,TRUE)||r.top>=dirty.bottom)break;
            paintRow(node,r,r.bottom,0);
        }
    }
};
static LRESULT CALLBACK outlineProc(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR id,DWORD_PTR p){
    auto a=(Outline*)p;
    if(m==WM_ERASEBKGND)return TRUE;
    if(m==WM_PAINT||m==WM_PRINTCLIENT){
        RECT dirty{};
        if(m!=WM_PAINT||!GetUpdateRect(h,&dirty,FALSE))GetClientRect(h,&dirty);
        return render(h,m,w,[&](G& g,float W,float H,float s){
            RECT rail=a->header?RECT{}:outlineGutter(h);
            if(IsRectEmpty(&rail)){a->draw(h,g,W,H,s,dirty);return;}
            if(dirty.left<rail.left)a->draw(h,g,rail.left/s,H,s,dirty);
            else g.Clear(ink(outlineBackground()));
            drawOutlineRail(h,g,s);
        },&a->scratch);
    }
    if(m==WM_SHOWWINDOW&&w&&!a->header){a->open.move(0,true);a->open.move(1);Mo::animate(h,pulse);}
    if(m==WM_MOUSEMOVE||m==WM_MOUSELEAVE){
        if(m==WM_MOUSEMOVE)leave(h);
        if(a->header){
            bool inside=m==WM_MOUSEMOVE&&a->label->closeBtnPos.Contains(Point(GET_X_LPARAM(l),GET_Y_LPARAM(l)));
            if(a->hover.to!=float(inside)){
                a->hover.move(inside?1.f:0.f);
                if(a->hover.running())Mo::animate(h,pulse);
                InvalidateRect(h,nullptr,FALSE);
            }
        }else{
            TVHITTESTINFO hit{};hit.pt={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
            auto item=m==WM_MOUSELEAVE?nullptr:a->fold.sliding()?a->fold.hit(hit.pt.y):TreeView_HitTest(h,&hit);
            a->point(h,item);
        }
    }
    if(m==WM_TIMER&&w==pulse){
        double now=nowMs();
        a->highlight.position.advance(now);
        bool other=a->highlight.running()||a->hover.running()||a->open.running()||a->fold.running();
        bool moving=a->cursor.running()||a->selectionBar.running(now);
        if(!other&&!moving)Mo::stop(h,pulse);
        // During reading, repaint just the rows crossed by the selection.
        if(!other&&a->cursorOnly&&a->selected){
            float s=scale(h);
            RECT dirty{};GetClientRect(h,&dirty);
            float top=std::min(a->cursor.from,a->cursor.to),bottom=std::max(a->cursor.from,a->cursor.to);
            for(auto& shade:a->shades){
                top=std::min(top,shade.y);
                bottom=std::max(bottom,shade.y);
            }
            if(a->toc){
                top=std::min(top,a->selectionBar.from.top);
                bottom=std::max(bottom,a->selectionBar.from.bottom);
            }
            dirty.top=px(top*s);
            dirty.bottom=px(bottom*s)+TreeView_GetItemHeight(h);
            InvalidateRect(h,&dirty,FALSE);
        }else InvalidateRect(h,nullptr,FALSE);
        a->cursorOnly=moving&&!other;
        return 0;
    }
    // Invalidate BEFORE the native tree moves its pixels. Otherwise Windows
    // can stretch the last scanline of a clipped row across the exposed strip.
    // Thumb drags change TVGN_FIRSTVISIBLE directly, without a WM_VSCROLL.
    // Asking to reveal an already visible row must not clear its hover fill.
    if(a->toc&&!a->header&&m==TVM_ENSUREVISIBLE){
        RECT row{};
        if(TreeView_GetItemRect(h,(HTREEITEM)l,&row,FALSE)&&row.top>=0&&row.bottom<=ClientRect(h).dy)
            return DefSubclassProc(h,m,w,l);
    }
    bool scroll=!a->header&&(m==WM_MOUSEWHEEL||m==WM_VSCROLL||m==TVM_ENSUREVISIBLE||
                            (m==TVM_SELECTITEM&&w==TVGN_FIRSTVISIBLE));
    if(scroll)InvalidateRect(h,nullptr,FALSE);
    if(scroll||(!a->header&&(m==WM_KEYDOWN||m==TVM_EXPAND||m==TVM_DELETEITEM||m==WM_SIZE||m==WM_SHOWWINDOW))){
        if(a->hot||a->highlight.opacity.val()>0)a->point(h,nullptr,true);
        if(m==TVM_DELETEITEM)a->selected=nullptr;
        a->fold.reset();
    }
    if((m==WM_LBUTTONDOWN||(a->toc&&m==WM_LBUTTONDBLCLK))&&!a->header){
        TVHITTESTINFO hit{};hit.pt={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if(a->fold.sliding()){
            auto visible=a->fold.hit(hit.pt.y);
            RECT row{};
            if(!visible||!TreeView_GetItemRect(h,visible,&row,FALSE))return 0;
            hit.pt.y=(row.top+row.bottom)/2;
            l=MAKELPARAM(hit.pt.x,hit.pt.y);
        }
        auto node=TreeView_HitTest(h,&hit);
        bool toggle=node&&(hit.flags&TVHT_ONITEMBUTTON);
        if(node&&a->toc){
            RECT bounds{};
            float s=scale(h);
            toggle=TreeView_GetItemRect(h,node,&bounds,TRUE)&&TreeView_GetChild(h,node)&&
                   (fabsf(hit.pt.x/s-a->arrowCenter(a->marker(bounds.left/s)))<=9.f||
                    (m==WM_LBUTTONDBLCLK&&(hit.flags&TVHT_ONITEMLABEL)));
        }
        if(toggle){
            a->fold.toggle(h,node,a->toc);
            a->point(h,node,true);
            if(a->toc)return 0;
        }else if(a->toc&&(hit.flags&TVHT_ONITEMBUTTON)){
            // The hidden native expander is in the left margin.
            return 0;
        }
    }
    if(m==WM_NCDESTROY){RemoveWindowSubclass(h,outlineProc,id);delete a;}
    auto result=DefSubclassProc(h,m,w,l);
    if(m==TVM_SELECTITEM||m==WM_LBUTTONUP||m==WM_VSCROLL||m==WM_MOUSEWHEEL||m==WM_KEYDOWN||m==TVM_EXPAND)
        InvalidateRect(h,nullptr,FALSE);
    return result;
}
void mountOutline(LabelWithCloseWnd* l,HWND tree){
    if(!l||!tree||!l->hwnd)return;
    DWORD_PTR prior=0;
    for(HWND h:{l->hwnd,tree}){
        if(GetWindowSubclass(h,outlineProc,42,&prior))continue;
        auto a=new Outline;a->header=h!=tree;a->tree=tree;a->label=l;a->toc=l->cmdId==IDC_TOC_LABEL_WITH_CLOSE;
        a->open.move(1,true);SetWindowSubclass(h,outlineProc,42,(DWORD_PTR)a);
        if(h==tree){
            mountScroll(h,ScrollOwner::Outline);
            SetWindowPos(h,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE);
            TreeView_SetItemHeight(h,DpiScale(h,37));
            TreeView_SetIndent(h,DpiScale(h,a->toc?12:24));
        }
    }
    InvalidateRect(l->hwnd,nullptr,FALSE);
}
}
#include "MoMenu.inl"
