/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct DocumentTextCache {
    EngineBase* engine = nullptr;
    int nPages = 0;
    PageText* pagesText = nullptr;
    size_t debugSize = 0;

    mutable CRITICAL_SECTION access;

    explicit DocumentTextCache(EngineBase* engine);
    ~DocumentTextCache();

    bool HasTextForPage(int pageNo) const;
    const WCHAR* GetTextForPage(int pageNo, int* lenOut = nullptr, Rect** coordsOut = nullptr);
    const WCHAR* GetSearchText(int pageNo, int* lenOut = nullptr);

  private:
    // Only these unshared coordinates may be reclaimed. Search strings and
    // coordinates returned to regular readers live as long as the cache.
    PageText* recentSearch[2]{};
    Vec<WCHAR*> replacedText;
    const WCHAR* LoadText(int pageNo, bool search, int* lenOut, Rect** coordsOut);
};

// TODO: replace with Vec<TextSel>
struct TextSel {
    int len = 0;
    int cap = 0;
    int* pages = nullptr;
    Rect* rects = nullptr;
};

struct TextSelection {
    int startPage = -1;
    int endPage = -1;
    int startGlyph = -1;
    int endGlyph = -1;

    EngineBase* engine = nullptr;
    DocumentTextCache* textCache = nullptr;

    TextSelection(EngineBase* engine, DocumentTextCache* textCache);
    ~TextSelection();

    bool IsOverGlyph(int pageNo, double x, double y);
    void StartAt(int pageNo, int glyphIx);
    void StartAt(int pageNo, double x, double y);
    void SelectUpTo(int pageNo, int glyphIx);
    void SelectUpTo(int pageNo, double x, double y);
    void SelectWordAt(int pageNo, double x, double y);
    void CopySelection(TextSelection* orig);
    WCHAR* ExtractText(const char* lineSep);
    void Reset();

    TextSel result{};

    void GetGlyphRange(int* fromPage, int* fromGlyph, int* toPage, int* toGlyph) const;
};

uint distSq(int x, int y);
bool isWordChar(WCHAR c);
