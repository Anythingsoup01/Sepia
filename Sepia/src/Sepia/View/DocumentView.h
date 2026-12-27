#pragma once

#include "DocumentCore/Edit.h"
#include "Sepia/Annotation/AnnotationStore.h"
#include "Sepia/View/GridView.h"
#include "Sepia/View/PageCache.h"
#include "Sepia/View/PageLayout.h"
#include "Sepia/View/PageSidebar.h"
#include "Sepia/View/RenderWorker.h"
#include "Sepia/View/TextSelection.h"
#include "Sepia/UI/FileDialog.h"

#include <imgui.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace Sepia {

class SignatureDialog;

// What a click or drag on a page does in edit mode.
// The toolbar's sections, each with its own row of tools in edit mode.
// (Comment comes after Pages in the enum only because the chosen one is
// saved as a number; it's shown before Pages.)
enum class ToolbarSection { Home, Data, Insert, Table, Picture, Review, Shape, Pages, Comment, Redact };

enum class EditTool {
  Select,    // Pick an annotation to move, recolour, edit or delete
  Highlight, // Drag across text to highlight it
  Note,      // Click to place a note
  Text,      // Click or drag to add a text box; click one to edit it
  Image,     // Click to add a picture there
  // Marks on words, dragged across them like Highlight.
  Underline,
  StrikeOut,
  Squiggly,
  // Shapes, dragged out from corner to corner or end to end.
  Rectangle,
  Ellipse,
  Line,
  Arrow,
  Pen, // Draw freehand
  // Marking for redaction: words dragged across, or an area dragged out.
  RedactText,
  RedactArea,
  Signature, // Click to sign there, with the signature chosen
  // Text that flows (an e-book): click to put the caret there and type.
  Write,
};

// The document area: the page sidebar on the left, and every page in a
// vertical strip on the right, drawn only where it is on screen, with zoom
// and page navigation. Annotations are drawn over the pages. When the document
// was opened by its format's edit module, the view is in edit mode and they
// can be added and changed.
class DocumentView {
public:
  DocumentView();
  ~DocumentView();
  // Pass nullptr to clear. The view reads the page sizes and annotations up
  // front; after that only the render worker's thread uses the document,
  // except while the view edits or saves it with rendering paused.
  void SetDocument(DocumentCore::IDocument *document, size_t cacheBudgetBytes,
                   size_t thumbnailBudgetBytes);
  bool HasDocument() const { return m_Cache != nullptr; }

  // For a tab in the background: rendering stops and page pictures go, but
  // the document and everything done to it stay. Resume picks up at the same
  // place.
  void Suspend();
  void Resume();
  // The choices that apply to every document (sidebar, layout, colours),
  // taken from another view, as when a new tab opens or one comes forward.
  void CopyPreferences(const DocumentView &from);

  // Draws the toolbar, sidebar and pages into the current ImGui window.
  void Draw();

  float GetZoom() const { return m_Zoom; }
  void SetZoom(float zoom); // Keeps the middle of the view in place
  void ZoomIn();
  void ZoomOut();
  void FitWidth();
  // Zoom so the current page (both, side by side) fits in the view.
  void FitPage();
  // Pages two side by side, as in a book, with the first on its own.
  bool GetTwoPages() const { return m_TwoPages; }
  void SetTwoPages(bool twoPages);
  // Night colours: dark pages with light text.
  bool GetNight() const { return m_Night; }
  void SetNight(bool night);
  // Presentation: one page at a time filling the screen, nothing else.
  // The owner makes the window full screen while it's on.
  bool IsPresenting() const { return m_Presenting; }
  void StartPresenting();
  void StopPresenting();

  uint32_t GetPageCount() const { return m_Layout.GetCount(); }
  uint32_t GetCurrentPage() const { return m_CurrentPage; } // 0 based
  DocumentCore::PageSize GetPageSize(uint32_t page) const {
    return m_Layout.GetSize(page);
  }
  void GoToPage(uint32_t page);
  void ScrollByPage(int direction); // +1 down a screen, -1 up a screen
  // A link's or contents entry's destination; Back returns from it.
  void GoTo(const DocumentCore::Destination &target);
  bool CanGoBack() const { return m_Grid ? m_Grid->CanGoBack() : !m_Back.empty(); }
  // A spreadsheet: shown as sheets of cells, its pages only for printing.
  bool HasGrid() const { return m_Grid != nullptr; }
  void NextSheet(int direction) {
    if (m_Grid && CommitGrid())
      m_Grid->NextSheet(direction);
  }
  // The page at the top of the view and how far down it, in points; and
  // going back there (after SetDocument, say).
  std::pair<uint32_t, float> GetPosition() const;
  void SetPosition(uint32_t page, float y);
  void GoBack();

  // Find (DocumentViewNavigation.cpp). OpenFind shows the find bar and puts
  // the cursor in it; FindNext moves to the next match, or the one before.
  void OpenFind();
  void FindNext(bool backwards = false);
  // Copying text, while viewing: the words chosen with the mouse.
  bool HasTextSelection() const {
    return m_TextSelection.has_value() || HasFlowSelection() || (m_Grid && HasDocument());
  }
  void CopySelection();
  void SelectAllText(); // On the current page (or the whole of flowing text)
  // Typing into text that flows: keys like Home and End are the caret's.
  bool WantsTextKeys() const;
  // Asks for the frames the view needs after this one, besides those for
  // input and finished renders: while work goes on a frame at a time or
  // something fades, and when a timer is next due.
  void RequestFrames();

  bool &ShowSidebar() { return m_ShowSidebar; }
  // A presentation's speaker notes, under its slides.
  bool &ShowNotes() { return m_ShowNotes; }
  bool HasSpeakerNotes() const;
  // The sidebar open at the list of every comment and mark.
  void ShowComments();
  ToolbarSection &Section() { return m_Section; }

  // Edit mode is a document opened by an edit module. The view can't reopen
  // the document itself: the Edit button leaves a request for its owner.
  bool IsEditing() const { return m_Editable != nullptr; }
  // Whether highlights and notes are drawn, with what they say beside the
  // pages. Always while editing; a choice while viewing.
  // (For documents that keep their own annotations, an e-book's, shown
  // unless hidden for this one: they're the reader's own marks.)
  bool &ShowAnnotations() { return m_ShowAnnotations; }
  bool AnnotationsShown() const {
    return IsEditing() || (m_Keeps ? m_ShowKept : m_ShowAnnotations);
  }
  void ToggleAnnotations() {
    bool &shown = m_Keeps ? m_ShowKept : m_ShowAnnotations;
    shown = !shown;
  }
  // Marking up while viewing: for documents that keep their own
  // annotations (e-books), which are saved as soon as they change.
  bool CanMarkWhileViewing() const {
    return m_Keeps && !IsEditing() && m_Annotations.CanEdit();
  }
  // Whether this kind of document has an edit module, for the Edit button.
  void SetEditAvailable(bool available) { m_EditAvailable = available; }
  // False for a new document not saved yet, which can't be reopened for
  // viewing until it's a file.
  void SetViewAvailable(bool available) { m_ViewAvailable = available; }
  // What the document is called (its file name without the extension),
  // where new files made from it go first, and its format, for the files
  // extracting and splitting make.
  void SetDocumentInfo(std::string name, std::filesystem::path folder,
                       FileDialog::Filter format);
  // The mode the user asked for with the Edit button, once.
  std::optional<bool> TakeEditRequest() {
    return std::exchange(m_EditRequest, std::nullopt);
  }
  // True once after the toolbar's Open button was pressed.
  // Asked for while typing in a cell, whose box has the keys.
  bool TakeSaveRequest() { return m_Grid && m_Grid->TakeSaveRequest(); }
  bool TakePrintRequest() { return std::exchange(m_PrintRequested, false); }
  bool TakeOpenRequest() {
    return std::exchange(m_OpenRequested, false);
  }
  // The toolbar's New and Combine buttons, once each.
  bool TakeNewRequest() { return std::exchange(m_NewRequested, false); }
  bool TakeCombineRequest() { return std::exchange(m_CombineRequested, false); }
  // A passing message for the owner to show (pages exported), once.
  std::string TakeStatus() { return std::exchange(m_Status, {}); }

  // Tools come from the edit module's features.
  bool HasTool(EditTool tool) const;
  EditTool GetTool() const { return m_Tool; }
  void SetTool(EditTool tool);

  // To keep the place when the document is reopened in the other mode.
  ImVec2 GetScroll() const { return m_Scroll; }
  void SetScroll(ImVec2 scroll) { m_PendingScroll = scroll; }

  // One history for annotation changes and page edits.
  bool CanUndo() const;
  bool CanRedo() const;
  void Undo();
  void Redo();

  // Page edits, on the pages selected in the sidebar, or else the current
  // page. Each reloads the pages afterwards.
  bool CanEditPages() const;
  void RotatePages(int degrees); // Clockwise, a multiple of 90
  void DeletePages();
  void InsertBlankPage(uint32_t before);
  // A presentation's: its pages are slides, which are made from a layout,
  // can be copied, and don't rotate. Both go after the selected ones, or
  // the current one.
  bool HasSlides() const {
    return (m_EditFeatures & DocumentCore::EditFeature_Slides) != 0;
  }
  void InsertSlide(uint32_t before, int layout = -1); // -1: the usual one there
  void NewSlide(int layout = -1);
  void DuplicatePages();
  // The layouts a new slide can have, by name; one chosen in a menu of them.
  void DrawLayoutMenu();
  void InsertPagesFromFile(uint32_t before); // Asks for the file

  // Extracting, splitting and exporting (DocumentViewExport.cpp). Extract
  // asks where to save the selected pages (or the current one) as a new
  // file; Split and Export open their dialogs. Exporting works while
  // viewing too, a few pages each frame; nothing else may change the
  // document until it's done.
  void ExtractPages();
  void OpenSplit();
  void OpenExport();
  bool IsExporting() const { return m_Export.has_value(); }

  // Redaction (DocumentViewRedact.cpp). Marks are annotations until
  // applied, which removes what's under them from the pages.
  size_t GetRedactionCount() const;
  // Every match of the find bar's search, marked for redaction.
  void MarkMatchesForRedaction();
  void OpenApplyRedactions(); // Asks first

  // Signing (DocumentViewSign.cpp): the dialog to make and choose
  // signatures; the Signature tool then puts the chosen one on pages.
  void OpenSignatures();
  // Where signatures are kept (in the settings folder).
  void SetSignatureFolder(std::filesystem::path folder) {
    m_SignatureFolder = std::move(folder);
  }

  // Recognising text in scanned pages (DocumentViewOCR.cpp), with Tesseract
  // if it's installed. It runs in the background, then adds the text as an
  // invisible layer, so it can be found and copied.
  bool CanRecognizeText() const;
  void OpenRecognizeText();
  bool IsRecognizing() const { return m_Ocr != nullptr; }
  struct OcrSettings; // The dialog's choices
  struct OcrJob;      // Recognising, as it goes (shared with its thread)

  // Autosave. The change version goes up with every edit (and undo), so the
  // owner can tell when to write a recovery copy: the document as it is
  // now, with its annotations and text being typed, to path, leaving the
  // document's own file, path and saved state alone.
  uint64_t GetChangeVersion() const;
  bool WriteRecovery(const std::filesystem::path &path, std::string &error);
  // Opened from a recovery copy: modified until saved, though it was just
  // opened.
  void MarkRecovered() { m_Recovered = true; }

  // Edits not yet saved: page edits and annotation changes.
  bool IsModified() const;
  // Saves the document to path (its own, or another to save a copy, which
  // becomes its path) and its annotations. On failure the toolbar says why.
  bool Save(const std::filesystem::path &path);

  const PageCacheStats *GetCacheStats() const;
  const PageCacheStats *GetThumbnailStats() const;
  void SetCacheBudget(size_t bytes);

  static constexpr float MinZoom = 0.1f;
  static constexpr float MaxZoom = 5.0f;

private:
  // A page on screen this frame.
  struct VisiblePage {
    uint32_t Page = 0;
    ImVec2 Min, Max; // Screen position
  };
  // A position on a page, in points.
  struct PagePoint {
    uint32_t Page = 0;
    ImVec2 Point;
  };
  // A page's words, read by the render worker when first needed.
  struct PageText {
    bool Requested = false;
    bool Ready = false;
    bool ForSearch = false; // Asked for by find: let go once searched
    std::vector<DocumentCore::TextWord> Words;
  };
  // A page's text as one string to search, with where each word starts in
  // it and its box. Kept, unlike the words, once read: it's smaller.
  struct SearchText {
    bool Ready = false;
    std::string Text, Lower; // Words with a space after each
    std::vector<uint32_t> Starts;
    std::vector<DocumentCore::Rect> Boxes;
  };
  struct FindMatch {
    uint32_t Page = 0;
    std::vector<DocumentCore::Rect> Rects; // One per line it covers
  };
  // A word on a page, an end of a text selection.
  struct TextPoint {
    uint32_t Page = 0;
    int Word = 0;
    bool operator<(const TextPoint &o) const {
      return Page != o.Page ? Page < o.Page : Word < o.Word;
    }
  };
  struct TextRange {
    TextPoint Anchor, Focus; // Where it started, where it ends now
  };
  // A mouse drag on a page, started this frame or earlier.
  struct Drag {
    enum Kind {
      Mark,  // Across words, with a text mark tool
      Move,  // A note or shape, picked up
      Shape, // A rectangle, ellipse, line or arrow, being drawn
      Pen,   // A freehand stroke
    } Type = Mark;
    uint32_t Page = 0;
    ImVec2 Start, Current; // Page points
    bool Constrain = false; // Shift: squares, circles, lines at 45 degrees
    uint64_t Target = 0;   // Move: what's moved
    std::vector<DocumentCore::Point> Points; // Pen: the stroke so far
  };
  struct HighlightShape {
    std::vector<DocumentCore::Rect> Rects;
    std::string Quote;
  };

  using EditFunction =
      std::function<bool(DocumentCore::IEditableDocument &, std::string &)>;

  // The layout, render worker, caches and sidebar for the document's pages
  // as they are now.
  void StartRendering();
  void StopRendering();
  // Runs edit with rendering stopped, as the document may change entirely,
  // then starts again from its new pages, keeping the place. If the edit
  // keeps every page and its size, rendering only pauses, and what's on
  // screen stays until it has rendered again.
  bool EditDocument(const EditFunction &edit, bool pagesKept = false);
  // Reads what the view caches of the document; it must not be rendering.
  void ReadDocumentState();
  std::vector<uint32_t> GetTargetPages() const;
  void MovePages(const std::vector<uint32_t> &pages, uint32_t before);
  void InsertPages(uint32_t before, const std::filesystem::path &source);
  void HandleSidebarAction(const SidebarAction &action);
  void DrawInsertDialog();
  // DocumentViewExport.cpp
  void DrawExtractDialog();
  void DrawSplitDialog();
  void DrawExportDialog();
  void DrawExportProgress();
  void StepExport(); // Some more of the export, while there's time
  void FinishExport(bool cancelled);
  void ForgetMissingSelection();

  void DrawToolbar();
  void DrawGrid();
  void DrawGridStatusBar();
  void DrawZoom(); // The status bar's
  void DrawStatusBar(); // Zoom and page number, under the pages
  void DrawEditTools();
  void DrawPages(float below); // Leaving that much room under them
  void HandleShortcuts();

  // Annotations
  void UpdateText();

  // Navigation (DocumentViewNavigation.cpp)
  void ReadNavigation();    // Links and contents, from the document
  void ResetTextAndFind();  // After the pages' text may have changed
  void DrawFindBar();
  void UpdateFind();        // Searches the pages whose text has arrived
  void RestartFind();
  void SearchPage(uint32_t page);
  void ShowMatch(int index);
  void ScrollToRect(uint32_t page, const DocumentCore::Rect &rect);
  void DrawFindMatches(ImDrawList *drawList, const VisiblePage &page,
                       float scale);
  void DrawTextSelection(ImDrawList *drawList, const VisiblePage &page,
                         float scale);
  // While viewing: choosing text, following links. Returns true if it used
  // the mouse.
  void HandleViewInput(const std::optional<PagePoint> &under, float scale);
  const DocumentCore::PageLink *LinkAt(const PagePoint &at) const;
  void FollowLink(const DocumentCore::PageLink &link);
  // The first and last word of the selection on page; false if none there.
  bool SelectionOn(uint32_t page, int &first, int &last) const;
  void HandleNavigationKeys();
  void DrawContents(float width); // The table of contents, in the sidebar
  void DrawOutlineItems(const std::vector<DocumentCore::OutlineItem> &items,
                        const DocumentCore::OutlineItem *current);
  void HandlePageInput(float scale);
  void FinishDrag(float scale);
  HighlightShape GetHighlightShape(const Drag &drag, float scale) const;
  // What a drag would add (a text mark, shape or stroke), if anything yet.
  std::optional<Annotation> DraggedAnnotation(const Drag &drag,
                                              float scale) const;
  // An annotation as drawn this frame: moved, while it's being dragged.
  const Annotation &Shown(const Annotation &a, Annotation &scratch) const;
  ImVec2 DragOffset(const Annotation &a) const;
  // The box around an annotation, in points (a note's icon at this scale).
  DocumentCore::Rect AnnotationBounds(const Annotation &a, float scale) const;
  void DrawAnnotations(ImDrawList *drawList, const VisiblePage &page,
                       float scale);
  void DrawAnnotation(ImDrawList *drawList, const Annotation &a,
                      const VisiblePage &page, float scale, bool selected);
  // Around what's pointed at in the comments list or beside the pages.
  void DrawAnnotationOutline(ImDrawList *drawList, const Annotation &a,
                             const VisiblePage &page, float scale,
                             ImU32 color);
  // The comments list, in the sidebar.
  void DrawCommentsList(float width);
  // Scrolls to an annotation and points it out (selects it, editing).
  void ShowAnnotation(uint64_t id);
  // Marking while viewing (DocumentViewAnnotations.cpp).
  void DrawMarkBar();
  void MarkSelection(AnnotationType type, uint32_t color, bool comment);
  void SaveKeptAnnotations();
  // Anchors new annotations in text that flows, so they follow it; for
  // other documents it does nothing.
  void AnchorAnnotations(std::vector<DocumentCore::Annotation> &annotations);
  Annotation Anchored(Annotation annotation);
  // While viewing: what notes and highlights say, on cards beside the page
  // nearest them, at their height; cards that would overlap join together.
  void DrawMarginNotes(ImDrawList *drawList, float scale);
  // The room kept beside the pages, on each side, for those cards; 0 when
  // there are none to show.
  float GetMarginWidth() const;
  void DrawNote(ImDrawList *drawList, ImVec2 min, uint32_t color,
                bool selected) const;
  void OpenEditor(uint64_t id, ImVec2 screenPos); // 0: m_PendingNote
  void DrawEditor();
  void CloseEditor();
  void SetColor(uint32_t color);      // Highlights and notes
  void SetInkColor(uint32_t color);   // Text lines, shapes and drawing
  void SetLineWidth(float width);     // Shapes and drawing

  // Forms (DocumentViewForms.cpp)
  bool CanFillForms() const;
  // The fillable widget under a point, or -1.
  int FormWidgetAt(const PagePoint &at) const;
  // A click on a widget: toggles, picks, or opens the text box over it.
  void ClickFormWidget(uint32_t widget, ImVec2 screenPos);
  void SetFieldValue(uint32_t field, const std::string &value);
  void DrawForm(ImDrawList *drawList, float scale);
  void DrawFieldEditor(float scale);
  void CommitField();
  void CloseField(); // Without saving what was typed

  // Text and pictures (DocumentViewItems.cpp)
  struct ItemDrag {
    enum Kind { Move, Resize, NewText } Type = Move;
    uint32_t Page = 0;
    ImVec2 Start, Current; // Page points
    int Item = -1;         // Move and Resize
    int Handle = -1;       // Resize: the corner, 0 top left, clockwise
    DocumentCore::Rect StartBox;
  };
  struct TextEdit {
    int Index = -1; // The item, or -1 for a new text box
    DocumentCore::PageItem Item;
    std::vector<char> Buffer;
    bool Focus = true;
  };
  bool CanAddItems() const;
  // Page text into text boxes (DocumentViewItems.cpp)
  bool CanConvertText() const;
  bool ParagraphAt(const PagePoint &at, TextSelection::Paragraph &out) const;
  void ConvertParagraph(uint32_t page, const TextSelection::Paragraph &paragraph);
  const DocumentCore::PageItem *SelectedItem() const;
  int ItemAt(const PagePoint &at) const;
  int ItemHandleAt(ImVec2 mouse, float scale) const;
  // Runs an item edit as one undo step.
  bool EditItems(const EditFunction &edit);
  // Takes the mouse for items when they're under it, or the tool is theirs.
  bool HandleItemInput(const std::optional<PagePoint> &under,
                       bool overAnnotation, float scale);
  void FinishItemDrag(const ItemDrag &drag, float scale);
  DocumentCore::Rect ItemDragBox(const ItemDrag &drag) const;
  void RemoveSelectedItem();
  // The style the formatting bar shows and changes: the text box being
  // typed in, else the selected one, else what new text boxes get.
  DocumentCore::TextStyle CurrentTextStyle() const;
  void SetTextStyle(const DocumentCore::TextStyle &style);
  void HandleTextShortcuts();
  void OpenTextEdit(int index, const DocumentCore::PageItem &item);
  void CommitText();
  // Spreadsheets: a change to cells, one undo step if it made a difference;
  // what's typed in a cell put there (false if it can't be); and the pages
  // they'd print on, laid out again only when they're needed.
  bool EditGrid(const EditFunction &edit, std::string &error);
  bool CommitGrid() { return !m_Grid || m_Grid->CommitTyping(); }
  void UpdateGridPages();
  void DrawGridSection();
  void DrawDataSection();
  bool m_GridPagesOld = false;
  void DrawPageItems(ImDrawList *drawList, float scale);
  void DrawTextEditor(float scale);
  void DrawPictureDialog();
  void AddPicture(const std::filesystem::path &file);

  // Toolbar (DocumentViewToolbar.cpp)
  void DrawHomeSection();
  void DrawInsertSection();
  void DrawCommentSection();
  void DrawPagesSection();
  void DrawRedactSection();
  void DrawFormattingBar(); // Font, size, styles, colours, alignment
  // A font combo; true when one was picked.
  bool DrawFontList(std::string &font, float width = 12.0f); // Width in ems

  const VisiblePage *FindVisible(uint32_t page) const;
  std::optional<PagePoint> PageAt(ImVec2 screen, float scale) const;
  uint64_t HitTest(const PagePoint &at, float scale) const;

  float GetScale() const; // View units per point at the current zoom
  float GetPageTop(uint32_t page) const;
  uint32_t GetPageAtY(float y) const; // In the pages' scrolled space

  // Zooms so the document point under anchor (view coordinates) stays put.
  void ZoomAround(float zoom, ImVec2 anchor);

private:
  PageLayout m_Layout;     // One page to a row: the thumbnails'
  PageLayout m_ViewLayout; // The main view's, with spreads if chosen
  bool m_TwoPages = false;
  bool m_Suspended = false;
  ImVec2 m_SuspendedScroll;
  bool m_Night = false;
  bool m_Presenting = false;
  bool m_PresentFocus = false;  // Bring its window to the front next frame
  uint32_t m_PresentPage = 0;
  static constexpr float PresentHideAfter = 2.0f; // Seconds still: no pointer
  float m_PresentIdle = 0.0f;   // Seconds since the mouse moved
  double m_PresentStarted = 0.0;
  float m_PresentLabel = 0.0f;  // Seconds left showing the page number
  void DrawPresentation();
  // Destroyed in reverse: the sidebar and cache, which use the worker, go
  // first.
  std::unique_ptr<RenderWorker> m_Worker;
  std::unique_ptr<PageCache> m_Cache;
  std::unique_ptr<GridView> m_Grid; // For a spreadsheet, else null
  PageSidebar m_Sidebar;
  bool m_ShowSidebar = true;
  // Speaker notes (DocumentViewNotes.cpp): the current slide's, read again
  // when it's another or the document has changed.
  bool m_ShowNotes = false;
  float m_NotesHeight = 0.0f; // 0: not dragged yet
  std::string m_NotesText;
  uint32_t m_NotesPage = ~0u;
  uint64_t m_NotesVersion = 0;
  bool m_NotesTyped = false; // Since the box was last clicked in
  int m_NotesBox = 0;        // Another number is another box, without what was typed
  float NotesHeight() const; // 0 when they're not shown
  void DrawNotes(float height);

  float m_Zoom = 1.0f;
  uint32_t m_CurrentPage = 0;
  std::optional<ImVec2> m_PendingScroll; // Applied before the next frame

  // The page area as of the last frame
  ImVec2 m_ViewPos{0.0f, 0.0f};
  ImVec2 m_ViewSize{0.0f, 0.0f};
  ImVec2 m_Scroll{0.0f, 0.0f};

  DocumentCore::IDocument *m_Document = nullptr;
  size_t m_CacheBudget = 0;
  size_t m_ThumbnailBudget = 0;

  // Annotations
  AnnotationStore m_Annotations;
  // Edit mode: the document's editing side, and what it supports.
  DocumentCore::IEditableDocument *m_Editable = nullptr;
  uint32_t m_EditFeatures = 0; // DocumentCore::EditFeature flags

  // ---- Text that flows (DocumentViewFlow.cpp): an e-book, edited as text
  DocumentCore::IFlowText *m_Flow = nullptr;
  struct FlowCursor {
    DocumentCore::TextPosition Anchor, Caret; // Selected between them
    float X = -1.0f; // The column Up and Down keep to (page points)
  };
  std::optional<FlowCursor> m_FlowCursor;
  bool m_FlowSelecting = false; // Dragging out a selection
  double m_FlowMoved = 0.0;     // When the caret last moved (it blinks after)
  bool m_FlowFollow = false;    // Scroll to the caret when it's laid out
  DocumentCore::FlowStyle m_FlowStyle; // At the caret, for the toolbar
  uint32_t m_FlowCaretPage = 0;
  DocumentCore::Rect m_FlowCaretRect;
  bool m_FlowCaretValid = false;
  std::vector<DocumentCore::PageRect> m_FlowRects; // The selection
  static constexpr double FlowNoticeSeconds = 5.0;
  std::string m_FlowNotice; // What a cleanup did, shown for a while
  double m_FlowNoticeTime = 0.0;
  bool m_BookInfoOpen = false, m_BookInfoRequested = false;
  char m_BookTitle[512] = {}, m_BookAuthor[512] = {}, m_BookLanguage[64] = {};

  bool IsWriting() const {
    return IsEditing() && m_Flow && m_Tool == EditTool::Write;
  }
  bool HasFlowSelection() const {
    return IsWriting() && m_FlowCursor && m_FlowCursor->Anchor != m_FlowCursor->Caret;
  }
  void HandleFlowInput(const std::optional<PagePoint> &under);
  void HandleFlowKeys();
  void DrawFlow(ImDrawList *drawList, float scale);
  void DrawFlowToolbar();
  void DrawBookInfo();
  // A word processor's formatting (EditFeature_RichText: a Word document):
  // its own toolbar, and formatting the selection, or with none what's
  // typed at the caret next.
  bool HasRichText() const {
    return (m_EditFeatures & DocumentCore::EditFeature_RichText) != 0;
  }
  void DrawRichToolbar();
  // The part of it that's for any text: a spreadsheet's toolbar has it too.
  struct TextTools {
    const DocumentCore::FlowStyle &Style;
    std::function<void(const DocumentCore::TextFormat &)> Format;
    std::function<void()> Clear;
    const char *ClearTip;
    bool Cells = false;
  };
  void DrawTextTools(const TextTools &tools);
  void DrawAlignTools(std::optional<DocumentCore::TextAlign> now, const std::function<void(DocumentCore::TextAlign)> &align);
  uint32_t m_CellFill = 0xFFF2CC; // The fill colour button's
  // Done to the selection (or the caret's place), or to all the text in
  // chosen shapes.
  using FormatFunction = std::function<bool(DocumentCore::IFlowText &, DocumentCore::TextPosition from,
                                            DocumentCore::TextPosition to, std::string &error)>;
  void FormatFlow(const FormatFunction &edit);
  std::span<const uint32_t> TextPalette(); // Font colours to offer
  void FlowFormat(const DocumentCore::TextFormat &format);
  void FlowParagraphFormat(const DocumentCore::ParagraphFormat &format);
  void FlowIndent(int steps);
  void FlowBreak(DocumentCore::FlowBreak what);
  uint32_t m_RichColor = 0xC00000;     // The font colour button's
  uint32_t m_RichHighlight = 0xFFFF00; // The highlight button's
  std::vector<std::string> m_ParagraphStyles; // The document's, for the list
  // Text on slides (EditFeature_Slides: a presentation): line breaks and
  // list levels, and prompts where a slide's boxes are empty. The prompts
  // are read again after every change.
  void HandleSlideKeys();
  void DrawNewSlideButton();
  // After an edit to which slides there are: the caret goes, as positions
  // are counted through the whole presentation.
  void SlidesMoved();
  std::vector<std::string> m_SlideLayouts; // As the open menu lists them

  // Shapes on slides (DocumentViewShapes.cpp): read for a page when first
  // needed, and again after every edit.
  struct ShapeChoice {
    uint32_t Page = 0;
    std::vector<uint32_t> Items; // In order; never empty
    size_t Count = 0;            // How many shapes the slide had
  };
  struct ShapeHit {
    int Index = -1;
    bool OnText = false; // A click there types
  };
  struct ShapeDrag {
    enum Kind { Move, Resize, Turn, End, New, Band } Type = Move;
    uint32_t Page = 0;
    ImVec2 Start, Current; // Page points
    int Handle = -1;
    std::vector<DocumentCore::SlideShape> Shapes; // As they were
  };
  using ShapeFunction = std::function<bool(DocumentCore::ISlideShapes &, std::string &error)>;
  // Null unless slides are being edited.
  DocumentCore::ISlideShapes *SlideShapes() const;
  const std::vector<DocumentCore::SlideShape> &ShapesOn(uint32_t page);
  std::vector<DocumentCore::SlideShape> ChosenShapes();
  void ChooseShapes(uint32_t page, std::vector<uint32_t> items);
  ShapeHit ShapeAt(const PagePoint &at, float scale);
  int ShapeHandleAt(ImVec2 mouse, float scale);
  bool EditShapes(uint32_t page, const ShapeFunction &edit);
  void PlaceShapes(const std::vector<DocumentCore::SlideShape> &shapes, bool join);
  void RemoveChosenShapes();
  void DuplicateChosenShapes();
  void OrderChosenShapes(DocumentCore::ShapeOrder order);
  void TurnChosenShapes(float degrees);
  void TypeInShape(uint32_t page, uint32_t item);
  // The shape the caret's in, on the page it's on, or -1.
  int TypedShape();
  bool ChooseTypedShape(); // Done typing: picks it up
  // The next drag draws one (again: stops).
  void DrawNewShape(const std::string &outline);
  void AddDrawnShape(const ShapeDrag &drag, bool moved);
  void AddSlidePicture(const std::filesystem::path &file);
  void AddSlideTable(uint32_t rows, uint32_t columns);
  void AddSlideChart(DocumentCore::ChartType type);
  std::vector<DocumentCore::SlideShape> DraggedShapes(const ShapeDrag &drag) const;
  static ImVec2 Steadied(ImVec2 from, ImVec2 to);
  void FinishShapeDrag(const ShapeDrag &drag, float scale);
  bool HandleShapeInput(const std::optional<PagePoint> &under, float scale);
  void HandleShapeKeys();
  void DrawShapeFrames(ImDrawList *drawList, float scale);
  void DrawShapeMenu();
  void DrawShapeOrderItems();
  void DrawSlideInsertSection();
  void DrawShapeSection();
  void FormatChosenText(const FormatFunction &edit);
  // The toolbar's style made the chosen shapes' text's; false if they have
  // none.
  bool ShowChosenStyle();
  void SetShapeLook(const DocumentCore::ShapeLook &look);
  void DrawShapeLook(const std::vector<DocumentCore::SlideShape> &chosen);
  const std::vector<uint32_t> &SlideColors(); // The current slide's theme's
  std::vector<uint32_t> m_SlideColors;
  uint32_t m_SlideColorsPage = ~0u;
  uint64_t m_SlideColorsVersion = 0;
  uint64_t m_ChosenStyleVersion = 0; // What m_FlowStyle was read at
  bool m_ChosenStyleShown = false;
  uint32_t m_ShapeFill = 0x4472C4, m_ShapeLine = 0x000000; // The buttons'
  std::map<uint32_t, std::vector<DocumentCore::SlideShape>> m_Shapes;
  uint64_t m_ShapesVersion = 0;
  std::optional<ShapeChoice> m_ShapeChoice;
  std::optional<ShapeDrag> m_ShapeDrag;
  std::string m_NewShape; // What the next drag draws; empty for nothing
  int m_HoveredShape = -1;
  uint32_t m_HoveredShapePage = 0;
  void DrawFlowPrompts(ImDrawList *drawList, float scale);
  std::map<uint32_t, std::vector<DocumentCore::FlowPrompt>> m_FlowPrompts;
  uint64_t m_FlowPromptsVersion = 0;

  // Tables (EditFeature_Tables): the cell the caret is in, the Insert
  // section's table picker, and the Table section.
  std::optional<DocumentCore::TableCell> m_FlowTable;
  void DrawFlowInsertSection();
  // The pop-ups "##table-grid" and "##chart-types", below the button that
  // opens them.
  bool PickTableSize(uint32_t &rows, uint32_t &columns);
  std::optional<DocumentCore::ChartType> PickChartType();
  void DrawTableSection();
  void FlowTableEdit(DocumentCore::TableEdit what);
  bool FlowTableTab(bool back); // Tab in a table: false if not in one
  uint32_t m_TableShading = 0xDEEAF6;
  // Pictures (EditFeature_Pictures): the one selected (its size, points),
  // and its section.
  struct FlowPicture {
    float Width = 0, Height = 0;
  };
  std::optional<FlowPicture> m_FlowPicture;
  // The chart selected (the Picture section shows its tools too), and its
  // data being edited in a table.
  std::optional<DocumentCore::ChartData> m_FlowChart;
  struct ChartEditor {
    bool Requested = false;
    std::vector<std::array<char, 64>> Series, Categories;
    std::vector<std::vector<std::array<char, 32>>> Values; // [category][series]
  } m_ChartEditor;
  char m_ChartTitle[256] = {};
  void DrawChartTools(DocumentCore::ChartData chart, const std::function<void(const DocumentCore::ChartData &)> &set,
                      const std::function<void()> &edit);
  void DrawFlowChartTools();
  void DrawGridChartSection();
  uint64_t m_GridChartShown = ~0ull; // The change its title was last read after
  void DrawChartEditor();
  void OpenChartEditor();
  // On slides: the chosen shape's, if it's a chart (page, shape, version).
  void UpdateSlideChart();
  std::optional<std::tuple<uint32_t, uint32_t, uint64_t>> m_SlideChart;
  void FlowSetChart(const DocumentCore::ChartData &data);
  bool m_KeepProportions = true;
  void DrawPictureSection();
  // Page setup and breaks for a word processor's documents.
  bool m_ShowBreaks = false; // A word processor's page and section breaks drawn
  // The page style dialog's settings, till applied.
  struct PageStyleDialog {
    bool Requested = false;
    DocumentCore::PageSetup Setup;
    DocumentCore::PageSetup Was; // As the document has it
    bool Restart = false; // Numbering starts again, at Start
    int Start = 1;
    bool Everywhere = true;
    uint64_t Version = 0; // GetChangeVersion() when it was read
  };
  PageStyleDialog m_PageStyle;
  bool ReadPageStyle();
  void ApplyShowBreaks();
  void OpenPageStyle();
  void DrawPageStyleDialog();
  void FlowInsertPicture(const std::filesystem::path &file);
  // An edit of the flowing text, through EditDocument; annotations are put
  // back on the text after it. False (with the error shown) if it failed.
  using FlowFunction =
      std::function<bool(DocumentCore::IFlowText &, bool &newStep, std::string &)>;
  bool FlowEdit(const FlowFunction &edit);
  void FlowReplace(const std::string &text, bool typing);
  void FlowMoveTo(DocumentCore::TextPosition at, bool extend, bool keepX = false);
  void FlowCaretChanged();
  std::string FlowSelectedText() const;
  // Annotations kept by the document (an e-book's) placed on its text again,
  // after its pages were laid out again.
  void RelocateKept();
  bool m_EditAvailable = false;
  std::optional<bool> m_EditRequest;
  bool m_OpenRequested = false;
  bool m_PrintRequested = false;
  bool m_NewRequested = false;
  bool m_CombineRequested = false;
  bool m_ViewAvailable = true;
  std::string m_Status;
  std::string m_Name = "document";
  std::filesystem::path m_Folder;
  FileDialog::Filter m_Format{"PDF documents", "pdf"};

  // Extracting and splitting
  bool m_ExtractRequested = false;
  bool m_SplitRequested = false;
  struct SplitSettings {
    enum Kind { EveryN, AtSelection, SinglePages } Type = EveryN;
    int Every = 1;
    char Base[256] = {};
    std::filesystem::path Folder;
  } m_Split;
  // Exporting pages as pictures or text
  bool m_ExportRequested = false;
  struct ExportSettings {
    enum Kind { PNG, JPEG, Text } Type = PNG;
    enum Range { All, Current, Selected, Typed } Which = All;
    char Pages[128] = {};
    int Dpi = 150;
    int Quality = 90;
  } m_ExportSettings;
  struct ExportJob {
    ExportSettings::Kind Type = ExportSettings::PNG;
    std::vector<uint32_t> Pages;
    size_t Next = 0;
    float Scale = 1.0f;
    int Quality = 90;
    // Pictures: one file, or one a page in Folder named Base-<page>.
    std::filesystem::path File;
    std::filesystem::path Folder;
    std::string Base;
    int Digits = 1;
    std::string Text; // Text: built up, written at the end
    bool ProgressShown = false;
  };
  std::optional<ExportJob> m_Export;
  float m_ToolbarWidths[2] = {}; // Each row's, as last drawn, to centre it
  float m_SectionsWidth = 0.0f;  // The section tabs', as last drawn
  ToolbarSection m_Section = ToolbarSection::Home;
  // Read from the document while nothing else uses it, after each edit.
  bool m_DocumentModified = false;
  bool m_DocumentCanUndo = false;
  bool m_DocumentCanRedo = false;
  // Why the last edit or save failed; empty when it worked.
  std::string m_EditError;
  // Inserting pages from a file: the dialog asking which
  bool m_InsertRequested = false;
  uint32_t m_InsertBefore = 0;
  std::filesystem::path m_InsertFolder; // Where the last one came from

  std::vector<PageText> m_Text;        // One per page
  std::vector<SearchText> m_SearchText; // One per page, built as text comes
  std::vector<DocumentCore::PageLink> m_Links;
  std::vector<DocumentCore::OutlineItem> m_Outline;
  enum class SidebarTab { Pages, Contents, Comments };
  SidebarTab m_SidebarTab = SidebarTab::Pages;
  char m_CommentFilter[128] = {};
  uint64_t m_ListHovered = 0;  // In the comments list, this frame
  uint64_t m_Flash = 0;        // Just gone to from the list, outlined
  double m_FlashUntil = 0.0;   // Until this ImGui time
  // Places to go back to: a page, and how far down it in points.
  std::vector<std::pair<uint32_t, float>> m_Back;
  struct FindState {
    bool Open = false;
    bool Focus = false; // Put the cursor in the box next frame
    char Query[256] = {};
    bool MatchCase = false;
    std::string Searched; // What Matches are for, as searched
    bool SearchedCase = false;
    std::vector<FindMatch> Matches; // In page order
    uint32_t Start = 0, Scanned = 0; // Searched pages Start.. onwards
    int Current = -1;
    bool JumpPending = false; // Show the first match found
  } m_Find;
  std::optional<TextRange> m_TextSelection;
  bool m_Selecting = false;     // The mouse button is down, choosing text
  bool m_SelectionMoved = false;
  std::optional<TextPoint> m_PressWord; // Where a drag would start choosing
  ImVec2 m_PressPos;            // Where the button went down, on screen
  const DocumentCore::PageLink *m_PressLink = nullptr;
  uint64_t m_PressMark = 0;         // A mark pressed on, while viewing
  std::optional<PagePoint> m_MenuPoint; // Where the page menu was opened
  std::vector<VisiblePage> m_Visible;  // This frame's, for the mouse
  EditTool m_Tool = EditTool::Highlight;
  uint32_t m_Color = DefaultAnnotationColor;
  uint32_t m_InkColor = DefaultInkColor;
  float m_LineWidth = 2.0f;
  uint64_t m_Selected = 0; // 0: none
  bool m_ShowAnnotations = false; // Hidden until asked for
  // The document keeps its own annotations (an e-book), which can be added
  // while viewing; shown unless hidden; saved as of this revision.
  bool m_Keeps = false;
  bool m_ShowKept = true;
  uint64_t m_KeptSaved = 0;
  // The bar of marks offered for the text just chosen while viewing.
  bool m_MarkBar = false;
  ImVec2 m_MarkBarPos;
  ImVec2 m_MarkBarSize; // As last drawn, to keep it inside the window
  ImVec2 m_EditorSize; // The comment editor's, likewise
  bool m_HasMarginNotes = false;   // Worked out each frame
  uint64_t m_HoveredAnnotation = 0; // On the page, while viewing
  std::optional<Drag> m_Drag;

  // The note being placed: only added once it has text.
  std::optional<Annotation> m_PendingNote;
  // The text editor popup
  uint64_t m_EditorId = 0; // 0: m_PendingNote
  bool m_EditorOpen = false;
  bool m_EditorRequested = false;
  bool m_EditorDelete = false;
  ImVec2 m_EditorPos;
  char m_EditorBuffer[4096] = {};

  // Forms, read after every edit
  std::vector<DocumentCore::FormField> m_FormFields;
  std::vector<DocumentCore::FormWidget> m_FormWidgets;
  // The text field being typed in, over one of its widgets.
  struct FieldEdit {
    uint32_t Widget = 0;
    std::vector<char> Buffer;
    bool Focus = true; // Take keyboard focus next frame
  };
  std::optional<FieldEdit> m_Field;
  // The choice field whose list is open, and where.
  std::optional<uint32_t> m_ChoiceField;
  int m_HoveredWidget = -1; // Under the mouse this frame, or -1

  // Text and pictures, read after every edit
  std::vector<DocumentCore::PageItem> m_PageItems;
  int m_SelectedItem = -1;
  int m_HoveredItem = -1;
  std::optional<ItemDrag> m_ItemDrag;
  std::optional<TextEdit> m_TextEdit;
  // The page text a click would turn into a text box, under the mouse.
  std::optional<TextSelection::Paragraph> m_HoverParagraph;
  uint32_t m_HoverParagraphPage = 0;
  ImVec2 m_TextEditMin, m_TextEditMax; // On screen, as last drawn
  DocumentCore::TextStyle m_TextStyle; // For new text boxes
  char m_FontFilter[64] = {};          // Typed in the font list
  // Adding a picture: where, and the dialog asking for the file
  bool m_PictureRequested = false;
  // The link editor (Insert > Link, Ctrl+K): its address, and whether to
  // open it next frame.
  char m_LinkAddress[1024] = {};
  bool m_LinkRequested = false;
  void OpenLinkEditor();
  void DrawLinkEditor();
  // Replacing, from the find bar, in text that flows.
  char m_ReplaceWith[256] = {};
  bool FlowFindFrom(DocumentCore::TextPosition from); // The next match selected
  void FlowReplaceOne();
  void FlowReplaceAll();
  std::string m_ReplaceMessage;
  // Comments and tracked changes in a word processor's documents.
  bool HasReview() const;
  void DrawReviewSection();
  void FlowGoToChange(bool next);
  void FlowResolve(bool accept, bool all);
  void DrawFlowComments(float width);
  void DrawFlowCommentEditor();
  void OpenFlowCommentEditor(int32_t index);
  static std::string UserName(); // Who changes and comments are by
  struct FlowCommentEditor {
    bool Requested = false;
    int32_t Index = -1; // The comment changed, or -1 for a new one
    char Text[4096] = {};
  } m_FlowCommentEditor;
  std::vector<DocumentCore::FlowComment> m_FlowComments;
  size_t m_FlowChangeCount = 0;
  bool m_FlowTracking = false;
  bool m_FlowAuthorSet = false;
  std::string m_ReviewMessage;
  uint32_t m_PicturePage = 0;
  ImVec2 m_PicturePoint;
  std::filesystem::path m_PictureFolder; // Where the last one came from
  ImVec2 m_ChoicePos;
  bool m_ChoiceRequested = false;

  // Redaction
  bool m_RedactRequested = false;
  void DrawRedactDialog();
  void ApplyRedactions();

  // Signing
  std::unique_ptr<SignatureDialog> m_SignatureDialog;
  std::filesystem::path m_Signature; // The chosen one's picture
  std::filesystem::path m_SignatureFolder;
  bool m_SignaturesRequested = false;
  void DrawSignatureDialog();
  void PlaceSignature(uint32_t page, ImVec2 point);

  // Recognising text
  std::unique_ptr<OcrSettings> m_OcrSettings;
  std::unique_ptr<OcrJob> m_Ocr;
  bool m_OcrRequested = false;
  void DrawOcrDialog();
  void StepOcr();      // Each frame while it runs
  void StopOcr();      // Cancels, waiting for the background thread
  void DrawOcrProgress();

  // Autosave
  uint64_t m_ContentVersion = 0; // Goes up with every document edit
  bool m_Recovered = false;
};

} // namespace Sepia
