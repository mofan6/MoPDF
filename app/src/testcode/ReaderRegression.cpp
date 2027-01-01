// Run with python build-mopdf.py --test-reader. The save test creates its
// own temporary destination. No user settings, document or printer is used.
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include "utils/BaseUtil.h"
#include <string_view>
#include "utils/FileUtil.h"
#include "utils/ScopedWin.h"
#include "utils/WinUtil.h"
#include "utils/ZipUtil.h"
#include "utils/LzmaSimpleArchive.h"
#include "wingui/UIModels.h"
#include "wingui/Layout.h"
#include "wingui/WinGui.h"
#include "utils/Dpi.h"
#include "Settings.h"
#include "MoMotion.h"
#include "MoShelfData.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "DocProperties.h"
#include "EngineBase.h"
#include "FzImgReader.h"
#include "Annotation.h"
#include "EngineMupdf.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "GlobalPrefs.h"
#include "RenderCache.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "Translations.h"
struct WindowTab;
#include "Selection.h"
#include "MoPDFDialogs.h"
#include "MoPrintLayout.h"

static int checks;
static void Check(bool passed, int line) {
    ++checks;
    if (passed) return;
    fprintf(stderr, "ReaderRegression.cpp line %d failed\n", line);
    exit(1);
}
#define CHECK(x) Check(!!(x), __LINE__)

static void TestReaderAssets() {
    // build-mopdf.py runs this executable from vs2022. Compare the bytes
    // consumed by the application, not just the intermediate build products.
    auto checkResource = [](int id, const char* path) {
        auto raw = file::ReadFile(path);
        auto unpacked = LoadDataResource(id);
        CHECK(!raw.empty() && !unpacked.empty() && raw.size() == unpacked.size());
        CHECK(!memcmp(raw.data(), unpacked.data(), raw.size()) && unpacked.data()[raw.size()] == 0);
        unpacked.Free();
        raw.Free();
    };
    checkResource(402, "../gfx/HarmonyOS_Sans_SC_Medium.ttf");
    // Check each compressed column against the original translation table.
    LoadedDataResource table{};
    lzma::SimpleArchive archive{};
    CHECK(LockDataResource(2, &table) && lzma::ParseSimpleArchive(table.data, table.dataSize, &archive));
    auto source = file::ReadFile("../translations/translations-good.txt");
    CHECK(!source.empty() && archive.filesCount == trans::GetLangsCount());
    StrVec lines;
    Split(&lines, (const char*)source.data(), "\n", true);
    source.Free();
    for (int i = 0; i < archive.filesCount; ++i) {
        auto code = trans::GetLangCodeByIdx(i);
        ScopedMem<u8> column(lzma::GetFileDataByName(&archive, code, nullptr));
        CHECK(column.Get());
        const char* prefix = i == 0 ? ":" : str::JoinTemp(code, ":");
        str::Str expected;
        int row = -1;
        for (int j = 2; j < lines.Size(); ++j) {
            char* line = lines[j];
            if (*line == ':' && ++row > 0) expected.Append("\n");
            if (str::StartsWith(line, prefix)) {
                line += str::Len(prefix);
                expected.Append(line, (int)strcspn(line, "\r"));
            }
        }
        CHECK(str::Eq((const char*)column.Get(), expected.Get()));
        trans::SetCurrentLangByCode(code);
        CHECK(str::Eq(trans::GetCurrentLangCode(), code));
    }
    trans::SetCurrentLangByCode("cn");
    CHECK(str::Eq(_TRA("Cancel"), "取消"));
    trans::SetCurrentLangByCode("en");
    CHECK(str::Eq(_TRA("Cancel"), "Cancel"));
    trans::Destroy();
    checkResource(404, "../COPYING");
    LoadedDataResource packed{};
    CHECK(LockDataResource(402, &packed));
    CHECK(UnpackReaderData(packed.data, packed.dataSize - 1).empty());
    int len = 0, index = -1;
    auto cjk = fz_lookup_cjk_font(nullptr, FZ_ADOBE_GB, &len, &index);
    auto font = file::ReadFile("../mupdf/resources/fonts/droid/DroidSansFallbackFull.ttf");
    CHECK(cjk && index == 0 && len == font.Size() && !memcmp(cjk, font.data(), len));
    CHECK(cjk == fz_lookup_cjk_font(nullptr, FZ_ADOBE_JAPAN, &len, &index) && len == font.Size());
    font.Free();
    CHECK(fz_lookup_base14_font(nullptr, "Helvetica", &len) && len > 0);

    // Test the cold path even if PDFium is already cached on the machine.
    LoadedDataResource runtime{};
    CHECK(LockDataResource(409, &runtime) && runtime.dataSize > 36);
    u32 size;
    memcpy(&size, runtime.data, sizeof(size));
    CHECK(size && size <= 64 * 1024 * 1024);
    ScopedMem<u8> dll(AllocArray<u8>(size));
    CHECK(dll.Get() && lzma::Decompress(runtime.data + 36, runtime.dataSize - 36, dll.Get(), size));
    fz_sha256 sha;
    u8 digest[32];
    fz_sha256_init(&sha);
    fz_sha256_update(&sha, dll.Get(), size);
    fz_sha256_final(&sha, digest);
    CHECK(!memcmp(digest, runtime.data + 4, 32));
}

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

// Mixed page sizes, with a document preference for facing pages.
static const char joinedSample[] =
    "%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R /PageLayout /TwoColumnLeft >>\nendobj\n"
    "2 0 obj\n<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>\nendobj\n"
    "3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 163 277] /Resources << >> >>\nendobj\n"
    "4 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 211 243] /Resources << >> >>\nendobj\n"
    "5 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 182 287] /Resources << >> >>\nendobj\n"
    "xref\n0 6\n0000000000 65535 f \n0000000009 00000 n \n0000000085 00000 n \n0000000154 00000 n \n"
    "0000000242 00000 n \n0000000330 00000 n \ntrailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n418\n%%EOF\n";

struct LayoutProbe : DocControllerCallback {
    int reportedPage = 0;
    void PageNoChanged(DocController*, int pageNo) override { reportedPage = pageNo; }
    void ZoomChanged(DocController*, float) override {}
    void GotoLink(IPageDestination*) override {}
    void Repaint() override {}
    void RequestRendering(int) override {}
    void CleanUp(DisplayModel*) override {}
    void RenderThumbnail(DisplayModel*, Size, const OnBitmapRendered*) override {}
    void FocusFrame(bool) override {}
    void SaveDownload(const char*, const ByteSlice&) override {}
};

static void TestPreferenceMemory() {
    auto prefs = NewGlobalPrefs(nullptr);
    CHECK(prefs->showToolbar && !prefs->floatingToolbar && !prefs->seamlessContinuous);
    CHECK(prefs->floatingToolbarX == .5f && prefs->floatingToolbarY == 1.f && !prefs->floatingToolbarCollapsed);
    CHECK(prefs->toolbarOverrides == 0);
    CHECK(!prefs->mergeMenuIntoLogo && !prefs->skipStartupUpdateCheck);
    auto& a = prefs->annotations;
    CHECK(a.markerColor == 0xffe24e && a.markerWidth == 14 && a.markerOpacity == 108);
    CHECK(a.penColor == 0x2964dc && a.penWidth == 3 && a.penOpacity == 255 && a.toolShape == 0);
    auto& p = prefs->printerDefaults;
    CHECK(str::IsEmpty(p.printerName) && str::Eq(p.printScale, "shrink"));
    CHECK(!p.paperSize && !p.paperWidth && !p.paperHeight && !p.orientation);

    prefs->floatingToolbar = true;
    prefs->floatingToolbarX = .125f;
    prefs->floatingToolbarY = .75f;
    prefs->floatingToolbarCollapsed = true;
    prefs->toolbarOverrides = 0x425;
    prefs->mergeMenuIntoLogo = true;
    a.markerColor = 0x74c69d;
    a.markerWidth = 10;
    a.markerOpacity = 64;
    a.penColor = 0x9259bb;
    a.penWidth = 5;
    a.penOpacity = 191;
    a.toolShape = 2;
    str::ReplaceWithCopy(&p.printerName, "测试 Printer A");
    str::ReplaceWithCopy(&p.printScale, "fit");
    p.paperSize = DMPAPER_A4;
    p.paperWidth = 2100;
    p.paperHeight = 2970;
    p.orientation = DMORIENT_LANDSCAPE;
    auto bytes = SerializeGlobalPrefs(prefs, nullptr);
    DeleteGlobalPrefs(prefs);
    auto restored = NewGlobalPrefs(bytes);
    bytes.Free();
    CHECK(restored->floatingToolbar && !restored->seamlessContinuous);
    CHECK(restored->floatingToolbarX == .125f && restored->floatingToolbarY == .75f && restored->floatingToolbarCollapsed);
    CHECK(restored->toolbarOverrides == 0x425);
    CHECK(restored->mergeMenuIntoLogo && !restored->skipStartupUpdateCheck);
    auto& ink = restored->annotations;
    CHECK(ink.markerColor == 0x74c69d && ink.markerWidth == 10 && ink.markerOpacity == 64);
    CHECK(ink.penColor == 0x9259bb && ink.penWidth == 5 && ink.penOpacity == 191 && ink.toolShape == 2);
    auto& print = restored->printerDefaults;
    CHECK(str::Eq(print.printerName, "测试 Printer A") && str::Eq(print.printScale, "fit"));
    CHECK(print.paperSize == DMPAPER_A4 && print.paperWidth == 2100 && print.paperHeight == 2970);
    CHECK(print.orientation == DMORIENT_LANDSCAPE);
    DeleteGlobalPrefs(restored);
}

static void TestBookmarkBar() {
    Mo::BookmarkBar bar;
    constexpr double d = Mo::BookmarkBar::duration;
    double now = 1000;
    auto retarget = [&](float y) {
        auto before = bar.at(now);
        bar.move(y, true, now);
        auto after = bar.at(now);
        CHECK(bar.running(now) && before.top == after.top && before.bottom == after.bottom);
    };
    bar.move(40, false, now);
    CHECK(!bar.running(now) && bar.at(now).top == 40 && bar.at(now).bottom == 40);
    retarget(200);
    auto early = bar.at(now + d / 4);
    CHECK(early.top == 40 && early.bottom > 40 && early.bottom < 200);
    now += d * 5 / 8;
    auto late = bar.at(now);
    CHECK(late.top > 40 && late.top < 200 && late.bottom == 200);

    retarget(320);
    now += d / 8;
    auto down = bar.at(now);
    CHECK(down.top == late.top && down.bottom > late.bottom);
    retarget(4);
    now += d / 8;
    auto up = bar.at(now);
    CHECK(up.top < down.top && up.bottom == down.bottom);
    float middle = (up.top + up.bottom) / 2;
    retarget(middle);
    auto retract = bar.at(now + d / 8);
    CHECK(up.top < retract.top && retract.top < retract.bottom && retract.bottom < up.bottom);
    now += d;
    CHECK(!bar.running(now) && bar.at(now).top == middle && bar.at(now).bottom == middle);
    // A non-animated reposition must cancel even an active stretch.
    retarget(80);
    bar.move(16, false, now + d / 8);
    CHECK(!bar.running(now + d / 8) && bar.at(now + d).top == 16 && bar.at(now + d).bottom == 16);
}

static void TestShelf() {
    using namespace Mo::Shelf;
    auto prefs = NewGlobalPrefs("RememberOpenedFiles = false\nRememberStatePerDocument = false\n");
    CHECK(!prefs->shelfSort && !prefs->shelfGroups->Size() && !prefs->shelfLinks->Size());
    CHECK(!addGroup(prefs, " ") && !addGroup(prefs, "line\nbreak"));
    CHECK(addGroup(prefs, "Shelf A") && !addGroup(prefs, "shelf a"));
    CHECK(addGroup(prefs, "空组") && !renameGroup(prefs, "Shelf A", "空组"));
    Vec<const char*> books;
    books.Append("D:\\阅读\\École.pdf");
    books.Append("d:/阅读/./école.PDF");
    books.Append("relative.pdf");
    books.Append("C:relative.pdf");
    books.Append("D:\\阅读\\第二册.epub");
    CHECK(addLinks(prefs, books, false, "missing") == 0);
    CHECK(addLinks(prefs, books, false, "shelf a") == 2);
    CHECK(addLinks(prefs, books, false, nullptr) == 0);
    Vec<const char*> folders;
    folders.Append("D:\\文档资料\\");
    folders.Append("D:\\文档资料");
    CHECK(addLinks(prefs, folders, true, nullptr) == 1);
    CHECK(!moveLink(prefs, -1, nullptr) && !removeLink(prefs, 3));
    CHECK(!moveLink(prefs, 0, "missing") && !moveLink(prefs, 0, "Shelf A"));
    CHECK(moveLink(prefs, 2, "Shelf A") && moveLink(prefs, 1, ""));
    const char* name = "书架 $ \"A\"";
    CHECK(renameGroup(prefs, prefs->shelfGroups->At(0), name));
    prefs->shelfSort = 2;
    auto bytes = SerializeGlobalPrefs(prefs, nullptr);
    DeleteGlobalPrefs(prefs);
    prefs = NewGlobalPrefs(bytes);
    CHECK(!prefs->rememberOpenedFiles && !prefs->rememberStatePerDocument && prefs->shelfSort == 2);
    CHECK(prefs->shelfGroups->Size() == 2 && hasGroup(prefs, "空组") && groupIndex(prefs, name) == 0);
    auto links = prefs->shelfLinks;
    CHECK(links->Size() == 3 && !links->At(0)->isFolder && links->At(2)->isFolder);
    CHECK(str::Eq(links->At(0)->path, "D:\\阅读\\École.pdf") && str::Eq(links->At(2)->path, "D:\\文档资料"));
    CHECK(str::Eq(links->At(0)->groupName, name) && str::Eq(links->At(2)->groupName, name));
    CHECK(str::IsEmpty(links->At(1)->groupName));
    CHECK(removeGroup(prefs, prefs->shelfGroups->At(0)) && !removeGroup(prefs, name));
    CHECK(links->Size() == 3 && str::IsEmpty(links->At(0)->groupName) && str::IsEmpty(links->At(2)->groupName));
    CHECK(removeLink(prefs, 1));
    auto updated = SerializeGlobalPrefs(prefs, bytes);
    bytes.Free();
    DeleteGlobalPrefs(prefs);
    prefs = NewGlobalPrefs(updated);
    updated.Free();
    CHECK(prefs->shelfLinks->Size() == 2 && prefs->shelfLinks->At(1)->isFolder);
    CHECK(prefs->shelfGroups->Size() == 1 && hasGroup(prefs, "空组") && !hasGroup(prefs, name));
    DeleteGlobalPrefs(prefs);
}

static void TestReadingLayout() {
    auto original = gGlobalPrefs;
    // Older releases always wrote CheckForUpdates = false, even when checking on startup.
    auto prefs = NewGlobalPrefs("ShowToolbar = true\nSmoothScroll = false\nCheckForUpdates = false\n");
    CHECK(!prefs->mergeMenuIntoLogo && !prefs->skipStartupUpdateCheck);
    prefs->skipStartupUpdateCheck = true;
    CHECK(prefs->showToolbar && !prefs->floatingToolbar && !prefs->seamlessContinuous);
    CHECK(prefs->rememberWindowPosition && !prefs->usePdfium);
    prefs->rememberWindowPosition = false;
    prefs->usePdfium = prefs->comicBookUI.cbxMangaMode = true;
    prefs->floatingToolbar = prefs->seamlessContinuous = true;
    prefs->fixedPageUI.pageSpacing = Size(7, 23);
    auto bytes = SerializeGlobalPrefs(prefs, nullptr);
    DeleteGlobalPrefs(prefs);
    prefs = gGlobalPrefs = NewGlobalPrefs(bytes);
    bytes.Free();
    CHECK(prefs->floatingToolbar && prefs->seamlessContinuous && prefs->showToolbar && !prefs->smoothScroll);
    CHECK(!prefs->rememberWindowPosition && prefs->usePdfium && prefs->comicBookUI.cbxMangaMode);
    CHECK(!prefs->mergeMenuIntoLogo && prefs->skipStartupUpdateCheck);
    CHECK(prefs->fixedPageUI.pageSpacing == Size(7, 23));
    {
        auto engine = CreateEngineMupdfFromData(ByteSlice(joinedSample), "joined.pdf", nullptr);
        CHECK(engine && engine->PageCount() == 3);
        LayoutProbe probe;
        DisplayModel dm(engine, &probe);
        dm.SetInitialViewSettings(DisplayMode::Automatic, 1, Size(560, 300), 144);
        CHECK(dm.GetDisplayMode() == DisplayMode::Continuous);
        for (int angle : {0, 90, 180, 270}) {
            for (float zoom : {85.5f, kZoomFitWidth, kZoomFitPage}) {
                dm.Relayout(zoom, angle);
                dm.RecalcVisibleParts();
                CHECK(dm.IsSeamlessContinuous());
                auto p1 = dm.GetPageInfo(1)->pageOnScreen;
                auto p2 = dm.GetPageInfo(2)->pageOnScreen;
                auto p3 = dm.GetPageInfo(3)->pageOnScreen;
                CHECK(p1.y + p1.dy == p2.y && p2.y + p2.dy == p3.y);
                int x = std::max(p1.x, p2.x);
                CHECK(dm.GetPageNoByPoint(Point(x, p2.y - 1)) == 1);
                CHECK(dm.GetPageNoByPoint(Point(x, p2.y)) == 2);
            }
        }
        dm.Relayout(110.f, 0);
        dm.GoToPage(2, false);
        CHECK(dm.GetPageInfo(2)->pageOnScreen.y == 0);
        dm.ScrollYBy(41, false);
        prefs->seamlessContinuous = false;
        dm.RefreshPageSpacing();
        CHECK(dm.GetPageInfo(2)->pageOnScreen.y == -41);
        CHECK(!dm.IsSeamlessContinuous() && dm.pageSpacing.dy == 23);
        prefs->seamlessContinuous = true;
        dm.RefreshPageSpacing();
        CHECK(dm.GetPageInfo(2)->pageOnScreen.y == -41);
        dm.ScrollYBy(dm.GetPageInfo(2)->pageOnScreen.dy - 71, false);
        CHECK(dm.CurrentPageNo() == 3 && dm.GetScrollState().page == 2);
        dm.UpdateViewPortSize(Size(560, 357), false);
        CHECK(probe.reportedPage == 3 && dm.CurrentPageNo() == 3);
        dm.SetDisplayMode(DisplayMode::ContinuousFacing);
        CHECK(!dm.IsSeamlessContinuous() && dm.pageSpacing == Size(7, 23));
        CHECK(!dm.IsComic() && !dm.GetDisplayR2L());
        CHECK(dm.GetPageInfo(1)->pos.x < dm.GetPageInfo(2)->pos.x);
        dm.SetDisplayR2L(true);
        dm.Relayout(kZoomFitWidth, 0);
        CHECK(dm.GetPageInfo(1)->pos.x > dm.GetPageInfo(2)->pos.x);
        dm.SetDisplayR2L(false);
        dm.SetDisplayMode(DisplayMode::Automatic);
        CHECK(dm.IsSeamlessContinuous());
        dm.SetInPresentation(true);
        CHECK(!dm.IsSeamlessContinuous());
        dm.SetInPresentation(false);
        CHECK(dm.IsSeamlessContinuous());
        prefs->seamlessContinuous = false;
        prefs->fixedPageUI.pageSpacing.dy = 0;
        dm.RefreshPageSpacing();
        CHECK(dm.IsSeamlessContinuous());
    }
    DeleteGlobalPrefs(prefs);
    gGlobalPrefs = original;
}

static void TestSearchCache() {
    // Share the content stream to keep the test document small. Each page
    // has independent text, glyph boxes and MuPDF page ownership.
    constexpr int count = 64;
    constexpr int objects = count + 5;
    int offsets[objects]{};
    str::Str pdf("%PDF-1.4\n");
    auto begin = [&](int id) {
        offsets[id] = pdf.Size();
        pdf.AppendFmt("%d 0 obj\n", id);
    };
    begin(1);
    pdf.Append("<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    begin(2);
    pdf.AppendFmt("<< /Type /Pages /Count %d /Kids [", count);
    for (int i = 5; i < objects; i++) pdf.AppendFmt("%d 0 R ", i);
    pdf.Append("] /MediaBox [0 0 200 100] /Resources << /Font << /F1 3 0 R >> >> >>\nendobj\n");
    begin(3);
    pdf.Append("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n");
    begin(4);
    const char content[] = "BT /F1 12 Tf 20 50 Td (Alpha Beta) Tj ET\n";
    pdf.AppendFmt("<< /Length %d >>\nstream\n%sendstream\nendobj\n", (int)sizeof(content) - 1, content);
    for (int i = 5; i < objects; i++) {
        begin(i);
        pdf.Append("<< /Type /Page /Parent 2 0 R /Contents 4 0 R >>\nendobj\n");
    }
    int xref = pdf.Size();
    pdf.AppendFmt("xref\n0 %d\n0000000000 65535 f \n", objects);
    for (int i = 1; i < objects; i++) pdf.AppendFmt("%010d 00000 n \n", offsets[i]);
    pdf.AppendFmt("trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n", objects, xref);
    auto engine = CreateEngineMupdfFromData(pdf.AsByteSlice(), "search.pdf", nullptr);
    CHECK(engine && engine->PageCount() == count);
    defer { SafeEngineRelease(&engine); };
    DocumentTextCache cache(engine);
    TextSearch search(engine, &cache);
    CHECK(!search.FindFirst(1, L"absent"));
    Vec<Annotation*> annotations;
    EngineMupdfGetAnnotations(engine, annotations);
    CHECK(annotations.empty());
    CHECK(!str::IsEmpty(engine->GetPropertyTemp(kPropFontList)));
    auto mupdf = AsEngineMupdf(engine);
    int withCoords = 0;
    for (int i = 0; i < count; i++) {
        CHECK(!mupdf->pages[i].info && !cache.HasTextForPage(i + 1));
        CHECK(str::StartsWith(cache.pagesText[i].text, L"Alpha Beta"));
        if (cache.pagesText[i].coords) ++withCoords;
    }
    CHECK(withCoords <= 2);
    auto first = cache.GetSearchText(1);
    CHECK(search.FindFirst(1, L"Beta Alpha") && search.startPage == 1 && search.endPage == 2);
    CHECK(cache.HasTextForPage(1) && cache.HasTextForPage(2));
    CHECK(cache.GetTextForPage(1) == first);
    CHECK(search.FindNext() && search.startPage == 2 && search.endPage == 3);
    search.SetDirection(TextSearch::Direction::Backward);
    CHECK(search.FindNext() && search.startPage == 1 && search.endPage == 2);

    DocumentTextCache fresh(engine);
    fresh.GetSearchText(1);
    auto boxes = fresh.pagesText[0].coords;
    fresh.GetTextForPage(1); // renderer prefetch
    for (int page = 2; page <= count; ++page) fresh.GetSearchText(page);
    CHECK(boxes && boxes == fresh.pagesText[0].coords && fresh.HasTextForPage(1));
}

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
    auto engine = CreateEngineMupdfFromData(ByteSlice(sample), "hidden.pdf", nullptr);
    CHECK(engine);
    DisplayModel other(engine, nullptr);
    other.SetInitialViewSettings(DisplayMode::Continuous, 1, Size(600, 800), 96);
    req.dm = &other;
    CHECK(cache.Add(req, nullptr) && cache.cacheCount == MAX_BITMAPS_CACHED);
    cache.FreeForDisplayModel(&other);
    cache.FreeForDisplayModel(&dm);
    CHECK(cache.cacheCount == 0);

    // Count scanlines at the real bit depth. Under pressure discard the
    // hidden tab first, even if it was the most recently added bitmap.
    req.dm = &dm;
    auto bitmap = [](int bits) { return new RenderedBitmap(CreateBitmap(32, 32, 1, bits, nullptr), Size(32, 32)); };
    req.tile = TilePosition(1, 0, 0);
    CHECK(cache.Add(req, bitmap(1)) && cache.cacheBytes == 128);
    req.dm = &other;
    CHECK(cache.Add(req, bitmap(32)) && cache.cacheBytes == 128 + 4096);
    cache.SetTabVisible(&other, false);
    cache.maxCacheBytes = 128 + 4096;
    req.dm = &dm;
    req.tile = TilePosition(1, 0, 1);
    CHECK(cache.Add(req, bitmap(32)) && !cache.Exists(&other, 1, 0));
    CHECK(cache.cacheCount == 2 && cache.cacheBytes == cache.maxCacheBytes);

    cache.SetTabVisible(&dm, false);
    cache.SetTabVisible(&dm, true);
    CHECK(cache.TrimHiddenTabs() == INFINITE && cache.cacheCount == 2);
    pinned = cache.Find(&dm, 1, 0, 1.f, &req.tile);
    CHECK(pinned);
    cache.SetTabVisible(&dm, false);
    {
        ScopedCritSec guard(&cache.cacheAccess);
        dm.bitmapCacheExpiry = 1; // simulate the timeout without waiting
        CHECK(cache.TrimHiddenTabs() == INFINITE && !cache.cacheCount && !cache.cacheBytes);
        CHECK(pinned->refs == 1 && pinned->cacheIdx == -1 && pinned->bitmap->IsValid());
    }
    cache.ReleaseEntry(pinned);
    cache.SetTabVisible(&dm, true);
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

static void TestTabSwitch() {
    using Track = Mo::SegmentMotion;
    Track slide, ink;
    CHECK(slide.advance(1, 0, Track::Indicator) && slide.value == 0);
    CHECK(slide.advance(1, 64, Track::Indicator) && fabsf(slide.value - .7277f) < .001f);
    CHECK(slide.advance(1, 208, Track::Indicator) && slide.value > 1.04f && slide.value < 1.042f);
    CHECK(!slide.advance(1, 320, Track::Indicator) && slide.value == 1);
    CHECK(slide.advance(7, 400, Track::Indicator));
    CHECK(slide.advance(7, 608, Track::Indicator) && slide.value > 7 && slide.value < 7.042f);
    float before = slide.value;
    CHECK(slide.advance(0, 608, Track::Indicator) && slide.value == before);
    CHECK(slide.advance(0, 816, Track::Indicator) && slide.value < 0 && slide.value > -.042f);
    CHECK(!slide.advance(3, 830, Track::Indicator, true) && slide.value == 3);
    CHECK(ink.advance(1, 0, Track::Ink) && ink.value == 0);
    CHECK(ink.advance(1, 90, Track::Ink) && ink.value > 0 && ink.value < 1);
    CHECK(!ink.advance(1, 180, Track::Ink) && ink.value == 1);
    CHECK(!ink.advance(0, 181, Track::Ink, true) && ink.value == 0);
}

static void TestTabCloseTargets() {
    auto begin = Mo::TabFoldMotion::at(0);
    auto delay = Mo::TabFoldMotion::at(30);
    auto mid = Mo::TabFoldMotion::at(100);
    CHECK(begin.width == 1 && begin.opacity == 1 && begin.blur == 0);
    CHECK(delay.width < 1 && delay.opacity == delay.width);
    CHECK(mid.width > .45f && mid.width < .55f && mid.opacity < mid.width);
    auto last = begin;
    for (int ms = 10; ms <= 520; ms += 10) {
        auto pose = Mo::TabFoldMotion::at(ms);
        CHECK(pose.width <= last.width && pose.width >= 0);
        CHECK(pose.opacity <= last.opacity && pose.opacity >= 0);
        if (pose.width) CHECK(pose.blur >= last.blur);
        last = pose;
    }
    CHECK(!last.width && !last.opacity);
    INITCOMMONCONTROLSEX init{sizeof(init), ICC_TAB_CLASSES};
    CHECK(InitCommonControlsEx(&init));
    for (DWORD layout : {DWORD(0), DWORD(WS_EX_LAYOUTRTL)}) {
        TabsCtrl strip;
        strip.hwnd = CreateWindowExW(layout, WC_TABCONTROLW, L"", WS_POPUP | TCS_FIXEDWIDTH,
                                     0, 0, 960, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        CHECK(strip.hwnd);
        strip.tabDefaultDx = 128;
        for (int i = 0; i < 2; ++i) {
            auto tab = new TabInfo;
            tab->text = str::Dup("Test");
            CHECK(strip.InsertTab(i, tab) == i);
        }
        auto hit = [&](int x, int y) {
            if (layout) x = ClientRect(strip.hwnd).dx - 1 - x;
            return strip.TabStateFromMousePosition(Point(x, y));
        };
        auto tab = strip.GetTab(1);
        int x = tab->rClose.x + tab->rClose.dx / 2;
        int y = tab->rClose.y + tab->rClose.dy / 2;
        int edge = DpiScale(strip.hwnd, 9);
        CHECK(hit(x, y).overClose && hit(x, y).tabIdx == 1);
        CHECK(hit(x - edge, y).overClose && hit(x + edge, y).overClose);
        CHECK(hit(x, y - edge).overClose && hit(x, y + edge).overClose);
        CHECK(!hit(tab->closeHit.x - 1, y).overClose && !hit(tab->closeHit.Right(), y).overClose);
        int shift = DpiScale(strip.hwnd, 28) * (layout ? -1 : 1);
        tab->left.aim((float)(tab->r.x + shift), true);
        CHECK(hit(x + shift, y).overClose && !hit(x, y).overClose);
        tab->canClose = false;
        CHECK(!hit(x + shift, y).overClose);
        tab->canClose = true;
        strip.tabDefaultDx = 24;
        strip.LayoutTabs();
        CHECK(tab->closeHit.IsEmpty() && !hit(tab->rClose.x, tab->rClose.y).overClose);
        strip.RemoveAllTabs();
    }
}

static void TestPrintLayout(EngineBase& colors) {
    PrintPlan plan;
    PrintSheet paper;
    paper.paper = Size(520, 740);
    paper.printable = Rect(20, 30, 463, 665);
    paper.dpiX = 254;
    paper.dpiY = 127;
    CHECK(!plan.layout.multiple() && plan.layout.sides(11) == 11);
    for (auto grid : printLayouts) {
        int n = grid.capacity();
        CHECK(grid.sides(0) == 0 && grid.sides(n) == 1 && grid.sides(n + 1) == 2);
        CHECK(grid.filled(n + 1, 1) == 1 && grid.filled(n + 1, 2) == 0);
        CHECK(grid.sides(INT_MAX) == (INT_MAX - 1) / n + 1);
        auto cell = [&](int slot) { return grid.cell(paper.printable, slot, paper.dpi()); };
        CHECK(cell(0).TL() == paper.printable.TL() && cell(n - 1).BR() == paper.printable.BR());
        for (int i = 0; i < n; ++i) {
            if (i % grid.columns) CHECK(cell(i).x - cell(i - 1).Right() == 10);
            if (i >= grid.columns) CHECK(cell(i).y - cell(i - grid.columns).Bottom() == 10);
        }
    }
    plan.ranges.Append(PRINTPAGERANGE{11, 2});
    plan.ranges.Append(PRINTPAGERANGE{1, 5});
    plan.advData.range = PrintRangeAdv::Odd;
    plan.layout = {2, 3};
    PrintOrder odd(plan);
    PrintedSheet first(plan, paper, odd, 0), last(plan, paper, odd, 1);
    CHECK(odd.count == 8 && first.numbers.size() == 6 && last.numbers.size() == 2);
    CHECK(first.numbers[0] == 11 && first.numbers[4] == 3 && first.numbers[5] == 1);
    CHECK(last.numbers[0] == 3 && last.numbers[1] == 5);
    plan.advData.range = PrintRangeAdv::Even;
    CHECK(PrintOrder(plan).count == 7);

    // Reuse the red/blue test page. Exercise the actual output path on a
    // memory DC (asymmetric margins and unequal X/Y printer resolutions).
    plan.advData.range = PrintRangeAdv::All;
    plan.advData.scale = PrintScaleAdv::None;
    plan.advData.autoRotate = false;
    plan.ranges.Clear();
    for (int i = 0; i < 5; ++i) plan.ranges.Append(PRINTPAGERANGE{1, 1});
    PrintedSheet side(plan, paper, PrintOrder(plan), 0);
    plan.ranges.Clear();
    plan.layout = {3, 2};
    CHECK(side.numbers.size() == 5 && side.layout.columns == 2 && side.options.scale == PrintScaleAdv::Fit);
    CHECK(plan.advData.scale == PrintScaleAdv::None);
    Size size(1024, 768);
    RenderedBitmap bmp(CreateMemoryBitmap(size), size);
    AutoDeleteDC dc{CreateCompatibleDC(nullptr)};
    CHECK(dc && bmp.IsValid());
    auto old = SelectObject(dc, bmp.GetBitmap());
    constexpr COLORREF red = RGB(255, 0, 0), blue = RGB(0, 0, 255), white = RGB(255, 255, 255);
    for (float scale : {0.f, .5f}) {
        CHECK(PatBlt(dc, 0, 0, size.dx, size.dy, WHITENESS));
        CHECK(side.draw(colors, dc, nullptr, scale));
        auto pixel = [&](int x, int y) {
            if (scale) return GetPixel(dc, (int)(x * scale), (int)(y * scale));
            return GetPixel(dc, 2 * (x - paper.printable.x), y - paper.printable.y);
        };
        for (int i = 0; i < 6; ++i) {
            auto r = side.layout.cell(paper.printable, i, paper.dpi());
            int y = r.y + r.dy / 2;
            CHECK(pixel(r.x + r.dx / 4, y) == (i < 5 ? red : white));
            CHECK(pixel(r.x + 3 * r.dx / 4, y) == (i < 5 ? blue : white));
            if (i % 2) CHECK(pixel(r.x - 5, y) == white);
        }
        CHECK(pixel(200, 32) == white);
    }
    RenderCancellation stop;
    stop.Abort();
    CHECK(!side.draw(colors, dc, &stop));
    plan.layout = {2, 1};
    plan.ranges.Append(PRINTPAGERANGE{1, 1});
    plan.advData.autoRotate = true;
    PrintedSheet rotated(plan, paper, PrintOrder(plan), 0);
    CHECK(PatBlt(dc, 0, 0, size.dx, size.dy, WHITENESS) && rotated.draw(colors, dc, nullptr, 1));
    auto top = GetPixel(dc, 120, 300), bottom = GetPixel(dc, 120, 410);
    CHECK((top == blue && bottom == red) || (top == red && bottom == blue));
    CHECK(GetPixel(dc, 300, 350) == white);
    plan.rotation = 180;
    plan.layout = {1, 2};
    PrintedSheet corrected(plan, paper, PrintOrder(plan), 0);
    CHECK(PatBlt(dc, 0, 0, size.dx, size.dy, WHITENESS) && corrected.draw(colors, dc, nullptr, 1));
    CHECK(GetPixel(dc, 150, 180) == blue && GetPixel(dc, 350, 180) == red);
    plan.rotation = 0;
    plan.layout = {2, 1};
    plan.printSelection = true;
    plan.advData.autoRotate = false;
    RectF left(0, 0, 25, 80), right(75, 0, 25, 80);
    plan.sel.Append(SelectionOnPage(1, &left));
    plan.sel.Append(SelectionOnPage(1, &right));
    PrintedSheet selected(plan, paper, PrintOrder(plan), 0);
    CHECK(selected.numbers.size() == 1 && PatBlt(dc, 0, 0, size.dx, size.dy, WHITENESS));
    CHECK(selected.draw(colors, dc, nullptr, 1));
    CHECK(GetPixel(dc, 40, 350) == red && GetPixel(dc, 130, 350) == white && GetPixel(dc, 220, 350) == blue);
    SelectObject(dc, old);
}

static void TestPdfRasterizer() {
    // Red left half, blue right half. Check offsets as well as rotation to
    // catch tile origins being applied in page points instead of device pixels.
    static const char pdf[] =
        "%PDF-1.4\n"
        "1 0 obj\n"
        "<< /Type /Catalog /Pages 2 0 R >>\n"
        "endobj\n"
        "2 0 obj\n"
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>\n"
        "endobj\n"
        "3 0 obj\n"
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 80] /Resources << >> /Contents 4 0 R >>\n"
        "endobj\n"
        "4 0 obj\n"
        "<< /Length 49 >>\n"
        "stream\n"
        "1 0 0 rg 0 0 50 80 re f\n"
        "0 0 1 rg 50 0 50 80 re f\n"
        "endstream\n"
        "endobj\n"
        "xref\n"
        "0 5\n"
        "0000000000 65535 f \n"
        "0000000009 00000 n \n"
        "0000000058 00000 n \n"
        "0000000115 00000 n \n"
        "0000000218 00000 n \n"
        "trailer\n"
        "<< /Size 5 /Root 1 0 R >>\n"
        "startxref\n"
        "316\n"
        "%%EOF\n";
    // A landscape shelf preview must retain both edges, release the file
    // immediately, and fall back cleanly if the original disappears.
    WCHAR folder[MAX_PATH]{}, fileName[MAX_PATH]{};
    auto size = GetTempPathW(MAX_PATH, folder);
    CHECK(size && size < MAX_PATH && GetTempFileNameW(folder, L"MoC", 0, fileName));
    AutoFreeStr path(strconv::WStrToUtf8(fileName));
    CHECK(file::WriteFile(path, ByteSlice(pdf)));
    auto cover = LoadShelfCover(path, 200);
    CHECK(DeleteFileW(fileName));
    CHECK(cover && cover->GetWidth() == 200 && cover->GetHeight() == 160);
    Gdiplus::Color left, right;
    CHECK(cover->GetPixel(1, 80, &left) == Gdiplus::Ok && left.GetValue() == 0xffff0000);
    CHECK(cover->GetPixel(198, 80, &right) == Gdiplus::Ok && right.GetValue() == 0xff0000ff);
    delete cover;
    CHECK(!LoadShelfCover(path, 200));
    auto engine = CreateEngineMupdfFromData(ByteSlice(pdf), "colors.pdf", nullptr);
    CHECK(engine && engine->PageCount() == 1);
    TestPrintLayout(*engine);
    CHECK(SetPdfiumRendering(true));
    for (int angle : {0, 90, 180, 270}) {
        bool sideways = angle == 90 || angle == 270;
        RenderPageArgs args(1, 2.f, angle);
        auto bmp = engine->RenderPage(args);
        CHECK(bmp && bmp->IsValid() && args.renderedWithPdfium);
        CHECK(bmp->GetSize() == (sideways ? Size(160, 200) : Size(200, 160)));
        BITMAP b{};
        CHECK(GetObjectW(bmp->GetBitmap(), sizeof(b), &b) && b.bmBits);
        auto pixel = [&](int x, int y) { return ((DWORD*)b.bmBits)[y * b.bmWidth + x] & 0xffffff; };
        CHECK(pixel(20,20) == (angle < 180 ? 0xff0000 : 0x0000ff));
        CHECK(pixel(140,140) == (angle < 180 ? 0x0000ff : 0xff0000));
        delete bmp;
        RectF crop(60, 20, 30, 20);
        args.pageRect = &crop;
        bmp = engine->RenderPage(args);
        CHECK(bmp && bmp->IsValid() && args.renderedWithPdfium);
        CHECK(bmp->GetSize() == (sideways ? Size(40, 60) : Size(60, 40)));
        CHECK(GetObjectW(bmp->GetBitmap(), sizeof(b), &b) && b.bmBits);
        CHECK(pixel(10,10) == 0x0000ff);
        delete bmp;
    }
    RenderPageArgs printArgs(1, 1, 0, nullptr, RenderTarget::Print);
    auto native = engine->RenderPage(printArgs);
    CHECK(native && !printArgs.renderedWithPdfium);
    delete native;
    AnnotCreateArgs square{AnnotationType::Square};
    CHECK(EngineMupdfCreateAnnotation(engine, 1, {5, 5}, &square));
    RenderPageArgs edited(1, 1, 0);
    native = engine->RenderPage(edited);
    CHECK(native && !edited.renderedWithPdfium);
    delete native;
    CHECK(SetPdfiumRendering(false));
    SafeEngineRelease(&engine);
}

int main() {
    ScopedCom com;
    ScopedGdiPlus gdiplus;
    GlobalPrefs prefs{};
    prefs.annotations.textIconType = (char*)"Note";
    gGlobalPrefs = &prefs;
    TestReaderAssets();
    TestPreferenceMemory();
    TestBookmarkBar();
    TestShelf();
    TestReadingLayout();
    TestTabSwitch();
    TestTabCloseTargets();
    TestPdfRasterizer();
    TestCancellation();
    TestSaveCopies();
    TestEraser();
    TestSearchCache();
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
