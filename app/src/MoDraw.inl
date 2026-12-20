// MoPDF, 2026-12-15. Native Windows home surface. GPLv3.
// Motion cubicBezier and WPF UI theme tokens are adapted under MIT. See MoPDF-NOTICES.txt.
namespace Mo {
namespace gp = Gdiplus;
using C = gp::Color;
using P = gp::PointF;
using G = gp::Graphics;
static C ink(unsigned rgb, int a=255) {return C((BYTE)a,(BYTE)(rgb>>16),(BYTE)(rgb>>8),(BYTE)rgb);}
static C sys(COLORREF c) {return C(255,GetRValue(c),GetGValue(c),GetBValue(c));}
static void shape(gp::GraphicsPath& p,float x,float y,float w,float h,float r) {
    float d=std::min(std::min(w,h),2*r);
    p.AddArc(x,y,d,d,180,90); p.AddArc(x+w-d,y,d,d,270,90);
    p.AddArc(x+w-d,y+h-d,d,d,0,90); p.AddArc(x,y+h-d,d,d,90,90);p.CloseFigure();
}
static void box(G& g,float x,float y,float w,float h,float r,C c,C edge=C(0,0,0,0)) {
    if(w<=1||h<=1)return;
    gp::GraphicsPath p;shape(p,x,y,w,h,r);
    gp::SolidBrush b(c); g.FillPath(&b,&p);
    if(edge.GetA()){gp::Pen pen(edge,1.f);g.DrawPath(&pen,&p);}
}
static void chevron(G& g,float x,float y,C color,float weight){
    gp::Pen pen(color,weight);
    pen.SetLineJoin(gp::LineJoinRound);
    pen.SetLineCap(gp::LineCapRound,gp::LineCapRound,gp::DashCapRound);
    P points[]={{x-2,y-4},{x+2,y},{x-2,y+4}};
    g.DrawLines(&pen,points,3);
}
// Cache the actual font objects, not just the family names. Only used on the UI thread.
struct Face {
    gp::Font* font=nullptr;
    int family=0;
    float size=0;
    bool bold=false;
};
gp::PrivateFontCollection* fallbackCollection();
inline Face fontCache[52]{};
inline unsigned replaceFont=0;
static gp::Font* typeface(float size,bool bold,int family){
    for(auto& f:fontCache)if(f.font&&f.family==family&&f.size==size&&f.bold==bold)return f.font;
    auto& f=fontCache[replaceFont++%52];delete f.font;f.family=family;f.bold=bold;f.size=size;
    static bool fluent=[](){gp::FontFamily a(L"Segoe Fluent Icons");return a.GetLastStatus()==gp::Ok;}();
    const wchar_t* name=family==2?(fluent?L"Segoe Fluent Icons":L"Segoe MDL2 Assets"):
        uiFace;
    f.font=new gp::Font(name,size,gp::FontStyleRegular,gp::UnitPixel,family==2?nullptr:fallbackCollection());
    return f.font;
}
enum TextStyle { TextBold=1, TextCenter=2, TextIcon=4, TextLatin=8, TextWrap=16, TextTint=32 };
bool typeset(G&,const wchar_t*,float,float,float,float,float,C,int);
static void textBlock(G& g,const wchar_t* s,float x,float y,float w,float h,float size,C col,int style) {
    if(!s||w<4)return;
    if(typeset(g,s,x,y,w,h,size,col,style))return;
    g.SetTextRenderingHint(gp::TextRenderingHintAntiAliasGridFit);
    auto f=typeface(size,(style&TextBold)!=0,(style&TextLatin)?1:0);
    // Align the text baseline and the left edge to device pixels on fractional DPI screens.
    gp::Matrix mat;g.GetTransform(&mat);float m[6];mat.GetElements(m);
    if(m[1]==0&&m[2]==0&&m[0]>0&&m[3]>0){
        x=(roundf(x*m[0]+m[4])-m[4])/m[0];
        y=(roundf((y+h*.5f)*m[3]+m[5])-m[5])/m[3]-h*.5f;
    }
    gp::StringFormat fmt(gp::StringFormat::GenericTypographic());
    fmt.SetFormatFlags((style&TextWrap)?0:gp::StringFormatFlagsNoWrap);
    fmt.SetLineAlignment(gp::StringAlignmentCenter);
    fmt.SetAlignment((style&TextCenter)?gp::StringAlignmentCenter:gp::StringAlignmentNear);
    fmt.SetTrimming(gp::StringTrimmingEllipsisCharacter);
    gp::SolidBrush b(col);
    g.DrawString(s,-1,f,gp::RectF(x,y,w,h),&fmt,&b);
}
static void text(G& g,const wchar_t* s,float x,float y,float w,float h,float size,C col,
                 bool bold=false,bool center=false,bool latin=false) {
    textBlock(g,s,x,y,w,h,size,col,(bold?TextBold:0)|(center?TextCenter:0)|(latin?TextLatin:0));
}
static void symbol(G& g,int code,float x,float y,float size,C c){
    wchar_t s[]={(wchar_t)code,0};
    float r=ceilf(size*.85f);
    if(typeset(g,s,x-r,y-r,r*2,r*2,size,c,TextIcon|TextCenter))return;
    g.SetTextRenderingHint(gp::TextRenderingHintAntiAliasGridFit);
    auto f=typeface(size,false,2);
    gp::StringFormat fmt;
    fmt.SetAlignment(gp::StringAlignmentCenter);fmt.SetLineAlignment(gp::StringAlignmentCenter);
    gp::SolidBrush b(c);g.DrawString(s,1,f,P(x,y),&fmt,&b);
}
static void spark(G& g,float x,float y,float r,C c){
    gp::GraphicsPath p;
    p.AddBezier(x-r,y,x-.2f*r,y,x,y-.2f*r,x,y-r);
    p.AddBezier(x,y-r,x,y-.2f*r,x+.2f*r,y,x+r,y);
    p.AddBezier(x+r,y,x+.2f*r,y,x,y+.2f*r,x,y+r);
    p.AddBezier(x,y+r,x,y+.2f*r,x-.2f*r,y,x-r,y);
    gp::SolidBrush b(c);g.FillPath(&b,&p);
}
static void monogram(G& g,float x,float y,float s) {
    const auto a=g.Save();g.TranslateTransform(x,y);g.ScaleTransform(s/64,s/64);
    gp::GraphicsPath path;shape(path,0,0,64,64,16);
    gp::LinearGradientBrush fill(P(4,0),P(56,64),ink(blend(colors().button,0xffffff,35)),ink(blend(colors().button,0x000000,49)));fill.SetWrapMode(gp::WrapModeTileFlipXY);g.FillPath(&fill,&path);
    P left[]={{12,47},{12,16},{21,16},{32,31},{43,16},{52,16},{52,47},{43,47},{43,30},{32,45},{21,30},{21,47}};
    gp::SolidBrush page(ink(0xffffff));g.FillPolygon(&page,left,12);
    P mid[]={{21,30},{32,31},{43,16},{32,45}};
    gp::SolidBrush accent(ink(blend(colors().button,0xffffff,191)));g.FillPolygon(&accent,mid,4);
    g.Restore(a);
}
// Port of Motion's cubicBezier solver.
static double bez(double t,double a,double b){return t*(3*(1-t)*((1-t)*a+t*b)+t*t);}
static float cubicEase(double x,double x1,double y1,double x2,double y2) {
    if(x>=1)return 1; if(x<=0)return 0;
    double lo=0,hi=1,t=x;
    for(int i=0;i<40;i++){
        if(!(t>=lo && t<=hi))t=(lo+hi)*.5;
        double d=bez(t,x1,x2)-x;
        if(d*d<1e-28) break;
        if(d>0)hi=t;else lo=t;
        double step=bez(t+1e-7,x1,x2)-x-d;
        t=step!=0?t-d*1e-7/step:(lo+hi)*.5;
    }
    return (float)bez(t,y1,y2);
}
static float ease(double x){return cubicEase(x,0,0,.58,1);}
}
