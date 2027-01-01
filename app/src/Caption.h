/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// The caption and its buttons occupy a single row above the document.
int MoTitleInset(HWND hwnd);

void CreateCaption(MainWindow* win);
void RegisterCaptionWndClass();
LRESULT CustomCaptionFrameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, bool* callDef, MainWindow* win);
void PaintParentBackground(HWND hwnd, HDC hdc);
void RelayoutCaption(MainWindow* win);
void RefreshCaptionMenus();
void SetCaptionButtonsRtl(CaptionInfo*, bool isRtl);
void CaptionUpdateUI(MainWindow*, CaptionInfo*);
void DeleteCaption(CaptionInfo*);
void OpenSystemMenu(MainWindow* win);
