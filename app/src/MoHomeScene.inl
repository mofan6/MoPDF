// The two page snapshots form one texture. Each visual samples its own
// rectangle; no card text or cover art is rerasterized during navigation.
struct ShelfComposer {
    using Visual=ComPtr<IDCompositionVisual>;
    struct Pose { float x,y,alpha=1,angle=0,sx=1,sy=1; };
    HomeSlide& slide;
    const HomeAnchors& layout;
    float dpi;
    Visual root,tail;
    ComPtr<IDCompositionSurface> atlas;
    int w,h,pad;
    static constexpr int steps=32;
    float progress[steps+1];

    ShelfComposer(HomeSlide& s,MainWindow* win):slide(s),layout(win->homeAnchors),dpi(scale(win->hwndCanvas)){
        w=s.strip.w/2;h=s.strip.h;pad=px(3*dpi);
        for(int i=0;i<=steps;i++)progress[i]=(float)(s.position((double)i/steps)/w);
    }
    static float ramp(float p,float a,float b){
        float u=std::clamp((p-a)/(b-a),0.f,1.f);
        return u*u*(3-2*u);
    }
    // Fade by the visible fraction of each page so reversing mid-slide
    // retraces the same opacity. Both pages stay legible at the midpoint.
    static float pageAlpha(float visible){
        return ramp(visible,.025f,.89f);
    }
    // Every layer is inserted above its predecessor explicitly. With a null
    // reference DComp inserts at the opposite end of the visual list.
    bool append(Visual& v){
        if(FAILED(root->AddVisual(v.Get(),TRUE,tail.Get())))return false;
        tail=v;
        return true;
    }
    template<class F>bool move(Visual& v,F pose,float cx=0,float cy=0){
        MotionPoint x[steps+1],y[steps+1],alpha[steps+1],angle[steps+1],sx[steps+1],sy[steps+1];
        bool fade=false;
        for(int i=0;i<=steps;i++){
            float t=(float)i/steps;
            Pose a=pose(progress[i]);
            x[i]={t,a.x};y[i]={t,a.y};alpha[i]={t,a.alpha};angle[i]={t,a.angle};
            sx[i]={t,a.sx};sy[i]={t,a.sy};
            fade|=a.alpha<1;
        }
        ComPtr<IDCompositionAnimation> ax,ay,aa,turn;
        double seconds=slide.duration*.001;
        if(!track(x,seconds,0,1,ax)||FAILED(v->SetOffsetX(ax.Get())))return false;
        if((y[0].value||y[steps/2].value||y[steps].value)&&
           (!track(y,seconds,0,1,ay)||FAILED(v->SetOffsetY(ay.Get()))))return false;
        if(fade&&(!track(alpha,seconds,0,1,aa)||!opacityTrack(v.Get(),aa.Get())))return false;
        if(cx>0){
            ComPtr<IDCompositionRotateTransform> r;
            ComPtr<IDCompositionScaleTransform> size;
            ComPtr<IDCompositionTransform> transforms;
            ComPtr<IDCompositionAnimation> width,height;
            if(!track(angle,seconds,0,1,turn)||FAILED(compositor.comp->CreateRotateTransform(&r))||
               FAILED(r->SetCenterX(cx))||FAILED(r->SetCenterY(cy))||FAILED(r->SetAngle(turn.Get()))||
               !track(sx,seconds,0,1,width)||!track(sy,seconds,0,1,height)||
               FAILED(compositor.comp->CreateScaleTransform(&size))||FAILED(size->SetCenterX(cx))||
               FAILED(size->SetCenterY(cy))||FAILED(size->SetScaleX(width.Get()))||
               FAILED(size->SetScaleY(height.Get())))return false;
            IDCompositionTransform* parts[]={size.Get(),r.Get()};
            if(FAILED(compositor.comp->CreateTransformGroup(parts,2,&transforms))||
               FAILED(v->SetTransform(transforms.Get())))return false;
        }
        return append(v);
    }
    template<class F>bool crop(int l,int t,int r,int b,F pose){
        if(l>=r||t>=b)return true;
        Visual part;
        D2D_RECT_F clip{(float)l,(float)t,(float)r,(float)b};
        return SUCCEEDED(compositor.comp->CreateVisual(&part))&&
               SUCCEEDED(part->SetContent(atlas.Get()))&&SUCCEEDED(part->SetClip(clip))&&move(part,pose);
    }
    static Pose railPose(float p,float dpi){
        float f=ramp(p,0,.58f);
        return {12*dpi*(1-f),0,ramp(p,0,.52f)};
    }
    static Pose cardPose(Rect card,int w,int h,float p,float dpi){
        float delay=.34f*card.x/w+.18f*card.y/h;
        float f=ramp(p,delay,std::min(.98f,delay+.53f));
        float alpha=ramp(p,.8f*delay,std::min(.98f,delay+.63f));
        return {17*dpi*(1-f),10*dpi*(1-f),alpha};
    }
    bool pages(){
        const auto& chip=layout.chip;
        const auto& rail=layout.rail;
        int row=chip.y+chip.dy+pad,top=rail.y-pad,divider=rail.x+rail.dx+pad;
        auto home=[&](float p){return Pose{-w*p,0,pageAlpha(1-p)};};
        auto shelf=[&](float p){return Pose{-w*p,0,pageAlpha(p)};};
        // The page edges stay locked. Only the contents inside the shelf have
        // a short follow-through, which settles before the page stops.
        if(!crop(0,row,w,h,home)||!crop(0,0,chip.x-pad,row,home)||
           !crop(chip.x+chip.dx+pad,0,w,row,[&](float p){
               float f=ramp(p,0,.21f);
               return Pose{12*dpi*f,0,1-f};
           }))return false;
        const auto& back=layout.back;
        int headEnd=w+back.x+px(180*dpi);
        if(!crop(headEnd,0,2*w,top,shelf)||
           !crop(w,top,w+divider,h,[&](float p){
                auto a=railPose(p,dpi);a.x-=w*p;return a;
           }))return false;
        int bottom=layout.cards.At(0).y-pad;
        if(!crop(w+divider,top,2*w,bottom,shelf))return false;
        for(auto& card:layout.cards){
            int l=w+card.x-pad,r=std::min(2*w,l+card.dx+2*pad);
            int t=card.y-pad,b=std::min(h,t+card.dy+2*pad+px(2*dpi));
            bottom=std::max(bottom,b);
            if(!crop(l,t,r,b,[&](float p){
                auto a=cardPose(card,w,h,p,dpi);a.x-=w*p;return a;
            }))return false;
        }
        return crop(w+divider,bottom,2*w,h,shelf);
    }
    static Pose anchor(const HomeAnchors& layout,float dpi,float p){
        auto a=layout.chip,b=layout.back;
        float arc=4*p*(1-p);
        return {a.x+(b.x-a.x)*p,a.y+(b.y-a.y)*p-std::min(10*dpi,(float)std::min(a.y,b.y)-1)*arc};
    }
    Pose anchor(float p)const{return anchor(layout,dpi,p);}
    bool header(){
        auto a=layout.chip,b=layout.back;
        int t=b.y-pad,base=b.y+b.dy+pad;
        if(!crop(a.x-pad,a.y-pad,a.x+a.dx+pad,a.y+a.dy+pad,[&](float p){
               auto pos=anchor(p);
               return Pose{pos.x-a.x,pos.y-a.y,1-ramp(p,.015f,.18f)};
           }))return false;
        int split=w+b.x+b.dx+pad;
        if(!crop(split,t,w+b.x+px(180*dpi),base,[&](float p){
               auto pos=anchor(p);
               return Pose{pos.x-w-b.x+9*dpi*(1-p),pos.y-b.y,ramp(p,.15f,.46f)};
           })||!crop(w+b.x-pad,t,split,base,[&](float p){
               auto pos=anchor(p);
               return Pose{pos.x-w-b.x,pos.y-b.y,ramp(p,.79f,.94f)};
           }))return false;
        return emblem();
    }
    // The three spines fan apart, then rotate into the two fins and shaft
    // of the back arrow. Use the real buttons again at both endpoints.
    bool emblem(){
        struct Spine {float x,y,angle,dx,dy,turn,fan,arcX,arcY,length,endLength;};
        static constexpr Spine spines[]={
            {-6.2f,0,0,-4,-3.4f,45,16,0,-3.3f,14,10.6f},
            {-1.2f,1,0,-4,3.4f,-45,-18,0,2.6f,12,10.6f},
            {5,0,-16,0,0,-90,-17,3,0,14,15.5f}
        };
        for(int index=-1;index<3;index++){
            bool plate=index<0;
            auto bar=spines[plate?0:index];
            Surface shape;
            float width=plate?36.f:3.6f,height=plate?36.f:bar.length;
            if(!shape.init(px(width*dpi)+4,px(height*dpi)+4))return false;
            float cx=shape.w*.5f,cy=shape.h*.5f;
            {
                gp::Bitmap b(shape.w,shape.h,shape.w*4,PixelFormat32bppPARGB,(BYTE*)shape.bits);
                G g(&b);prep(g,dpi);g.Clear(ink(0,0));
                box(g,cx/dpi-width*.5f,cy/dpi-height*.5f,width,height,plate?10.f:1.6f,
                    plate?active():violet(),plate?violet(44):violet(0));
            }
            Visual part;
            if(FAILED(compositor.comp->CreateVisual(&part))||!compositor.photo(part.Get(),shape,true))return false;
            if(!move(part,[&](float p){
                auto pos=anchor(p);
                float f=ramp(p,.28f,.76f),fan=4*f*(1-f);
                float opacity=ramp(p,0,.13f)*(1-ramp(p,.79f,.94f));
                float x=plate?0:bar.x+(bar.dx-bar.x)*f+bar.arcX*fan;
                float y=plate?0:bar.y+(bar.dy-bar.y)*f+bar.arcY*fan;
                float angle=plate?0:bar.angle+(bar.turn-bar.angle)*f+bar.fan*fan;
                float thickness=1-.65f*f,length=1+f*(bar.endLength/bar.length-1);
                return Pose{pos.x+(18+x)*dpi-cx,pos.y+(18+y)*dpi-cy,opacity,angle,thickness,length};
            },plate?0:cx,cy))return false;
        }
        return true;
    }
    bool build(){
        if(layout.chip.IsEmpty()||layout.back.IsEmpty()||layout.rail.IsEmpty()||layout.cards.IsEmpty())return false;
        Surface pixel;
        if(!pixel.init(1,1))return false;
        pixel.bits[0]=colors().panel;
        D2D_MATRIX_3X2_F fill{(float)w,0,0,(float)h,0,0};
        auto& device=compositor.comp;
        Visual paper;
        return SUCCEEDED(device->CreateVisual(&root))&&SUCCEEDED(device->CreateVisual(&paper))&&
            compositor.photo(paper.Get(),pixel)&&SUCCEEDED(paper->SetTransform(fill))&&
            SUCCEEDED(paper->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD))&&append(paper)&&
            compositor.upload(slide.strip,false,atlas)&&pages()&&header();
    }
};
bool HomeSlide::play(MainWindow* win){
    ShelfComposer builder(*this,win);
    auto& device=compositor.comp;
    if(!builder.build())return false;
    if(!scene.target&&FAILED(device->CreateTargetForHwnd(win->hwndCanvas,TRUE,&scene.target)))return false;
    return SUCCEEDED(scene.target->SetRoot(builder.root.Get()))&&SUCCEEDED(device->Commit());
}
