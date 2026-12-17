// Run with python build-mopdf.py --test-reader. The save test creates its
// own temporary destination. No user settings, document or printer is used.
#include "utils/BaseUtil.h"
#include <string_view>
#include "utils/FileUtil.h"
#include "utils/ScopedWin.h"
#include "utils/WinUtil.h"
#include "wingui/UIModels.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "Annotation.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "GlobalPrefs.h"
#include "RenderCache.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"

static int checks;
static void Check(bool passed, int line) {
    ++checks;
    if (passed) return;
    fprintf(stderr, "ReaderRegression.cpp line %d failed\n", line);
    exit(1);
}
#define CHECK(x) Check(!!(x), __LINE__)

struct ProbeCookie : AbortCookie {
    bool* freed;
    bool aborted = false;
    explicit ProbeCookie(bool* freed) : freed(freed) {}
    ~ProbeCookie() override { *freed = true; }
    void Abort() override { aborted = true; }
    void* GetData() override { return nullptr; }
};

static void TestCancellation() {
    for (bool early : {true, false}) {
        bool freed = false;
        RenderCancellation job;
        if (early) job.Abort();
        auto cookie = new ProbeCookie(&freed);
        job.Publish(cookie);
        CHECK(!freed && cookie->aborted == early);
        job.Abort();
        CHECK(!freed && cookie->aborted && job.IsAborted());
        job.Reset();
        CHECK(freed && !job.IsAborted());
    }
}

// A valid one-page document with an xref table, loaded via IStream.
static const char sample[] =
    "%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n"
    "2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n"
    "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Resources << >> >>\nendobj\n"
    "xref\n0 4\n0000000000 65535 f \n0000000009 00000 n \n0000000058 00000 n \n0000000115 00000 n \n"
    "trailer\n<< /Size 4 /Root 1 0 R >>\nstartxref\n203\n%%EOF\n";

static void TestSearch(EngineBase* engine) {
    DocumentTextCache cache(engine);
    int len = -1;
    CHECK(!cache.HasTextForPage(0) && !cache.HasTextForPage(2));
    CHECK(str::IsEmpty(cache.GetTextForPage(2, &len)) && !len);
    // Supply fixed glyph positions so the test is independent of installed fonts.
    auto& page = cache.pagesText[0];
    page.text = str::Dup(L"abcd CD cd  X cd X");
    page.len = str::Leni(page.text);
    page.coords = AllocArray<Rect>(page.len);
    for (int i = 0; i < page.len; ++i) page.coords[i] = Rect(i * 4, 10, 4, 10);
    TextSearch search(engine, &cache);
    CHECK(!search.FindFirst(1, L" bcd") && search.pagesToSkip[0]);
    CHECK(search.FindFirst(1, L"bcd") && search.startGlyph == 1);
    CHECK(!search.FindFirst(1, L"abc "));
    CHECK(search.FindFirst(1, L" cd ") && search.startGlyph == 5);
    search.SetMatchCase(true);
    CHECK(search.FindFirst(1, L" cd ") && search.startGlyph == 8);
    CHECK(search.FindFirst(1, L"cd X") && search.startGlyph == 8 && search.endGlyph == 13);
    CHECK(search.FindNext() && search.startGlyph == 14);
    search.SetDirection(TextSearch::Direction::Backward);
    CHECK(search.FindNext() && search.startGlyph == 8);
    search.SetDirection(TextSearch::Direction::Forward);
    CHECK(search.findIndex == 13 && search.FindNext() && search.startGlyph == 14);
    TextSelection reversed(engine, &cache);
    reversed.StartAt(1, 10);
    reversed.SelectUpTo(1, 8);
    search.SetLastResult(&reversed);
    CHECK(search.FindNext() && search.startGlyph == 14);
    CHECK(!search.FindNext());
    CHECK(!search.FindFirst(1, L" "));
    for (int i = 0; i < 14; ++i) page.coords[i].y = -40;
    CHECK(search.FindFirst(1, L"cd") && search.startGlyph == 14);
}

static void TestCache(DisplayModel& dm) {
    RenderCache cache;
    PageRenderRequest req;
    req.dm = &dm;
    req.pageNo = 1;
    req.zoom = 1.f;
    req.tile = TilePosition(0, 0, 0);
    CHECK(cache.Add(req, nullptr));
    auto pinned = cache.Find(&dm, 1, 0, 1.f, &req.tile);
    CHECK(pinned && pinned->refs == 2);
    CHECK(cache.ReduceTileSize());
    CHECK(!cache.cacheCount && pinned->refs == 1 && pinned->cacheIdx == -1);
    cache.ReleaseEntry(pinned);
    dm.GetPageInfo(1)->visibleRatio = 1;
    for (int i = 0; i < MAX_BITMAPS_CACHED; ++i) {
        req.tile = TilePosition(4, i / 16, i % 16);
        CHECK(cache.Add(req, nullptr));
    }
    req.tile = TilePosition(4, 15, 15);
    CHECK(!cache.Add(req, nullptr));
    CHECK(cache.cacheCount == MAX_BITMAPS_CACHED);
    cache.cache[0]->outOfDate = true;
    CHECK(cache.Add(req, nullptr));
    CHECK(cache.cacheCount == MAX_BITMAPS_CACHED);
    cache.FreeForDisplayModel(&dm);
    CHECK(cache.cacheCount == 0);
}

struct Result {
    int count = 0;
    int rendered = 0;
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~Result() { CloseHandle(done); }
};
static void OnRendered(Result* r, RenderedBitmap* image) {
    ++r->count;
    if (image && image->IsValid()) ++r->rendered;
    delete image;
    SetEvent(r->done);
}

static void TestWorker(DisplayModel& dm) {
    Result result;
    auto callback = MkFunc1(OnRendered, &result);
    RenderCache cache;
    for (int i = 0; i < 100; ++i) {
        cache.Render(&dm, 1, 0, 1.f, RectF(0, 0, 100, 100), callback);
        if (i % 2) cache.CancelRendering(&dm);
        CHECK(WaitForSingleObject(result.done, 3000) == WAIT_OBJECT_0);
        cache.CancelRendering(&dm);
        CHECK(result.count == i + 1);
    }
    CHECK(result.rendered >= 50);
}

static void TestSaveCopies() {
    auto engine = CreateEngineMupdfFromData(ByteSlice(sample), "sample.pdf", nullptr);
    CHECK(engine);
    AnnotCreateArgs args{};
    args.annotType = AnnotationType::Square;
    auto mark = EngineMupdfCreateAnnotation(engine, 1, PointF(8, 8), &args);
    CHECK(mark);
    WCHAR folder[MAX_PATH]{}, fileName[MAX_PATH]{};
    auto size = GetTempPathW(MAX_PATH, folder);
    CHECK(size && size < MAX_PATH);
    CHECK(SetContents(mark, "Pending"));
    CHECK(GetTempFileNameW(folder, L"MoT", 0, fileName));
    AutoFreeStr lockedPath(strconv::WStrToUtf8(fileName));
    CHECK(file::WriteFile(lockedPath, ByteSlice(sample)));
    auto lock = CreateFileW(fileName, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    bool overwritten = EngineMupdfSaveUpdated(engine, lockedPath, {});
    CloseHandle(lock);
    auto unchanged = file::ReadFile(lockedPath);
    CHECK(DeleteFileW(fileName));
    CHECK(!overwritten && unchanged.size() == sizeof(sample) - 1 && !memcmp(unchanged.data(), sample, unchanged.size()));
    unchanged.Free();
    CHECK(EngineMupdfHasUnsavedAnnotations(engine) && str::Eq(Contents(mark), "Pending"));
    // A failed replace followed by a retry, or a multi-tab close cancelled
    // after saving a copy, must not change the original xref offset.
    for (auto note : {"First", "Second"}) {
        CHECK(SetContents(mark, note));
        CHECK(GetTempFileNameW(folder, L"MoT", 0, fileName));
        AutoFreeStr path(strconv::WStrToUtf8(fileName));
        bool saved = EngineMupdfSaveUpdated(engine, path, {});
        ByteSlice bytes = file::ReadFile(path);
        CHECK(DeleteFileW(fileName));
        CHECK(saved && !bytes.empty() && EngineMupdfHasUnsavedAnnotations(engine));
        std::string_view contents((char*)bytes.data(), bytes.size());
        auto trailer = contents.rfind("trailer");
        CHECK(trailer != std::string_view::npos && contents.find("/Prev 203", trailer) != std::string_view::npos);
        auto copy = CreateEngineMupdfFromData(bytes, "copy.pdf", nullptr);
        CHECK(copy && copy->PageCount() == 1);
        Vec<Annotation*> marks;
        EngineMupdfGetAnnotations(copy, marks);
        CHECK(marks.Size() == 1 && str::Eq(Contents(marks[0]), note));
        SafeEngineRelease(&copy);
        bytes.Free();
    }
    SafeEngineRelease(&engine);
}

static void TestEraser() {
    auto engine = CreateEngineMupdfFromData(ByteSlice(sample), "erase.pdf", nullptr);
    CHECK(engine);
    auto draw = [&](AnnotationType type, PointF start, PointF end, bool arrow = false) {
        AnnotCreateArgs args{type};
        args.endPoint = &end;
        args.borderWidth = 3;
        args.arrow = arrow;
        return EngineMupdfCreateAnnotation(engine, 1, start, &args);
    };
    auto arrow = draw(AnnotationType::Line, {5, 18}, {95, 18}, true);
    auto line = draw(AnnotationType::Line, {5, 80}, {41, 96});
    auto box = draw(AnnotationType::Square, {45, 70}, {5, 36});
    auto oval = draw(AnnotationType::Circle, {55, 40}, {95, 66});
    AnnotCreateArgs args{AnnotationType::Text};
    auto note = EngineMupdfCreateAnnotation(engine, 1, {65, 76}, &args);
    CHECK(arrow && line && box && oval && note);
    CHECK(SetContents(note, "Keep this on undo"));
    auto hit = [&](float x, float y) { return FindErasableAnnotation(engine, 1, {x, y}, 1.f); };
    CHECK(hit(50, 18) == arrow);
    CHECK(hit(73, 29) == arrow && hit(73, 7) == arrow); // both wings, away from the shaft
    CHECK(!hit(30, 28) && !hit(8, 94));
    CHECK(hit(23, 88) == line);
    CHECK(hit(5, 55) == box && hit(25, 72) == box && !hit(25, 53));
    CHECK(hit(75, 40) == oval && hit(91, 60.8f) == oval);
    CHECK(!hit(56, 41) && !hit(75, 53)); // empty corner and unfilled centre
    CHECK(hit(73, 84) == note);
    CHECK(FindMovableAnnotation(engine, 1, {25, 53}, 1.f) == box);
    SetOpacity(box, 0);
    CHECK(!hit(5, 55));
    SetOpacity(box, 255);
    SetBorderWidth(arrow, 5);
    CHECK(hit(56, 38) == arrow); // outside the old arrowhead's cached bounds
    SetBorderWidth(arrow, 3);
    CHECK(SetInteriorColor(oval, 0xff335577) && hit(75, 53) == oval && !hit(56, 41));
    CHECK(SetInteriorColor(oval, 0) && !hit(75, 53));

    // One sweep, one undo. Restoring a note must bring its contents back too.
    auto batch = NextAnnotationBatch(engine);
    for (auto mark : {hit(73, 29), hit(23, 88), hit(5, 55), hit(75, 40), hit(73, 84)})
        CHECK(DeleteAnnotation(mark, batch));
    Vec<Annotation*> marks;
    EngineMupdfGetAnnotations(engine, marks);
    CHECK(marks.empty());
    CHECK(ReplayAnnotation(engine, false));
    EngineMupdfGetAnnotations(engine, marks);
    CHECK(marks.Size() == 5 && hit(73, 84) == note && str::Eq(Contents(note), "Keep this on undo"));
    CHECK(hit(73, 7) == arrow && hit(23, 88) == line && hit(5, 55) == box && hit(75, 40) == oval);
    CHECK(ReplayAnnotation(engine, true));
    EngineMupdfGetAnnotations(engine, marks);
    CHECK(marks.empty() && !hit(73, 84));
    SafeEngineRelease(&engine);
}

static void TestAnnotations(EngineBase* engine) {
    AnnotCreateArgs args{};
    args.annotType = AnnotationType::Square;
    auto box = EngineMupdfCreateAnnotation(engine, 1, PointF(10, 10), &args);
    CHECK(box && CanEditAnnotation(box));
    CHECK(SetContents(box, "Note"));
    CHECK(!SetContents(box, "Note"));
    CHECK(ReplayAnnotation(engine, false) && str::IsEmpty(Contents(box)));
    CHECK(ReplayAnnotation(engine, true) && str::Eq(Contents(box), "Note"));
    CHECK(SetColor(box, 0xff335577));
    CHECK(SetInteriorColor(box, 0xff556677));
    CHECK(!SetInteriorColor(box, 0xff556677));
    SetBorderWidth(box, 3);
    SetOpacity(box, 100);
    CHECK(BorderWidth(box) == 3 && abs(Opacity(box) - 100) <= 1);
    CHECK(DeleteAnnotation(box) && !CanEditAnnotation(box));
    CHECK(!SetContents(box, "Detached"));
    CHECK(ReplayAnnotation(engine, false) && CanEditAnnotation(box));
    CHECK(str::Eq(Contents(box), "Note"));

    args.annotType = AnnotationType::FreeText;
    auto text = EngineMupdfCreateAnnotation(engine, 1, PointF(4, 4), &args);
    CHECK(text && SetContents(text, "MoPDF"));
    CHECK(SetQuadding(text, 2) && Quadding(text) == 2);
    CHECK(!SetQuadding(text, 2) && !SetQuadding(text, 3));
    SetDefaultAppearanceTextFont(text, "Cour");
    SetDefaultAppearanceTextSize(text, 17);
    SetDefaultAppearanceTextColor(text, 0xff334455);
    CHECK(DefaultAppearanceTextSize(text) == 17);
    CHECK(str::Eq(DefaultAppearanceTextFont(text), "Cour"));

    PointF stroke[] = {{5, 5}, {45, 10}, {20, 30}};
    args.annotType = AnnotationType::Ink;
    args.stroke = stroke;
    args.strokeSize = 3;
    auto ink = EngineMupdfCreateAnnotation(engine, 1, stroke[0], &args);
    CHECK(ink);
    CHECK(FindErasableAnnotation(engine, 1, {25, 7.5f}, 1.f) == ink);
    auto before = GetBounds(ink);
    SetRect(ink, RectF(before.x + 5, before.y + 5, before.dx + 12, before.dy));
    CHECK(GetBounds(ink).dx > before.dx);
    CHECK(ReplayAnnotation(engine, false) && fabsf(GetBounds(ink).dx - before.dx) < .01f);

    Vec<RectF> selected;
    selected.Append(RectF(10, 50, 80, 14));
    args.annotType = AnnotationType::Highlight;
    args.selection = &selected;
    auto mark = EngineMupdfCreateAnnotation(engine, 1, PointF(10, 50), &args);
    CHECK(mark);
    CHECK(FindErasableAnnotation(engine, 1, {50, 56}, 1.f) == mark);
    Vec<RectF> middle;
    middle.Append(RectF(40, 50, 20, 14));
    CHECK(ClearPageTextMarkup(engine, 1, middle, NextAnnotationBatch(engine)));
    CHECK(!ClearPageTextMarkup(engine, 1, middle, NextAnnotationBatch(engine)));
    CHECK(ReplayAnnotation(engine, false));
    CHECK(ClearPageTextMarkup(engine, 1, selected, NextAnnotationBatch(engine)));
    CHECK(!CanEditAnnotation(mark));
    CHECK(ReplayAnnotation(engine, false) && CanEditAnnotation(mark));
}

int main() {
    ScopedCom com;
    GlobalPrefs prefs{};
    prefs.annotations.textIconType = (char*)"Note";
    gGlobalPrefs = &prefs;
    TestCancellation();
    TestSaveCopies();
    TestEraser();
    auto engine = CreateEngineMupdfFromData(ByteSlice(sample), "sample.pdf", nullptr);
    CHECK(engine && engine->PageCount() == 1);
    TestSearch(engine);
    {
        DisplayModel dm(engine, nullptr);
        dm.SetInitialViewSettings(DisplayMode::Continuous, 1, Size(600, 800), 96);
        TestCache(dm);
        TestWorker(dm);
        TestAnnotations(engine);
    }
    gGlobalPrefs = nullptr;
    DestroyTempAllocator();
    printf("Reader regression checks passed: %d\n", checks);
    return 0;
}
