// Semantic control IDs shared by the PDF editor and the glass dialog renderer.
#pragma once
namespace Mo {
constexpr wchar_t annotationClass[] = L"MoPDF.Annotations";
constexpr UINT layoutAnnotations = WM_APP + 0x639;
// Only the editor region changes when switching between annotation types.
constexpr WPARAM annotationSelectionChanged = 1;
const wchar_t* annotationPreview(HWND editor, int index);
unsigned annotationInk(HWND editor, int index);
int annotationTotal(HWND editor);
void dressAnnotationField(HWND editor, HWND field);
enum AnnotationControl {
    annList = 6200, annRect, annPopup, annAuthor, annDate, annContentsLabel, annContents,
    // Property labels immediately precede their input.
    annAlignLabel, annAlign, annFontLabel, annFont, annSizeLabel, annSize, annTextColorLabel, annTextColor,
    annLineStartLabel, annLineStart, annLineEndLabel, annLineEnd, annIconLabel, annIcon,
    annBorderLabel, annBorder, annColorLabel, annColor, annFillLabel, annFill, annOpacityLabel, annOpacity,
    annSaveFile, annEmbedFile, annDelete, annSave, annSaveAs, annDone,
    annSearch, annFilter, annUndo, annRedo
};
inline bool annotationColor(int id) {
    return id == annColor || id == annTextColor || id == annFill;
}
inline bool annotationCombo(int id) {
    return id == annFilter || id == annAlign || id == annFont || id == annIcon ||
           id == annLineStart || id == annLineEnd || annotationColor(id);
}
}
