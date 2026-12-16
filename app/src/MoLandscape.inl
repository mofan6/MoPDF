// Original scalable wash paintings for the setting swatches and home screen.
// Deterministic detail is painted once per size / appearance. Only birds move.
namespace Mo {
struct BrushSeed {
    unsigned value;
    float next(){value=value*1664525u+1013904223u;return (value>>8)*(1.f/16777216.f);}
};
static void geese(G& g,float x,float y,float size,C pigment,float t){
    auto bird=[&](float cx,float cy,float k,float turn){
        gp::GraphicsPath line;float a=k*(.23f+turn*.18f);
        line.AddBezier(cx-k,cy-a,cx-k*.56f,cy-a-1,cx-k*.2f,cy-.8f,cx,cy);
        line.AddBezier(cx,cy,cx+k*.23f,cy-k*.4f,cx+k*.5f,cy-k*.63f,cx+k,cy-k*.51f);
        gp::Pen pen(pigment,std::max(.65f,k*.15f));pen.SetLineJoin(gp::LineJoinRound);
        g.DrawPath(&pen,&line);
    };
    bird(x,y,size,t);bird(x+size*2.45f,y-size*1.21f,size*.69f,-t);
    bird(x-size*1.75f,y+size*1.48f,size*.52f,t);
}
static void pine(G& g,float x,float y,float h,C color,BrushSeed& rand){
    gp::SolidBrush b(color);float w=h*(.14f+rand.next()*.08f);
    P trunk[]={{x-w*.08f,y},{x,y-h},{x+w*.12f,y}};
    g.FillPolygon(&b,trunk,3);
    for(int j=0;j<7;j++){
        float k=j/7.f,cy=y-h*(.98f-.71f*k),dx=w*(.18f+.9f*k);
        P branch[]={{x,cy},{x-dx*(.74f+rand.next()*.49f),cy+h*.19f},{x,cy+h*.13f},{x+dx*(.74f+rand.next()*.45f),cy+h*.17f}};
        g.FillPolygon(&b,branch,4);
    }
}
static void pavilion(G& g,float x,float base,float width,unsigned pigment,unsigned gold){
    auto saved=g.Save();g.TranslateTransform(x,base);g.ScaleTransform(width/80.f,width/80.f);
    gp::SolidBrush wood(ink(pigment)),window(ink(gold,201));
    g.FillRectangle(&wood,-27,-4,54,5);
    g.FillRectangle(&wood,-23,-7,46,4);
    g.FillRectangle(&window,-13,-28,26,21);
    for(int pos:{-20,-14,-7,0,7,14,19})g.FillRectangle(&wood,pos,-31,2,25);
    g.FillRectangle(&wood,-23,-29,46,3);
    gp::GraphicsPath roof;
    roof.AddBezier(-39,-34,-28,-27,-9,-43,0,-53);roof.AddBezier(0,-53,9,-43,28,-27,39,-34);
    roof.AddLine(39,-34,30,-28);roof.AddBezier(30,-28,14,-26,-14,-26,-30,-28);roof.CloseFigure();
    g.FillPath(&wood,&roof);g.FillRectangle(&wood,-1,-58,2,10);
    g.FillEllipse(&wood,-2,-59,4,4);
    g.FillRectangle(&wood,-29,-13,58,2);
    for(int i=-28;i<=28;i+=4)g.FillRectangle(&wood,i,-13,1,10);
    g.Restore(saved);
}
static void landscape(G& g,float w,float h,int id,bool wide){
    const Scheme& p=schemes[id];bool night=id&1;int family=id/2;
    BrushSeed rand{(unsigned)(8603+family*231)};
    float horizon=h*.696f;
    auto gradient=[&](float top,float bottom,unsigned a,unsigned b){
        gp::LinearGradientBrush shade(P(0,top-1),P(0,bottom+1),ink(a),ink(b));
        shade.SetWrapMode(gp::WrapModeTileFlipXY);g.FillRectangle(&shade,0.f,top,w,bottom-top);
    };
    gradient(0,horizon,p.sky,p.haze);
    gradient(horizon,h,blend(p.haze,p.sky,23),blend(p.haze,p.sky,160));
    constexpr float suns[]={.29f,.54f,.68f,.36f,.61f,.31f,.69f,.35f};
    float sunX=w*(wide?.68f:suns[family]);
    float sunY=h*(wide?.284f:.232f+.022f*(family%3)),rad=h*(wide?.108f:.116f);
    for(int j=5;j>=1;j--){
        float r=rad*(1+j*.31f);gp::SolidBrush halo(ink(p.sun,night?6:7));
        g.FillEllipse(&halo,sunX-r,sunY-r,2*r,2*r);
    }
    gp::SolidBrush sun(ink(p.sun,night?250:229));g.FillEllipse(&sun,sunX-rad,sunY-rad,rad*2,rad*2);
    if(night)for(int n=0;n<(wide?45:12);n++){
        float x=rand.next()*w,y=rand.next()*h*.46f;
        gp::SolidBrush star(ink(p.sun,68+(int)(rand.next()*94)));
        float r=(.4f+rand.next()*.94f)*(wide?1.f:.68f);g.FillEllipse(&star,x,y,r,r);
    }
    for(int j=0;j<80;j++){
        float t=rand.next();float dx=(rand.next()-.5f)*rad*(1+2*t);
        float a=rand.next()*rad*.9f,y=horizon+h*.26f*t;
        gp::Pen wave(ink(p.sun,night?51:76),wide?.86f:.49f);g.DrawLine(&wave,sunX+dx-a,y,sunX+dx+a,y);
    }
    for(int i=0;i<(wide?198:44);i++){
        float x=w*rand.next(),y=horizon+h*.31f*rand.next(),len=h*rand.next()*.29f;
        gp::Pen wave(ink(i%3?p.ridge:p.haze,i%3?21:101),wide?.68f:.45f);g.DrawLine(&wave,x,y,x+len,y);
    }
    // Ridges are a stack of low-contrast ink washes, fading into the water.
    float peaks[]={.55f,.79f,.36f,.72f,.48f,.86f,.26f,.67f};
    for(int layer=0;layer<5;++layer){
        bool left=layer==2||layer==4;
        float extent=layer<2?1.f:(left?(layer==2?.55f:.39f):(layer==3?.54f:.26f));
        float depth=layer<2?0.f:.027f*(layer-1);
        float water=horizon+h*depth;
        int opacity[]={74,106,137,171,196};
        unsigned top=blend(p.haze,p.ridge,opacity[layer]);
        unsigned bottom=blend(top,p.haze,layer<2?228:117);
        gp::LinearGradientBrush wash(P(0,h*.26f),P(0,water+3),ink(top),ink(bottom));
        wash.SetWrapMode(gp::WrapModeTileFlipXY);
        int steps=wide?470:132;
        gp::GraphicsPath mass;
        float phase=rand.next()*5,prevY=0,prevX=0;
        for(int i=0;i<=steps;i++){
            float t=(float)i/steps,x=w*(left?extent*t:1-extent+extent*t);
            float u=x/w,edge=left?1-t:t;
            float mainPeak=wide?.875f:peaks[family];
            float k=(u-mainPeak)/(wide?.085f:.165f);
            float ridge=expf(-k*k)*.24f;
            float v=.26f+.088f*sinf(u*15+phase)+.056f*sinf(u*31-phase*2)+.022f*sinf(u*89+phase)+
              .014f*sinf(u*203+phase)+.013f*(rand.next()-.5f);
            if(layer<2){
                v+=ridge*(layer?.75f:1.17f);
                float d=(x-sunX)/(rad*1.85f),ease=expf(-d*d);
                v-=std::max(0.f,v-(.69f-sunY/h-rad/h-.049f))*ease;
            }
            else v*=powf(edge,.76f)*1.37f;
            v*=1.f-layer*.094f;
            if(wide&&u<.45f)v*=.57f+.43f*(u/.45f);
            float yy=water-std::max(0.f,h*v);
            if(i==0)mass.AddLine(x,water,x,yy);else mass.AddLine(prevX,prevY,x,yy);
            if(layer>=3&&edge>.15f&&rand.next()>.53f)pine(g,x,yy+h*.012f,h*(.023f+.029f*rand.next()),ink(top,143),rand);
            prevY=yy;prevX=x;
        }
        mass.AddLine(prevX,prevY,prevX,water);mass.CloseFigure();g.FillPath(&wash,&mass);
    }
    for(int j=0;j<17;j++){
        float x=w*rand.next(),y=h*(.37f+.34f*rand.next());
        gp::SolidBrush mist(ink(p.haze,34));
        g.FillEllipse(&mist,x-.13f*w,y,rand.next()*.29f*w,h*(.003f+.008f*rand.next()));
    }
    bool mirror=!wide&&(family==1||family==4||family==6);
    auto state=g.Save();if(mirror){g.TranslateTransform(w,0.f);g.ScaleTransform(-1.f,1.f);}
    float hub=w*(wide?.831f:.775f),shore=h*.81f;
    auto nearInk=blend(p.ridge,0x0c191b,night?64:84);
    gp::GraphicsPath land;
    land.AddBezier(hub-w*.224f,h+1.f,hub-w*.165f,h*.963f,hub-w*.136f,h*.986f,hub-w*.096f,h*.90f);
    land.AddBezier(hub-w*.096f,h*.90f,hub-w*.052f,h*.858f,hub-w*.043f,shore-.5f,hub,shore);
    land.AddBezier(hub,shore,hub+w*.078f,shore+h*.035f,hub+w*.087f,h*.67f,w,h*.64f);
    land.AddLine(w,h*.64f,w,h);land.AddLine(w,h,hub-w*.224f,h);land.CloseFigure();
    gp::SolidBrush brush(ink(nearInk,248));g.FillPath(&brush,&land);
    for(int j=0;j<(wide?112:36);j++){
        float k=rand.next(),x=hub+(w-hub)*k;
        if(k<.18f)continue;
        float y=shore+h*(.045f-.17f*k*k);
        pine(g,x,y,h*(.065f+rand.next()*(.09f+.22f*k)),ink(nearInk,206+(int)(49*rand.next())),rand);
    }
    float dist=wide?.053f:.11f;
    for(int i=0;i<7;i++)pine(g,hub-w*dist*rand.next(),shore+h*.065f,h*(.045f+.108f*rand.next()),ink(nearInk,219),rand);
    if(wide||family%3!=1)pavilion(g,hub,shore+.5f,h*(wide?.193f:.21f),nearInk,p.sun);
    else pine(g,hub,shore+3.f,h*.3f,ink(nearInk),rand);
    g.Restore(state);
    if(wide){
        // A narrow skiff and its reflection cross the strip of open water.
        if(w>590){
            float bx=w*.575f,by=h*.847f,bh=h*.063f;
            auto boat=g.Save();g.TranslateTransform(bx,by);g.ScaleTransform(bh/14,bh/14);
            gp::SolidBrush boatInk(ink(nearInk,216)),glint(ink(p.sun,216));
            P hull[]={{-18,0},{-11,1},{17,0},{12,3},{-12,3}};
            g.FillPolygon(&boatInk,hull,5);g.FillPie(&boatInk,-2,-5,12,10,180,180);
            g.FillEllipse(&boatInk,-9.f,-9.f,2.9f,3.1f);g.FillRectangle(&boatInk,-9,-7,3,8);
            gp::Pen pole(ink(nearInk,192),.9f);g.DrawLine(&pole,-15,4,-2,-10);
            g.FillEllipse(&glint,2,-3,2,2);
            gp::Pen ripples(ink(nearInk,83),.8f);
            g.DrawLine(&ripples,-24,5,9,5);g.DrawLine(&ripples,-11,7,16,7);g.DrawLine(&ripples,-8,9,3,9);
            g.Restore(boat);
        }
        auto parchment=blend(p.panel,p.sky,night?111:97);
        gp::LinearGradientBrush veil(P(-1,0),P(.61f*w,0),ink(parchment),ink(parchment,0));
        C stops[]={ink(parchment),ink(parchment,247),ink(parchment,0)};
        float pos[]={0,.48f,1};veil.SetInterpolationColors(stops,pos,3);veil.SetWrapMode(gp::WrapModeTileFlipXY);
        g.FillRectangle(&veil,-1.f,-1.f,w*.608f,h+2);
    }else geese(g,w*(family==1?.29f:.5f),h*.218f,h*.044f,ink(night?p.sun:nearInk,172),.6f);
}
}
