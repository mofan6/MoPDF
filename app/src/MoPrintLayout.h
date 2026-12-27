/* Copyright 2025 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */
#pragma once

#include <vector>

// One output side, independent of any duplex or copy settings in the driver.
struct PrintLayout {
    int columns = 1, rows = 1;

    int capacity() const { return columns * rows; }
    bool multiple() const { return capacity() > 1; }
    int sides(int pages) const { return pages > 0 ? 1 + (pages - 1) / capacity() : 0; }
    int filled(int pages, int index) const {
        if (index < 0 || index >= sides(pages)) return 0;
        return std::min(capacity(), pages - index * capacity());
    }
    Rect cell(Rect area, int slot, int dpi) const;
};

inline constexpr PrintLayout printLayouts[] = {
    {1, 1}, {1, 2}, {2, 1}, {2, 2}, {2, 3}, {3, 2}, {3, 3}, {4, 4},
};

struct PrintPlan {
    Vec<PRINTPAGERANGE> ranges; // empty when printing a selection
    Vec<SelectionOnPage> sel;   // immutable while preview workers read it
    bool printSelection = false;
    Print_Advanced_Data advData;
    int rotation = 0;
    PrintLayout layout;
};

// The preview and the spooler must agree on the order even for reverse ranges,
// selected fragments and odd/even filtering. Store runs, not a copy of every page.
struct PrintOrder {
    struct Run { int first, step, count; };
    std::vector<Run> runs;
    int count = 0;

    explicit PrintOrder(const PrintPlan& pd) {
        if (pd.printSelection) {
            for (const auto& part : pd.sel) {
                if (part.rect.IsEmpty()) continue;
                int n = part.pageNo;
                if (!runs.empty() && runs.back().first == n) continue;
                runs.push_back({n, 1, 1});
                ++count;
            }
            return;
        }
        for (const auto& r : pd.ranges) {
            int first = r.nFromPage, last = r.nToPage;
            int dir = first <= last ? 1 : -1;
            int length = abs(first - last) + 1;
            if (pd.advData.range != PrintRangeAdv::All) {
                if ((first % 2 == 0) != (pd.advData.range == PrintRangeAdv::Even)) {
                    first += dir;
                    --length;
                }
                length = length / 2 + length % 2;
                dir *= 2;
            }
            if (!length) continue;
            if (length > INT_MAX - count) { runs.clear(); count = 0; return; }
            runs.push_back({first, dir, length});
            count += length;
        }
    }

    int page(int index) const {
        if (runs.size() == (size_t)count && (unsigned)index < (unsigned)count) return runs[index].first;
        for (const auto& run : runs) {
            if (index < run.count) return run.first + index * run.step;
            index -= run.count;
        }
        return 0;
    }
};

struct PrintSheet {
    // Offline preview uses A4 at 254 dpi. A real job always queries the driver.
    Size paper{2100, 2970};
    Rect printable{0, 0, 2100, 2970};
    int dpiX = 254, dpiY = 254;
    bool portrait = true;
    int dpi() const { return std::min(dpiX, dpiY); }

    bool read(HDC dc, const DEVMODEW* mode);
};

// Snapshot just one side before dispatching to a preview worker. Only the
// immutable selection can be shared with the dialog, never its live ranges.
struct PrintedSheet {
    PrintSheet sheet;
    PrintLayout layout;
    Print_Advanced_Data options;
    int rotation;
    const Vec<SelectionOnPage>* selection;
    Vec<int> numbers;
    float percent = 0;

    PrintedSheet(const PrintPlan& plan, const PrintSheet& sheet, const PrintOrder& order, int index);
    bool draw(EngineBase& engine, HDC dc, RenderCancellation* cancel, float previewScale = 0);

  private:
    bool drawPage(EngineBase& engine, HDC dc, RenderCancellation* cancel, float previewScale, int number, Rect area);
};
