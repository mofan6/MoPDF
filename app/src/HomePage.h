/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

/* styling for About/Properties windows */

struct MainWindow;

constexpr const char* kLeftTextFont = "HarmonyOS Sans SC Medium";
constexpr int kLeftTextFontSize = 14;
constexpr const char* kRightTextFont = "HarmonyOS Sans SC Medium";
constexpr int kRightTextFontSize = 14;

void ShowAboutWindow(MainWindow*);

void DrawAboutPage(MainWindow* win, HDC hdc);

TempStr GetStaticLinkAtTemp(Vec<StaticLink*>& linkInfo, int x, int y, StaticLink** info);

constexpr const char* kLinkOpenFile = "<File,Open>";
constexpr const char* kLinkShowList = "<View,ShowList>";
constexpr const char* kLinkHideList = "<View,HideList>";

void SetPromoString(const char*);

void DrawHomePage(MainWindow* win, HDC hdc);
void ShowBookShelf(MainWindow*);
bool BookShelfAction(MainWindow*, const char* target, int x, int y, bool context = false);
void BookShelfDrop(MainWindow*, StrVec&);
bool BookShelfKey(MainWindow*, WPARAM key);
bool BookShelfWheel(MainWindow*, WPARAM, LPARAM);
void AddToBookShelf(MainWindow*, const char* path);
void RefreshBookShelves();
