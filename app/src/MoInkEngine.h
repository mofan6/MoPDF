// One history per open PDF. The cursor separates applied and redoable steps.
// Each entry owns only the data required to run the inverse operation.
#include <vector>
enum class MarkField {
    None, Position, Alignment, Note, Icon, EndStyle, StartStyle, Color, Fill, Font, Size, TextColor, Width, Opacity
};

struct AnnotationHistory {
    struct Entry {
        Annotation* mark;
        AnnotationChange action;
        bool wasDirty;
        unsigned batch;
        pdf_obj* saved = nullptr;
        int index = -1, popupIndex = -1, listIndex = -1;
        MarkField field = MarkField::None;
        ULONGLONG stamp = 0;
    };
    std::vector<Entry> steps;
    size_t cursor = 0;
    unsigned serial = 0;

    void push(EngineMupdf* e, Entry entry) {
        ScopedCritSec guard(e->ctxAccess);
        auto ctx = e->Ctx();
        while (cursor < steps.size()) {
            pdf_drop_obj(ctx, steps.back().saved);
            steps.pop_back();
        }
        // Never trim a multi-page selection or eraser stroke halfway through.
        while (cursor >= 128 && (!entry.batch || entry.batch != steps.back().batch)) {
            auto oldest = steps.front().batch;
            size_t n = 0;
            do { pdf_drop_obj(ctx, steps[n++].saved); }
            while (oldest && n < cursor && steps[n].batch == oldest);
            steps.erase(steps.begin(), steps.begin()+n);
            cursor -= n;
        }
        steps.push_back(entry);
        ++cursor;
    }
};
static AnnotationHistory& HistoryOf(EngineMupdf* e) {
    if (!e->annotationHistory) e->annotationHistory = new AnnotationHistory();
    return *e->annotationHistory;
}
void ClearAnnotationHistory(EngineMupdf* e) {
    auto history = e->annotationHistory;
    if (!history) return;
    ScopedCritSec guard(e->ctxAccess);
    for (auto& step : history->steps) pdf_drop_obj(e->_ctx, step.saved);
    delete history;
    e->annotationHistory = nullptr;
}
unsigned NextAnnotationBatch(EngineBase* engine) {
    return ++HistoryOf(AsEngineMupdf(engine)).serial;
}
bool CanUndoAnnotation(EngineBase* engine) {
    auto history = AsEngineMupdf(engine)->annotationHistory;
    return history && history->cursor != 0;
}
bool CanRedoAnnotation(EngineBase* engine) {
    auto history = AsEngineMupdf(engine)->annotationHistory;
    return history && history->cursor < history->steps.size();
}
static constexpr int protectedMark = PDF_ANNOT_IS_LOCKED | PDF_ANNOT_IS_READ_ONLY | PDF_ANNOT_IS_LOCKED_CONTENTS;
static constexpr int hiddenMark = PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_INVISIBLE | PDF_ANNOT_IS_NO_VIEW;
bool CanEditAnnotation(Annotation* a) {
    if (!a || !a->engine || !a->pdfannot) return false;
    auto ctx = a->engine->Ctx();
    ScopedCritSec guard(a->engine->ctxAccess);
    int flags = 0;
    fz_try(ctx) { flags = pdf_annot_flags(ctx, a->pdfannot); }
    fz_catch(ctx) { fz_report_error(ctx); return false; }
    return !(flags & protectedMark);
}

struct AnnotationEdit {
    EngineMupdf* e;
    unsigned revision;
    AnnotationHistory::Entry step;
    bool merge = false;
    AnnotationEdit(Annotation* a, MarkField field) : e(a->engine), revision(e->annotationRevision),
        step{a, AnnotationChange::Modify, e->modifiedAnnotations, 0} {
        auto& history = HistoryOf(e);
        step.field = field;
        step.stamp = GetTickCount64();
        bool continuous = field == MarkField::Note || field == MarkField::Width ||
                          field == MarkField::Size || field == MarkField::Opacity;
        if (continuous && history.cursor && history.cursor == history.steps.size()) {
            auto& last = history.steps.back();
            merge = last.mark == a && last.field == field && step.stamp - last.stamp < 650;
            if (merge) return;
        }
        auto ctx = e->Ctx();
        ScopedCritSec guard(e->ctxAccess);
        fz_try(ctx) {
            auto obj = pdf_annot_obj(ctx, a->pdfannot);
            step.saved = pdf_deep_copy_obj(ctx, pdf_resolve_indirect(ctx, obj));
        }
        fz_catch(ctx) { fz_report_error(ctx); }
    }
    ~AnnotationEdit() {
        auto& history = HistoryOf(e);
        if (revision == e->annotationRevision) {
            ScopedCritSec guard(e->ctxAccess);
            pdf_drop_obj(e->Ctx(), step.saved);
        } else if (merge) history.steps.back().stamp = step.stamp;
        else if (step.saved) history.push(e, step);
        else ClearAnnotationHistory(e);
    }
};

// A setter can succeed even if appearance generation fails (for example
// when a font is missing). Keep the actual edit dirty and undoable.
static void RefreshAnnotationAppearance(fz_context* ctx, pdf_annot* a) {
    fz_try(ctx) { pdf_update_annot(ctx, a); }
    fz_catch(ctx) { fz_report_error(ctx); }
}

template <typename Change>
static bool ChangeAnnotation(Annotation* a, MarkField field, Change change) {
    if (!CanEditAnnotation(a)) return false;
    AnnotationEdit edit(a, field);
    auto e = a->engine;
    {
        ScopedCritSec guard(e->ctxAccess);
        auto ctx = e->Ctx();
        bool changed = false;
        fz_try(ctx) { changed = change(ctx, a->pdfannot); }
        fz_catch(ctx) { fz_report_error(ctx); return false; }
        if (!changed) return false;
        RefreshAnnotationAppearance(ctx, a->pdfannot);
        // The broad phase of hit testing uses the cached display bounds.
        if (field == MarkField::Width || field == MarkField::StartStyle ||
            field == MarkField::EndStyle || field == MarkField::Icon)
            GetBounds(a);
    }
    // Notify after releasing ctxAccess to preserve lock order with pagesAccess.
    MarkNotificationAsModified(e, a);
    return true;
}

static bool ReverseMark(EngineMupdf* e, AnnotationHistory::Entry& step) {
    auto a = step.mark;
    auto ctx = e->Ctx();
    auto pi = e->GetFzPageInfo(a->pageNo, true);
    if (!pi || !pi->page) return false;
    const bool detach = step.action == AnnotationChange::Add;
    const bool attach = step.action == AnnotationChange::Remove;
    if (attach ? (!step.saved || a->pdfannot) : !a->pdfannot) return false;
    bool dirty = e->modifiedAnnotations;
    pdf_obj* inverse = nullptr;
    fz_var(inverse);
    {
        ScopedCritSec guard(e->ctxAccess);
        fz_try(ctx) {
            auto page = pdf_page_from_fz_page(ctx, pi->page);
            auto array = pdf_dict_get(ctx, page->obj, PDF_NAME(Annots));
            if (detach) {
                auto obj = pdf_annot_obj(ctx, a->pdfannot);
                step.index = pdf_array_find(ctx, array, obj);
                step.listIndex = pi->annotations.Find(a);
                auto popup = pdf_dict_get(ctx, obj, PDF_NAME(Popup));
                step.popupIndex = popup ? pdf_array_find(ctx, array, popup) : -1;
                if (step.index < 0 || step.listIndex < 0)
                    fz_throw(ctx, FZ_ERROR_GENERIC, "Detached annotation");
                inverse = pdf_keep_obj(ctx, obj);
                pdf_delete_annot(ctx, page, a->pdfannot);
                a->pdfannot = nullptr;
                step.action = AnnotationChange::Remove;
            } else if (attach) {
                auto popup = pdf_dict_get(ctx, step.saved, PDF_NAME(Popup));
                auto insert = [&](pdf_obj* obj, int i) {
                    if (i >= 0 && obj && pdf_array_find(ctx, array, obj) < 0)
                        pdf_array_insert(ctx, array, obj, std::min(i, pdf_array_len(ctx, array)));
                };
                if (step.popupIndex < step.index) insert(popup, step.popupIndex);
                insert(step.saved, step.index);
                if (step.popupIndex >= step.index) insert(popup, step.popupIndex);
                pdf_sync_annots(ctx, page);
                for (auto p=pdf_first_annot(ctx,page); p; p=pdf_next_annot(ctx,p)) {
                    if (!pdf_objcmp(ctx, pdf_annot_obj(ctx,p), step.saved)) {
                        a->pdfannot = p;
                        break;
                    }
                }
                if (!a->pdfannot) fz_throw(ctx, FZ_ERROR_GENERIC, "Could not restore annotation");
                step.action = AnnotationChange::Add;
            } else {
                auto obj = pdf_annot_obj(ctx, a->pdfannot);
                inverse = pdf_deep_copy_obj(ctx, pdf_resolve_indirect(ctx, obj));
                for (int i = pdf_dict_len(ctx, obj)-1; i >= 0; --i) {
                    auto key = pdf_dict_get_key(ctx, obj, i);
                    if (!pdf_dict_get(ctx, step.saved, key)) pdf_dict_del(ctx, obj, key);
                }
                for (int i = 0; i < pdf_dict_len(ctx, step.saved); ++i)
                    pdf_dict_put(ctx, obj, pdf_dict_get_key(ctx, step.saved, i), pdf_dict_get_val(ctx, step.saved, i));
                pdf_dirty_annot(ctx, a->pdfannot);
                RefreshAnnotationAppearance(ctx, a->pdfannot);
            }
        }
        fz_catch(ctx) {
            pdf_drop_obj(ctx, inverse);
            fz_report_error(ctx);
            return false;
        }
        pdf_drop_obj(ctx, step.saved);
        step.saved = inverse;
    }
    if (a->pdfannot) a->bounds = GetBounds(a);
    MarkNotificationAsModified(e, a, step.action, step.listIndex);
    e->modifiedAnnotations = step.wasDirty;
    step.wasDirty = dirty;
    step.stamp = 0;
    return true;
}

bool DeleteAnnotation(Annotation* a, unsigned batch) {
    if (!CanEditAnnotation(a)) return false;
    auto e = a->engine;
    AnnotationHistory::Entry entry{a, AnnotationChange::Add, true, batch};
    if (!ReverseMark(e, entry)) return false;
    HistoryOf(e).push(e, entry);
    return true;
}

bool ReplayAnnotation(EngineBase* engine, bool redo, Annotation** affected) {
    if (redo ? !CanRedoAnnotation(engine) : !CanUndoAnnotation(engine)) return false;
    auto e = AsEngineMupdf(engine);
    auto& h = HistoryOf(e);
    const size_t start = h.cursor;
    auto available = [&] { return redo ? h.cursor < h.steps.size() : h.cursor != 0; };
    auto next = [&]() -> AnnotationHistory::Entry& { return h.steps[redo ? h.cursor : h.cursor - 1]; };
    const auto batch = next().batch;
    do {
        auto& step = next();
        if (!ReverseMark(e, step)) {
            while (h.cursor != start) {
                auto& rollback = h.steps[redo ? h.cursor - 1 : h.cursor];
                if (!ReverseMark(e, rollback)) break;
                if (redo) --h.cursor; else ++h.cursor;
            }
            return false;
        }
        if (affected) *affected = step.mark->pdfannot ? step.mark : nullptr;
        if (redo) ++h.cursor; else --h.cursor;
    } while (batch && available() && next().batch == batch);
    return true;
}

static bool IsTextMarkup(AnnotationType type) {
    return type == AnnotationType::Highlight || type == AnnotationType::Underline ||
           type == AnnotationType::Squiggly || type == AnnotationType::StrikeOut;
}

// Clip the centre line of each text quad to the selected runs. Splitting both
// edges at the same fractions keeps the original angle and thickness.
static bool CutTextQuad(fz_quad q, const Vec<RectF>& lines, std::vector<fz_quad>& keep) {
    auto at = [](fz_point a, fz_point b, float t) -> fz_point {
        return {a.x + t*(b.x-a.x), a.y + t*(b.y-a.y)};
    };
    auto start = at(q.ul, q.ll, .5f), end = at(q.ur, q.lr, .5f);
    float dx = end.x-start.x, dy = end.y-start.y;
    float length = sqrtf(dx*dx + dy*dy);
    std::vector<std::pair<float,float>> cuts;
    for (auto& r : lines) {
        float lo = 0, hi = 1;
        auto clip = [&](float origin, float delta, float a, float b) {
            if (fabsf(delta) < .0001f) return a <= origin && origin < b;
            float x = (a-origin)/delta, y = (b-origin)/delta;
            lo = std::max(lo, std::min(x,y));
            hi = std::min(hi, std::max(x,y));
            return lo < hi;
        };
        if (clip(start.x,dx,r.x,r.x+r.dx) && clip(start.y,dy,r.y,r.y+r.dy) && (hi-lo)*length > .25f)
            cuts.emplace_back(lo, hi);
    }
    if (cuts.empty()) {
        keep.push_back(q);
        return false;
    }
    std::sort(cuts.begin(), cuts.end());
    auto retain = [&](float a, float b) {
        if ((b-a)*length <= .5f) return; // ignore sub-point rounding at glyph boundaries
        keep.push_back({at(q.ul,q.ur,a), at(q.ul,q.ur,b), at(q.ll,q.lr,a), at(q.ll,q.lr,b)});
    };
    float pos = 0;
    for (auto [lo, hi] : cuts) {
        retain(pos, lo);
        pos = std::max(pos, hi);
    }
    retain(pos, 1);
    return true;
}

static bool ClearTextRuns(Annotation* a, const Vec<RectF>& lines, unsigned batch) {
    if (!a->pdfannot || !IsTextMarkup(a->type)) return false;
    auto e = a->engine;
    auto ctx = e->Ctx();
    std::vector<fz_quad> quads;
    {
        ScopedCritSec guard(e->ctxAccess);
        fz_try(ctx) {
            if (!(pdf_annot_flags(ctx, a->pdfannot) & (protectedMark | hiddenMark))) {
                int n = pdf_annot_quad_point_count(ctx, a->pdfannot);
                quads.reserve(n);
                for (int i = 0; i < n; ++i) quads.push_back(pdf_annot_quad_point(ctx, a->pdfannot, i));
            }
        }
        fz_catch(ctx) { fz_report_error(ctx); return false; }
    }
    std::vector<fz_quad> keep;
    bool changed = false;
    for (auto q : quads) changed |= CutTextQuad(q, lines, keep);
    if (!changed) return false;
    if (keep.empty()) return DeleteAnnotation(a, batch);

    // Preserve this annotation's style, note and identity on a partial clear.
    AnnotationEdit edit(a, MarkField::Position);
    if (!edit.step.saved) return false;
    edit.step.batch = batch;
    {
        ScopedCritSec guard(e->ctxAccess);
        fz_try(ctx) {
            pdf_set_annot_quad_points(ctx, a->pdfannot, (int)keep.size(), keep.data());
            RefreshAnnotationAppearance(ctx, a->pdfannot);
        }
        fz_catch(ctx) { fz_report_error(ctx); return false; }
    }
    a->bounds = GetBounds(a);
    MarkNotificationAsModified(e, a);
    return true;
}

bool ClearPageTextMarkup(EngineBase* engine, int pageNo, const Vec<RectF>& lines, unsigned batch) {
    auto page = AsEngineMupdf(engine)->GetFzPageInfo(pageNo, true);
    if (!page || lines.empty()) return false;
    bool changed = false;
    // A fully covered mark is removed from this list in place.
    for (int i = page->annotations.Size()-1; i >= 0; --i)
        changed |= ClearTextRuns(page->annotations[i], lines, batch);
    return changed;
}

// The hand can grab a shape anywhere in its frame. An eraser has to
// touch the outline or a painted interior, including on a resized shape.
static bool EraserHitsShape(fz_context* ctx, Annotation* a, PointF p, float radius) {
    auto mark = a->pdfannot;
    auto rect = pdf_annot_rect(ctx, mark); // centre of the stroke, excluding PDF /RD padding
    float half = pdf_annot_border_width(ctx, mark) * .5f;
    float x = fabsf(p.x - (rect.x0 + rect.x1) * .5f);
    float y = fabsf(p.y - (rect.y0 + rect.y1) * .5f);
    float rx = (rect.x1 - rect.x0) * .5f, ry = (rect.y1 - rect.y0) * .5f;
    auto inside = [&](float pad) {
        float w = rx + pad, h = ry + pad;
        if (w <= 0 || h <= 0 || x > w || y > h) return false;
        if (a->type == AnnotationType::Square) return true;
        float u = x / w, v = y / h;
        return u*u + v*v <= 1;
    };
    float reach = radius + half;
    if (!inside(reach)) return false;
    if (!inside(-reach)) return true;
    float color[4]{};
    int channels = 0;
    pdf_annot_interior_color(ctx, mark, &channels, color);
    return channels > 0;
}

static bool HitsMark(fz_context* ctx, Annotation* a, PointF p, float radius, bool move) {
    auto mark = a->pdfannot;
    if (!mark || (move && !AnnotationCanBeMoved(a->type))) return false;
    int flags = pdf_annot_flags(ctx, mark);
    if (flags & (hiddenMark | protectedMark)) return false;
    if (!move && pdf_annot_opacity(ctx, mark) <= 0) return false;
    auto nearSegment = [&](fz_point start, fz_point end, float r) {
        float dx=end.x-start.x,dy=end.y-start.y;
        float t=std::clamp(((p.x-start.x)*dx+(p.y-start.y)*dy)/std::max(.00001f,dx*dx+dy*dy),0.f,1.f);
        float x=start.x+t*dx-p.x,y=start.y+t*dy-p.y;
        return x*x+y*y <= r*r;
    };
    if (a->type == AnnotationType::Line) {
        fz_point start{}, end{};
        pdf_annot_line(ctx, mark, &start, &end);
        float width = pdf_annot_border_width(ctx, mark);
        float reach = radius + width * .5f;
        if (nearSegment(start, end, reach)) return true;
        pdf_line_ending first, last;
        pdf_annot_line_ending_styles(ctx, mark, &first, &last);
        auto hitsHead = [&](fz_point tip, fz_point other, pdf_line_ending style) {
            bool reverse = style == PDF_ANNOT_LE_R_OPEN_ARROW || style == PDF_ANNOT_LE_R_CLOSED_ARROW;
            bool closed = style == PDF_ANNOT_LE_CLOSED_ARROW || style == PDF_ANNOT_LE_R_CLOSED_ARROW;
            if (!reverse && !closed && style != PDF_ANNOT_LE_OPEN_ARROW) return false;
            float dx = other.x - tip.x, dy = other.y - tip.y;
            float length = hypotf(dx, dy);
            if (length == 0) return false;
            // Match MuPDF's pdf_write_arrow_appearance, including thick arrowheads.
            float k = (reverse ? -1.f : 1.f) * std::max(1.f, width) / length;
            dx *= k;
            dy *= k;
            fz_point base{tip.x + 8.8f*dx, tip.y + 8.8f*dy};
            fz_point left{base.x - 4.5f*dy, base.y + 4.5f*dx};
            fz_point right{base.x + 4.5f*dy, base.y - 4.5f*dx};
            return nearSegment(tip, left, reach) || nearSegment(tip, right, reach) ||
                   (closed && nearSegment(left, right, reach));
        };
        return hitsHead(start, end, first) || hitsHead(end, start, last);
    }
    if (move && a->type != AnnotationType::Ink) return true;
    if (a->type == AnnotationType::Text) return true; // already inside the note icon's display bounds
    if (a->type == AnnotationType::Square || a->type == AnnotationType::Circle)
        return EraserHitsShape(ctx, a, p, radius);
    if (a->type == AnnotationType::Ink) {
        float r = radius + pdf_annot_border_width(ctx, mark) * .5f;
        int n = pdf_annot_ink_list_count(ctx, mark);
        for (int i=0;i<n;i++) {
            int count=pdf_annot_ink_list_stroke_count(ctx,mark,i);
            fz_point prev{};
            for (int j=0;j<count;j++) {
                auto q=pdf_annot_ink_list_stroke_vertex(ctx,mark,i,j);
                if (!j) prev=q;
                if (nearSegment(prev,q,r)) return true;
                prev=q;
            }
        }
    } else if (IsTextMarkup(a->type)) {
        int count=pdf_annot_quad_point_count(ctx,mark);
        for(int i=0;i<count;i++)
            if(fz_is_point_inside_quad({p.x,p.y},pdf_annot_quad_point(ctx,mark,i)))return true;
    }
    return false;
}

static Annotation* FindMark(EngineBase* engine,int pageNo,PointF pos,float radius,bool move) {
    auto e=AsEngineMupdf(engine);
    // Both tools accept a single click. Do not lose it to a renderer busy after undo.
    auto pi=e->GetFzPageInfo(pageNo,true);
    if(!pi)return nullptr;
    auto ctx=e->Ctx();
    ScopedCritSec guard(e->ctxAccess);
    Annotation* hit=nullptr;
    fz_try(ctx) {
        for(int i=pi->annotations.Size()-1;i>=0;i--) {
            auto mark=pi->annotations[i];
            auto r=mark->bounds;
            if(pos.x<r.x-radius || pos.y<r.y-radius || pos.x>r.x+r.dx+radius || pos.y>r.y+r.dy+radius)continue;
            if(HitsMark(ctx,mark,pos,radius,move)){hit=mark;break;}
        }
    }
    fz_catch(ctx){fz_report_error(ctx);hit=nullptr;}
    return hit;
}

Annotation* FindErasableAnnotation(EngineBase* engine,int pageNo,PointF pos,float radius) {
    return FindMark(engine,pageNo,pos,radius,false);
}
Annotation* FindMovableAnnotation(EngineBase* engine,int pageNo,PointF pos,float radius) {
    return FindMark(engine,pageNo,pos,radius,true);
}
