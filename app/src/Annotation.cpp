/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

extern "C" {
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
}

#include "utils/BaseUtil.h"
#include "utils/ScopedWin.h"
#include "utils/WinUtil.h"

#include "wingui/UIModels.h"

#include "Annotation.h"
#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineMupdf.h"
#include "GlobalPrefs.h"
#include "Commands.h"

#include "utils/Log.h"
#include "MoInkEngine.h"

/*
Vec<RectF> GetQuadPointsAsRect(Annotation*);
time_t CreationDate(Annotation*);

const char* AnnotationName(AnnotationType);
*/

// spot checks the definitions are the same
static_assert((int)AnnotationType::Link == (int)PDF_ANNOT_LINK);
static_assert((int)AnnotationType::ThreeD == (int)PDF_ANNOT_3D);
static_assert((int)AnnotationType::Sound == (int)PDF_ANNOT_SOUND);
static_assert((int)AnnotationType::Unknown == (int)PDF_ANNOT_UNKNOWN);

// clang-format off
const char* gAnnotationTextIcons = "Comment\0Help\0Insert\0Key\0NewParagraph\0Note\0Paragraph\0";
// clang-format on

// clang format-off

#if 0
// must match the order of enum class AnnotationType
static const char* gAnnotNames =
    "Text\0"
    "Link\0"
    "FreeText\0"
    "Line\0"
    "Square\0"
    "Circle\0"
    "Polygon\0"
    "PolyLine\0"
    "Highlight\0"
    "Underline\0"
    "Squiggly\0"
    "StrikeOut\0"
    "Redact\0"
    "Stamp\0"
    "Caret\0"
    "Ink\0"
    "Popup\0"
    "FileAttachment\0"
    "Sound\0"
    "Movie\0"
    "RichMedia\0"
    "Widget\0"
    "Screen\0"
    "PrinterMark\0"
    "TrapNet\0"
    "Watermark\0"
    "3D\0"
    "Projection\0";
#endif

static const char* gAnnotReadableNames =
    "Text\0"
    "Link\0"
    "Free Text\0"
    "Line\0"
    "Square\0"
    "Circle\0"
    "Polygon\0"
    "Poly Line\0"
    "Highlight\0"
    "Underline\0"
    "Squiggly\0"
    "StrikeOut\0"
    "Redact\0"
    "Stamp\0"
    "Caret\0"
    "Ink\0"
    "Popup\0"
    "File Attachment\0"
    "Sound\0"
    "Movie\0"
    "RichMedia\0"
    "Widget\0"
    "Screen\0"
    "Printer Mark\0"
    "Trap Net\0"
    "Watermark\0"
    "3D\0"
    "Projection\0";
// clang format-on

/*
const char* AnnotationName(AnnotationType tp) {
    int n = (int)tp;
    ReportIf(n < -1 || n > (int)AnnotationType::ThreeD);
    if (n < 0) {
        return "Unknown";
    }
    const char* s = seqstrings::IdxToStr(gAnnotNames, n);
    ReportIf(!s);
    return s;
}
*/

static bool gDebugAnnotDestructor = false;
Annotation::~Annotation() {
    if (gDebugAnnotDestructor) {
        logf("deleting an annotation\n");
    }
}

TempStr AnnotationReadableNameTemp(AnnotationType tp) {
    int n = (int)tp;
    if (n < 0) {
        return (char*)"Unknown";
    }
    char* s = (char*)seqstrings::IdxToStr(gAnnotReadableNames, n);
    ReportIf(!s);
    return s;
}

bool IsAnnotationEq(Annotation* a1, Annotation* a2) {
    if (a1 == a2) {
        return true;
    }
    return a1->pdfannot == a2->pdfannot;
}

AnnotationType Type(Annotation* annot) {
    ReportIf((int)annot->type < 0);
    return annot->type;
}

int PageNo(Annotation* annot) {
    ReportIf(annot->pageNo < 1);
    return annot->pageNo;
}

RectF GetBounds(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    fz_rect rc = {};

    fz_try(ctx) {
        rc = pdf_bound_annot(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("GetBounds(): pdf_bound_annot() failed\n");
    }
    annot->bounds = ToRectF(rc);
    return annot->bounds;
}

RectF GetRect(Annotation* annot) {
    return annot->bounds;
}

// Rasterize only the annotation, once per gesture. Keep the alpha channel so
// the page below remains visible even when moving a very large outline.
RenderedBitmap* MakeAnnotationPreview(Annotation* annot, float zoom, int rotation) {
    auto e = annot->engine;
    auto ctx = e->Ctx();
    ScopedCritSec guard(e->ctxAccess);
    float extent = std::max(annot->bounds.dx, annot->bounds.dy);
    if (!annot->pdfannot || !(extent > 0 && zoom > 0)) return nullptr;
    float scale = std::min(zoom, 1536.f / extent);
    auto ctm = fz_pre_scale(fz_rotate((float)rotation), scale, scale);
    fz_pixmap* pixmap = nullptr;
    RenderedBitmap* bitmap = nullptr;
    fz_var(pixmap);
    fz_try(ctx) {
        pixmap = pdf_new_pixmap_from_annot(ctx, annot->pdfannot, ctm, fz_device_bgr(ctx), nullptr, 1);
        bitmap = NewRenderedFzPixmap(ctx, pixmap);
    }
    fz_always(ctx) { fz_drop_pixmap(ctx, pixmap); }
    fz_catch(ctx) { fz_report_error(ctx); return nullptr; }
    return bitmap;
}

// InkList, L and Vertices own the geometry. Their PDF Rect also includes
// stroke padding and arrowheads, which must not scale with the path.
static void TransformMarkPath(std::vector<fz_point>& points, RectF old, RectF target) {
    auto lo = points.front(), hi = lo;
    for (auto p : points) {
        lo.x = std::min(lo.x, p.x); hi.x = std::max(hi.x, p.x);
        lo.y = std::min(lo.y, p.y); hi.y = std::max(hi.y, p.y);
    }
    auto map = [](float v, float start, float end, float shift, float growth) {
        float length = end - start;
        if (growth == 0) return v + shift;
        if (length < .001f) return v + shift + growth * .5f;
        float size = std::max(std::min(1.f, length), length + growth);
        if (fabsf(shift + growth) < .001f) shift = length - size;
        return start + shift + (v - start) * size / length;
    };
    for (auto& p : points) {
        p.x = map(p.x, lo.x, hi.x, target.x - old.x, target.dx - old.dx);
        p.y = map(p.y, lo.y, hi.y, target.y - old.y, target.dy - old.dy);
    }
}

void SetRect(Annotation* annot, RectF r) {
    if (!CanEditAnnotation(annot)) return;
    AnnotationEdit edit(annot, MarkField::Position);
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    bool failed = false;
    {
        auto ctx = e->Ctx();
        ScopedCritSec cs(e->ctxAccess);
        std::vector<fz_point> points;
        std::vector<int> counts;
        auto type = annot->type;
        auto old = annot->bounds;
        fz_try(ctx) {
            if (type == AnnotationType::Line || type == AnnotationType::Ink ||
                type == AnnotationType::PolyLine || type == AnnotationType::Polygon) {
                if (type == AnnotationType::Line) {
                    points.resize(2);
                    pdf_annot_line(ctx, a, &points[0], &points[1]);
                } else if (type == AnnotationType::Ink) {
                    int n = pdf_annot_ink_list_count(ctx, a);
                    for (int i = 0; i < n; ++i) {
                        int count = pdf_annot_ink_list_stroke_count(ctx, a, i);
                        counts.push_back(count);
                        for (int j = 0; j < count; ++j)
                            points.push_back(pdf_annot_ink_list_stroke_vertex(ctx, a, i, j));
                    }
                } else {
                    int n = pdf_annot_vertex_count(ctx, a);
                    for (int i = 0; i < n; ++i) points.push_back(pdf_annot_vertex(ctx, a, i));
                }
                if (points.empty()) fz_throw(ctx, FZ_ERROR_FORMAT, "Empty annotation path");
                TransformMarkPath(points, old, r);
                if (type == AnnotationType::Line)
                    pdf_set_annot_line(ctx, a, points[0], points[1]);
                else if (type == AnnotationType::Ink)
                    pdf_set_annot_ink_list(ctx, a, (int)counts.size(), counts.data(), points.data());
                else
                    pdf_set_annot_vertices(ctx, a, (int)points.size(), points.data());
            } else {
                // MuPDF's setter takes the design rectangle without the border.
                auto rc = pdf_annot_rect(ctx, a);
                rc.x0 += r.x - old.x;
                rc.y0 += r.y - old.y;
                rc.x1 += r.x - old.x + r.dx - old.dx;
                rc.y1 += r.y - old.y + r.dy - old.dy;
                rc.x1 = std::max(rc.x0 + 1.f, rc.x1);
                rc.y1 = std::max(rc.y0 + 1.f, rc.y1);
                pdf_set_annot_rect(ctx, a, rc);
            }
            RefreshAnnotationAppearance(ctx, a);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            // can happen for non-moveable annotations
            failed = true;
            logf("SetRect(): failed to update annotation geometry\n");
        }
    }
    ReportIf(failed);
    if (failed) {
        return;
    }
    annot->bounds = GetBounds(annot);
    // must be called outside ctxAccess to avoid deadlock with pagesAccess
    MarkNotificationAsModified(e, annot);
}

const char* Author(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);

    const char* s = nullptr;

    fz_var(s);
    fz_try(ctx) {
        s = pdf_annot_author(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        s = nullptr;
    }
    if (!s || str::IsEmptyOrWhiteSpace(s)) {
        return {};
    }
    return s;
}

int Quadding(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    int res = 0;
    fz_try(ctx) {
        res = pdf_annot_quadding(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("Quadding(): pdf_annot_quadding() failed\n");
    }
    return res;
}

static bool IsValidQuadding(int i) {
    return i >= 0 && i <= 2;
}

// return true if changed
bool SetQuadding(Annotation* annot, int newQuadding) {
    if (!IsValidQuadding(newQuadding)) return false;
    return ChangeAnnotation(annot, MarkField::Alignment, [&](fz_context* ctx, pdf_annot* a) {
        if (pdf_annot_quadding(ctx, a) == newQuadding) return false;
        pdf_set_annot_quadding(ctx, a, newQuadding);
        return true;
    });
}

TempStr Contents(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    const char* s = nullptr;
    fz_try(ctx) {
        s = pdf_annot_contents(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        s = nullptr;
        logf("Contents(): pdf_annot_contents()\n");
    }
    return (TempStr)s;
}

bool SetContents(Annotation* annot, const char* sv) {
    return ChangeAnnotation(annot, MarkField::Note, [&](fz_context* ctx, pdf_annot* a) {
        if (str::Eq(sv, pdf_annot_contents(ctx, a))) return false;
        pdf_set_annot_contents(ctx, a, sv ? sv : "");
        return true;
    });
}

// -1 if not exist
int PopupId(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    pdf_obj* obj = nullptr;
    int res = -1;
    fz_try(ctx) {
        obj = pdf_dict_get(ctx, pdf_annot_obj(ctx, a), PDF_NAME(Popup));
        if (obj) {
            res = pdf_to_num(ctx, obj);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}

/*
time_t CreationDate(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    auto pdf = annot->pdf;
    ScopedCritSec cs(e->ctxAccess);
    int64_t res = 0;
    fz_try(ctx)
    {
        res = pdf_annot_creation_date(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}
*/

time_t ModificationDate(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    int64_t res = 0;
    fz_try(ctx) {
        res = pdf_annot_modification_date(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return res;
}

// return empty() if no icon
const char* IconName(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    bool hasIcon = false;
    const char* iconName = nullptr;
    fz_try(ctx) {
        hasIcon = pdf_annot_has_icon_name(ctx, a);
        if (hasIcon) {
            // can only call if pdf_annot_has_icon_name() returned true
            iconName = pdf_annot_icon_name(ctx, a);
        }
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return iconName;
}

void SetIconName(Annotation* annot, const char* iconName) {
    ChangeAnnotation(annot, MarkField::Icon, [&](fz_context* ctx, pdf_annot* a) {
        if (!iconName || str::Eq(pdf_annot_icon_name(ctx, a), iconName)) return false;
        pdf_set_annot_icon_name(ctx, a, iconName);
        return true;
    });
}

static void SetLineStyle(Annotation* annot, int style, bool start) {
    ChangeAnnotation(annot, start ? MarkField::StartStyle : MarkField::EndStyle, [&](fz_context* ctx, pdf_annot* a) {
        pdf_line_ending first, last;
        pdf_annot_line_ending_styles(ctx, a, &first, &last);
        if ((start ? first : last) == style) return false;
        if (start) pdf_set_annot_line_start_style(ctx, a, (pdf_line_ending)style);
        else pdf_set_annot_line_end_style(ctx, a, (pdf_line_ending)style);
        return true;
    });
}

void SetLineEndStyles(Annotation* annot, int end) {
    SetLineStyle(annot, end, false);
}

void SetLineStartStyles(Annotation* annot, int start) {
    SetLineStyle(annot, start, true);
}

void PdfColorToFloat(PdfColor c, float rgb[3]) {
    u8 r, g, b, a;
    UnpackPdfColor(c, r, g, b, a);
    rgb[0] = (float)r / 255.0f;
    rgb[1] = (float)g / 255.0f;
    rgb[2] = (float)b / 255.0f;
}

static float GetOpacityFloat(PdfColor c) {
    u8 alpha = GetAlpha(c);
    return alpha / 255.0f;
}

static PdfColor MkPdfColorFromFloat(float rf, float gf, float bf) {
    u8 r = (u8)(rf * 255.0f);
    u8 g = (u8)(gf * 255.0f);
    u8 b = (u8)(bf * 255.0f);
    return MkPdfColor(r, g, b, 0xff);
}

// n = 1 (grey), 3 (rgb) or 4 (cmyk).
static PdfColor PdfColorFromFloat(fz_context* ctx, int n, float color[4]) {
    if (n == 0) {
        return 0; // transparent
    }
    if (n == 1) {
        return MkPdfColorFromFloat(color[0], color[0], color[0]);
    }
    if (n == 3) {
        return MkPdfColorFromFloat(color[0], color[1], color[2]);
    }
    if (n == 4) {
        float rgb[4]{};
        fz_try(ctx) {
            fz_convert_color(ctx, fz_device_cmyk(ctx), color, fz_device_rgb(ctx), rgb, nullptr,
                             fz_default_color_params);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
        }
        return MkPdfColorFromFloat(rgb[0], rgb[1], rgb[2]);
    }
    ReportIf(true);
    return 0;
}

PdfColor GetColor(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    float color[4]{};
    int n = -1;
    fz_try(ctx) {
        pdf_annot_color(ctx, a, &n, color);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        n = -1;
    }
    if (n == -1) {
        return 0;
    }
    PdfColor res = PdfColorFromFloat(ctx, n, color);
    return res;
}

// return true if color changed
static bool SetAnnotationColor(Annotation* annot, PdfColor c, bool fill) {
    return ChangeAnnotation(annot, fill ? MarkField::Fill : MarkField::Color, [&](fz_context* ctx, pdf_annot* a) {
        float old[4]{}, rgb[3]{};
        int n = 0, channels = c ? 3 : 0;
        if (fill) pdf_annot_interior_color(ctx, a, &n, old);
        else pdf_annot_color(ctx, a, &n, old);
        PdfColorToFloat(c, rgb);
        bool colorChanged = n != channels || !std::equal(rgb, rgb + channels, old);
        float opacity = GetOpacityFloat(c);
        bool alphaChanged = !fill && c && pdf_annot_opacity(ctx, a) != opacity;
        if (colorChanged) {
            if (fill) pdf_set_annot_interior_color(ctx, a, channels, rgb);
            else pdf_set_annot_color(ctx, a, channels, rgb);
        }
        if (alphaChanged) {
            fz_try(ctx) { pdf_set_annot_opacity(ctx, a, opacity); }
            fz_catch(ctx) { fz_report_error(ctx); return colorChanged; }
        }
        return colorChanged || alphaChanged;
    });
}

bool SetColor(Annotation* annot, PdfColor c) {
    return SetAnnotationColor(annot, c, false);
}

PdfColor InteriorColor(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    float color[4]{};
    int n = -1;
    fz_try(ctx) {
        pdf_annot_interior_color(ctx, a, &n, color);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        n = -1;
    }
    if (n == -1) {
        return 0;
    }
    PdfColor res = PdfColorFromFloat(ctx, n, color);
    return res;
}

bool SetInteriorColor(Annotation* annot, PdfColor c) {
    return SetAnnotationColor(annot, c, true);
}

const char* DefaultAppearanceTextFont(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    const char* fontName = nullptr;
    float sizeF{0.0};
    int n = 0;
    float textColor[4]{};
    fz_try(ctx) {
        pdf_annot_default_appearance(ctx, a, &fontName, &sizeF, &n, textColor);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return fontName;
}

static void ChangeTextAppearance(Annotation* annot, MarkField field, const char* font, int size, PdfColor color) {
    ChangeAnnotation(annot, field, [&](fz_context* ctx, pdf_annot* a) {
        const char* name = nullptr;
        float em = 0, rgb[4]{};
        int channels = 0;
        pdf_annot_default_appearance(ctx, a, &name, &em, &channels, rgb);
        if (field == MarkField::Font) {
            if (!font || str::Eq(name, font)) return false;
            name = font;
        } else if (field == MarkField::Size) {
            if (em == size) return false;
            em = (float)size;
        } else {
            float next[3]{};
            PdfColorToFloat(color, next);
            if (channels == 3 && std::equal(next, next + 3, rgb)) return false;
            std::copy(next, next + 3, rgb);
            channels = 3;
        }
        pdf_set_annot_default_appearance(ctx, a, name, em, channels, rgb);
        return true;
    });
}

void SetDefaultAppearanceTextFont(Annotation* annot, const char* sv) {
    ChangeTextAppearance(annot, MarkField::Font, sv, 0, 0);
}

int DefaultAppearanceTextSize(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    const char* fontName = nullptr;
    float sizeF{0.0};
    int n = 0;
    float textColor[4]{};
    fz_try(ctx) {
        pdf_annot_default_appearance(ctx, a, &fontName, &sizeF, &n, textColor);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    return (int)sizeF;
}

void SetDefaultAppearanceTextSize(Annotation* annot, int textSize) {
    ChangeTextAppearance(annot, MarkField::Size, nullptr, textSize, 0);
}

PdfColor DefaultAppearanceTextColor(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    const char* fontName = nullptr;
    float sizeF{0.0};
    int n = 0;
    float textColor[4]{};
    fz_try(ctx) {
        pdf_annot_default_appearance(ctx, a, &fontName, &sizeF, &n, textColor);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
    }
    PdfColor res = PdfColorFromFloat(ctx, n, textColor);
    return res;
}

void SetDefaultAppearanceTextColor(Annotation* annot, PdfColor col) {
    ChangeTextAppearance(annot, MarkField::TextColor, nullptr, 0, col);
}

void GetLineEndingStyles(Annotation* annot, int* start, int* end) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    pdf_line_ending leStart = PDF_ANNOT_LE_NONE;
    pdf_line_ending leEnd = PDF_ANNOT_LE_NONE;
    fz_try(ctx) {
        pdf_annot_line_ending_styles(ctx, a, &leStart, &leEnd);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("GetLineEndingStyles: pdf_annot_line_ending_styles() failed\n");
    }
    *start = (int)leStart;
    *end = (int)leEnd;
}

int BorderWidth(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    float res = 0;
    fz_try(ctx) {
        res = pdf_annot_border(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("BorderWidth: pdf_annot_border() failed\n");
    }

    return (int)res;
}

void SetBorderWidth(Annotation* annot, int newWidth) {
    ChangeAnnotation(annot, MarkField::Width, [&](fz_context* ctx, pdf_annot* a) {
        if (pdf_annot_border_width(ctx, a) == newWidth) return false;
        pdf_set_annot_border_width(ctx, a, (float)newWidth);
        return true;
    });
}

int Opacity(Annotation* annot) {
    EngineMupdf* e = annot->engine;
    auto a = annot->pdfannot;
    auto ctx = e->Ctx();
    ScopedCritSec cs(e->ctxAccess);
    float fopacity = 0;
    fz_try(ctx) {
        fopacity = pdf_annot_opacity(ctx, a);
    }
    fz_catch(ctx) {
        fz_report_error(ctx);
        logf("Opacity: pdf_annot_opacity() failed\n");
    }
    int res = (int)(fopacity * 255.f);
    return res;
}

void SetOpacity(Annotation* annot, int newOpacity) {
    ChangeAnnotation(annot, MarkField::Opacity, [&](fz_context* ctx, pdf_annot* a) {
        float opacity = std::clamp(newOpacity, 0, 255) / 255.f;
        if (pdf_annot_opacity(ctx, a) == opacity) return false;
        pdf_set_annot_opacity(ctx, a, opacity);
        return true;
    });
}

static const char* getuser(void) {
    const char* u;
    u = getenv("USER");
    if (!u) {
        u = getenv("USERNAME");
    }
    if (!u) {
        u = "user";
    }
    return u;
}

static TempStr GetAnnotationTextIconTemp() {
    char* s = str::DupTemp(gGlobalPrefs->annotations.textIconType);
    // this way user can use "new paragraph" and we'll match "NewParagraph"
    str::RemoveCharsInPlace(s, " ");
    int idx = seqstrings::StrToIdxIS(gAnnotationTextIcons, s);
    if (idx < 0) {
        return (char*)"Note";
    }
    char* real = (char*)seqstrings::IdxToStr(gAnnotationTextIcons, idx);
    return real;
}

static AnnotationType supportsInteriorColor[] = {
    AnnotationType::Circle,  AnnotationType::Line,   AnnotationType::PolyLine,
    AnnotationType::Polygon, AnnotationType::Square,
};

// rect_subtypes in pdf-annot.c plus the path types transformed by SetRect().
// TODO: should include AnnotationType::ThreeD but mupdf doesn't
static AnnotationType moveableAnnotations[] = {
    AnnotationType::Text,           AnnotationType::FreeText, AnnotationType::Square, AnnotationType::Circle,
    AnnotationType::Redact,         AnnotationType::Stamp,    AnnotationType::Caret,  AnnotationType::Popup,
    AnnotationType::FileAttachment, AnnotationType::Sound,    AnnotationType::Movie,  AnnotationType::Widget,
    AnnotationType::Line,           AnnotationType::Ink,      AnnotationType::Polygon, AnnotationType::PolyLine,
};

static AnnotationType supportsBorder[] = {
    AnnotationType::FreeText, AnnotationType::Ink,     AnnotationType::Line,     AnnotationType::Square,
    AnnotationType::Circle,   AnnotationType::Polygon, AnnotationType::PolyLine,
};

static AnnotationType supportsColor[] = {
    AnnotationType::Stamp,     AnnotationType::Text,      AnnotationType::FileAttachment,
    AnnotationType::Sound,     AnnotationType::Caret,     AnnotationType::FreeText,
    AnnotationType::Ink,       AnnotationType::Line,      AnnotationType::Square,
    AnnotationType::Circle,    AnnotationType::Polygon,   AnnotationType::PolyLine,
    AnnotationType::Highlight, AnnotationType::Underline, AnnotationType::StrikeOut,
    AnnotationType::Squiggly,
};

static bool IsAnnotationInList(AnnotationType tp, AnnotationType* allowed, int nAllowed) {
    if (!allowed) {
        return true;
    }
    for (int i = 0; i < nAllowed; i++) {
        AnnotationType tp2 = allowed[i];
        if (tp2 == tp) {
            return true;
        }
    }
    return false;
}

bool AnnotationCanBeMoved(AnnotationType tp) {
    return IsAnnotationInList(tp, moveableAnnotations, dimofi(moveableAnnotations));
}

bool AnnotationCanBeResized(AnnotationType tp) {
    switch (tp) {
        // TODO: for now don't allow resizing text annotation because it's just an icon
        // would have to figure out how to change the size of the icon
        case AnnotationType::Text:
            return false;
    }
    return AnnotationCanBeMoved(tp);
}

bool AnnotationSupportsInteriorColor(AnnotationType tp) {
    return IsAnnotationInList(tp, supportsInteriorColor, dimofi(supportsInteriorColor));
}

bool AnnotationSupportsBorder(AnnotationType tp) {
    return IsAnnotationInList(tp, supportsBorder, dimofi(supportsBorder));
}

bool AnnotationSupportsColor(AnnotationType tp) {
    return IsAnnotationInList(tp, supportsColor, dimofi(supportsColor));
}

Annotation* EngineMupdfCreateAnnotation(EngineBase* engine, int pageNo, PointF pos, AnnotCreateArgs* args) {
    static const float black[3] = {0, 0, 0};

    EngineMupdf* epdf = AsEngineMupdf(engine);
    fz_context* ctx = epdf->Ctx();

    auto pageInfo = epdf->GetFzPageInfo(pageNo, true);
    pdf_annot* annot = nullptr;
    auto typ = args->annotType;
    auto col = args->col;
    auto bgCol = args->bgCol;
    auto interiorCol = args->interiorCol;
    if (!pageInfo || !pageInfo->page) return nullptr;
    bool dirty = epdf->modifiedAnnotations;
    std::vector<fz_quad> quads;
    if (args->selection) {
        quads.reserve(args->selection->Size());
        for (auto& r : *args->selection) quads.push_back(fz_quad_from_rect(ToFzRect(r)));
        if (quads.empty()) return nullptr;
    }
    fz_var(annot);
    std::vector<fz_point> path;
    if (typ == AnnotationType::Ink) {
        if (!args->stroke || args->strokeSize < 2) return nullptr;
        path.reserve(args->strokeSize);
        for (int i=0;i<args->strokeSize;i++) path.push_back({args->stroke[i].x,args->stroke[i].y});
    }
    {
        ScopedCritSec cs(epdf->ctxAccess);

        fz_try(ctx) {
            auto page = pdf_page_from_fz_page(ctx, pageInfo->page);
            enum pdf_annot_type atyp = (enum pdf_annot_type)typ;

            annot = pdf_create_annot(ctx, page, atyp);

            pdf_set_annot_modification_date(ctx, annot, time(nullptr));
            if (pdf_annot_has_author(ctx, annot)) {
                char* defAuthor = gGlobalPrefs->annotations.defaultAuthor;
                // if "(none)" we don't set it
                if (!str::Eq(defAuthor, "(none)")) {
                    const char* author = getuser();
                    if (!str::IsEmptyOrWhiteSpace(defAuthor)) {
                        author = defAuthor;
                    }
                    pdf_set_annot_author(ctx, annot, author);
                }
            }

            switch (typ) {
                case AnnotationType::Ink: {
                    pdf_set_annot_ink_list(ctx, annot, 1, &args->strokeSize, path.data());
                    pdf_set_annot_border_width(ctx, annot, (float)std::max(1, args->borderWidth));
                } break;
                case AnnotationType::Link:
                case AnnotationType::Polygon:
                case AnnotationType::Redact:
                case AnnotationType::Popup:
                case AnnotationType::PolyLine:
                case AnnotationType::Unknown:
                case AnnotationType::FileAttachment:
                case AnnotationType::Sound:
                case AnnotationType::Movie:
                case AnnotationType::RichMedia:
                case AnnotationType::Widget:
                case AnnotationType::Screen:
                case AnnotationType::PrinterMark:
                case AnnotationType::Watermark:
                case AnnotationType::TrapNet:
                case AnnotationType::ThreeD:
                case AnnotationType::Projection:
                    // do nothing
                    break;

                case AnnotationType::Highlight:
                case AnnotationType::Underline:
                case AnnotationType::Squiggly:
                case AnnotationType::StrikeOut: {
                    if (!quads.empty()) pdf_set_annot_quad_points(ctx, annot, (int)quads.size(), quads.data());
                    if (!str::IsEmptyOrWhiteSpace(args->content)) {
                        pdf_set_annot_contents(ctx, annot, args->content);
                    }
                } break;
                case AnnotationType::Text:
                case AnnotationType::FreeText:
                case AnnotationType::Stamp:
                case AnnotationType::Caret:
                case AnnotationType::Square:
                case AnnotationType::Circle: {
                    fz_rect trect = pdf_annot_rect(ctx, annot);
                    float dx = trect.x1 - trect.x0;
                    trect.x0 = pos.x;
                    trect.x1 = trect.x0 + dx;
                    float dy = trect.y1 - trect.y0;
                    trect.y0 = pos.y;
                    trect.y1 = trect.y0 + dy;
                    if (auto end = args->endPoint) {
                        trect = {std::min(pos.x,end->x), std::min(pos.y,end->y),
                                 std::max(pos.x,end->x), std::max(pos.y,end->y)};
                    }
                    pdf_set_annot_rect(ctx, annot, trect);
                } break;
                case AnnotationType::Line: {
                    fz_point a{pos.x, pos.y};
                    fz_point b{pos.x + 100, pos.y + 50};
                    if (auto end = args->endPoint) b = {end->x, end->y};
                    pdf_set_annot_line(ctx, annot, a, b);
                    if (args->arrow) pdf_set_annot_line_end_style(ctx, annot, PDF_ANNOT_LE_OPEN_ARROW);
                } break;
            }
            if (typ == AnnotationType::FreeText) {
                if (args->borderWidth >= 0) {
                    pdf_set_annot_border_width(ctx, annot, (float)args->borderWidth);
                }
                if (!str::IsEmptyOrWhiteSpace(args->content)) {
                    pdf_set_annot_contents(ctx, annot, args->content);
                } else {
                    pdf_set_annot_contents(ctx, annot, "This is a text...");
                }
                int fontSize = args->textSize;
                if (fontSize <= 0) {
                    fontSize = 12;
                }
                int nCol = 3;
                const float* fcol = black;
                float textColor[3]{};

                if (col.parsedOk) {
                    PdfColorToFloat(col.pdfCol, textColor);
                    fcol = textColor;
                }
                pdf_set_annot_default_appearance(ctx, annot, "Helv", (float)fontSize, nCol, fcol);
                if (bgCol.parsedOk) {
                    float bgColor[3]{};
                    PdfColorToFloat(bgCol.pdfCol, bgColor);
                    pdf_set_annot_color(ctx, annot, 3, bgColor);
                }
                // 100 is fuly opaque, the default
                if (args->opacity < 100) {
                    float fop = (float)args->opacity / 100.0f;
                    pdf_set_annot_opacity(ctx, annot, fop);
                }
            }

            // Finish geometry and style before publishing a single history entry.
            if (typ == AnnotationType::Text) {
                auto icon = GetAnnotationTextIconTemp();
                if (!str::EqI(icon, "Note")) pdf_set_annot_icon_name(ctx, annot, icon);
            }
            if (args->endPoint && args->borderWidth > 0)
                pdf_set_annot_border_width(ctx, annot, (float)args->borderWidth);
            if (col.parsedOk && typ != AnnotationType::FreeText && AnnotationSupportsColor(typ)) {
                float rgb[3]{};
                PdfColorToFloat(col.pdfCol, rgb);
                pdf_set_annot_color(ctx, annot, col.pdfCol ? 3 : 0, rgb);
                if (col.pdfCol) pdf_set_annot_opacity(ctx, annot, GetOpacityFloat(col.pdfCol));
            }
            if (interiorCol.parsedOk && AnnotationSupportsInteriorColor(typ)) {
                float interiorColor[3]{};
                PdfColorToFloat(interiorCol.pdfCol, interiorColor);
                pdf_set_annot_interior_color(ctx, annot, 3, interiorColor);
            }
            pdf_update_annot(ctx, annot);
        }
        fz_catch(ctx) {
            fz_report_error(ctx);
            if (annot) {
                fz_try(ctx) { pdf_delete_annot(ctx, pdf_annot_page(ctx, annot), annot); }
                fz_catch(ctx) { fz_report_error(ctx); }
                pdf_drop_annot(ctx, annot);
                annot = nullptr;
            }
        }
        if (!annot) {
            return nullptr;
        }
    }

    auto res = MakeAnnotationWrapper(epdf, annot, pageNo);
    if (!res) {pdf_drop_annot(ctx, annot);return nullptr;}
    auto& history = HistoryOf(epdf);
    history.push(epdf, {res, AnnotationChange::Add, dirty, args->batch});
    MarkNotificationAsModified(epdf, res, AnnotationChange::Add);

    {
        ScopedCritSec guard(epdf->ctxAccess);
        pdf_drop_annot(ctx, annot);
    }
    return res;
}

AnnotationType CmdIdToAnnotationType(int cmdId) {
    // clang-format off
    switch (cmdId) {
        case CmdCreateAnnotText:           return AnnotationType::Text;
        case CmdCreateAnnotLink:           return AnnotationType::Link;
        case CmdCreateAnnotFreeText:       return AnnotationType::FreeText;
        case CmdCreateAnnotLine:           return AnnotationType::Line;
        case CmdCreateAnnotSquare:         return AnnotationType::Square;
        case CmdCreateAnnotCircle:         return AnnotationType::Circle;
        case CmdCreateAnnotPolygon:        return AnnotationType::Polygon;
        case CmdCreateAnnotPolyLine:       return AnnotationType::PolyLine;
        case CmdCreateAnnotHighlight:      return AnnotationType::Highlight;
        case CmdCreateAnnotUnderline:      return AnnotationType::Underline;
        case CmdCreateAnnotSquiggly:       return AnnotationType::Squiggly;
        case CmdCreateAnnotStrikeOut:      return AnnotationType::StrikeOut;
        case CmdCreateAnnotRedact:         return AnnotationType::Redact;
        case CmdCreateAnnotStamp:          return AnnotationType::Stamp;
        case CmdCreateAnnotCaret:          return AnnotationType::Caret;
        case CmdCreateAnnotInk:            return AnnotationType::Ink;
        case CmdCreateAnnotPopup:          return AnnotationType::Popup;
        case CmdCreateAnnotFileAttachment: return AnnotationType::FileAttachment;
    }
    // clang-format on
    return AnnotationType::Unknown;
}
