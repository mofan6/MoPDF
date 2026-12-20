/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "utils/BaseUtil.h"
#include "utils/ScopedWin.h"
#include "utils/WinUtil.h"

#include "wingui/UIModels.h"

#include "DocController.h"
#include "EngineBase.h"
#include "TextSelection.h"

uint distSq(int x, int y) {
    return x * x + y * y;
}
// underscore is mainly used for programming and is thus considered a word character
bool isWordChar(WCHAR c) {
    return IsCharAlphaNumeric(c) || c == '_';
}

static bool isDigit(WCHAR c) {
    return c >= '0' && c <= '9';
}

DocumentTextCache::DocumentTextCache(EngineBase* engine) : engine(engine) {
    nPages = engine->PageCount();
    pagesText = AllocArray<PageText>(nPages);
    debugSize = nPages * sizeof(PageText);

    InitializeCriticalSection(&access);
}

DocumentTextCache::~DocumentTextCache() {
    EnterCriticalSection(&access);

    for (int i = 0; i < nPages; i++) {
        FreePageText(&pagesText[i]);
    }
    replacedText.FreeMembers();
    free(pagesText);
    LeaveCriticalSection(&access);
    DeleteCriticalSection(&access);
}

bool DocumentTextCache::HasTextForPage(int pageNo) const {
    // Mouse hit-testing should not wait for extraction on a different page.
    if (pageNo < 1 || pageNo > nPages || !TryEnterCriticalSection(&access)) return false;
    auto page = &pagesText[pageNo - 1];
    bool cached = page->text && (!page->len || (page->coords && page != recentSearch[0] && page != recentSearch[1]));
    LeaveCriticalSection(&access);
    return cached;
}

const WCHAR* DocumentTextCache::GetTextForPage(int pageNo, int* lenOut, Rect** coordsOut) {
    return LoadText(pageNo, false, lenOut, coordsOut);
}

const WCHAR* DocumentTextCache::GetSearchText(int pageNo, int* lenOut) {
    return LoadText(pageNo, true, lenOut, nullptr);
}

const WCHAR* DocumentTextCache::LoadText(int pageNo, bool search, int* lenOut, Rect** coordsOut) {
    if (lenOut) *lenOut = 0;
    if (coordsOut) *coordsOut = nullptr;
    if (pageNo < 1 || pageNo > nPages) return L"";

    ScopedCritSec scope(&access);
    auto page = &pagesText[pageNo - 1];
    if (!page->text || (!search && page->len && !page->coords)) {
        auto data = search ? engine->ExtractSearchText(pageNo) : engine->ExtractPageText(pageNo);
        if ((!data.text && page->text) || (data.len && (!data.text || !data.coords))) {
            // A transient failure must not invalidate a previous search.
            FreePageText(&data);
            return L"";
        }
        if (!data.text) data.text = str::Dup(L"");
        if (!data.len) {
            free(data.coords);
            data.coords = nullptr;
        }
        if (page->text && data.len == page->len && str::Eq(page->text, data.text)) {
            free(data.text);
            data.text = page->text;
        } else {
            // An edit may have changed the contents since the search. Keep
            // the old string alive for a search in progress on another thread.
            if (page->text) replacedText.Append(page->text);
            size_t bytes = (size_t(data.len) + 1) * sizeof(WCHAR);
            // Engine vectors transfer their spare capacity along with the data.
            if (bytes >= 1024) {
                if (auto compact = (WCHAR*)realloc(data.text, bytes)) data.text = compact;
            }
            debugSize += bytes;
        }
        *page = data;
        size_t bytes = size_t(page->len) * sizeof(Rect);
        if (!search && bytes >= 1024) {
            if (auto compact = (Rect*)realloc(page->coords, bytes)) page->coords = compact;
        }
        debugSize += bytes;

        // Most hits fit on one page or straddle a single page break.
        // Reuse those boxes for highlighting without extracting twice.
        if (search && page->len) {
            if (auto old = recentSearch[1]) {
                debugSize -= size_t(old->len) * sizeof(Rect);
                free(old->coords);
                old->coords = nullptr;
            }
            recentSearch[1] = recentSearch[0];
            recentSearch[0] = page;
        }
    }
    if (!search) {
        // Includes the renderer's prefetch, even when coordsOut is null.
        for (auto& pending : recentSearch) {
            if (pending == page) pending = nullptr;
        }
    }
    if (lenOut) *lenOut = page->len;
    if (coordsOut) *coordsOut = page->coords;
    return page->text;
}

TextSelection::TextSelection(EngineBase* engine, DocumentTextCache* textCache) : engine(engine), textCache(textCache) {}

TextSelection::~TextSelection() {
    Reset();
}

void TextSelection::Reset() {
    result.len = 0;
    result.cap = 0;
    free(result.pages);
    result.pages = nullptr;
    free(result.rects);
    result.rects = nullptr;
}

// returns the index of the glyph closest to the right of the given coordinates
// (i.e. when over the right half of a glyph, the returned index will be for the
// glyph following it, which will be the first glyph (not) to be selected)
static int FindClosestGlyph(TextSelection* ts, int pageNo, double x, double y) {
    int textLen;
    Rect* coords;
    ts->textCache->GetTextForPage(pageNo, &textLen, &coords);
    PointF pt((float)x, (float)y);

    unsigned int maxDist = UINT_MAX;
    Point pti = ToPoint(pt);
    bool overGlyph = false;
    int result = -1;

    for (int i = 0; i < textLen; i++) {
        Rect& coord = coords[i];
        if (!coord.x && !coord.dx) {
            continue;
        }
        if (overGlyph && !coord.Contains(pti)) {
            continue;
        }

        uint dist = distSq((int)x - coord.x - coord.dx / 2, (int)y - coord.y - coord.dy / 2);
        if (dist < maxDist) {
            result = i;
            maxDist = dist;
        }
        // prefer glyphs the cursor is actually over
        if (!overGlyph && coord.Contains(pti)) {
            overGlyph = true;
            result = i;
            maxDist = dist;
        }
    }

    if (-1 == result) {
        return 0;
    }
    ReportIf(result < 0 || result >= textLen);

    // the result indexes the first glyph to be selected in a forward selection
    RectF bbox = ts->engine->Transform(ToRectF(coords[result]), pageNo, 1.0, 0);
    pt = ts->engine->Transform(pt, pageNo, 1.0, 0);
    if (pt.x > bbox.x + 0.5 * bbox.dx) {
        result++;
        // for some (DjVu) documents, all glyphs of a word share the same bbox
        while (result < textLen && coords[result - 1] == coords[result]) {
            result++;
        }
    }
    ReportIf(result > 0 && result < textLen && coords[result] == coords[result - 1]);

    return result;
}

static void FillResultRects(TextSelection* ts, int pageNo, int glyph, int length, StrVec* lines = nullptr) {
    int len;
    Rect* coords;
    const WCHAR* text = ts->textCache->GetTextForPage(pageNo, &len, &coords);
    if (!coords || glyph < 0 || length <= 0 || glyph > len || length > len - glyph) return;
    Rect mediabox = ts->engine->PageMediabox(pageNo).Round();
    Rect *c = &coords[glyph], *end = c + length;
    while (c < end) {
        // skip line breaks
        for (; c < end && !c->x && !c->dx; c++) {
            // no-op
        }

        Rect bbox, *c0 = c;
        for (; c < end && (c->x || c->dx); c++) {
            bbox = bbox.Union(*c);
        }
        bbox = bbox.Intersect(mediabox);
        // skip text that's completely outside a page's mediabox
        if (bbox.IsEmpty()) {
            continue;
        }

        if (lines) {
            char* s = ToUtf8Temp(text + (c0 - coords), c - c0);
            lines->Append(s);
            continue;
        }

        // cut the right edge, if it overlaps the next character
        if (c < coords + len && (c->x || c->dx) && bbox.x < c->x && bbox.x + bbox.dx > c->x) {
            bbox.dx = c->x - bbox.x;
        }

        int currLen = ts->result.len;
        int left = ts->result.cap - currLen;
        ReportIf(left < 0);
        if (left == 0) {
            int newCap = ts->result.cap * 2;
            if (newCap < 64) {
                newCap = 64;
            }
            int* newPages = (int*)realloc(ts->result.pages, sizeof(int) * newCap);
            Rect* newRects = (Rect*)realloc(ts->result.rects, sizeof(Rect) * newCap);
            ReportIf(!newPages);
            ReportIf(!newRects);
            ts->result.pages = newPages;
            ts->result.rects = newRects;
            ts->result.cap = newCap;
        }

        ts->result.pages[currLen] = pageNo;
        ts->result.rects[currLen] = bbox;
        ts->result.len++;
    }
}

bool TextSelection::IsOverGlyph(int pageNo, double x, double y) {
    int textLen;
    Rect* coords;
    textCache->GetTextForPage(pageNo, &textLen, &coords);
    if (!coords || !textLen) return false;

    int glyphIx = FindClosestGlyph(this, pageNo, x, y);
    Point pt = ToPoint(PointF((float)x, (float)y));
    // when over the right half of a glyph, FindClosestGlyph returns the
    // index of the next glyph, in which case glyphIx must be decremented
    if (glyphIx == textLen || !coords[glyphIx].Contains(pt)) {
        glyphIx--;
    }
    if (-1 == glyphIx) {
        return false;
    }
    return coords[glyphIx].Contains(pt);
}

void TextSelection::StartAt(int pageNo, int glyphIx) {
    startPage = pageNo;
    startGlyph = glyphIx;
    if (glyphIx < 0) {
        int textLen;
        textCache->GetTextForPage(pageNo, &textLen);
        startGlyph += textLen + 1;
    }
}

void TextSelection::StartAt(int pageNo, double x, double y) {
    StartAt(pageNo, FindClosestGlyph(this, pageNo, x, y));
}

void TextSelection::SelectUpTo(int pageNo, double x, double y) {
    SelectUpTo(pageNo, FindClosestGlyph(this, pageNo, x, y));
}

void TextSelection::SelectUpTo(int pageNo, int glyphIx) {
    if (startPage == -1 || startGlyph == -1) {
        return;
    }

    endPage = pageNo;
    endGlyph = glyphIx;
    if (glyphIx < 0) {
        int textLen;
        textCache->GetTextForPage(pageNo, &textLen);
        endGlyph = textLen + glyphIx + 1;
    }

    result.len = 0;
    int fromPage, fromGlyph, toPage, toGlyph;
    GetGlyphRange(&fromPage, &fromGlyph, &toPage, &toGlyph);

    for (int page = fromPage; page <= toPage; page++) {
        int textLen;
        textCache->GetTextForPage(page, &textLen);

        int glyph = page == fromPage ? fromGlyph : 0;
        int last = page == toPage ? toGlyph : textLen;
        // After re-extracting an edited page, an old hit may extend past
        // the new text. Never return a partial hit with an invalid cursor.
        if (glyph < 0 || glyph > last || last > textLen) {
            result.len = 0;
            return;
        }
        int length = last - glyph;
        if (length > 0) {
            FillResultRects(this, page, glyph, length);
        }
    }
}

void TextSelection::SelectWordAt(int pageNo, double x, double y) {
    int i = FindClosestGlyph(this, pageNo, x, y);
    int textLen;
    const WCHAR* text = textCache->GetTextForPage(pageNo, &textLen);

    bool isAllDigits = true;
    WCHAR c = 0;
    for (; i > 0; i--) {
        c = text[i - 1];
        if (!isWordChar(c)) {
            break;
        }
        if (!isDigit(c)) {
            isAllDigits = false;
        }
    }
    int wordStart = i;
    int maybeNumberStart = i;
    int nDigits = 0;
    if (isAllDigits && c == '.') {
        for (int j = i - 2; j >= 0; j--) {
            c = text[j];
            if (isDigit(c)) {
                nDigits++;
                continue;
            }
            if (nDigits > 0) {
                maybeNumberStart = j + 1;
            } else {
                isAllDigits = false;
            }
            break;
        }
    }

    for (; i < textLen; i++) {
        c = text[i];
        if (!isWordChar(c)) {
            break;
        }
        if (!isDigit(c)) {
            isAllDigits = false;
        }
    }

    // try to select fractional numbers i.e. if c is '.', chars before are all digits and chars after are all digits,
    // extend to digits
    int wordEnd = i;
    nDigits = 0;
    if (isAllDigits && c == '.') {
        for (int j = wordEnd + 1; j < textLen; j++) {
            c = text[j];
            if (isDigit(c)) {
                nDigits++;
                continue;
            }
            break;
        }
        if (nDigits > 0) {
            wordEnd += nDigits + 1; // +1 for '.'
        }
    }
    if (isAllDigits) {
        wordStart = maybeNumberStart;
    }
    StartAt(pageNo, wordStart);
    SelectUpTo(pageNo, wordEnd);
}

void TextSelection::CopySelection(TextSelection* orig) {
    Reset();
    StartAt(orig->startPage, orig->startGlyph);
    SelectUpTo(orig->endPage, orig->endGlyph);
}

WCHAR* TextSelection::ExtractText(const char* lineSep) {
    StrVec lines;

    int fromPage, fromGlyph, toPage, toGlyph;
    GetGlyphRange(&fromPage, &fromGlyph, &toPage, &toGlyph);

    for (int page = fromPage; page <= toPage; page++) {
        int textLen;
        textCache->GetTextForPage(page, &textLen);
        int glyph = page == fromPage ? fromGlyph : 0;
        int length = (page == toPage ? toGlyph : textLen) - glyph;
        if (length > 0) {
            FillResultRects(this, page, glyph, length, &lines);
        }
    }

    TempStr res = JoinTemp(&lines, lineSep);
    return ToWStr(res);
}

void TextSelection::GetGlyphRange(int* fromPage, int* fromGlyph, int* toPage, int* toGlyph) const {
    *fromPage = std::min(startPage, endPage);
    *toPage = std::max(startPage, endPage);
    *fromGlyph = (*fromPage == endPage ? endGlyph : startGlyph);
    *toGlyph = (*fromPage == endPage ? startGlyph : endGlyph);
    if (*fromPage == *toPage && *fromGlyph > *toGlyph) {
        std::swap(*fromGlyph, *toGlyph);
    }
}
