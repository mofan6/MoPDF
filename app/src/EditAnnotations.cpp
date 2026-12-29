/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

extern "C" {
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
}

#include "utils/BaseUtil.h"
#include "MoSurface.h"
#include "MoAnnotations.h"
#include <map>
#include <string>
#include "utils/BitManip.h"
#include "utils/FileUtil.h"
#include "utils/ScopedWin.h"
#include "utils/WinUtil.h"
#include "utils/Dpi.h"

#include "wingui/UIModels.h"
#include "wingui/Layout.h"
#include "wingui/WinGui.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "Annotation.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "EngineMupdf.h"
#include "Translations.h"
#include "MoPDFConfig.h"
#include "GlobalPrefs.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "ProgressUpdateUI.h"
#include "Notifications.h"
#include "MainWindow.h"
#include "Toolbar.h"
#include "WindowTab.h"
#include "EditAnnotations.h"
#include "MoPDF.h"
#include "MoPDFDialogs.h"
#include "Canvas.h"
#include "Commands.h"
#include "DarkModeSubclass.h"

#include "utils/Log.h"

#include "theme.h"

constexpr int borderWidthMin = 0;
constexpr int borderWidthMax = 12;
constexpr int inkWidthMax = 20;

// clang-format off
static const char *gFileAttachmentUcons = "Graph\0Paperclip\0PushPin\0Tag\0";
static const char *gSoundIcons = "Speaker\0Mic\0";
static const char *gStampIcons = "Approved\0AsIs\0Confidential\0Departmental\0Draft\0Experimental\0Expired\0Final\0ForComment\0ForPublicRelease\0NotApproved\0NotForPublicRelease\0Sold\0TopSecret\0";
// those are in order of pdf_line_ending enum in annot.h
static const char *gLineEndingStyles = "None\0Square\0Circle\0Diamond\0OpenArrow\0ClosedArrow\0Butt\0ROpenArrow\0RClosedArrow\0Slash\0";
static const char* gColors = "Transparent\0Aqua\0Black\0Blue\0Fuchsia\0Gray\0Green\0Lime\0Maroon\0Navy\0Olive\0Orange\0Purple\0Red\0Silver\0Teal\0White\0Yellow\0";
static const char *gFontNames = "Cour\0Helv\0TiRo\0";
static const char *gFontReadableNames = "Courier\0Helvetica\0TimesRoman\0";
static const char* gQuaddingNames = "Left\0Center\0Right\0";

static PdfColor gColorsValues[] = {
	0x00000000, /* transparent */
	0xff00ffff, /* aqua */
	0xff000000, /* black */
	0xff0000ff, /* blue */
	0xffff00ff, /* fuchsia */
	0xff808080, /* gray */
	0xff008000, /* green */
	0xff00ff00, /* lime */
	0xff800000, /* maroon */
	0xff000080, /* navy */
	0xff808000, /* olive */
	0xffffa500, /* orange */
	0xff800080, /* purple */
	0xffff0000, /* red */
	0xffc0c0c0, /* silver */
	0xff008080, /* teal */
	0xffffffff, /* white */
	0xffffff00, /* yellow */
};

// list of annotations where GetColor() returns background color
// TODO: probably incomplete;
static AnnotationType gAnnotsIsColorBackground[] = {
    AnnotationType::FreeText,
};
// clang-format on

const char* GetKnownColorName(PdfColor c) {
    int n = (int)dimof(gColorsValues);
    for (int i = 0; i < n; i++) {
        if (c == gColorsValues[i]) {
            const char* s = seqstrings::IdxToStr(gColors, i);
            return s;
        }
    }
    return nullptr;
}

struct EditAnnotationsWindow : Wnd {
    WindowTab* tab = nullptr;
    Vec<Wnd*> controls;
    bool initializing = true;
    bool loadingNote = false;

    ListBox* listBox = nullptr;
    Static* staticRect = nullptr;
    Static* staticAuthor = nullptr;
    Static* staticModificationDate = nullptr;
    Static* staticPopup = nullptr;
    Static* staticContents = nullptr;
    Edit* editContents = nullptr;
    Static* staticTextAlignment = nullptr;
    DropDown* dropDownTextAlignment = nullptr;
    Static* staticTextFont = nullptr;
    DropDown* dropDownTextFont = nullptr;
    Static* staticTextSize = nullptr;
    Trackbar* trackbarTextSize = nullptr;
    Static* staticTextColor = nullptr;
    DropDown* dropDownTextColor = nullptr;

    Static* staticLineStart = nullptr;
    DropDown* dropDownLineStart = nullptr;
    Static* staticLineEnd = nullptr;
    DropDown* dropDownLineEnd = nullptr;

    Static* staticIcon = nullptr;
    DropDown* dropDownIcon = nullptr;

    Static* staticBorder = nullptr;
    Trackbar* trackbarBorder = nullptr;

    Static* staticColor = nullptr;
    DropDown* dropDownColor = nullptr;
    Static* staticInteriorColor = nullptr;
    DropDown* dropDownInteriorColor = nullptr;

    Static* staticOpacity = nullptr;
    Trackbar* trackbarOpacity = nullptr;

    Button* buttonSaveAttachment = nullptr;
    Button* buttonEmbedAttachment = nullptr;

    Button* buttonDelete = nullptr;

    Button* buttonSaveToCurrentFile = nullptr;
    Button* buttonSaveToNewFile = nullptr;
    Button* buttonDone = nullptr;

    // Stable engine references and a filtered view. List indices always refer to the latter.
    Vec<Annotation*> all;
    Vec<Annotation*> annotations;
    std::map<Annotation*, std::wstring> index;
    Edit* search = nullptr;
    DropDown* filter = nullptr;
    Button* undo = nullptr;
    Button* redo = nullptr;
    bool filtering = false;
    int selectedObject = 0;
    int selectedPage = 0;
    bool show[Mo::annDelete-Mo::annRect+1]{};
    void expose(Wnd* control) { show[GetDlgCtrlID(control->hwnd)-Mo::annRect] = true; }
    bool applyFields(bool editable) {
        bool changed = false;
        for (auto control : controls) {
            int id = GetDlgCtrlID(control->hwnd);
            if (id < Mo::annRect || id > Mo::annDelete) continue;
            bool on = show[id-Mo::annRect];
            if (on && id >= Mo::annContents && id != Mo::annSaveFile && control->IsEnabled() != editable)
                control->SetIsEnabled(editable);
            if (control->IsVisible() != on) {
                control->SetIsVisible(on);
                changed = true;
            }
        }
        return changed;
    }

    bool skipGoToPage = false;

    void OnFocus() override;
    bool PreTranslateMessage(MSG&) override;

    void ListBoxSelectionChanged();

    ~EditAnnotationsWindow() override;
};

// Keep the previous frame on screen while the cache updates just the affected pages.
void RefreshAnnotationPages(WindowTab* tab) {
    auto dm = tab ? tab->AsFixed() : nullptr;
    if (!dm || !EngineSupportsAnnotations(dm->GetEngine())) return;
    auto engine = AsEngineMupdf(dm->GetEngine());
    auto win = tab->win;
    for (int page : engine->changedMarkPages) {
        gRenderCache->Invalidate(dm, page, engine->PageMediabox(page));
    }
    engine->changedMarkPages.Clear();
    if (tab != win->CurrentTab()) return;
    InvalidateRect(win->hwndCanvas, nullptr, FALSE);
    bool wasDirty = GetWindowTextLengthW(win->hwndTbWarningMsg) > 0;
    if (wasDirty != engine->modifiedAnnotations) ToolbarUpdateStateForWindow(win, false);
    else if (win->hwndToolbar) InvalidateRect(win->hwndToolbar, nullptr, FALSE);
}

void DeleteAnnotationAndUpdateUI(WindowTab* tab, Annotation* annot) {
    auto win = tab->win;
    if (annot && win->annotationBeingDragged == annot) CancelDrag(win);
    if (!annot || !DeleteAnnotation(annot)) return;
    if (win->annotationUnderCursor == annot) win->annotationUnderCursor = nullptr;
    auto next = tab->selectedAnnotation == annot ? nullptr : tab->selectedAnnotation;
    auto ew = tab->editAnnotsWindow;
    int row = ew ? ew->annotations.Find(annot) : -1;
    UpdateAnnotationsList(ew);
    if (!next && ew && row >= 0 && !ew->annotations.empty()) {
        next = ew->annotations[std::min(row, ew->annotations.Size()-1)];
    }
    SetSelectedAnnotation(tab, next, false, EditAnnotFocus::List);
    RefreshAnnotationPages(tab);
}

static void DeleteSelectedAnnotation(EditAnnotationsWindow* ew) {
    int i = ew->listBox->GetCurrentSelection();
    if (ew->annotations.isValidIndex(i)) DeleteAnnotationAndUpdateUI(ew->tab, ew->annotations[i]);
}

static EngineMupdf* GetEngineMupdf(EditAnnotationsWindow* ew) {
    return AsEngineMupdf(ew->tab->GetEngine());
}

static int FindStringInArray(const char* items, const char* toFind, int valIfNotFound = -1) {
    int idx = seqstrings::StrToIdx(items, toFind);
    if (idx < 0) {
        idx = valIfNotFound;
    }
    return idx;
}

static bool IsAnnotationTypeInArray(AnnotationType* arr, size_t arrSize, AnnotationType toFind) {
    for (size_t i = 0; i < arrSize; i++) {
        if (toFind == arr[i]) {
            return true;
        }
    }
    return false;
}

// return true if closed the window, false if there was no window to close
bool CloseAndDeleteEditAnnotationsWindow(WindowTab* tab) {
    if (!tab->editAnnotsWindow) {
        return false;
    }
    auto ew = tab->editAnnotsWindow;
    tab->editAnnotsWindow = nullptr;
    // this will trigger closing the window
    delete ew;
    return true;
}

EditAnnotationsWindow::~EditAnnotationsWindow() {
    if (!IsIconic(hwnd) && !IsZoomed(hwnd)) tab->lastEditAnnotsWindowPos = WindowRect(hwnd);

    if (tab->selectedAnnotation != nullptr) {
        tab->selectedAnnotation = nullptr;
        InvalidateRect(tab->win->hwndCanvas, nullptr, FALSE);
        ToolbarUpdateStateForWindow(tab->win, false);
    }
    if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
    DeleteVecMembers(controls);
}

static bool DidAnnotationsChange(EditAnnotationsWindow* ew) {
    EngineMupdf* engine = GetEngineMupdf(ew);
    if (!engine) { // maybe seen in crash report
        ReportIf(true);
        return false;
    }
    return EngineMupdfHasUnsavedAnnotations(engine);
}

static void EnableSaveIfAnnotationsChanged(EditAnnotationsWindow* ew) {
    bool didChange = DidAnnotationsChange(ew);
    auto engine = ew->tab->GetEngine();
    ew->undo->SetIsEnabled(CanUndoAnnotation(engine));
    ew->redo->SetIsEnabled(CanRedoAnnotation(engine));
    bool changed = !!IsWindowEnabled(ew->buttonSaveToCurrentFile->hwnd) != didChange;
    ew->buttonSaveToCurrentFile->SetIsEnabled(didChange);
    ew->buttonSaveToNewFile->SetIsEnabled(didChange);
    if (changed && !ew->initializing) SendMessageW(ew->hwnd, Mo::layoutAnnotations, 0, 0);
}

void NotifyAnnotationsChanged(EditAnnotationsWindow* ew) {
    if (!ew) {
        return;
    }
    EnableSaveIfAnnotationsChanged(ew);
    RefreshAnnotationPages(ew->tab);
}

const char* AnnotationLabel(Annotation* annot) {
    // Use the same captions as the creation menu in the user's language.
    switch (annot->type) {
        case AnnotationType::Text: return Mo::local("&Text", "便笺", "Note");
        case AnnotationType::FreeText: return Mo::local("&Free Text", "自由文本", "Free text");
        case AnnotationType::Highlight: return Mo::local("&Highlight", "高亮", "Highlight");
        case AnnotationType::Underline: return Mo::local("&Underline", "下划线", "Underline");
        case AnnotationType::StrikeOut: return Mo::local("&Strike Out", "删除线", "Strikeout");
        case AnnotationType::Squiggly: return Mo::local("S&quiggly", "波浪线", "Squiggly");
        case AnnotationType::Stamp: return Mo::local("&Stamp", "图章", "Stamp");
        case AnnotationType::Caret: return Mo::local("&Caret", "插入符", "Caret");
        case AnnotationType::Line: {
            int start = 0, end = 0;
            GetLineEndingStyles(annot, &start, &end);
            if (start == PDF_ANNOT_LE_OPEN_ARROW || end == PDF_ANNOT_LE_OPEN_ARROW ||
                start == PDF_ANNOT_LE_CLOSED_ARROW || end == PDF_ANNOT_LE_CLOSED_ARROW)
                return Mo::local("Arrow", "箭头", "Arrow");
            return Mo::local("Line", "直线");
        }
        case AnnotationType::Square: return Mo::local("Square", "矩形", "Rectangle");
        case AnnotationType::Circle: return Mo::local("Circle", "椭圆", "Ellipse");
        case AnnotationType::Link: return Mo::local("Link", "链接");
        case AnnotationType::Ink: return Mo::local("Ink", "手写");
        case AnnotationType::FileAttachment: return Mo::local("File Attachment", "附件");
        case AnnotationType::Polygon: return Mo::local("Polygon", "多边形");
        case AnnotationType::PolyLine: return Mo::local("Poly Line", "折线");
        case AnnotationType::Redact: return Mo::local("Redact", "密文");
        case AnnotationType::Popup: return Mo::local("Popup", "弹出注释");
        case AnnotationType::Sound: return Mo::local("Sound", "声音");
        default: return AnnotationReadableNameTemp(annot->type);
    }
}

static EditAnnotationsWindow* AnnotationEditor(HWND h) {
    return static_cast<EditAnnotationsWindow*>(WndListFindByHwnd(h));
}
static Annotation* VisibleMark(HWND h, int index) {
    auto ew = AnnotationEditor(h);
    if (!ew || !ew->annotations.isValidIndex(index)) return nullptr;
    auto mark = ew->annotations[index];
    return mark && mark->pdfannot ? mark : nullptr;
}
int Mo::annotationTotal(HWND h) {
    auto ew = AnnotationEditor(h);
    return ew ? ew->all.Size() : 0;
}
unsigned Mo::annotationInk(HWND h, int index) {
    auto a = VisibleMark(h, index);
    if (!a) return 0;
    if (a->type == AnnotationType::FreeText) return DefaultAppearanceTextColor(a);
    return AnnotationSupportsColor(a->type) ? GetColor(a) : 0;
}
const wchar_t* Mo::annotationPreview(HWND h, int index) {
    auto a = VisibleMark(h, index);
    if (!a) return L"";
    auto note = Contents(a);
    if (!str::IsEmptyOrWhiteSpace(note)) return ToWStrTemp(note);
    auto ew = AnnotationEditor(h);
    if (a->type >= AnnotationType::Highlight && a->type <= AnnotationType::StrikeOut &&
        ew && HasPermission(Perm::CopySelection) && a->engine->AllowsCopyingText()) {
        AutoFreeStr excerpt(ew->tab->AsFixed()->GetTextInRegion(a->pageNo, a->bounds));
        if (!str::IsEmptyOrWhiteSpace(excerpt.Get())) return ToWStrTemp(excerpt.Get());
    }
    if (AnnotationSupportsBorder(a->type)) {
        auto label = str::FormatTemp("%d pt   ·   %d%%", BorderWidth(a), (Opacity(a)*100+127)/255);
        return ToWStrTemp(label);
    }
    auto author = Author(a);
    if (!str::IsEmptyOrWhiteSpace(author)) return ToWStrTemp(author);
    return L"";
}

static int MarkCategory(AnnotationType type) {
    switch (type) {
        case AnnotationType::Highlight: case AnnotationType::Underline:
        case AnnotationType::StrikeOut: case AnnotationType::Squiggly: return 1;
        case AnnotationType::Ink: return 2;
        case AnnotationType::Text: case AnnotationType::FreeText: return 3;
        case AnnotationType::Square: case AnnotationType::Circle:
        case AnnotationType::Line: case AnnotationType::PolyLine: case AnnotationType::Polygon: return 4;
        default: return 5;
    }
}

static void RebuildAnnotationsListBox(EditAnnotationsWindow* ew) {
    int category = ew->filter ? ew->filter->GetCurrentSelection() : 0;
    std::wstring query;
    if (ew->search) query = ToWStrTemp(ew->search->GetTextTemp());
    auto model = new ListBoxModelStrings();
    ew->annotations.Clear();
    for (auto a : ew->all) {
        if (!a->pdfannot || (category > 0 && MarkCategory(a->type) != category)) continue;
        auto name = AnnotationLabel(a);
        if (!query.empty()) {
            // Only create the search index when the user actually starts searching.
            auto [it, inserted] = ew->index.try_emplace(a);
            if (inserted) {
                auto& doc = it->second;
                doc = ToWStrTemp(name);
                doc += L" " + std::to_wstring(a->pageNo) + L" ";
                if (auto author = Author(a)) doc += ToWStrTemp(author);
                doc += L" ";
                if (auto note = Contents(a)) doc += ToWStrTemp(note);
            }
            if (FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
                                it->second.c_str(), -1, query.c_str(), -1, nullptr, nullptr, nullptr, 0) < 0) continue;
        }
        ew->annotations.Append(a);
        model->strings.Append(str::FormatTemp("%s\t%d", name, a->pageNo));
    }
    auto list = ew->listBox->hwnd;
    auto top = ListBoxGetTopIndex(list);
    bool visible = IsWindowVisible(list) != FALSE;
    if (visible) SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ew->listBox->SetModel(model);
    for (int i = 0; i < ew->annotations.Size(); ++i)
        SendMessageW(list, LB_SETITEMDATA, i, (LPARAM)ew->annotations[i]->type);
    int selected = ew->annotations.Find(ew->tab->selectedAnnotation);
    if (selected >= 0) ew->listBox->SetCurrentSelection(selected);
    if (top > 0 && ew->annotations.Size()) ListBoxSetTopIndex(list, std::min(top, ew->annotations.Size()-1));
    if (visible) SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    EnableSaveIfAnnotationsChanged(ew);
    if (!ew->initializing) SendMessageW(ew->hwnd, Mo::layoutAnnotations, 0, 0);
}

static void FilterAnnotations(EditAnnotationsWindow* ew) {
    if (ew->initializing || ew->filtering) return;
    RebuildAnnotationsListBox(ew);
    auto current = ew->tab->selectedAnnotation;
    if (current && ew->annotations.Find(current) < 0) {
        SetSelectedAnnotation(ew->tab, nullptr, false, EditAnnotFocus::Preserve);
    }
    if (ew->annotations.Size()) ListBoxSetTopIndex(ew->listBox->hwnd, 0);
}
static void ClearAnnotationFilter(EditAnnotationsWindow* ew) {
    ew->filtering = true;
    ew->search->SetText("");
    ew->filter->SetCurrentSelection(0);
    ew->filtering = false;
    FilterAnnotations(ew);
}
static void UndoEdit(EditAnnotationsWindow* ew) { Mo::replayMark(ew->tab->win, false); }
static void RedoEdit(EditAnnotationsWindow* ew) { Mo::replayMark(ew->tab->win, true); }

// TODO: this should be OnDestroy()
static void OnClose(Wnd::CloseEvent* ev) {
    auto w = (EditAnnotationsWindow*)ev->e->self;
    HWND toActivate = w->tab->win->hwndFrame;
    ev->e->didHandle = true;
    CloseAndDeleteEditAnnotationsWindow(w->tab);
    SetActiveWindow(toActivate);
}

void EditAnnotationsWindow::OnFocus() {
    SelectTabInWindow(tab);
}

extern bool SaveAnnotationsToMaybeNewPdfFile(WindowTab*);

static void ButtonSaveToNewFileHandler(EditAnnotationsWindow* ew) {
    WindowTab* tab = ew->tab;
    bool ok = SaveAnnotationsToMaybeNewPdfFile(tab);
    if (!ok) {
        return;
    }
}

extern bool SaveAnnotationsToExistingFile(WindowTab* tab);

static void ButtonSaveToCurrentPDFHandler(EditAnnotationsWindow* ew) {
    SaveAnnotationsToExistingFile(ew->tab);
}

static void AdvanceFocus(EditAnnotationsWindow* ew, bool forward) {
    Vec<HWND> controls;
    for (auto c : ew->controls) {
        if (IsWindowVisible(c->hwnd) && IsWindowEnabled(c->hwnd) && (GetWindowLongW(c->hwnd, GWL_STYLE) & WS_TABSTOP)) {
            controls.Append(c->hwnd);
        }
    }
    int n = controls.Size();

    if (n == 0) {
        return;
    }

    HWND focused = ::GetFocus();
    int idx = -1;
    for (int i = 0; i < n; i++) {
        if (controls[i] == focused || ::IsChild(controls[i], focused)) {
            idx = i;
            break;
        }
    }

    int next;
    if (forward) {
        next = (idx + 1) % n;
    } else {
        next = (idx <= 0) ? n - 1 : idx - 1;
    }
    HwndSetFocus(controls[next]);
}

bool EditAnnotationsWindow::PreTranslateMessage(MSG& msg) {
    if (msg.message == WM_KEYDOWN) {
        int key = (int)msg.wParam;
        auto target = ::GetFocus();
        HWND searchBox = search ? search->hwnd : nullptr;
        if (key == 'F' && IsCtrlPressed() && searchBox && !all.empty()) {
            HwndSetFocus(search->hwnd);
            search->SelectAll();
            return true;
        }
        if (key == VK_RETURN && target == searchBox && !annotations.empty()) {
            SetSelectedAnnotation(tab, annotations[0], false, EditAnnotFocus::List);
            return true;
        }
        if (target != searchBox && key == 'Z' && IsCtrlPressed()) {
            return Mo::replayMark(tab->win, IsShiftPressed());
        }
        if (key == VK_ESCAPE && searchBox && (GetWindowTextLengthW(searchBox) || filter->GetCurrentSelection() > 0)) {
            ClearAnnotationFilter(this);
            return true;
        }
        if (key == VK_ESCAPE) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return true;
        }
        if (key == VK_TAB) {
            bool forward = !IsShiftPressed();
            AdvanceFocus(this, forward);
            return true;
        }
        if (key == VK_DELETE) {
            if (IsCtrlPressed()) {
                DeleteSelectedAnnotation(this);
                return true;
            }
            // we don't want this to trigger in edit control
            HWND focused = ::GetFocus();
            TempStr cls = HwndGetClassName(focused);
            if (str::EqI(cls, "Edit")) {
                return false;
            }
            DeleteSelectedAnnotation(this);
            return true;
        }
        if (key == 'S' && IsShiftPressed() && IsCtrlPressed()) {
            // TODO: delay by posting a message?
            // TODO: the keybinding could be changed so this should
            // be more sophisticated and match the shortcut
            ButtonSaveToCurrentPDFHandler(this);
            return true;
        }
    }
    return false;
}

// Native controls can paint into their DC during WM_SETTEXT or CB_RESETCONTENT.
// Silence only the control being changed. WM_SETREDRAW on the layered popup
// itself temporarily clears WS_VISIBLE and exposes the page underneath.
struct AnnotationFieldUpdate {
    Wnd* field;
    explicit AnnotationFieldUpdate(Wnd* w) : field(IsWindowVisible(w->hwnd) ? w : nullptr) {
        if (field) field->SuspendRedraw();
    }
    ~AnnotationFieldUpdate() {
        if (!field) return;
        field->ResumeRedraw();
        InvalidateRect(field->hwnd, nullptr, FALSE);
    }
};

static void SetAnnotationLabel(Static* field, const char* label) {
    if (str::Eq(field->GetTextTemp(), label)) return;
    AnnotationFieldUpdate update(field);
    // Wnd::SetText calls UpdateWindow immediately, before layout has settled.
    HwndSetText(field->hwnd, label);
}

static void SetAnnotationChoice(DropDown* w, const char* names, int idx, PdfColor color = 0) {
    StrVec items;
    for (auto name = names; name; seqstrings::Next(name)) items.Append(name);
    bool colors = Mo::annotationColor(GetDlgCtrlID(w->hwnd));
    if (colors && idx < 0) {
        str::Str customColor;
        SerializePdfColor(color, customColor);
        items.Append(customColor.LendData());
        idx = items.Size() - 1;
    }
    bool changed = w->items.Size() != items.Size();
    for (int i = 0; !changed && i < items.Size(); ++i) changed = !str::Eq(w->items.At(i), items.At(i));
    if (!changed && w->GetCurrentSelection() == idx) return;

    AnnotationFieldUpdate update(w);
    if (changed) {
        w->SetItems(items);
        if (colors) {
            for (int i = 0; i < items.Size(); ++i) {
                PdfColor value = i < (int)dimof(gColorsValues) ? gColorsValues[i] : color;
                SendMessageW(w->hwnd, CB_SETITEMDATA, i, (LPARAM)value);
            }
        }
    }
    w->SetCurrentSelection(idx);
}

static void DropDownFillColors(DropDown* w, PdfColor col) {
    SetAnnotationChoice(w, gColors, seqstrings::StrToIdx(gColors, GetKnownColorName(col)), col);
}

static PdfColor GetDropDownColor(const char* sv) {
    int idx = seqstrings::StrToIdx(gColors, sv);
    if (idx >= 0) {
        int nMaxColors = (int)dimof(gColorsValues);
        ReportIf(idx >= nMaxColors);
        if (idx < nMaxColors) {
            return gColorsValues[idx];
        }
        return 0;
    }
    ParsedColor col;
    ParseColor(col, sv);
    return col.pdfCol;
}

// TODO: mupdf shows it in 1.6 but not 1.7. Why?
bool gShowRect = true;

// TODO: only limit to widgets that have rect?
static void DoRect(EditAnnotationsWindow* ew, Annotation* annot) {
    if (!gShowRect) {
        return;
    }
    str::Str s;
    RectF rect = GetBounds(annot);
    int x = (int)rect.x;
    int y = (int)rect.y;
    int dx = (int)rect.dx;
    int dy = (int)rect.dy;
    s.AppendFmt(Mo::local("Rect: x=%d y=%d dx=%d dy=%d", "位置  %d, %d      尺寸  %d × %d",
                          "Position  %d, %d     Size  %d × %d"), x, y, dx, dy);
    SetAnnotationLabel(ew->staticRect, s.Get());
    ew->expose(ew->staticRect);
}

static void DoAuthor(EditAnnotationsWindow* ew, Annotation* annot) {
    const char* author = Author(annot);
    bool isVisible = !str::IsEmpty(author);
    if (!isVisible) {
        return;
    }
    str::Str s;
    s.AppendFmt(_TRA("Author: %s"), author);
    SetAnnotationLabel(ew->staticAuthor, s.Get());
    ew->expose(ew->staticAuthor);
}

static void AppendPdfDate(str::Str& s, time_t secs) {
    struct tm tm;
    if (localtime_s(&tm, &secs) != 0) return;
    char buf[100];
    strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    s.Append(buf);
}

static void DoModificationDate(EditAnnotationsWindow* ew, Annotation* annot) {
    bool isVisible = (ModificationDate(annot) != 0);
    if (!isVisible) {
        return;
    }
    str::Str s;
    s.Append(_TRA("Date:"));
    s.Append(" "); // apptranslator doesn't handle spaces at the end of translated string
    AppendPdfDate(s, ModificationDate(annot));
    SetAnnotationLabel(ew->staticModificationDate, s.Get());
    ew->expose(ew->staticModificationDate);
}

static void DoPopup(EditAnnotationsWindow* ew, Annotation* annot) {
    int popupId = PopupId(annot);
    if (popupId < 0) {
        return;
    }
    str::Str s;
    s.AppendFmt(_TRA("Popup: %d 0 R"), popupId);
    SetAnnotationLabel(ew->staticPopup, s.Get());
    ew->expose(ew->staticPopup);
}

static void DoContents(EditAnnotationsWindow* ew, Annotation* annot) {
    auto heading = str::FormatTemp(Mo::local("Page %d", "第 %d 页", "Page %d"), annot->pageNo);
    SetAnnotationLabel(ew->staticContents, str::JoinTemp(AnnotationLabel(annot), "   ·   ", heading));
    TempStr s = Contents(annot);
    // don't replace if already is "\r\n"
    s = str::ReplaceTemp(s, "\r\n", "\n");
    s = str::ReplaceTemp(s, "\n", "\r\n");
    auto note = ew->editContents->hwnd;
    if (!str::IsEmpty(s) || GetWindowTextLengthW(note)) {
        AnnotationFieldUpdate update(ew->editContents);
        ew->loadingNote = true;
        HwndSetText(note, s);
        ew->loadingNote = false;
    } else {
        // Never carry an undo entry from one empty note into another.
        SendMessageW(note, EM_EMPTYUNDOBUFFER, 0, 0);
    }
    ew->expose(ew->staticContents);
    ew->expose(ew->editContents);
}

static void DoTextAlignment(EditAnnotationsWindow* ew, Annotation* annot) {
    if (Type(annot) != AnnotationType::FreeText) {
        return;
    }
    int itemNo = Quadding(annot);
    SetAnnotationChoice(ew->dropDownTextAlignment, gQuaddingNames, itemNo);
    ew->expose(ew->staticTextAlignment);
    ew->expose(ew->dropDownTextAlignment);
}

static void TextAlignmentSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto idx = ew->dropDownTextAlignment->GetCurrentSelection();
    int newQuadding = idx;
    SetQuadding(annot, newQuadding);
    NotifyAnnotationsChanged(ew);
}

static void DoTextFont(EditAnnotationsWindow* ew, Annotation* annot) {
    if (Type(annot) != AnnotationType::FreeText) {
        return;
    }
    const char* fontName = DefaultAppearanceTextFont(annot);
    // TODO: might have other fonts, like "Symb" and "ZaDb"
    auto itemNo = seqstrings::StrToIdx(gFontNames, fontName);
    if (itemNo < 0) {
        return;
    }
    SetAnnotationChoice(ew->dropDownTextFont, gFontReadableNames, itemNo);
    ew->expose(ew->staticTextFont);
    ew->expose(ew->dropDownTextFont);
}

static void TextFontSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto idx = ew->dropDownTextFont->GetCurrentSelection();
    const char* font = seqstrings::IdxToStr(gFontNames, idx);
    SetDefaultAppearanceTextFont(annot, font);
    NotifyAnnotationsChanged(ew);
}

static void DoTextSize(EditAnnotationsWindow* ew, Annotation* annot) {
    if (Type(annot) != AnnotationType::FreeText) {
        return;
    }
    int fontSize = DefaultAppearanceTextSize(annot);
    TempStr s = str::FormatTemp(_TRA("Text Size: %d"), fontSize);
    SetAnnotationLabel(ew->staticTextSize, s);
    // TODO: DoTextSize() shouldn't modify the annotation but I'm not sure
    // if it's not needed to be called for free text annotations
    // at some point (i.e. when creating)
    // SetDefaultAppearanceTextSize(ew->tab->selectedAnnotation, fontSize);
    ew->trackbarTextSize->SetValue(fontSize);
    ew->expose(ew->staticTextSize);
    ew->expose(ew->trackbarTextSize);
}

static void TextFontSizeChanging(EditAnnotationsWindow* ew, Trackbar::PositionChangingEvent* ev) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    int fontSize = ev->pos;
    SetDefaultAppearanceTextSize(annot, fontSize);
    TempStr s = str::FormatTemp(_TRA("Text Size: %d"), fontSize);
    SetAnnotationLabel(ew->staticTextSize, s);
    NotifyAnnotationsChanged(ew);
}

static void DoTextColor(EditAnnotationsWindow* ew, Annotation* annot) {
    if (Type(annot) != AnnotationType::FreeText) {
        return;
    }
    PdfColor col = DefaultAppearanceTextColor(annot);
    DropDownFillColors(ew->dropDownTextColor, col);
    ew->expose(ew->staticTextColor);
    ew->expose(ew->dropDownTextColor);
}

static void TextColorSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto idx = ew->dropDownTextColor->GetCurrentSelection();
    char* item = ew->dropDownTextColor->items.At(idx);
    auto col = GetDropDownColor(item);
    SetDefaultAppearanceTextColor(annot, col);
    NotifyAnnotationsChanged(ew);
}

static void DoBorder(EditAnnotationsWindow* ew, Annotation* annot) {
    if (!AnnotationSupportsBorder(annot->type)) {
        return;
    }
    int borderWidth = BorderWidth(annot);
    bool pen = annot->type == AnnotationType::Ink;
    int limit = pen ? inkWidthMax : borderWidthMax;
    ew->trackbarBorder->SetRange(borderWidthMin, limit);
    borderWidth = std::clamp(borderWidth, borderWidthMin, limit);
    TempStr s = str::FormatTemp(pen ? Mo::local("Border: %d", "笔迹粗细  %d pt", "Width  %d pt") : _TRA("Border: %d"), borderWidth);
    SetAnnotationLabel(ew->staticBorder, s);
    ew->trackbarBorder->SetValue(borderWidth);
    ew->expose(ew->staticBorder);
    ew->expose(ew->trackbarBorder);
}

static void BorderWidthChanging(EditAnnotationsWindow* ew, Trackbar::PositionChangingEvent* ev) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    int borderWidth = ev->pos;
    SetBorderWidth(annot, borderWidth);
    bool pen = annot->type == AnnotationType::Ink;
    TempStr s = str::FormatTemp(pen ? Mo::local("Border: %d", "笔迹粗细  %d pt", "Width  %d pt") : _TRA("Border: %d"), borderWidth);
    SetAnnotationLabel(ew->staticBorder, s);
    NotifyAnnotationsChanged(ew);
}

static void DoLineStartEnd(EditAnnotationsWindow* ew, Annotation* annot) {
    if (Type(annot) != AnnotationType::Line) {
        return;
    }
    int start = 0;
    int end = 0;
    GetLineEndingStyles(annot, &start, &end);
    SetAnnotationChoice(ew->dropDownLineStart, gLineEndingStyles, start);
    SetAnnotationChoice(ew->dropDownLineEnd, gLineEndingStyles, end);
    ew->expose(ew->staticLineStart);
    ew->expose(ew->dropDownLineStart);
    ew->expose(ew->staticLineEnd);
    ew->expose(ew->dropDownLineEnd);
}

static void LineStartSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto start = ew->dropDownLineStart->GetCurrentSelection();
    if (start < 0) {
        return;
    }
    SetLineStartStyles(annot, start);
    NotifyAnnotationsChanged(ew);
}

static void LineEndSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto end = ew->dropDownLineEnd->GetCurrentSelection();
    if (end < 0) {
        return;
    }
    SetLineEndStyles(annot, end);
    NotifyAnnotationsChanged(ew);
}

static void DoIcon(EditAnnotationsWindow* ew, Annotation* annot) {
    const char* itemName = IconName(annot);
    const char* items = nullptr;
    switch (Type(annot)) {
        case AnnotationType::Text:
            items = gAnnotationTextIcons;
            break;
        case AnnotationType::FileAttachment:
            items = gFileAttachmentUcons;
            break;
        case AnnotationType::Sound:
            items = gSoundIcons;
            break;
        case AnnotationType::Stamp:
            items = gStampIcons;
            break;
        default:
            // no-op
            break;
    }
    if (!items || str::IsEmpty(itemName)) {
        return;
    }
    int idx = FindStringInArray(items, itemName, 0);
    SetAnnotationChoice(ew->dropDownIcon, items, idx);
    ew->expose(ew->staticIcon);
    ew->expose(ew->dropDownIcon);
}

static void IconSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto idx = ew->dropDownIcon->GetCurrentSelection();
    auto item = ew->dropDownIcon->items.At(idx);
    SetIconName(annot, item);
    NotifyAnnotationsChanged(ew);
}

static void DoColor(EditAnnotationsWindow* ew, Annotation* annot) {
    if (!AnnotationSupportsColor(annot->type)) {
        return;
    }
    PdfColor col = GetColor(annot);
    DropDownFillColors(ew->dropDownColor, col);
    int n = dimof(gAnnotsIsColorBackground);
    bool isBgCol = IsAnnotationTypeInArray(gAnnotsIsColorBackground, n, Type(annot));
    if (isBgCol) {
        SetAnnotationLabel(ew->staticColor, _TRA("Background Color:"));
    } else {
        SetAnnotationLabel(ew->staticColor, _TRA("Color:"));
    }
    ew->expose(ew->staticColor);
    ew->expose(ew->dropDownColor);
}

static void ColorSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto idx = ew->dropDownColor->GetCurrentSelection();
    auto item = ew->dropDownColor->items.At(idx);
    auto col = GetDropDownColor(item);
    if (col && (annot->type == AnnotationType::Highlight || annot->type == AnnotationType::Ink))
        col = (col & 0xffffff) | (PdfColor(Opacity(annot)) << 24);
    SetColor(annot, col);
    NotifyAnnotationsChanged(ew);
}

static void DoInteriorColor(EditAnnotationsWindow* ew, Annotation* annot) {
    if (!AnnotationSupportsInteriorColor(annot->type)) {
        return;
    }
    PdfColor col = InteriorColor(annot);
    DropDownFillColors(ew->dropDownInteriorColor, col);
    ew->expose(ew->staticInteriorColor);
    ew->expose(ew->dropDownInteriorColor);
}

static void InteriorColorSelectionChanged(EditAnnotationsWindow* ew) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    auto idx = ew->dropDownInteriorColor->GetCurrentSelection();
    auto item = ew->dropDownInteriorColor->items.At(idx);
    auto col = GetDropDownColor(item);
    SetInteriorColor(annot, col);
    NotifyAnnotationsChanged(ew);
}

static void SetOpacityLabel(EditAnnotationsWindow* ew, int value) {
    auto percent = (value * 100 + 127) / 255;
    auto label = str::FormatTemp(Mo::local("Opacity: %d", "不透明度  %d", "Opacity  %d"), percent);
    SetAnnotationLabel(ew->staticOpacity, str::JoinTemp(label, "%"));
}

static void DoOpacity(EditAnnotationsWindow* ew, Annotation* annot) {
    if (Type(annot) != AnnotationType::Highlight && Type(annot) != AnnotationType::Ink) {
        return;
    }
    int opacity = Opacity(ew->tab->selectedAnnotation);
    SetOpacityLabel(ew, opacity);
    ew->expose(ew->staticOpacity);
    ew->expose(ew->trackbarOpacity);
    ew->trackbarOpacity->SetValue(opacity);
}

static void DoSaveEmbed(EditAnnotationsWindow* ew, Annotation* annot) {
    if (Type(annot) != AnnotationType::FileAttachment) {
        return;
    }
    ew->expose(ew->buttonSaveAttachment);
    ew->expose(ew->buttonEmbedAttachment);
}

static void OpacityChanging(EditAnnotationsWindow* ew, Trackbar::PositionChangingEvent* ev) {
    auto annot = ew->tab->selectedAnnotation;
    if (!CanEditAnnotation(annot)) {
        return;
    }
    int opacity = ev->pos;
    SetOpacity(annot, opacity);
    SetOpacityLabel(ew, opacity);
    NotifyAnnotationsChanged(ew);
}

// Construct only the controls used by the current selection. Later selections
// keep existing HWNDs, event handlers, focus order and the same glass skin.
static void CreateAnnotationControls(EditAnnotationsWindow* ew, Annotation* annot = nullptr);
static void UpdateUIForSelectedAnnotation(EditAnnotationsWindow* ew, Annotation* annot, bool isNew = false,
                                          EditAnnotFocus focus = EditAnnotFocus::Default) {
    int itemNo = annot ? ew->annotations.Find(annot) : -1;
    if (annot && itemNo < 0) return; // out of sync after a reload
    bool layoutChanged = false;
    std::fill(std::begin(ew->show), std::end(ew->show), false);
    if (annot) {
        CreateAnnotationControls(ew, annot);
        DoRect(ew, annot);
        DoAuthor(ew, annot);
        DoModificationDate(ew, annot);
        DoPopup(ew, annot);
        DoContents(ew, annot);

        DoTextAlignment(ew, annot);
        DoTextFont(ew, annot);
        DoTextSize(ew, annot);
        DoTextColor(ew, annot);

        DoLineStartEnd(ew, annot);

        DoIcon(ew, annot);

        DoBorder(ew, annot);
        DoColor(ew, annot);
        DoInteriorColor(ew, annot);

        DoOpacity(ew, annot);
        DoSaveEmbed(ew, annot);

        if (ew->listBox->GetCurrentSelection() != itemNo) ew->listBox->SetCurrentSelection(itemNo);
        ew->expose(ew->buttonDelete);

        bool editable = CanEditAnnotation(annot);
        layoutChanged = ew->applyFields(editable);
        if (focus == EditAnnotFocus::Preserve) {
            // Keep the search caret or slider focus in place.
        } else if (focus == EditAnnotFocus::Edit && editable) {
            HwndSetFocus(ew->editContents->hwnd);
            ew->editContents->SelectAll();
        } else if (focus == EditAnnotFocus::List) {
            HwndSetFocus(ew->listBox->hwnd);
        } else if (editable && isNew && annot->type == AnnotationType::FreeText) {
            HwndSetFocus(ew->editContents->hwnd);
            // ew->editContents->SetCursorPositionAtEnd();
            ew->editContents->SelectAll();
        } else {
            HwndSetFocus(ew->listBox->hwnd);
        }
    }

    if (!annot) {
        layoutChanged = ew->applyFields(false);
        ew->listBox->SetCurrentSelection(-1);
    }
    // With the same set of fields, only changed values and list rows need paint.
    // Let the compositor publish them together when the current event returns.
    if (layoutChanged && !ew->initializing)
        SendMessageW(ew->hwnd, Mo::layoutAnnotations, Mo::annotationSelectionChanged, 0);

    if (!annot) {
        return;
    }
    if (ew->skipGoToPage) {
        ew->skipGoToPage = false;
        return;
    }

    int annotPageNo = annot->pageNo;
    DisplayModel* dm = ew->tab->AsFixed();
    int nPages = dm->PageCount();
    if (annotPageNo > nPages) {
        // see upstream #1701
        logf("UpdateUIForSelectedAnnotation: invalid annotPageNo (%d), should be <= than nPages (%d)\n", annotPageNo,
             nPages);
        ReportIf(annotPageNo > nPages);
        return;
    }

    // don't switch pages if already visible. needed for cases where
    // we show more than one page at a time and GoToPage() scrolls
    // to top page
    // TODO: this is not perfect. We should skipGoToPage if this
    // is caused by creating an annotation. by definition the page
    // was visible when user created an annotation.
    // but that requires passing down more stuff
    if (!dm->PageVisible(annotPageNo)) {
        dm->GoToPage(annotPageNo, true);
    }
}

static void AttachmentUnavailable(EditAnnotationsWindow* ew) {
    MoConfirm(ew->hwnd, Mo::local("Not implemented yet", "暂不支持保存或嵌入标注附件。",
                                  "Saving or embedding annotation attachments is not available yet."),
              Mo::local("File Attachment", "标注附件"), MB_OK | MB_ICONINFORMATION);
}

void SetSelectedAnnotation(WindowTab* tab, Annotation* annot, bool isNew, EditAnnotFocus focus) {
    auto win = tab->win;
    auto ew = tab->editAnnotsWindow;
    if (annot && ew && ew->annotations.Find(annot) < 0 && ew->all.Find(annot) >= 0) ClearAnnotationFilter(ew);
    if (annot && (!annot->pdfannot || (ew && ew->annotations.Find(annot) < 0))) annot = nullptr;
    if (tab->selectedAnnotation != annot) tab->didScrollToSelectedAnnotation = false;
    tab->selectedAnnotation = annot;
    // go to page with a given annotations before triggering repaint
    if (ew) {
        UpdateUIForSelectedAnnotation(ew, annot, isNew, focus);
        if (!ew->initializing && !IsWindowVisible(ew->hwnd)) HwndMakeVisible(ew->hwnd);
    }
    InvalidateRect(win->hwndCanvas, nullptr, FALSE);
    ToolbarUpdateStateForWindow(win, false);
}

void UpdateAnnotationsList(EditAnnotationsWindow* ew) {
    if (!ew) {
        return;
    }
    auto engine = GetEngineMupdf(ew);
    EngineMupdfGetAnnotations(engine, ew->all);
    ew->index.clear();
    if (!ew->listBox || (!ew->search && !ew->all.empty())) CreateAnnotationControls(ew);
    if (ew->all.empty() && ew->search) {
        ew->filtering = true;
        ew->search->SetText("");
        ew->filter->SetCurrentSelection(0);
        ew->filtering = false;
    }
    RebuildAnnotationsListBox(ew);
}

static int ObjectNumber(Annotation* a) {
    if (!a || !a->pdfannot) return 0;
    ScopedCritSec guard(a->engine->ctxAccess);
    auto ctx = a->engine->Ctx();
    int number = 0;
    fz_try(ctx) { number = pdf_to_num(ctx, pdf_annot_obj(ctx, a->pdfannot)); }
    fz_catch(ctx) { fz_report_error(ctx); return 0; }
    return number;
}

// The HWND and filter belong to the tab. Annotation pointers belong to the
// old engine and must all be detached before the controller is replaced.
void PrepareAnnotationReload(WindowTab* tab) {
    auto win = tab->win;
    win->annotationUnderCursor = nullptr;
    if (win->annotationBeingDragged) CancelDrag(win);
    auto ew = tab->editAnnotsWindow;
    if (ew) {
        ew->selectedObject = ObjectNumber(tab->selectedAnnotation);
        ew->selectedPage = tab->selectedAnnotation ? tab->selectedAnnotation->pageNo : 0;
        ew->annotations.Clear();
        ew->all.Clear();
        ew->index.clear();
        ew->initializing = true;
    }
    tab->tools.quick = {};
    tab->selectedAnnotation = nullptr;
}

void FinishAnnotationReload(WindowTab* tab) {
    auto ew = tab->editAnnotsWindow;
    if (!ew) return;
    if (!tab->AsFixed() || !EngineSupportsAnnotations(tab->GetEngine())) {
        CloseAndDeleteEditAnnotationsWindow(tab);
        return;
    }
    UpdateAnnotationsList(ew);
    Annotation* selected = nullptr;
    if (ew->selectedObject > 0) {
        for (auto a : ew->annotations) {
            if (a->pageNo == ew->selectedPage && ObjectNumber(a) == ew->selectedObject) {
                selected = a;
                break;
            }
        }
    }
    ew->initializing = false;
    ew->skipGoToPage = selected != nullptr;
    SetSelectedAnnotation(tab, selected, false, EditAnnotFocus::Preserve);
}

static void ButtonDeleteHandler(EditAnnotationsWindow* ew) {
    ReportIf(!ew->tab->selectedAnnotation);
    DeleteSelectedAnnotation(ew);
}

static void ListBoxSelectionChanged(EditAnnotationsWindow* ew) {
    ew->ListBoxSelectionChanged();
}

void EditAnnotationsWindow::ListBoxSelectionChanged() {
    int itemNo = listBox->GetCurrentSelection();
    if (itemNo < 0) {
        // an item has been deselected because e.g. selected annotation was deleted
        return;
    }
    if (!annotations.isValidIndex(itemNo)) {
        logfa("EditAnnotationsWindow::ListBoxSelectionChanged: invalid itemNo=%d, annotations.size()=%d\n", itemNo,
              annotations.Size());
        ReportDebugIf(true);
        return;
    }
    Annotation* annot = annotations.at(itemNo);
    SetSelectedAnnotation(tab, annot);
}

static void ContentsChanged(EditAnnotationsWindow* ew) {
    if (ew->loadingNote) return;
    auto a = ew->tab->selectedAnnotation;
    if (!a) return;
    auto txt = ew->editContents->GetTextTemp();
    txt = str::ReplaceTemp(txt, "\r\n", "\n");
    if (!SetContents(a, txt)) return;
    ew->index.erase(a);
    EnableSaveIfAnnotationsChanged(ew);

    // Tabs share a canvas. The user may have switched or closed tabs by
    // the time this fires, so only visit live documents with pending edits.
    auto scheduled = SetTimer(ew->tab->win->hwndCanvas, 0x4d41, 140, [](HWND canvas, UINT, UINT_PTR timer, DWORD) {
        KillTimer(canvas, timer);
        auto win = FindMainWindowByHwnd(canvas);
        if (!win) return;
        for (auto tab : win->Tabs()) {
            auto dm = tab->AsFixed();
            auto engine = dm ? AsEngineMupdf(dm->GetEngine()) : nullptr;
            if (engine && !engine->changedMarkPages.empty()) RefreshAnnotationPages(tab);
        }
    });
    if (!scheduled) RefreshAnnotationPages(ew->tab);
}

static void ReturnToDocument(EditAnnotationsWindow* ew) {
    PostMessageW(ew->hwnd, WM_CLOSE, 0, 0);
}

static void CreateAnnotationControls(EditAnnotationsWindow* ew, Annotation* annot) {
    using namespace Mo;
    auto create = [&](int id, auto* control, auto args) {
        args.parent = ew->hwnd;
        args.font = GetAppFont();
        args.isRtl = IsUIRtl();
        // New fields may join a live popup. Keep them hidden until populated
        // and positioned with the rest of the selected annotation.
        bool addFilter = ew->listBox && (id == annSearch || id == annFilter);
        if (annot || addFilter) control->visibility = Visibility::Collapse;
        HWND child = control->Create(args);
        ReportIf(!child);
        SetWindowLongPtrW(child, GWLP_ID, id);
        int pos = ew->controls.Size();
        if (annot) {
            // Search, filter and list precede the editor. Its controls have
            // consecutive IDs, followed by the history and save buttons.
            while (pos > 3 && GetDlgCtrlID(ew->controls[pos - 1]->hwnd) > id) --pos;
        }
        if (addFilter) pos = id == annSearch ? 0 : 1;
        if (annot || addFilter) dressAnnotationField(ew->hwnd, child);
        ew->controls.InsertAt(pos, control);
        return control;
    };
    auto label = [&](int id, const char* text = nullptr) {
        Static::CreateArgs args;
        args.text = text;
        return create(id, new Static(), args);
    };
    auto choice = [&](int id, auto change) {
        auto field = create(id, new DropDown(), DropDown::CreateArgs{});
        field->onSelectionChanged = MkFunc0(change, ew);
        return field;
    };
    auto slider = [&](int id, int min, int max, auto change) {
        Trackbar::CreateArgs args;
        args.rangeMin = min;
        args.rangeMax = max;
        auto field = create(id, new Trackbar(), args);
        field->onPositionChanging = MkFunc1(change, ew);
        return field;
    };
    auto action = [&](int id, const char* text, auto click) {
        Button::CreateArgs args;
        args.text = text;
        auto button = create(id, new Button(), args);
        button->onClick = MkFunc0(click, ew);
        return button;
    };

    if (!annot) {
        // Search and filtering are absent from the empty view. A reload or
        // the first undo can populate that same window without reopening it.
        if (!ew->all.empty() && !ew->search) {
            ew->search = create(annSearch, new Edit(), Edit::CreateArgs{});
            ew->search->onTextChanged = MkFunc0(FilterAnnotations, ew);
            ew->filter = choice(annFilter, FilterAnnotations);
            StrVec filters;
            filters.Append(local("All", "全部类型", "All types"));
            filters.Append(local("Highlight", "文本标记", "Markup"));
            filters.Append(local("Ink", "手写", "Ink"));
            filters.Append(local("Text", "文字便笺", "Notes"));
            filters.Append(local("Shapes", "图形", "Shapes"));
            filters.Append(local("Other", "其他", "Other"));
            ew->filter->SetItems(filters);
            ew->filter->SetCurrentSelection(0);
        }
        if (ew->listBox) return;
        ew->listBox = create(annList, new ListBox(), ListBox::CreateArgs{});
        ew->listBox->onSelectionChanged = MkFunc0(ListBoxSelectionChanged, ew);
        ew->undo = action(annUndo, local("Undo", "撤销", "Undo"), UndoEdit);
        ew->redo = action(annRedo, local("Redo", "重做", "Redo"), RedoEdit);
        ew->buttonSaveToCurrentFile = action(annSave, local("Save changes to existing PDF", "保存到当前 PDF", "Save PDF"), ButtonSaveToCurrentPDFHandler);
        ew->buttonSaveToNewFile = action(annSaveAs, local("Save changes to a new PDF", "另存为新 PDF", "Save a copy"), ButtonSaveToNewFileHandler);
        ew->buttonDone = action(annDone, local("Close", "返回文档", "Back to document"), ReturnToDocument);
        return;
    }
    auto type = annot->type;
    if (!ew->editContents) {
        ew->staticRect = label(annRect);
        ew->staticPopup = label(annPopup);
        ew->staticAuthor = label(annAuthor);
        ew->staticModificationDate = label(annDate);
        ew->staticContents = label(annContentsLabel, local("Contents:", "标注内容", "Note"));
        Edit::CreateArgs edit;
        edit.isMultiLine = true;
        ew->editContents = create(annContents, new Edit(), edit);
        ew->editContents->onTextChanged = MkFunc0(ContentsChanged, ew);
        ew->buttonDelete = action(annDelete, local("Delete Annotation", "删除标注", "Delete"), ButtonDeleteHandler);
    }
    if (type == AnnotationType::FreeText && !ew->dropDownTextAlignment) {
        ew->staticTextAlignment = label(annAlignLabel, _TRA("Text Alignment:"));
        ew->dropDownTextAlignment = choice(annAlign, TextAlignmentSelectionChanged);
        ew->staticTextFont = label(annFontLabel, _TRA("Text Font:"));
        ew->dropDownTextFont = choice(annFont, TextFontSelectionChanged);
        ew->staticTextSize = label(annSizeLabel);
        ew->trackbarTextSize = slider(annSize, 8, 36, TextFontSizeChanging);
        ew->staticTextColor = label(annTextColorLabel, _TRA("Text Color:"));
        ew->dropDownTextColor = choice(annTextColor, TextColorSelectionChanged);
    }
    if (type == AnnotationType::Line && !ew->dropDownLineStart) {
        ew->staticLineStart = label(annLineStartLabel, _TRA("Line Start:"));
        ew->dropDownLineStart = choice(annLineStart, LineStartSelectionChanged);
        ew->staticLineEnd = label(annLineEndLabel, _TRA("Line End:"));
        ew->dropDownLineEnd = choice(annLineEnd, LineEndSelectionChanged);
    }
    if (!ew->dropDownIcon && (type == AnnotationType::Text || type == AnnotationType::FileAttachment ||
                              type == AnnotationType::Sound || type == AnnotationType::Stamp)) {
        ew->staticIcon = label(annIconLabel, _TRA("Icon:"));
        ew->dropDownIcon = choice(annIcon, IconSelectionChanged);
    }
    if (!ew->trackbarBorder && AnnotationSupportsBorder(type)) {
        ew->staticBorder = label(annBorderLabel);
        ew->trackbarBorder = slider(annBorder, borderWidthMin, borderWidthMax, BorderWidthChanging);
    }
    if (!ew->dropDownColor && AnnotationSupportsColor(type)) {
        ew->staticColor = label(annColorLabel);
        ew->dropDownColor = choice(annColor, ColorSelectionChanged);
    }
    if (!ew->dropDownInteriorColor && AnnotationSupportsInteriorColor(type)) {
        ew->staticInteriorColor = label(annFillLabel, _TRA("Interior Color:"));
        ew->dropDownInteriorColor = choice(annFill, InteriorColorSelectionChanged);
    }
    if (!ew->trackbarOpacity && (type == AnnotationType::Highlight || type == AnnotationType::Ink)) {
        ew->staticOpacity = label(annOpacityLabel);
        ew->trackbarOpacity = slider(annOpacity, 0, 255, OpacityChanging);
    }
    if (type == AnnotationType::FileAttachment && !ew->buttonSaveAttachment) {
        ew->buttonSaveAttachment = action(annSaveFile, local("Save...", "保存附件", "Save attachment"), AttachmentUnavailable);
        ew->buttonEmbedAttachment = action(annEmbedFile, local("Embed...", "嵌入附件", "Embed attachment"), AttachmentUnavailable);
    }
}

void ShowEditAnnotationsWindow(WindowTab* tab, Annotation* annot, EditAnnotFocus focus) {
    if (!tab) return;
    auto engine = tab->GetEngine();
    auto canAnnotate = EngineSupportsAnnotations(engine);
    if (!canAnnotate) {
        ReportDebugIf(true);
        return;
    }
    EditAnnotationsWindow* ew = tab->editAnnotsWindow;
    if (ew) {
        bool isNew = annot != ew->tab->win->annotationUnderCursor;
        HwndMakeVisible(ew->hwnd);
        SetForegroundWindow(ew->hwnd);
        if (ew->listBox && ew->listBox->model->ItemsCount() > 0) {
            HwndSetFocus(ew->listBox->hwnd);
        }
        if (!annot) return;
        if (ew->all.Find(annot) < 0) UpdateAnnotationsList(ew);
        SetSelectedAnnotation(tab, annot, isNew, focus);
        return;
    }
    ew = new EditAnnotationsWindow();
    ew->onClose = MkFunc1Void(OnClose);
    CreateCustomArgs args;
    HMODULE h = GetModuleHandleW(nullptr);
    WCHAR* iconName = MAKEINTRESOURCEW(GetAppIconID());
    args.icon = LoadIconW(h, iconName);
    args.title = str::JoinTemp(_TRA("Annotations"), ": ", tab->GetTabTitle());
    args.className = Mo::annotationClass;
    args.style = WS_POPUP | WS_SYSMENU;
    args.exStyle = WS_EX_TOOLWINDOW;
    args.visible = false;
    args.font = GetAppFont();
    args.bgColor = ThemeControlBackgroundColor();
    HWND owner = tab->win->hwndFrame;
    Rect anchor = WindowRect(owner);
    args.pos = Rect(anchor.x, anchor.y, DpiScale(owner, 432), DpiScale(owner, 580));
    ew->tab = tab;
    ew->CreateCustom(args);
    SetWindowLongPtrW(ew->hwnd, GWLP_HWNDPARENT, (LONG_PTR)owner);
    tab->editAnnotsWindow = ew;
    UpdateAnnotationsList(ew);

    Rect work = GetWorkAreaRect(anchor, owner);
    Rect pos = tab->lastEditAnnotsWindowPos;
    bool empty = ew->annotations.Size() == 0;
    int minHeight = DpiScale(owner, empty ? 342 : 512);
    if (pos.IsEmpty() || (empty && pos.dy>=DpiScale(owner,512)) || (!empty && pos.dy<minHeight)) {
        pos.dx = DpiScale(owner, empty ? 432 : 744);
        pos.dy = DpiScale(owner, empty ? 374 : 580);
        pos.x = anchor.x + (anchor.dx - pos.dx) / 2;
        pos.y = anchor.y + (anchor.dy - pos.dy) / 2;
    }
    pos.dx = std::min(work.dx, std::max(DpiScale(owner, 364), pos.dx));
    pos.dy = std::min(work.dy, std::max(minHeight, pos.dy));
    pos = ShiftRectToWorkArea(pos, nullptr, true);
    SetWindowPos(ew->hwnd, nullptr, pos.x, pos.y, pos.dx, pos.dy, SWP_NOZORDER | SWP_NOACTIVATE);
    if (!annot) annot = tab->selectedAnnotation;
    if (!annot && !ew->all.empty()) {
        int page = tab->AsFixed()->CurrentPageNo();
        for (auto candidate : ew->all) if (candidate->pageNo == page) {annot = candidate; break;}
    }
    ew->skipGoToPage = annot != nullptr;
    if (annot) SetSelectedAnnotation(tab, annot, focus == EditAnnotFocus::Edit, focus);

    Mo::dress(ew->hwnd, false, owner);
    ew->initializing = false;
    ShowWindow(ew->hwnd, SW_SHOW);
    if (empty) HwndSetFocus(IsWindowEnabled(ew->buttonSaveToCurrentFile->hwnd) ?
                            ew->buttonSaveToCurrentFile->hwnd : ew->buttonDone->hwnd);
    else if (ew->editContents && (focus == EditAnnotFocus::Edit ||
             (annot && annot->type == AnnotationType::FreeText && focus != EditAnnotFocus::List)))
        HwndSetFocus(ew->editContents->hwnd);
    else HwndSetFocus(ew->listBox->hwnd);
}
