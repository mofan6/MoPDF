// One DirectWrite rasterizer per UI thread. Grayscale glyph coverage avoids
// colored subpixels on translucent panels and while compositing moving layers.
#include <d2d1.h>
#pragma push_macro("NTDDI_VERSION")
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN10_RS2
#include <dwrite_3.h>
#pragma pop_macro("NTDDI_VERSION")
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wincodec.h>
#pragma comment(lib,"D2d1.lib")
#pragma comment(lib,"Dwrite.lib")
#pragma comment(lib,"Windowscodecs.lib")
namespace Mo {
using Microsoft::WRL::ComPtr;
// Resource 402 is the actual 500-weight binary. A process-local collection
// prevents Windows picking the user's installed Regular or Black for Medium.
// Supplying the owner to DirectWrite avoids a second full-size font copy.
struct FaceData final : Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IUnknown> {
    ByteSlice bytes;
    ~FaceData(){bytes.Free();}
};
struct UiTypeface {
    HANDLE gdi=nullptr;
    gp::PrivateFontCollection* fallback=nullptr;
    ComPtr<FaceData> data;
    ComPtr<IDWriteFactory5> factory;
    ComPtr<IDWriteInMemoryFontFileLoader> loader;
    ComPtr<IDWriteFontCollection1> collection;
    wchar_t family[128]=L"HarmonyOS Sans SC";
    int selectedWeight=0;
    void init(IDWriteFactory* base){
        if(!base||!data||data->bytes.empty()||FAILED(base->QueryInterface(IID_PPV_ARGS(&factory))))return;
        if(FAILED(factory->CreateInMemoryFontFileLoader(&loader))||
           FAILED(factory->RegisterFontFileLoader(loader.Get())))return;
        ComPtr<IDWriteFontFile> file;
        ComPtr<IDWriteFontSetBuilder1> builder;
        ComPtr<IDWriteFontSet> set;
        if(FAILED(loader->CreateInMemoryFontFileReference(factory.Get(),data->bytes.data(),data->bytes.Size(),data.Get(),&file))||
           FAILED(factory->CreateFontSetBuilder(&builder))||FAILED(builder->AddFontFile(file.Get()))||
           FAILED(builder->CreateFontSet(&set))||FAILED(factory->CreateFontCollectionFromFontSet(set.Get(),&collection)))return;
        ComPtr<IDWriteFontFamily> fam;
        ComPtr<IDWriteLocalizedStrings> names;
        ComPtr<IDWriteFont> face;
        if(SUCCEEDED(collection->GetFontFamily(0,&fam))&&SUCCEEDED(fam->GetFamilyNames(&names))){
            names->GetString(0,family,128);
            if(SUCCEEDED(fam->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_MEDIUM,DWRITE_FONT_STRETCH_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,&face)))selectedWeight=face->GetWeight();
        }
    }
    void shutdown(){
        collection.Reset();
        if(factory&&loader)factory->UnregisterFontFileLoader(loader.Get());
        loader.Reset();factory.Reset();
        if(gdi)RemoveFontMemResourceEx(gdi);
        gdi=nullptr;
        delete fallback;fallback=nullptr;
        data.Reset();
    }
};
static UiTypeface uiFont;
void registerFace(ByteSlice& prepared){
    if(uiFont.data)return;
    uiFont.data=Microsoft::WRL::Make<FaceData>();
    if(!uiFont.data)return;
    uiFont.data->bytes=prepared.empty()?LoadDataResource(402):prepared;
    prepared={};
    const auto& bytes=uiFont.data->bytes;
    if(bytes.empty())return;
    DWORD count=0;
    uiFont.gdi=AddFontMemResourceEx(bytes.data(),bytes.Size(),nullptr,&count);
}
gp::PrivateFontCollection* fallbackCollection(){
    if(!uiFont.fallback&&uiFont.data&&!uiFont.data->bytes.empty()){
        const auto& bytes=uiFont.data->bytes;
        uiFont.fallback=new gp::PrivateFontCollection;
        uiFont.fallback->AddMemoryFont(bytes.data(),bytes.Size());
    }
    return uiFont.fallback;
}
struct GlyphTile {
    std::wstring label;
    gp::Bitmap* bitmap=nullptr;
    int width=0,height=0,style=0;
    float em=0;
    DWORD color=0;
    unsigned age=0;
    std::vector<BYTE> mask;
    void release(){delete bitmap;bitmap=nullptr;label.clear();mask.clear();}
    static DWORD pixel(int coverage,C ink){
        if(!coverage)return 0;
        // A small coverage boost preserves fine horizontal CJK strokes.
        coverage+=coverage*(ink.GetA()-coverage)/2100;
        return ((DWORD)coverage<<24)|(((coverage*ink.GetR()+127)/255)<<16)|
               (((coverage*ink.GetG()+127)/255)<<8)|((coverage*ink.GetB()+127)/255);
    }
    // Recolor animated icons and labels without another text layout.
    bool tint(C ink){
        if(mask.empty())return false;
        gp::BitmapData data{};gp::Rect area(0,0,width,height);
        if(bitmap->LockBits(&area,gp::ImageLockModeWrite,PixelFormat32bppPARGB,&data)!=gp::Ok)return false;
        for(int y=0;y<height;y++){
            auto dst=(DWORD*)((BYTE*)data.Scan0+y*data.Stride);
            for(int x=0;x<width;x++)dst[x]=pixel((mask[y*width+x]*ink.GetA()+127)/255,ink);
        }
        bitmap->UnlockBits(&data);color=ink.GetValue();return true;
    }
};
struct Typography {
    ID2D1Factory* factory=nullptr;
    IDWriteFactory* writer=nullptr;
    IWICImagingFactory* wic=nullptr;
    IWICBitmap* surface=nullptr;
    ID2D1RenderTarget* target=nullptr;
    ID2D1SolidColorBrush* brush=nullptr;
    int width=0,height=0;
    GlyphTile cache[192];unsigned age=0;
    bool tried=false,fluent=false;
    void releaseTarget(){
        if(brush)brush->Release();brush=nullptr;
        if(target)target->Release();target=nullptr;
        if(surface)surface->Release();surface=nullptr;
    }
    void shutdown(){
        for(auto& c:cache)c.release();
        releaseTarget();
        if(writer)writer->Release();writer=nullptr;
        if(wic)wic->Release();wic=nullptr;
        if(factory)factory->Release();factory=nullptr;
    }
    bool ready(int w,int h){
        if(!tried){
            tried=true;
            warmComposition();
            gp::FontFamily symbols(L"Segoe Fluent Icons");fluent=symbols.GetLastStatus()==gp::Ok;
            D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,&factory);
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),(IUnknown**)&writer);
            uiFont.init(writer);
            // The SDK aliases CLSID_WICImagingFactory to WIC 2, absent on stock Windows 7.
            if(FAILED(CoCreateInstance(CLSID_WICImagingFactory2,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))))
                CoCreateInstance(CLSID_WICImagingFactory1,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
        }
        if(!wic||!writer||!factory)return false;
        if(target&&brush&&width>=w&&height>=h)return true;
        releaseTarget();
        width=std::max(640,std::max(w,width));height=std::max(96,std::max(h,height));
        if(FAILED(wic->CreateBitmap(width,height,GUID_WICPixelFormat32bppPBGRA,WICBitmapCacheOnLoad,&surface)))return false;
        auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        if(FAILED(factory->CreateWicBitmapRenderTarget(surface,props,&target)))return false;
        target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return SUCCEEDED(target->CreateSolidColorBrush(D2D1::ColorF(1.f,1.f,1.f),&brush));
    }
    gp::Bitmap* raster(const wchar_t* label,int w,int h,float em,C color,int style){
        // Wrapped dialog messages can exceed the single-line cache limit at high DPI.
        bool wrap=(style&TextWrap)!=0;
        if(w<1||h<1||w>2560||h>(wrap?384:160)||w*h>(wrap?600000:135000))return nullptr;
        int aa=em<30.f&&w*h<40000?3:2;
        style&=TextCenter|TextIcon|TextWrap|TextTint; // A single 500-weight face for all script and emphasis variants.
        ++age;GlyphTile* item=&cache[0];
        for(auto& t:cache){
            if(t.age<item->age)item=&t;
            if(t.bitmap&&t.em==em&&t.style==style&&t.width==w&&t.height==h&&
               t.label==label&&(t.color==color.GetValue()||t.tint(color))){t.age=age;return t.bitmap;}
        }
        if(!ready(w*aa,h*aa))return nullptr;
        bool icon=(style&TextIcon)!=0;
        bool cacheMask=(icon&&w*h<=16384)||((style&TextTint)&&w*h<=32768);
        const wchar_t* font=icon?(fluent?L"Segoe Fluent Icons":L"Segoe MDL2 Assets"):
            uiFont.family;
        IDWriteTextFormat* format=nullptr;
        auto weight=icon?DWRITE_FONT_WEIGHT_NORMAL:DWRITE_FONT_WEIGHT_MEDIUM;
        if(FAILED(writer->CreateTextFormat(font,icon?nullptr:uiFont.collection.Get(),weight,DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,em*aa,L"zh-CN",&format)))return nullptr;
        format->SetTextAlignment((style&TextCenter)?DWRITE_TEXT_ALIGNMENT_CENTER:DWRITE_TEXT_ALIGNMENT_LEADING);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(wrap?DWRITE_WORD_WRAPPING_WRAP:DWRITE_WORD_WRAPPING_NO_WRAP);
        if(!icon){
            IDWriteInlineObject* dots=nullptr;
            if(SUCCEEDED(writer->CreateEllipsisTrimmingSign(format,&dots))){
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
                format->SetTrimming(&trim,dots);dots->Release();
            }
        }
        brush->SetColor(D2D1::ColorF(1.f,1.f,1.f,cacheMask?1.f:color.GetA()/255.f));
        target->BeginDraw();
        auto rect=D2D1::RectF(0,0,(float)w*aa,(float)h*aa);
        target->PushAxisAlignedClip(rect,D2D1_ANTIALIAS_MODE_ALIASED);
        target->Clear(D2D1::ColorF(0,0.f));
        target->DrawTextW(label,(UINT32)wcslen(label),format,rect,brush,D2D1_DRAW_TEXT_OPTIONS_CLIP,DWRITE_MEASURING_MODE_NATURAL);
        target->PopAxisAlignedClip();
        auto hr=target->EndDraw();format->Release();
        if(FAILED(hr)){releaseTarget();return nullptr;}
        item->release();
        auto b=new gp::Bitmap(w,h,PixelFormat32bppPARGB);
        gp::BitmapData data{};gp::Rect area(0,0,w,h);
        if(b->LockBits(&area,gp::ImageLockModeWrite,PixelFormat32bppPARGB,&data)!=gp::Ok){delete b;return nullptr;}
        WICRect part{0,0,w*aa,h*aa};
        if(cacheMask)item->mask.resize(w*h);
        {
            IWICBitmapLock* lock=nullptr;
            hr=surface->Lock(&part,WICBitmapLockRead,&lock);
            if(SUCCEEDED(hr)){
                BYTE* src=nullptr;UINT bytes=0,stride=0;
                hr=lock->GetStride(&stride);
                if(SUCCEEDED(hr))hr=lock->GetDataPointer(&bytes,&src);
                if(SUCCEEDED(hr))for(int y=0;y<h;y++){
                    auto dst=(DWORD*)((BYTE*)data.Scan0+y*data.Stride);
                    auto p=src+aa*y*stride;
                    for(int x=0;x<w;x++,p+=4*aa){
                        int sum=p[3]+p[7]+p[stride+3]+p[stride+7];
                        if(aa==3)sum+=p[11]+p[stride+11]+p[2*stride+3]+p[2*stride+7]+p[2*stride+11];
                        int coverage=aa==2?(sum+2)/4:(sum+4)/9;
                        if(cacheMask){
                            item->mask[y*w+x]=(BYTE)coverage;
                            coverage=(coverage*color.GetA()+127)/255;
                        }
                        dst[x]=GlyphTile::pixel(coverage,color);
                    }
                }
                lock->Release();
            }
        }
        b->UnlockBits(&data);
        if(FAILED(hr)){delete b;return nullptr;}
        item->age=age;item->label=label;item->width=w;item->height=h;item->em=em;item->bitmap=b;
        item->style=style;item->color=color.GetValue();return b;
    }
};
static Typography typography;
// Only the tint changes during a tab switch. Keep one DirectWrite coverage
// mask at native pixel size instead of building a new layout for each color.
bool tabInk(G& g,const wchar_t* label,gp::RectF bounds,int em,C color,int style){
    int w=px(bounds.Width),h=px(bounds.Height);
    auto mask=typography.raster(label,w,h,(float)em,ink(0xffffff),style);
    if(!mask)return false;
    gp::ColorMatrix tint{};
    tint.m[0][0]=color.GetR()/255.f;
    tint.m[1][1]=color.GetG()/255.f;
    tint.m[2][2]=color.GetB()/255.f;
    tint.m[3][3]=color.GetA()/255.f;
    tint.m[4][4]=1.f;
    gp::ImageAttributes attr;
    attr.SetColorMatrix(&tint);
    gp::Rect dest(px(bounds.X),px(bounds.Y),w,h);
    return g.DrawImage(mask,dest,0,0,w,h,gp::UnitPixel,&attr)==gp::Ok;
}
void releaseType(){typography.shutdown();uiFont.shutdown();}
bool typeset(G& g,const wchar_t* label,float x,float y,float w,float h,float size,C color,int style){
    gp::Matrix transform;g.GetTransform(&transform);float m[6];transform.GetElements(m);
    if(m[1]!=0||m[2]!=0||m[0]<=0||m[3]<=0)return false;
    int width=px(w*m[0]),height=px(h*m[3]);
    auto bitmap=typography.raster(label,width,height,roundf(size*m[3]*4)/4.f,color,style);
    if(!bitmap)return false;
    auto state=g.Save();g.ResetTransform();
    g.DrawImage(bitmap,px(x*m[0]+m[4]),px(y*m[3]+m[5]),width,height);
    g.Restore(state);return true;
}
}
