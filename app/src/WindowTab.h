/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "MoMotion.h"
struct SelectionOnPage;
struct WatchedFile;
struct EditAnnotationsWindow;
struct MainWindow;

/* Data related to a single document loaded into a tab/window */
/* (none of these depend on MainWindow, so that a WindowTab could
   be moved between windows once this is supported) */
struct WindowTab {
    enum class Type {
        None,
        About,
        Shelf,
        Document,
    };
    Type type = Type::None;
    const char* filePath = nullptr;
    MainWindow* win = nullptr;
    DocController* ctrl = nullptr;
    // text of win->hwndFrame when the tab is selected
    const char* frameTitle = nullptr;
    // state of the table of contents
    bool showToc = false;
    bool showTocPresentation = false;
    // an array of ids for ToC items that have been expanded/collapsed by user
    Vec<int> tocState;
    // canvas dimensions when the document was last visible
    Rect canvasRc;
    // whether to auto-reload the document when the tab is selected
    bool reloadOnFocus = false;
    // FileWatcher token for unsubscribing
    WatchedFile* watcher = nullptr;
    // list of rectangles of the last rectangular, text or image selection
    // (split by page, in user coordinates)
    Vec<SelectionOnPage>* selectionOnPage = nullptr;
    // previous View settings, needed when unchecking the Fit Width/Page toolbar buttons
    float prevZoomVirtual{kInvalidZoom};
    DisplayMode prevDisplayMode{DisplayMode::Automatic};
    TocTree* currToc = nullptr; // not owned by us
    EditAnnotationsWindow* editAnnotsWindow = nullptr;
    Rect lastEditAnnotsWindowPos = {};

    // Both the close confirmation and the file picker run nested message loops.
    bool askedToSaveAnnotations = false;
    // Version on disk represented by this controller, including our own saves.
    FILETIME sourceWriteTime{};

    TabState* tabState = nullptr; // when lazy loading

    Annotation* selectedAnnotation = nullptr;
    bool didScrollToSelectedAnnotation = false; // only automatically scroll once

    bool hideAnnotations = false;

    // Active tools are local. Freeze the shared defaults at pointer-down so
    // a settings reload cannot change the ink halfway through a gesture.
    struct PaperTools {
        enum Shape { Arrow, Line, Rectangle, Ellipse, Note };
        Shape shape = Arrow;
        int mode = 0;
        int textMark = 0; // per-document text markup tool, initially Highlight
        struct Brush {
            unsigned rgb;
            int width, opacity;
        } brush{};
        int page = 0;
        bool selecting = false;
        unsigned eraseBatch = 0;
        Point last{};
        Vec<PointF> stroke;
        struct SelectionBar {
            Rect rect{};
            Rect viewport{};
            RECT bounds{}; // bar, entrance travel and shadow, clipped to the page viewport
            bool presented=false, pending=false;
            int hot=-1, pressed=-1;
            Mo::HoverTrack track;
            Mo::Glide width;
            Mo::Spring appear{0,0,0,135};
        } quick;
    } tools;

    WindowTab(MainWindow* win);
    ~WindowTab();

    // Home and Bookshelf share the same non-document canvas.
    bool IsAboutTab() const;

    DisplayModel* AsFixed() const;

    void SetFilePath(const char* path);

    // only if AsFixed()
    EngineBase* GetEngine() const;
    Kind GetEngineType() const;

    ChmModel* AsChm() const;

    const char* GetTabTitle() const;
    bool IsDocLoaded() const;
    void MoveDocBy(int dx, int dy) const;
    void ToggleZoom() const;
};

bool SaveDataToFile(HWND hwndParent, char* fileName, ByteSlice data);
