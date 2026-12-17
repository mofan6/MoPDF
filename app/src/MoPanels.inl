// Native tree model + input, animated document outline and favorites views.
namespace Mo {
struct Outline {
    Surface scratch;
    bool header=false,toc=false;LabelWithCloseWnd* label=nullptr;HWND tree=nullptr;
    HTREEITEM hot=nullptr,selected=nullptr,branch=nullptr;Spring cursor,hover,open,twist;
    HoverTrack highlight;
    BookmarkBar selectionBar;
    bool expanding=false,cursorOnly=false;
    // Reserve the leading inset for the selection bar even at depth zero.
    float marker(float nativeLeft) const {return toc?nativeLeft+3.5f:std::max(23.f,nativeLeft-8.f);}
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
        if(strength>0){
            float stretch=std::min(1.f,fabsf(highlight.position.speed)/830.f);
            float inset=8+stretch+3*(1-strength);
            box(g,inset,bar+3-1.5f*stretch,W-2*inset,row-6+3*stretch,10,violet(px(27*strength)));
        }
        if(sel&&TreeView_GetItemRect(h,sel,&r,FALSE)&&r.bottom>0&&r.top<H*s){
            float y=r.top/s;
            if(sel!=selected||cursor.to!=y){
                // Scroll and expansion can move the tree underneath the selection.
                // Stretch only between two rows in the same viewport.
                RECT old{};
                bool moved=selected&&sel!=selected&&cursor.to!=y&&
                           TreeView_GetItemRect(h,selected,&old,FALSE)&&old.top==px(cursor.to*s);
                if(moved&&fabsf(cursor.val()-y)>row*5.f){
                    float origin=std::clamp(y+(cursor.val()>y?row:-row),0.f,std::max(0.f,H-row));
                    cursor.move(origin,true);
                }
                cursor.move(y,!moved);selected=sel;
                if(toc)selectionBar.move(y,moved&&cursor.running(),now);
                if(cursor.running()||selectionBar.running(now))Mo::animate(h,pulse);
            }
            float v=cursor.val();
            auto mark=toc?selectionBar.at(now):BookmarkBar::Span{v,v};
            box(g,8,v+3,W-16,row-6,10,active());
            box(g,9,mark.top+row*.25f,3,row*.5f+mark.bottom-mark.top,1.5f,violet());
        }else selected=nullptr;
        int k=0;float intro=open.val();
        for(auto node=TreeView_GetFirstVisible(h);node;node=TreeView_GetNextVisible(h,node)){
            if(!TreeView_GetItemRect(h,node,&r,TRUE)||r.top>=dirty.bottom)break;
            if(r.bottom<=dirty.top){++k;continue;}
            float y=r.top/s,cy=y+row*.5f;
            bool chosen=node==sel;
            float t=strength*std::max(0.f,1-fabsf(bar-y)/std::max(row,1.f));
            wchar_t title[1024]{};TVITEMW item{};item.hItem=node;item.mask=TVIF_TEXT|TVIF_PARAM|TVIF_STATE|TVIF_CHILDREN;
            item.pszText=title;item.cchTextMax=1024;item.stateMask=TVIS_EXPANDED;
            if(!TreeView_GetItem(h,&item))continue;
            float dx=(1-intro)*(-12-std::min(k++,8)*1.3f);
            float base=marker(r.left/s),left=base+dx;
            bool top=!TreeView_GetParent(h,node);
            if(item.cChildren){
                auto save=g.Save();
                float amount=(item.state&TVIS_EXPANDED)?1.f:0.f;
                if(node==branch&&twist.running())amount=expanding?twist.val():1-twist.val();
                g.TranslateTransform(left+1.8f*t*(1-amount),cy+1.4f*t*amount);g.RotateTransform(90.f*amount);
                symbol(g,0xe76c,0,0,10,chosen?violet():low());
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
            if(expanding&&twist.running()&&TreeView_GetParent(h,node)==branch)left-=12*(1-twist.val());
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
            a->point(h,m==WM_MOUSEMOVE?TreeView_HitTest(h,&hit):nullptr);
        }
    }
    if(m==WM_TIMER&&w==pulse){
        double now=nowMs();
        a->highlight.position.advance(now);
        bool other=a->highlight.running()||a->hover.running()||a->open.running()||a->twist.running();
        bool moving=a->cursor.running()||a->selectionBar.running(now);
        if(!other&&!moving)Mo::stop(h,pulse);
        // During reading, repaint just the rows crossed by the selection.
        if(!other&&a->cursorOnly&&a->selected){
            float s=scale(h);
            RECT dirty{};GetClientRect(h,&dirty);
            float top=std::min(a->cursor.from,a->cursor.to),bottom=std::max(a->cursor.from,a->cursor.to);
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
    bool scroll=!a->header&&(m==WM_MOUSEWHEEL||m==WM_VSCROLL||m==TVM_ENSUREVISIBLE||
                            (m==TVM_SELECTITEM&&w==TVGN_FIRSTVISIBLE));
    if(scroll)InvalidateRect(h,nullptr,FALSE);
    if(scroll||(!a->header&&(m==WM_KEYDOWN||m==TVM_EXPAND||m==TVM_DELETEITEM||m==WM_SIZE||m==WM_SHOWWINDOW))){
        if(a->hot||a->highlight.opacity.val()>0)a->point(h,nullptr,true);
        if(m==TVM_DELETEITEM){a->selected=nullptr;a->branch=nullptr;}
    }
    if(m==WM_LBUTTONDOWN&&!a->header){
        TVHITTESTINFO hit{};hit.pt={GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        auto node=TreeView_HitTest(h,&hit);
        bool toggle=node&&(hit.flags&TVHT_ONITEMBUTTON);
        if(node&&a->toc){
            RECT bounds{};
            float s=scale(h);
            toggle=TreeView_GetItemRect(h,node,&bounds,TRUE)&&
                   fabsf(hit.pt.x/s-a->marker(bounds.left/s))<=9.f&&TreeView_GetChild(h,node);
        }
        if(toggle){
            a->point(h,node,true);
            a->branch=node;a->expanding=(TreeView_GetItemState(h,node,TVIS_EXPANDED)&TVIS_EXPANDED)==0;
            a->twist.move(0,true);a->twist.move(1);Mo::animate(h,pulse);
            if(a->toc){
                TreeView_Expand(h,node,TVE_TOGGLE);
                return 0;
            }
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
