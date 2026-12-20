/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "utils/BaseUtil.h"
#include "utils/ScopedWin.h"
#include "utils/WinUtil.h"
#include "utils/Timer.h"

#include "wingui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "GlobalPrefs.h"
#include "RenderCache.h"
#include "TextSelection.h"

#include "utils/Log.h"

#pragma warning(disable : 28159) // silence /analyze: Consider using 'GetTickCount64' instead of 'GetTickCount'

bool gConserveMemory = true;

static DWORD WINAPI RenderCacheThread(LPVOID data);

bool gShowTileLayout = false;

RenderCache::RenderCache() : maxTileSize({GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)}) {
    // Six screens of BGRA, with lower ceilings on small machines and x86.
    constexpr i64 mib = 1024 * 1024;
    i64 limit = (sizeof(void*) == 4 ? 80 : 128) * mib;
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) limit = std::min(limit, i64(memory.ullTotalPhys / 64));
    maxCacheBytes = std::max(48 * mib, std::min(limit, i64(maxTileSize.dx) * maxTileSize.dy * 4 * 6));

    isRemoteSession = GetSystemMetrics(SM_REMOTESESSION);
    textColor = WIN_COL_BLACK;
    backgroundColor = WIN_COL_WHITE;

    InitializeCriticalSection(&cacheAccess);
    InitializeCriticalSection(&requestAccess);

    startRendering = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (startRendering) renderThread = CreateThread(nullptr, 0, RenderCacheThread, this, 0, nullptr);
    ReportIf(nullptr == renderThread);
}

RenderCache::~RenderCache() {
    // The worker needs both locks to finish. Never destroy its locks or
    // events while it can still be inside RenderPage or Add.
    AtomicBoolSet(&shouldExit, true);
    AbortCurrentRequest();
    if (startRendering) SetEvent(startRendering);
    if (renderThread) {
        WaitForSingleObject(renderThread, INFINITE);
        CloseHandle(renderThread);
    }
    if (startRendering) CloseHandle(startRendering);
    if (curReq || 0 != requestCount || cacheCount != 0) {
        logvf("RenderCache::~RenderCache: curReq: 0x%p, requestCount: %d, cacheCount: %d\n", curReq, requestCount,
              cacheCount);
        ReportIf(true);
    }

    DeleteCriticalSection(&cacheAccess);
    DeleteCriticalSection(&requestAccess);
}

/* Find a bitmap for a page defined by <dm> and <pageNo> and optionally also
   <rotation> and <zoom> in the cache - call ReleaseEntry when you
   no longer need a found entry. */
BitmapCacheEntry* RenderCache::Find(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition* tile) {
    ScopedCritSec scope(&cacheAccess);
    rotation = NormalizeRotation(rotation);
    for (int i = 0; i < cacheCount; i++) {
        BitmapCacheEntry* e = cache[i];
        if ((dm == e->dm) && (pageNo == e->pageNo) && (rotation == e->rotation) &&
            (kInvalidZoom == zoom || zoom == e->zoom) && (!tile || e->tile == *tile)) {
            e->refs++;
            ReportIf(i != e->cacheIdx);
            return e;
        }
    }
    return nullptr;
}

bool RenderCache::Exists(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition* tile) {
    BitmapCacheEntry* entry = Find(dm, pageNo, rotation, zoom, tile);
    if (entry) {
        ReleaseEntry(entry);
    }
    return entry != nullptr;
}

void RenderCache::ReleaseEntry(BitmapCacheEntry* entry) {
    ScopedCritSec scope(&cacheAccess);
    ReportIf(entry->refs <= 0);
    if (--entry->refs == 0) delete entry;
}

// Called under cacheAccess. Eviction releases only the cache's ownership.
// A paint in progress can finish using the detached bitmap safely.
void RenderCache::RemoveEntry(BitmapCacheEntry* entry) {
    int idx = entry->cacheIdx;
    ReportIf(idx < 0 || idx >= cacheCount || cache[idx] != entry);
    int last = --cacheCount;
    if (idx != last) {
        cache[idx] = cache[last];
        cache[idx]->cacheIdx = idx;
    }
    cache[last] = nullptr;
    cacheBytes -= entry->bytes;
    entry->cacheIdx = -1;
    ReleaseEntry(entry);
}

void RenderCache::SetTabVisible(DisplayModel* dm, bool visible) {
    if (!dm) return;
    ScopedCritSec request(&requestAccess);
    ScopedCritSec scope(&cacheAccess);
    // Keep a warm tab for quick switches. Thumbnail callbacks are independent.
    dm->bitmapCacheExpiry = visible ? 0 : GetTickCount64() + 30000;
    if (!visible) {
        if (curReq && curReq->dm == dm && !curReq->renderCb) cancellation.Abort();
        if (startRendering) SetEvent(startRendering);
    }
}

// Called on the worker when idle. Sleep until the next expiry or render request.
DWORD RenderCache::TrimHiddenTabs() {
    ScopedCritSec scope(&cacheAccess);
    auto now = GetTickCount64();
    DWORD next = INFINITE;
    for (int i = cacheCount - 1; i >= 0; --i) {
        auto entry = cache[i];
        auto expiry = entry->dm->bitmapCacheExpiry;
        if (!expiry) continue;
        if (expiry <= now) RemoveEntry(entry);
        else next = std::min(next, DWORD(expiry - now));
    }
    return next;
}

static i64 BitmapBytes(RenderedBitmap* bmp) {
    if (!bmp || !bmp->GetBitmap()) return 0;
    BITMAP bm{};
    if (!GetObjectW(bmp->GetBitmap(), sizeof(bm), &bm)) return BlittableBitmapByteSize(bmp);
    return i64(bm.bmWidthBytes) * bm.bmHeight * bm.bmPlanes;
}

// Prefer the longest hidden tab. The byte limit is soft for visible pages
// and their immediate neighbors, to avoid re-rendering them as we scroll.
static bool MakeRoom(RenderCache* rc, DisplayModel* dm, i64 bytes) {
    while (rc->cacheCount >= MAX_BITMAPS_CACHED || rc->cacheBytes + bytes > rc->maxCacheBytes) {
        BitmapCacheEntry* oldestHidden = nullptr;
        BitmapCacheEntry* stale = nullptr;
        BitmapCacheEntry* otherWindow = nullptr;
        for (int i = 0; i < rc->cacheCount; ++i) {
            auto entry = rc->cache[i];
            auto expiry = entry->dm->bitmapCacheExpiry;
            if (expiry && (!oldestHidden || expiry < oldestHidden->dm->bitmapCacheExpiry)) {
                oldestHidden = entry;
            } else if (!stale && (entry->outOfDate || (entry->dm == dm && !dm->PageVisibleNearby(entry->pageNo)))) {
                stale = entry;
            } else if (entry->dm != dm && rc->cacheCount >= MAX_BITMAPS_CACHED &&
                       (!otherWindow || !entry->dm->PageVisible(entry->pageNo))) {
                // Don't starve a new foreground window at the hard slot limit.
                otherWindow = entry;
            }
        }
        auto victim = oldestHidden ? oldestHidden : stale;
        if (!victim) victim = otherWindow;
        if (!victim) return rc->cacheCount < MAX_BITMAPS_CACHED;
        rc->RemoveEntry(victim);
    }
    return true;
}

bool RenderCache::Add(PageRenderRequest& req, RenderedBitmap* bmp) {
    i64 bytes = BitmapBytes(bmp);
    ScopedCritSec request(&requestAccess);
    if (cancellation.IsAborted()) {
        delete bmp;
        return false;
    }
    ScopedCritSec scope(&cacheAccess);
    ReportIf(!req.dm);

    /* It's possible there still is a cached bitmap with different zoom/rotation */
    FreePage(req.dm, req.pageNo, &req.tile);

    if (!MakeRoom(this, req.dm, bytes)) {
        delete bmp;
        return false;
    }

    // Copy the PageRenderRequest as it will be reused
    auto entry = new BitmapCacheEntry(req.dm, req.pageNo, NormalizeRotation(req.rotation), req.zoom, req.tile, bmp);
    entry->bytes = bytes;
    cacheBytes += bytes;
    entry->cacheIdx = cacheCount;
    cache[cacheCount] = entry;
    cacheCount++;

    return true;
}

static RectF GetTileRect(RectF pagerect, TilePosition tile) {
    ReportIf(tile.res > 30);
    RectF rect;
    rect.dx = pagerect.dx / (1ULL << tile.res);
    rect.dy = pagerect.dy / (1ULL << tile.res);
    rect.x = pagerect.x + tile.col * rect.dx;
    rect.y = pagerect.y + ((1ULL << tile.res) - tile.row - 1) * rect.dy;
    return rect;
}

// get the coordinates of a specific tile
static Rect GetTileRectDevice(EngineBase* engine, int pageNo, int rotation, float zoom, TilePosition tile) {
    RectF mediabox = engine->PageMediabox(pageNo);
    if (tile.res > 0 && tile.res != INVALID_TILE_RES) {
        mediabox = GetTileRect(mediabox, tile);
    }
    RectF pixelbox = engine->Transform(mediabox, pageNo, zoom, rotation);
    return pixelbox.Round();
}

static RectF GetTileRectUser(EngineBase* engine, int pageNo, int rotation, float zoom, TilePosition tile) {
    Rect pixelbox = GetTileRectDevice(engine, pageNo, rotation, zoom, tile);
    return engine->Transform(ToRectF(pixelbox), pageNo, zoom, rotation, true);
}

static Rect GetTileOnScreen(EngineBase* engine, int pageNo, int rotation, float zoom, TilePosition tile,
                            Rect pageOnScreen) {
    Rect bbox = GetTileRectDevice(engine, pageNo, rotation, zoom, tile);
    bbox.Offset(pageOnScreen.x, pageOnScreen.y);
    return bbox;
}

static bool IsTileVisible(DisplayModel* dm, int pageNo, TilePosition tile, float fuzz = 0) {
    if (!dm) {
        return false;
    }
    PageInfo* pageInfo = dm->GetPageInfo(pageNo);
    EngineBase* engine = dm->GetEngine();
    if (!engine || !pageInfo) {
        return false;
    }
    int rotation = dm->GetRotation();
    float zoom = dm->GetZoomReal(pageNo);
    Rect r = pageInfo->pageOnScreen;
    Rect tileOnScreen = GetTileOnScreen(engine, pageNo, rotation, zoom, tile, r);
    // consider nearby tiles visible depending on the fuzz factor
    tileOnScreen.x -= (int)(tileOnScreen.dx * fuzz * 0.5);
    tileOnScreen.dx = (int)(tileOnScreen.dx * (fuzz + 1));
    tileOnScreen.y -= (int)(tileOnScreen.dy * fuzz * 0.5);
    tileOnScreen.dy = (int)(tileOnScreen.dy * (fuzz + 1));
    Rect screen(Point(), dm->GetViewPort().Size());
    return !tileOnScreen.Intersect(screen).IsEmpty();
}

/* Free all bitmaps in the cache that are of a specific page (or all pages
   of the given DisplayModel, or even all invisible pages). */
void RenderCache::FreePage(DisplayModel* dm, int pageNo, TilePosition* tile) {
    logvf("RenderCache::FreePage: dm: 0x%p, pageNo: %d\n", dm, pageNo);
    ReportIf(!dm || (pageNo == kInvalidPageNo));
    if (!dm || (pageNo == kInvalidPageNo)) {
        return;
    }
    ScopedCritSec scope(&cacheAccess);

    // must go from end becaues freeing changes the cache
    for (int i = cacheCount - 1; i >= 0; i--) {
        BitmapCacheEntry* entry = cache[i];
        bool shouldFree = (entry->dm == dm) && (entry->pageNo == pageNo);
        if (shouldFree && tile) {
            // a given tile of the page or all tiles not rendered at a given resolution
            // (and at resolution 0 for quick zoom previews)
            shouldFree = (entry->tile == *tile ||
                          tile->row == (USHORT)-1 && entry->tile.res > 0 && entry->tile.res != tile->res ||
                          tile->row == (USHORT)-1 && entry->tile.res == 0 && entry->outOfDate);
        }
        if (shouldFree) {
            RemoveEntry(entry);
        }
    }
}

void RenderCache::FreeForDisplayModel(DisplayModel* dm) {
    logvf("RenderCache::FreeForDisplayModel: dm: 0x%p\n", dm);
    ScopedCritSec scope(&cacheAccess);
    // must go from end becaues freeing changes the cache
    for (int i = cacheCount - 1; i >= 0; i--) {
        BitmapCacheEntry* entry = cache[i];
        if (entry->dm == dm) {
            RemoveEntry(entry);
        }
    }
}

void RenderCache::FreeNotVisible() {
    // logvf("RenderCache::FreeNotVisible\n");
    ScopedCritSec scope(&cacheAccess);
    // must go from end becaues freeing changes the cache
    for (int i = cacheCount - 1; i >= 0; i--) {
        BitmapCacheEntry* entry = cache[i];
        if (entry->dm->bitmapCacheExpiry) continue; // handled by TrimHiddenTabs
        // all invisible pages resp. page tiles
        bool shouldFree = !entry->dm->PageVisibleNearby(entry->pageNo);
        if (!shouldFree && entry->tile.res > 1) {
            shouldFree = !IsTileVisible(entry->dm, entry->pageNo, entry->tile, 2.0);
        }
        if (shouldFree) {
            RemoveEntry(entry);
        }
    }
}

// keep the cached bitmaps for visible pages to avoid flickering during a reload.
// mark invisible pages as out-of-date to prevent inconsistencies
void RenderCache::KeepForDisplayModel(DisplayModel* oldDm, DisplayModel* newDm) {
    ScopedCritSec scope(&cacheAccess);
    for (int i = 0; i < cacheCount; i++) {
        BitmapCacheEntry* entry = cache[i];
        if (entry->dm != oldDm) {
            continue;
        }
        if (oldDm->PageVisible(entry->pageNo)) {
            entry->dm = newDm;
        }
        // make sure that the page is rerendered eventually
        entry->zoom = kInvalidZoom;
        entry->outOfDate = true;
    }
}

// marks all tiles containing rect of pageNo as out of date
void RenderCache::Invalidate(DisplayModel* dm, int pageNo, RectF rect) {
    ScopedCritSec scopeReq(&requestAccess);

    ClearQueueForDisplayModel(dm, pageNo);
    if (curReq && curReq->dm == dm && curReq->pageNo == pageNo) {
        AbortCurrentRequest();
    }

    ScopedCritSec scopeCache(&cacheAccess);

    RectF mediabox = dm->GetEngine()->PageMediabox(pageNo);
    for (int i = 0; i < cacheCount; i++) {
        auto e = cache[i];
        if (e->dm == dm && e->pageNo == pageNo && !GetTileRect(mediabox, e->tile).Intersect(rect).IsEmpty()) {
            e->zoom = kInvalidZoom;
            e->outOfDate = true;
        }
    }
}

// determine the count of tiles required for a page at a given zoom level
USHORT RenderCache::GetTileRes(DisplayModel* dm, int pageNo) const {
    auto engine = dm->GetEngine();
    RectF mediabox = engine->PageMediabox(pageNo);
    float zoom = dm->GetZoomReal(pageNo);
    float zoomVirt = dm->GetZoomVirtual();
    Rect viewPort = dm->GetViewPort();
    int rotation = dm->GetRotation();
    RectF pixelbox = engine->Transform(mediabox, pageNo, zoom, rotation);

    float factorW = (float)pixelbox.dx / (maxTileSize.dx + 1);
    float factorH = (float)pixelbox.dy / (maxTileSize.dy + 1);
    // using the geometric mean instead of the maximum factor
    // so that the tile area doesn't get too small in comparison
    // to maxTileSize (but remains smaller)
    float factorAvg = sqrtf(factorW * factorH);

    // use larger tiles when fitting page or width or when a page is smaller
    // than the visible canvas width/height or when rendering pages
    // without clipping optimizations
    if (zoomVirt == kZoomFitPage || zoomVirt == kZoomFitWidth || pixelbox.dx <= viewPort.dx ||
        pixelbox.dy < viewPort.dy || !engine->HasClipOptimizations(pageNo)) {
        factorAvg /= 2.0;
    }

    // Clamp before narrowing so that (1 << res) always fits a signed int.
    if (!(factorAvg > 1.5f)) return 0;
    return (USHORT)std::min(30.f, ceilf(log2f(factorAvg)));
}

// get the maximum resolution available for the given page
USHORT RenderCache::GetMaxTileRes(DisplayModel* dm, int pageNo, int rotation) {
    ScopedCritSec scope(&cacheAccess);
    USHORT maxRes = 0;
    for (int i = 0; i < cacheCount; i++) {
        auto e = cache[i];
        if (e->dm == dm && e->pageNo == pageNo && e->rotation == rotation) {
            maxRes = std::max(e->tile.res, maxRes);
        }
    }
    return maxRes;
}

// reduce the size of tiles in order to hopefully use less memory overall
bool RenderCache::ReduceTileSize() {
    logvf("RenderCache::ReduceTileSize: reducing tile size (current: %d x %d)\n", maxTileSize.dx, maxTileSize.dy);
    if (maxTileSize.dx < 200 || maxTileSize.dy < 200) {
        return false;
    }

    ScopedCritSec scope1(&requestAccess);
    ScopedCritSec scope2(&cacheAccess);

    if (maxTileSize.dx > maxTileSize.dy) {
        maxTileSize.dx /= 2;
    } else {
        maxTileSize.dy /= 2;
    }

    // invalidate all rendered bitmaps and all requests
    while (cacheCount > 0) {
        FreeForDisplayModel(cache[0]->dm);
    }
    while (requestCount > 0) {
        ClearQueueForDisplayModel(requests[0].dm);
    }
    AbortCurrentRequest();

    return true;
}

void RenderCache::RequestRendering(DisplayModel* dm, int pageNo) {
    TilePosition tile(GetTileRes(dm, pageNo), 0, 0);
    // only honor the request if there's a good chance that the
    // rendered tile will actually be used
    if (tile.res > 1) {
        return;
    }

    RequestRendering(dm, pageNo, tile);
    // render both tiles of the first row when splitting a page in four
    // (which always happens on larger displays for Fit Width)
    if (tile.res == 1 && !IsRenderQueueFull()) {
        tile.col = 1;
        RequestRendering(dm, pageNo, tile, false);
    }
}

/* Render a bitmap for page <pageNo> in <dm>. */
void RenderCache::RequestRendering(DisplayModel* dm, int pageNo, TilePosition tile, bool clearQueueForPage) {
    logvf("RenderCache::RequestRendering: pageNo %d\n", pageNo);
    ScopedCritSec scope(&requestAccess);
    ReportIf(!dm);
    if (!dm || AtomicBoolGet(&dm->pauseRendering)) {
        return;
    }

    int rotation = NormalizeRotation(dm->GetRotation());
    float zoom = dm->GetZoomReal(pageNo);

    if (curReq && !cancellation.IsAborted() && (curReq->pageNo == pageNo) && (curReq->dm == dm) && (curReq->tile == tile)) {
        if ((curReq->zoom == zoom) && (curReq->rotation == rotation)) {
            /* we're already rendering exactly the same page */
            return;
        }
        /* Currently rendered page is for the same page but with different zoom
        or rotation, so abort it */
        AbortCurrentRequest();
    }

    // clear requests for tiles of different resolution and invisible tiles
    if (clearQueueForPage) {
        ClearQueueForDisplayModel(dm, pageNo, &tile);
    }

    for (int i = 0; i < requestCount; i++) {
        PageRenderRequest* req = &(requests[i]);
        if ((req->pageNo == pageNo) && (req->dm == dm) && (req->tile == tile)) {
            if ((req->zoom == zoom) && (req->rotation == rotation)) {
                /* Request with exactly the same parameters already queued for
                   rendering. Move it to the top of the queue so that it'll
                   be rendered faster. */
                PageRenderRequest tmp;
                tmp = requests[requestCount - 1];
                requests[requestCount - 1] = *req;
                *req = tmp;
            } else {
                /* There was a request queued for the same page but with different
                   zoom or rotation, so only replace this request */
                req->zoom = zoom;
                req->rotation = rotation;
                req->pageRect = GetTileRectUser(dm->GetEngine(), pageNo, rotation, zoom, tile);
            }
            return;
        }
    }

    if (Exists(dm, pageNo, rotation, zoom, &tile)) {
        /* This page has already been rendered in the correct dimensions
           and isn't about to be rerendered in different dimensions */
        return;
    }

    Render(dm, pageNo, rotation, zoom, &tile);
}

void RenderCache::Render(DisplayModel* dm, int pageNo, int rotation, float zoom, RectF pageRect,
                         const OnBitmapRendered& callback) {
    bool ok = Render(dm, pageNo, rotation, zoom, nullptr, &pageRect, &callback);
    if (!ok) {
        callback.Call(nullptr);
    }
}

bool RenderCache::Render(DisplayModel* dm, int pageNo, int rotation, float zoom, TilePosition* tile, RectF* pageRect,
                         const OnBitmapRendered* renderCb) {
    logvf("RenderCache::Render: pageNo %d\n", pageNo);
    ReportIf(!dm);
    if (!dm || AtomicBoolGet(&dm->pauseRendering)) {
        return false;
    }

    ReportIf(!(tile || pageRect && renderCb));
    if (!tile && !(pageRect && renderCb)) {
        return false;
    }

    ScopedCritSec scope(&requestAccess);
    PageRenderRequest* newRequest;
    if (!renderThread || AtomicBoolGet(&shouldExit)) return false;

    /* add request to the queue */
    if (requestCount == MAX_PAGE_REQUESTS) {
        /* queue is full -> remove the oldest items on the queue */
        if (requests[0].renderCb) {
            requests[0].renderCb->Call(nullptr);
        }
        memmove(&(requests[0]), &(requests[1]), sizeof(PageRenderRequest) * (MAX_PAGE_REQUESTS - 1));
        newRequest = &(requests[MAX_PAGE_REQUESTS - 1]);
    } else {
        newRequest = &(requests[requestCount]);
        requestCount++;
    }
    ReportIf(requestCount > MAX_PAGE_REQUESTS);

    newRequest->dm = dm;
    newRequest->pageNo = pageNo;
    newRequest->rotation = rotation;
    newRequest->zoom = zoom;
    if (tile) {
        newRequest->pageRect = GetTileRectUser(dm->GetEngine(), pageNo, rotation, zoom, *tile);
        newRequest->tile = *tile;
    } else if (pageRect) {
        newRequest->tile = TilePosition();
        newRequest->pageRect = *pageRect;
        // can't cache bitmaps that aren't for a given tile
        ReportIf(!renderCb);
    } else {
        CrashMe();
    }
    newRequest->timestamp = GetTickCount();
    newRequest->renderCb = renderCb;

    SetEvent(startRendering);

    return true;
}

bool RenderCache::IsRenderQueueFull() {
    ScopedCritSec scope(&requestAccess);
    return requestCount >= MAX_PAGE_REQUESTS;
}

int RenderCache::GetRenderDelay(DisplayModel* dm, int pageNo, TilePosition tile) {
    ScopedCritSec scope(&requestAccess);

    if (curReq && !cancellation.IsAborted() && curReq->pageNo == pageNo && curReq->dm == dm && curReq->tile == tile) {
        return GetTickCount() - curReq->timestamp;
    }

    for (int i = 0; i < requestCount; i++) {
        if (requests[i].pageNo == pageNo && requests[i].dm == dm && requests[i].tile == tile) {
            return GetTickCount() - requests[i].timestamp;
        }
    }

    return RENDER_DELAY_UNDEFINED;
}

bool RenderCache::GetNextRequest(PageRenderRequest* req) {
    ScopedCritSec scope(&requestAccess);

    if (requestCount == 0 || AtomicBoolGet(&shouldExit)) {
        return false;
    }

    ReportIf(requestCount < 0);
    ReportIf(requestCount > MAX_PAGE_REQUESTS);
    requestCount--;
    *req = requests[requestCount];
    if (!req->renderCb) {
        ScopedCritSec scopeCache(&cacheAccess);
        if (req->dm->bitmapCacheExpiry) return false;
    }
    curReq = req;
    ReportIf(requestCount < 0);

    return true;
}

bool RenderCache::ClearCurrentRequest() {
    ScopedCritSec scope(&requestAccess);
    if (curReq) {
        cancellation.Reset();
        curReq = nullptr;
        WakeAllConditionVariable(&requestFinished);
    }
    return requestCount == 0;
}

// Sleep without holding the queue lock. The renderer notifies us as soon
// as it no longer references this model, including the early return paths.
void RenderCache::CancelRendering(DisplayModel* dm) {
    ScopedCritSec scope(&requestAccess);
    ClearQueueForDisplayModel(dm);
    while (curReq && curReq->dm == dm) {
        cancellation.Abort();
        SleepConditionVariableCS(&requestFinished, &requestAccess, INFINITE);
        ClearQueueForDisplayModel(dm);
    }
}

void RenderCache::ClearQueueForDisplayModel(DisplayModel* dm, int pageNo, TilePosition* tile) {
    ScopedCritSec scope(&requestAccess);
    int reqCount = requestCount;
    int curPos = 0;
    for (int i = 0; i < reqCount; i++) {
        PageRenderRequest* req = &(requests[i]);
        bool shouldRemove = req->dm == dm && (pageNo == kInvalidPageNo || req->pageNo == pageNo) &&
                            (!tile || (!req->renderCb && (req->tile.res != tile->res ||
                             !IsTileVisible(dm, req->pageNo, req->tile, 0.5))));
        if (shouldRemove) {
            if (req->renderCb) {
                req->renderCb->Call(nullptr);
            }
            requestCount--;
        } else {
            if (i != curPos) requests[curPos] = *req;
            curPos++;
        }
    }
}

void RenderCache::AbortCurrentRequest() {
    ScopedCritSec scope(&requestAccess);
    if (curReq) cancellation.Abort();
}

static DWORD WINAPI RenderCacheThread(LPVOID data) {
    RenderCache* cache = (RenderCache*)data;
    PageRenderRequest req;
    RenderedBitmap* bmp;

    for (;;) {
        bool idle = cache->ClearCurrentRequest();
        ResetTempAllocator();
        if (AtomicBoolGet(&cache->shouldExit)) {
            break;
        }
        if (idle) {
            DWORD waitResult = WaitForSingleObject(cache->startRendering, cache->TrimHiddenTabs());
            if (AtomicBoolGet(&cache->shouldExit)) {
                break;
            }
            // Is it not a page render request?
            if (WAIT_OBJECT_0 != waitResult) {
                continue;
            }
        }

        if (!cache->GetNextRequest(&req)) {
            continue;
        }

        if (!req.dm->PageVisibleNearby(req.pageNo) && !req.renderCb) {
            continue;
        }

        if (AtomicBoolGet(&req.dm->pauseRendering) || cache->cancellation.IsAborted()) {
            if (req.renderCb) {
                req.renderCb->Call(nullptr);
            }
            continue;
        }

        // make sure that we have extracted page text for
        // all rendered pages to allow text selection and
        // searching without any further delays
        req.dm->textCache->GetTextForPage(req.pageNo);

        EngineBase* engine = req.dm->GetEngine();
        RenderPageArgs args(req.pageNo, req.zoom, req.rotation, &req.pageRect, RenderTarget::View, &cache->cancellation);
        auto timeStart = TimeGet();
        bmp = cache->cancellation.IsAborted() ? nullptr : engine->RenderPage(args);
        if (cache->cancellation.IsAborted()) {
            delete bmp;
            if (req.renderCb) {
                req.renderCb->Call(nullptr);
            }
            continue;
        }
        auto durMs = TimeSinceInMs(timeStart);
        if (durMs > 100) {
            auto path = engine->FilePath();
            logfa("Slow rendering: %.2f ms, page: %d in '%s'\n", (float)durMs, req.pageNo, path);
        }

        if (req.renderCb) {
            // the callback must free the RenderedBitmap
            req.renderCb->Call(bmp);
            // req.renderCb = (RenderingCallback*)1; // will crash if accessed again, which should not happen
        } else {
            // don't replace colors for individual images
            if (bmp && !engine->IsImageCollection()) {
                UpdateBitmapColors(bmp->GetBitmap(), cache->textColor, cache->backgroundColor);
            }
            if (cache->Add(req, bmp)) req.dm->RepaintDisplay();
        }
    }
    logf("RenderCacheThread: exiting\n");
    DestroyTempAllocator();
    return 0;
}

// TODO: conceptually, RenderCache is not the right place for code that paints
//       (this is the only place that knows about Tiles, though)
int RenderCache::PaintTile(HDC hdc, Rect bounds, DisplayModel* dm, int pageNo, TilePosition tile, Rect tileOnScreen,
                           bool renderMissing, bool* renderOutOfDateCue, bool* renderedReplacement) {
    float zoom = dm->GetZoomReal(pageNo);
    BitmapCacheEntry* entry = Find(dm, pageNo, dm->GetRotation(), zoom, &tile);
    int renderDelay = 0;

    if (!entry) {
        if (!isRemoteSession) {
            if (renderedReplacement) {
                *renderedReplacement = true;
            }
            entry = Find(dm, pageNo, dm->GetRotation(), kInvalidZoom, &tile);
        }
        // Keep a usable tile across intermediate zooms. Newly exposed
        // pages without a cached tile can still start rendering immediately.
        if (!entry || !dm->IsResizePreview()) {
            renderDelay = GetRenderDelay(dm, pageNo, tile);
            if (renderMissing && RENDER_DELAY_UNDEFINED == renderDelay && !IsRenderQueueFull()) {
                RequestRendering(dm, pageNo, tile);
            }
        }
    }
    RenderedBitmap* renderedBmp = entry ? entry->bitmap : nullptr;
    HBITMAP hbmp = renderedBmp ? renderedBmp->GetBitmap() : nullptr;

    if (!hbmp) {
        if (entry && !(renderedBmp && ReduceTileSize())) {
            renderDelay = RENDER_DELAY_FAILED;
        } else if (0 == renderDelay) {
            renderDelay = 1;
        }

        if (entry) {
            ReleaseEntry(entry);
        }
        return renderDelay;
    }

    HDC bmpDC = CreateCompatibleDC(hdc);
    if (bmpDC) {
        Size bmpSize = renderedBmp->GetSize();
        int xSrc = -std::min(tileOnScreen.x, 0);
        int ySrc = -std::min(tileOnScreen.y, 0);
        float factor = std::min(1.0f * bmpSize.dx / tileOnScreen.dx, 1.0f * bmpSize.dy / tileOnScreen.dy);

        HGDIOBJ prevBmp = SelectObject(bmpDC, hbmp);
        int xDst = bounds.x;
        int yDst = bounds.y;
        int dxDst = bounds.dx;
        int dyDst = bounds.dy;
        if (factor != 1.0f) {
            xSrc = (int)(xSrc * factor);
            ySrc = (int)(ySrc * factor);
            int dxSrc = (int)(bounds.dx * factor);
            int dySrc = (int)(bounds.dy * factor);
            int oldMode = dm->IsResizePreview() ? SetStretchBltMode(hdc, COLORONCOLOR) : 0;
            StretchBlt(hdc, xDst, yDst, dxDst, dyDst, bmpDC, xSrc, ySrc, dxSrc, dySrc, SRCCOPY);
            if (oldMode) SetStretchBltMode(hdc, oldMode);
        } else {
            BitBlt(hdc, xDst, yDst, dxDst, dyDst, bmpDC, xSrc, ySrc, SRCCOPY);
        }

        SelectObject(bmpDC, prevBmp);
        DeleteDC(bmpDC);

        if (gShowTileLayout) {
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(0xff, 0xff, 0x00));
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            DrawRect(hdc, bounds);
            DeletePen(SelectObject(hdc, oldPen));
        }
    }

    if (entry->outOfDate) {
        if (renderOutOfDateCue) {
            *renderOutOfDateCue = true;
        }
        ReportIf(renderedReplacement && !*renderedReplacement);
    }

    ReleaseEntry(entry);
    return 0;
}

static int cmpTilePosition(const void* a, const void* b) {
    const TilePosition *ta = (const TilePosition*)a, *tb = (const TilePosition*)b;
    return ta->res != tb->res ? ta->res - tb->res : ta->row != tb->row ? ta->row - tb->row : ta->col - tb->col;
}

int RenderCache::Paint(HDC hdc, Rect bounds, DisplayModel* dm, int pageNo, PageInfo* pageInfo,
                       bool* renderOutOfDateCue) {
    ReportIf(!pageInfo->shown || 0.0 == pageInfo->visibleRatio);

#if 0
    auto timeStart = TimeGet();
    defer {
        auto dur = TimeSinceInMs(timeStart);
        logvf("RenderCache::Paint() pageNo: %d, bounds={%d,%d,%d,%d} in %.2f ms\n", pageNo, bounds.x, bounds.y, bounds.dx,
             bounds.dy, dur);
    };
#endif

    if (!dm->ShouldCacheRendering(pageNo)) {
        int rotation = dm->GetRotation();
        float zoom = dm->GetZoomReal(pageNo);
        bounds = pageInfo->pageOnScreen.Intersect(bounds);

        RectF area = ToRectF(bounds);
        area.Offset(-(float)pageInfo->pageOnScreen.x, -(float)pageInfo->pageOnScreen.y);
        area = dm->GetEngine()->Transform(area, pageNo, zoom, rotation, true);

        RenderPageArgs args(pageNo, zoom, rotation, &area);
        RenderedBitmap* bmp = dm->GetEngine()->RenderPage(args);
        bool success = bmp && bmp->IsValid() && bmp->Blit(hdc, bounds);
        delete bmp;

        return success ? 0 : RENDER_DELAY_FAILED;
    }

    int rotation = dm->GetRotation();
    float zoom = dm->GetZoomReal(pageNo);
    USHORT targetRes = GetTileRes(dm, pageNo);
    USHORT maxRes = GetMaxTileRes(dm, pageNo, rotation);
    if (maxRes < targetRes) {
        maxRes = targetRes;
    }

    Vec<TilePosition> queue;
    queue.Append(TilePosition(0, 0, 0));
    int renderDelayMin = RENDER_DELAY_UNDEFINED;
    bool neededScaling = false;

    while (queue.size() > 0) {
        TilePosition tile = queue.PopAt(0);
        Rect tileOnScreen = GetTileOnScreen(dm->GetEngine(), pageNo, rotation, zoom, tile, pageInfo->pageOnScreen);
        if (tileOnScreen.IsEmpty()) {
            // display an error message when only empty tiles should be drawn (i.e. on page loading errors)
            renderDelayMin = std::min(RENDER_DELAY_FAILED, renderDelayMin);
            continue;
        }
        tileOnScreen = pageInfo->pageOnScreen.Intersect(tileOnScreen);
        Rect isect = bounds.Intersect(tileOnScreen);
        if (isect.IsEmpty()) {
            continue;
        }

        bool isTargetRes = tile.res == targetRes;
        int renderDelay = PaintTile(hdc, isect, dm, pageNo, tile, tileOnScreen, isTargetRes, renderOutOfDateCue,
                                    isTargetRes ? &neededScaling : nullptr);
        if (!(isTargetRes && 0 == renderDelay) && tile.res < maxRes) {
            queue.Append(TilePosition(tile.res + 1, tile.row * 2, tile.col * 2));
            queue.Append(TilePosition(tile.res + 1, tile.row * 2, tile.col * 2 + 1));
            queue.Append(TilePosition(tile.res + 1, tile.row * 2 + 1, tile.col * 2));
            queue.Append(TilePosition(tile.res + 1, tile.row * 2 + 1, tile.col * 2 + 1));
        }
        if (isTargetRes && renderDelay != 0) {
            neededScaling = true;
        }
        if (renderDelay == RENDER_DELAY_FAILED || renderDelayMin == RENDER_DELAY_FAILED) {
            renderDelayMin = RENDER_DELAY_FAILED;
        } else {
            renderDelayMin = std::min(renderDelay, renderDelayMin);
        }
        // paint tiles from left to right from top to bottom
        if (tile.res > 0 && queue.size() > 0 && tile.res < queue.at(0).res) {
            queue.Sort(cmpTilePosition);
        }
    }

    if (gConserveMemory) {
        if (!neededScaling) {
            if (renderOutOfDateCue) {
                *renderOutOfDateCue = false;
            }
            // free tiles with different resolution
            TilePosition tile(targetRes, (USHORT)-1, 0);
            logvf("RenderCache::Paint: calling FreePage() pageNo: %d\n", pageNo);
            FreePage(dm, pageNo, &tile);
        }
        FreeNotVisible();
    }

    return renderDelayMin;
}

void RenderCache::LogCacheSize() {
    ScopedCritSec scope(&cacheAccess);
    logValueSize("bitmapCache", cacheBytes);
}
