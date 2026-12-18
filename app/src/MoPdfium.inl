// Screen rasterizer. The render cache, text, navigation, printing and
// annotation objects all keep their original document and coordinate system.
#include "utils/LzmaSimpleArchive.h"

static AtomicBool usePdfium = 0;
bool SetPdfiumRendering(bool enabled) {
    return AtomicBoolSet(&usePdfium, enabled) != enabled;
}

namespace {
static SRWLOCK pdfiumLock = SRWLOCK_INIT; // PDFium has process-global state.

// Resource format: little-endian size, SHA-256 of the DLL, LzSA payload.
// Only materialize a runtime when PDFium is first selected. Keep a read lock
// from verification through LoadLibrary, and never search the document folder.
static HMODULE LoadPdfiumRuntime() {
    LoadedDataResource res{};
    if (!LockDataResource(409, &res) || res.dataSize <= 36) return nullptr;
    auto bytes = res.data;
    DWORD size = 0;
    memcpy(&size, bytes, 4);
    if (!size || size > 64 * 1024 * 1024) return nullptr;
    auto local = GetSpecialFolderTemp(CSIDL_LOCAL_APPDATA, true);
    if (!local) return nullptr;
    auto dirName = path::JoinTemp(local, "MoPDF\\Runtime");
    if (!dir::CreateAll(dirName)) return nullptr;
    WCHAR leaf[80] = L"pdfium-";
    for (int i = 0; i < 32; i++) swprintf_s(leaf + 7 + i * 2, 8, L"%02x", bytes[i + 4]);
    wcscat_s(leaf, L".dll");
    auto name = ToWStrTemp(path::JoinTemp(dirName, ToUtf8Temp(leaf)));
    auto verified = [&]() -> HMODULE {
        HANDLE file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE) return nullptr;
        defer { CloseHandle(file); };
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            || info.nFileSizeHigh || info.nFileSizeLow != size) return nullptr;
        HANDLE map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!map) return nullptr;
        defer { CloseHandle(map); };
        auto data = (const u8*)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        if (!data) return nullptr;
        defer { UnmapViewOfFile(data); };
        fz_sha256 sha;
        u8 digest[32];
        fz_sha256_init(&sha);
        fz_sha256_update(&sha, data, size);
        fz_sha256_final(&sha, digest);
        if (memcmp(digest, bytes + 4, 32)) return nullptr;
        return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    };
    if (auto cached = verified()) return cached;
    auto dll = (u8*)malloc(size);
    if (!dll) return nullptr;
    defer { free(dll); };
    if (!lzma::Decompress(bytes + 36, res.dataSize - 36, dll, size)) return nullptr;
    auto tmp = str::FormatTemp("%s.%lu.%lu.tmp", ToUtf8Temp(name), GetCurrentProcessId(), GetCurrentThreadId());
    auto tmpPath = ToWStrTemp(tmp);
    HANDLE out = CreateFileW(tmpPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return nullptr;
    DWORD n = 0;
    bool ok = WriteFile(out, dll, size, &n, nullptr) && n == size;
    CloseHandle(out);
    if (!ok || !MoveFileExW(tmpPath, name, MOVEFILE_REPLACE_EXISTING)) DeleteFileW(tmpPath);
    return verified();
}

// The cdecl public ABI of the pinned non-V8 PDFium wheels (fpdfview.h,
// fpdf_progressive.h). No Python runtime, JavaScript host or form callbacks.
struct PdfiumApi {
    struct Access {
        unsigned long size;
        int (*read)(void*, unsigned long, unsigned char*, unsigned long);
        void* user;
    };
    struct Pause {
        int version;
        int (*shouldPause)(Pause*);
        void* user;
    };
    HMODULE mod = nullptr;
    void (*init)();
    void (*destroy)();
    void* (*open)(Access*, const char*);
    void (*close)(void*);
    int (*pageCount)(void*);
    int (*formType)(void*);
    void* (*loadPage)(void*, int);
    void (*closePage)(void*);
    float (*width)(void*);
    float (*height)(void*);
    void* (*bitmap)(int, int, int, void*, int);
    void (*dropBitmap)(void*);
    int (*start)(void*, void*, int, int, int, int, int, int, Pause*);
    int (*resume)(void*, Pause*);
    void (*end)(void*);
    PdfiumApi() {
        HMODULE dll = LoadPdfiumRuntime();
        if (!dll) return;
        auto bind = [dll](auto& fn, const char* symbol) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(dll, symbol));
            return fn != nullptr;
        };
        if (!bind(init, "FPDF_InitLibrary") || !bind(destroy, "FPDF_DestroyLibrary") ||
            !bind(open, "FPDF_LoadCustomDocument") || !bind(close, "FPDF_CloseDocument") ||
            !bind(pageCount, "FPDF_GetPageCount") || !bind(formType, "FPDF_GetFormType") ||
            !bind(loadPage, "FPDF_LoadPage") || !bind(closePage, "FPDF_ClosePage") ||
            !bind(width, "FPDF_GetPageWidthF") || !bind(height, "FPDF_GetPageHeightF") ||
            !bind(bitmap, "FPDFBitmap_CreateEx") || !bind(dropBitmap, "FPDFBitmap_Destroy") ||
            !bind(start, "FPDF_RenderPageBitmap_Start") || !bind(resume, "FPDF_RenderPage_Continue") ||
            !bind(end, "FPDF_RenderPage_Close")) {
            FreeLibrary(dll);
            return;
        }
        init();
        mod = dll;
    }
    ~PdfiumApi() { if (mod) { destroy(); FreeLibrary(mod); } }
};
} // namespace

struct PdfiumView {
    PdfiumApi::Access access{};
    PdfiumApi* api = nullptr;
    void* doc = nullptr;
    // The caller already owns ctxAccess. Read just the requested ranges of
    // the original stream, not a second full copy or a possibly changed path.
    static int read(void* user, unsigned long offset, unsigned char* data, unsigned long size) {
        auto engine = (EngineMupdf*)user;
        auto ctx = engine->Ctx();
        auto stream = engine->pdfdoc->file;
        int64_t pos = fz_tell(ctx, stream);
        size_t n = 0;
        fz_var(n);
        fz_try(ctx) {
            fz_seek(ctx, stream, offset, SEEK_SET);
            n = fz_read(ctx, stream, data, size);
        }
        fz_always(ctx) { fz_seek(ctx, stream, pos, SEEK_SET); }
        fz_catch(ctx) { fz_report_error(ctx); return 0; }
        return n == size;
    }
    void attach(EngineMupdf* e) {
        static PdfiumApi library;
        api = &library;
        auto file = e->pdfdoc;
        if (!api->mod || !file->file || file->file_size <= 0 || file->file_size > ULONG_MAX) return;
        access = {(unsigned long)file->file_size, read, e};
        doc = api->open(&access, nullptr);
        // The native renderer draws form widgets and their appearance streams.
        if (doc && (api->pageCount(doc) != e->PageCount() || api->formType(doc) != 0)) {
            api->close(doc);
            doc = nullptr;
        }
    }
    ~PdfiumView() {
        if (!doc) return;
        AcquireSRWLockExclusive(&pdfiumLock);
        api->close(doc);
        ReleaseSRWLockExclusive(&pdfiumLock);
    }
    static int interrupted(PdfiumApi::Pause* p) {
        auto token = (RenderCancellation*)p->user;
        return token && token->IsAborted();
    }
    RenderedBitmap* render(EngineMupdf* e, RenderPageArgs& args, fz_irect tile) {
        PdfiumApi::Pause pause{1, interrupted, args.cancellation};
        AcquireSRWLockExclusive(&pdfiumLock);
        defer { ReleaseSRWLockExclusive(&pdfiumLock); };
        if (interrupted(&pause)) return nullptr;
        if (!api) attach(e);
        if (!doc) return nullptr;
        void* page = api->loadPage(doc, args.pageNo - 1);
        if (!page) return nullptr;
        defer { api->closePage(page); };
        auto media = e->PageMediabox(args.pageNo);
        if (media.x || media.y || fabsf(api->width(page) - media.dx) > .1f ||
            fabsf(api->height(page) - media.dy) > .1f) return nullptr;
        auto full = fz_round_rect(fz_transform_rect(ToFzRect(media), e->viewctm(args.pageNo, args.zoom, args.rotation)));
        int w = tile.x1 - tile.x0, h = tile.y1 - tile.y0;
        if (w <= 0 || h <= 0 || (int64_t)w * h > 128 * 1024 * 1024) return nullptr;
        HBITMAP dib = CreateMemoryBitmap(Size(w, h));
        if (!dib) return nullptr;
        defer { if (dib) DeleteObject(dib); };
        BITMAP bm{};
        if (!GetObjectW(dib, sizeof(bm), &bm) || !bm.bmBits) return nullptr;
        memset(bm.bmBits, 255, (size_t)bm.bmWidthBytes * h);
        void* bmp = api->bitmap(w, h, 3 /* BGRx */, bm.bmBits, bm.bmWidthBytes);
        if (!bmp) return nullptr;
        defer { api->dropBitmap(bmp); };
        int turns = ((args.rotation % 360 + 360) % 360) / 90;
        int status = api->start(bmp, page, full.x0 - tile.x0, full.y0 - tile.y0, full.x1 - full.x0,
                                full.y1 - full.y0, turns, e->hideAnnotations ? 0 : 1 /* FPDF_ANNOT */, &pause);
        while (status == 1 && !interrupted(&pause)) status = api->resume(page, &pause);
        api->end(page);
        if (status != 2 || interrupted(&pause)) return nullptr;
        auto result = new RenderedBitmap(dib, Size(w, h));
        dib = nullptr;
        return result;
    }
};
