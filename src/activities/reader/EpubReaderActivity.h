#pragma once

#include <Epub.h>
#include <Epub/ChapterToc.h>
#include <Epub/FootnoteEntry.h>
#include <Epub/Page.h>
#include <Epub/PageLink.h>
#include <Epub/Section.h>
#include <HalMemory.h>

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include "AaCatchUp.h"
#include "BookmarkEntry.h"
#include "ChapterPosition.h"
#include "PageTurnBackpressure.h"
#include "ReaderActivity.h"
#include "ReaderChromeUi.h"
#include "ReaderThemes.h"
#include "ReaderToolbarUi.h"
#include "WeReadReaderHighlights.h"
#include "components/OptionPopup.h"
#include "reading/ProgressSync.h"

// The reader text settings the 字体 sheet edits (EpubReaderActivity::textDraft_).
struct ReaderTextDraft {
  uint8_t fontPointSize = 0;
  uint8_t lineSpacing = 0;
  uint8_t screenMargin = 0;
  uint8_t paragraphIndentSpaces = 0;
  uint8_t paragraphSpacingLevel = 0;  // 段间距, quarter lines
  uint8_t textRuledLines = 0;         // 文字下划线
  char sdFontFamilyName[64] = {};     // CrossPointSettings::sdFontFamilyName
  // 主题与设置 / 自定义主题 (2.5.5, ReaderThemes.h).
  uint8_t paragraphAlignment = 0;
  uint8_t characterSpacing = 0;  // stored 0..4 = -2..+2 px
  uint8_t wordSpacing = 100;
  uint8_t boldText = 0;          // readerBoldText: drawn struck twice, the layout as it was
  uint8_t focusChrome = 0;       // readerFocusChrome (安静): the page footer hidden
  uint8_t theme = 0;             // readerTheme (ReaderThemes.h: 原始 安静 粗体 自定义一..三)
  uint8_t publisherFonts = 0;    // 使用出版方字体
};

// The toolbar's 更多 panel rows.
enum class MoreAction : uint8_t {
  Footnotes,
  Bookmarks,
  Community,
  NightMode,
  Light,
  Rotate,
  AutoTurn,
  GoToPercent,
  Screenshot,
  ShowQr,
  GoHome,
  DeleteCache,
  ReadingSettings,  // 设置 › 阅读
  SyncProgress,     // 同步进度: KOReader sync for a local book
  // 2.5.5 Books chrome: the ⋯ sheet also holds what the former tool bar and top band had.
  Contents,   // 目录
  Notes,      // 书签与笔记
  Theme,      // 主题与设置
  Marks,      // 微信读书: 划线想法 shown on the page (a switch)
  Cache,      // 微信读书: cache the whole book
  Shelf,      // 微信读书: on the shelf
  Shake,      // 摇一摇翻页 (a switch)
};
struct MoreItem {
  MoreAction action;
  StrId labelId;
};

class EpubReaderActivity final : public ReaderActivity {
  WeReadReaderHighlights highlights_;
  std::atomic<int> missingChapter_{-1}, missingState_{0};
  int requestedMissing_ = -1;
  bool handleMissingChapter();
  void requestMissingChapter(bool approved = false);
  mutable std::array<int, 4> communityFooter_{};
  std::optional<HighlightLocationResult> initialHighlight_;
  // The book's progress source (微信读书 cloud), null for a book that syncs nowhere.
  std::unique_ptr<reading::ProgressSync> progressSync_;
  bool progressPromptOpen_ = false;
  unsigned long progressPollAt_ = 0;
  // 已同步到云端进度: shown over the page a cloud jump landed on, then cleared.
  unsigned long cloudJumpAt_ = 0, cloudBannerAt_ = 0;
  bool cloudBannerPending_ = false;
  // From loop(): picks up cloud positions, jumps or asks.
  void pollProgressSync();
  void applyProgressTarget(const reading::ReaderTarget& target);
  void askProgressOffer(const reading::ProgressOffer& offer);
  void prewarmNextPage();
  void extendLayoutAhead();
  int chapterSelectionSpine(int spine) const;
  void applyHighlightLocation(const HighlightLocationResult& location);
  // Popular highlights (or one highlight's thoughts); myNotes: the account's own.
  void openCommunity(const WeReadCommunity::Highlight* highlight = nullptr, bool myNotes = false);
  std::shared_ptr<Epub> epub;
  std::unique_ptr<Section> section = nullptr;
  int currentSpineIndex = 0;
  int nextPageNumber = 0;
  std::optional<uint16_t> pendingPageJump;
  std::string pendingAnchor;
  int cachedSpineIndex = 0;
  int cachedChapterTotalPageCount = 0;
  std::optional<uint32_t> cachedVisibleTextOffset;
  std::optional<uint32_t> currentPageVisibleOffset;
  std::optional<uint32_t> pendingOffsetJump;
  std::string pendingHighlightQuote_;
  unsigned long lastPageTurnTime = 0UL;
  unsigned long pageTurnDuration = 0UL;
  PageTurnBackpressure turnBackpressure_;
  // [PERF] marks of the frame renderContents() draws (millis(), see ReaderPerf.h).
  uint32_t perfRefreshAt_ = 0, perfBwShownAt_ = 0, perfPrewarmMs_ = 0, perfBwRenderMs_ = 0;
  bool perfHalfRefresh_ = false;
  // How openSection() got its layout: c cached, p partial, b built, f full build.
  char perfSectionKind_ = '-';
  std::atomic<bool> slowTurnHintRequested_{false};
  std::atomic<bool> fastTurnRequested_{false};
  bool fastTurnFrame_ = false;
  bool showSlowTurnHint_ = false;
  // Grays a quick turn skipped come back once the reader is still (AaCatchUp.h). loop() owns aaCatchUp_; the
  // render task reports each render through aaShown_ (AA_SHOWN_*) at aaShownAt_, and the page renderContents()
  // showed in aaShownSpine_ / aaShownPage_ (render lock).
  static constexpr uint8_t AA_SHOWN_DONE = 1, AA_SHOWN_OWED = 2;
  AaCatchUp aaCatchUp_;
  std::atomic<uint8_t> aaShown_{0};
  std::atomic<uint32_t> aaShownAt_{0};
  int aaShownSpine_ = -1, aaShownPage_ = -1;
  // loop() -> render task: show that page again with its grays. The pass gives way once input moves
  // aaInputEpoch_ off aaRequestEpoch_.
  std::atomic<bool> aaCatchUpRequested_{false};
  std::atomic<uint32_t> aaInputEpoch_{0};
  uint32_t aaRequestEpoch_ = 0;
  bool aaCatchUpInFlight_ = false;  // loop(): asked for, its render not reported yet
  bool aaCatchUpFrame_ = false;     // render task: this render is the catch-up
  bool aaPageOwed_ = false;         // render task: the page this render shows still owes its grays
  bool aaCatchUpCancelled() const {
    return aaCatchUpFrame_ && aaInputEpoch_.load(std::memory_order_relaxed) != aaRequestEpoch_;
  }
  void foldAaShown();
  // Top of loop(): takes the render task's report; input stops a catch-up in flight.
  void trackAaCatchUp();
  // A turn or jump: the catch-up waits, a running one stops.
  void noteAaInput();
  bool catchUpAaWhenIdle();
  std::unique_ptr<Page> prefetchedPage_;
  const Section* prefetchedSection_ = nullptr;
  int prefetchedSpine_ = -1;
  int prefetchedPageIndex_ = -1;
  // Optional PSRAM only; each plane is one physical framebuffer (48 KB on Metalio).
  HalMemory::PsramBuffer grayLsb_;
  HalMemory::PsramBuffer grayMsb_;
  size_t grayPlaneBytes_ = 0;
  // 16-level text (HalDisplay::displayInk4) draws into the one ink canvas every reader shares (reserveInkCanvas).
  bool pendingManualTurnTouch = false;
  bool pendingPercentJump = false;
  float pendingSpineProgress = 0.0f;
  bool pendingScreenshot = false;
  uint8_t pageLoadRetryCount = 0;
  static constexpr uint8_t MAX_PAGE_LOAD_RETRIES = 3;
  bool skipNextButtonCheck = false;
  bool automaticPageTurnActive = false;
  bool showBookmarkMessage = false;
  bool currentPageBookmarked = false;
  int idlePrewarmSpine = -1;
  bool nextPrewarmPending_ = false;  // a page went up: warm the next one once the reader is still
  static constexpr unsigned long NEXT_PREWARM_AFTER_MS = 600;
  bool prewarmNextWhenIdle();
  int idlePrewarmPage = -1;
  unsigned long lastRenderCompleteMs = 0;
  bool bookmarkRemoved = false;
  std::vector<BookmarkEntry> cachedBookmarks;
  unsigned long bookmarkMessageTime = 0UL;

  // The reader menu: a toolbar drawn over the page. Select opens it; its tools
  // open the Contents / Text / More bottom-sheet panels.
  // Text: 主题与设置 (the sheet); Custom: 自定义主题 (a page of its own). Both edit textDraft_.
  enum class Overlay { None, Toolbar, Contents, Text, More, Custom };
  static bool editsTextDraft(const Overlay o) { return o == Overlay::Text || o == Overlay::Custom; }
  Overlay overlay = Overlay::None;
  int focusedTool = 0;  // tool bar focus / open panel: a ReaderToolbarUi::Tool
  int panelIndex = 0;   // selected row within the active panel
  // Panel list navigation: a tap steps one row, a hold jumps PANEL_HOLD_STEP rows in one go
  // (a contents list runs to hundreds of chapters). One jump per hold, not a repeat -- every
  // step repaints the panel, so repeating is bounded by the e-ink refresh anyway and reads as
  // sluggish. True once a hold has jumped, so the release that ends it is swallowed.
  static constexpr unsigned long PANEL_HOLD_MS = 1500;
  static constexpr int PANEL_HOLD_STEP = 10;
  bool panelHoldJumped = false;
  // Whether the panel draws its cursor row. Button boards always do; touch
  // boards only once a button has moved it, so a tapped row is not left inverted.
  bool panelCursorShown = false;
  // FreeInkUI chrome + tap targets for the overlay; created when it opens,
  // released when it closes.
  std::unique_ptr<ReaderToolbarUi> toolbarUi;
  // Modal option picker over the panel (same component the Settings screens
  // use), for enum rows: font size / line spacing / alignment / orientation /
  // auto page turn. Toggle rows stay one-tap toggles, as in Settings.
  OptionPopup overlayPopup;
  // True while a clean-page snapshot (renderer.storeBwBuffer) backs the open
  // overlay, letting panel->toolbar steps restore the page without a full
  // re-render. Discarded on close / whenever the page under the overlay changes.
  bool overlayPageStored = false;
  // A background build step lent the framebuffer: it came back white while the panel still shows the
  // page. Until renderBook() redraws, nothing may be painted straight onto it. Set by the loop task,
  // cleared by the render task.
  std::atomic<bool> pageBufferStale{false};
  // True while a deferred overlay chrome refresh (pushOverlayRefresh) may still
  // be running on the panel. settleOverlayRefresh() must run before the
  // framebuffer is touched or another differential refresh is pushed.
  bool overlayRefreshPending = false;
  void pushOverlayRefresh();
  void settleOverlayRefresh();
  // Automatic page-turn rates (pages per minute); index 0 is off.
  static constexpr int PAGE_TURN_RATES[] = {1, 1, 3, 6, 12};
  int autoTurnOption = 0;      // current auto page-turn rate index (More panel)
  // The next overlay render can measure its band/sheet edges on a clean page.
  bool bandsDirty_ = true;
  // The top band's 缓存 / 书架 state, read when the toolbar opens (SD scans).
  int toolbarCacheState_ = -1;
  bool toolbarOnShelf_ = false;
  void refreshToolbarBookState();
  // 加入书架 from the toolbar runs in the background; its generation, 0 = none.
  uint32_t shelfAddGeneration_ = 0;
  void pollShelfAdd();
  std::vector<MoreItem> moreItems;

  // Footnote support
  std::vector<FootnoteEntry> currentPageFootnotes;
  std::vector<PageLink> currentPageLinks;
  int currentPageLinkMarginLeft = 0;
  int currentPageLinkMarginTop = 0;
  struct SavedPosition {
    int spineIndex;
    int pageNumber;
  };
  static constexpr int MAX_FOOTNOTE_DEPTH = 3;
  SavedPosition savedPositions[MAX_FOOTNOTE_DEPTH] = {};
  int footnoteDepth = 0;
  // The back-stack outlives the reader (sleep, home) in links.bin so Back
  // still returns to where a followed link was tapped.
  void saveLinkStack() const;
  void loadLinkStack();

  uint16_t buildViewportWidth = 0;
  uint16_t buildViewportHeight = 0;
  bool partialRebuildStartFailed = false;

  int lastSavedSpineIndex = -1;
  int lastSavedPage = -1;
  int lastSavedPageCount = -1;
  // The page on screen whose position is not on the card yet. renderBook() queues it
  // (render lock held); loop() writes it once it settles or right after a chapter
  // change, the destructor before the reader closes -- never on the render path.
  struct PendingProgress {
    int spine = -1;
    int page = -1;
    int pageCount = -1;
    std::optional<uint32_t> offset;
    unsigned long queuedAt = 0;
  };
  PendingProgress pendingProgress_;
  std::atomic<bool> progressPending_{false};
  int writtenProgressSpine_ = -1;
  static constexpr unsigned long PROGRESS_SETTLE_MS = 2500;

  // Idle-time layout from loop(): first the rest of the chapter being read, then the
  // next spine item, then the previous one (turning back over a chapter start needs its
  // last page), so page and chapter turns find their pages cached. One page per
  // step under the render lock; resetSection() drops the neighbour build (a half-built
  // one is kept as a partial cache).
  std::unique_ptr<Section> aheadSection_;
  int aheadSpine_ = -1;      // spine aheadSection_ builds
  ReaderRenderSpec aheadSpec_;  // what aheadSection_ lays out with (a take-over must match the page's)
  int nextReadySpine_ = -1;  // the next spine item was found cached, or its build ran (done or failed)
  int prevReadySpine_ = -1;  // the same for the previous one
  unsigned long aheadStartedAt_ = 0;
  unsigned long aheadMaxStepMs_ = 0;
  static constexpr unsigned long IDLE_BUILD_AFTER_MS = 800;
  // One idle build step's time on the main loop, checked between parse steps; a
  // pressed key, a touch or a console command ends it at the next check. A parse step
  // that lays out a long paragraph with glyphs not seen yet still takes a few hundred ms.
  static constexpr uint32_t IDLE_BUILD_STEP_MS = 60;
  // Free internal heap a new next-item build needs to start (it brings its own parser).
  static constexpr size_t IDLE_BUILD_MIN_FREE_HEAP = 64 * 1024;
  static constexpr size_t IDLE_BUILD_MIN_MAX_ALLOC = 24 * 1024;
  // A waiting next-item build gives its parser and page buffers back below this.
  static constexpr size_t IDLE_BUILD_RELEASE_HEAP = 48 * 1024;
  void buildAheadWhenIdle();
  void queueProgress(int spineIndex, int currentPage, int pageCount);
  void flushProgress(bool force);
  bool writeProgress(const PendingProgress& progress);

  static constexpr int BUILD_PAGES_PER_CHUNK = 8;
  static constexpr int BACKGROUND_BUILD_PAGES_PER_TICK = 2;
  static constexpr size_t BACKGROUND_BUILD_MIN_FREE_HEAP = 32 * 1024;
  static constexpr size_t BACKGROUND_BUILD_MIN_MAX_ALLOC = 16 * 1024;
  // Requires the render lock; heap admission is checked separately by the build tick.
  bool backgroundBuildWanted() const;
  // buildAheadWhenIdle() would run a build step on this pass (its gates that need no state change): no turn or render
  // in the last IDLE_BUILD_AFTER_MS, no WeRead background job, the page in the framebuffer.
  bool idleBuildReady() const;
  bool buildTickHeapGate();
  bool buildHeapPaused = false;
  static constexpr size_t RENDER_MIN_FREE_HEAP = 24 * 1024;
  static constexpr int BUILD_WINDOW_AHEAD = 5;
  static constexpr int PARTIAL_REBUILD_START_MARGIN = 15;
  static constexpr int BUILD_POPUP_PAGE_THRESHOLD = 20;
  static constexpr size_t BUILD_POPUP_BYTE_THRESHOLD = 96 * 1024;
  static constexpr unsigned long BUILD_POPUP_DEADLINE_MS = 1000;
  bool buildPopupPending = false;
  void showBuildPopup();
  bool applyDeferredReposition();
  void clearDeferredReposition();
  void rememberCurrentContentOffset();
  void keepReadingPosition();
  bool saveProgress(int spineIndex, int currentPage, int pageCount);
  void jumpToPercent(int percent);
  // The progress bar: to `fraction` of the book by its bytes, as the bar is drawn (a share of the
  // file count put the thumb up to 73% away from where it landed).
  void jumpToProgress(float fraction);
  // The open chapter's contents entries and their pages, refreshed as its layout grows.
  mutable ChapterToc chapterToc_;
  // The contents entry being read: the last one starting at or before the page. -1: none.
  int currentTocIndex() const;
  // 上一章 / 下一章 and the long-press skip, by contents entry; toStartFirst (the long press): back
  // goes to the start of the entry being read before the one before it.
  bool stepChapter(int direction, bool toStartFirst);
  bool gotoTocEntry(int tocIndex);
  void runMoreAction(MoreAction action);
  // Live section position, or the values cached before a child screen
  // released the section.
  ChapterPosition chapterPosition() const;
  int bookPercentFor(const ChapterPosition& position) const;
  void openReaderMenu();
  // openPanelOnStart(): true when it opened something.
  bool runStartPanel();
  // Toolbar reader menu (see Overlay above).
  void openOverlay(Overlay target);
  void closeOverlayToPage();
  void discardOverlayPage();
  void handleOverlayInput();
  void runToolbarTool(int tool);
  void runToolbarTop(int button);
  void renderOverlay();
  std::string currentChapterTitle() const;
  // The 字体 sheet edits a draft of the text settings and only repaints
  // itself; the book is re-laid out once, when the sheet is left
  // (re-paginating a chapter takes seconds, too long to pay per tap).
  ReaderTextDraft textDraft_;
  bool textDraftDirty_ = false;
  void beginTextDraft();
  // Writes the draft into SETTINGS; false when it holds no change.
  bool storeTextDraft();
  // storeTextDraft() and re-lay the book out; true when that happened.
  bool commitTextDraft();
  // The cloud font library (download fonts); back to the 字体 sheet after.
  void openFontLibrary();
  // The cursor of the open card (a target of its last drawing; None until a button moves it on touch
  // boards), shared by every card.
  readerchrome::Hit themeFocusHit_ = readerchrome::Hit::None;
  int themeFocusIndex_ = 0;
  // Repaint the open overlay over the stored page, one FAST refresh.
  void redrawOverlay();
  // Button-cursor steps over the last drawing's targets (Up / Down by row, Left / Right along one); true
  // when the press was one of them and the overlay was repainted.
  bool stepCardFocus(bool up, bool down, bool left, bool right);
  void showOrientationPopup();
  void paintOverlayPopup();

  // 主题与设置 (Overlay::Text) and 自定义 (Overlay::Custom): one card over the lower page. Above it 主题与设置
  // has the frosted page (SETTINGS.frostedPopups, as 更多), 自定义 the live preview (EpubReaderActivityTheme.cpp).
  void renderThemeSheet(bool pageClean);
  // 小 A / 大 A black for one refresh before the step: the tap landed (themePressed_ while it is drawn).
  void flashThemeButton(readerchrome::Hit hit);
  readerchrome::Hit themePressed_ = readerchrome::Hit::None;
  void renderCustomSheet(bool pageClean);
  void handleThemeInput(const ReaderToolbarUi::Routed& routed);
  void runThemeTarget(readerchrome::Hit hit, int index, int permille, bool hold);
  // Back from the sheet to the chrome: the draft applied (the page laid out anew when it needs it).
  void closeThemeSheet();
  // Theme t: its text into the draft (previewed above the sheet), its light, night mode and page
  // turning at once.
  void pickTheme(int theme);
  void applyThemeExtras(const readerthemes::Look& look);
  // The page's own text laid out anew with the draft over the page above the sheet (y < limitY).
  void renderThemePreview(int limitY);
  bool previewShown_ = false;   // the page above shows the draft, not the stored page
  int previewFontId_ = 0;       // a face loaded for the draft's family / size (sdFontSystem.loadPreview)
  std::string previewFamily_;   // what previewFontId_ was loaded for
  uint8_t previewSize_ = 0;
  int draftFontId();
  void releasePreviewFont();
  // 自定义: the tab, the slot being edited (-1: the reader's own settings), the slot's light / night /
  // page turning as edited and its name, the draft as the sheet found it (✕ gives it back).
  int customTab_ = 0;
  int customSlot_ = -1;
  readerthemes::Look slotLook_;
  char slotName_[readerthemes::kNameMax] = {};
  ReaderTextDraft slotBackup_;
  bool slotBackupDirty_ = false;
  readerchrome::CustomModel customModel_;
  char customValues_[readerchrome::kMaxCustomRows][32] = {};
  uint8_t customIds_[readerchrome::kMaxCustomRows] = {};
  bool fontLibraryRequested_ = false;  // 更多字体 picked in the font list: opened on the next input pass
  void buildCustomModel();
  void handleCustomInput(const ReaderToolbarUi::Routed& routed);
  void runCustomTarget(readerchrome::Hit hit, int index, int permille);
  void stepCustomRow(int row, int direction);
  void toggleCustomRow(int row);
  void openCustomRow(int row);
  void segmentCustomRow(int row, int segment);
  void trackCustomRow(int row, int permille);
  void showFontPopup();
  void openSlotEditor(int slot);
  // ‹ (自定义: back to the tiles, the draft kept) / ✕ (a slot: its edits dropped) / 完成 (a slot: saved, picked).
  void closeCustom(bool keep);
  void saveAsSlot();
  void renameSlot();

  // 目录 (Overlay::Contents): a card over the frosted page (EpubReaderActivityContents.cpp).
  enum class TocLayer : uint8_t { List, Menu, Jump, Alert };
  TocLayer tocLayer_ = TocLayer::List;
  int tocTab_ = 0;                       // 0 章节, 1 书签, 2 笔记
  int tocFirst_ = 0;                     // the first item on this screen
  std::vector<uint16_t> tocStarts_;      // the first items of the screens before it
  int tocShown_ = 0;                     // items the last drawing fit
  bool tocEditing_ = false;
  std::vector<uint16_t> tocMarks_;       // 书签 in book order: cachedBookmarks indices
  std::vector<uint8_t> tocTicked_;       // 书签 editing: ticked, by tocMarks_ position
  int tocHeld_ = -1;                     // the held 书签 (tocMarks_ position) the menu is for
  int jumpPercent_ = 0;
  bool jumpTyped_ = false;               // a digit typed since the card opened: the next one appends
  bool layerFrosted_ = false;            // a layer (menu / 跳转 / confirm) is over the frosted card already
  int tocOpenTab_ = 0;                   // the tab the next openContents() starts on
  void leaveCardTo(bool pageChanged);    // close the card for a page that changed (or not) under it
  readerchrome::TocModel tocModel_;
  std::string tocText_[readerchrome::kTocRows][3];
  std::string tocTitle_, tocSubtitle_, tocPercent_, tocDelete_, jumpLands_, jumpNow_;
  void openContents();
  void renderContentsCard();
  void buildTocModel();
  int tocItemCount() const;
  void handleContentsInput(const ReaderToolbarUi::Routed& routed);
  void runContentsTarget(readerchrome::Hit hit, int index, int permille, bool hold);
  void setTocTab(int tab);
  void pageToc(int direction);
  void activateTocRow(int row, bool hold);
  void gotoBookmark(const BookmarkEntry& mark);
  void deleteTickedBookmarks();
  void renameBookmark(int position);
  void openJump();
  int tocEntryAt(float bookFraction) const;

  // 更多 (Overlay::More): a card over the frosted page.
  readerchrome::MoreModel moreModel_;
  void buildMoreModel();
  void handleMoreInput(const ReaderToolbarUi::Routed& routed);
  void runMoreTarget(readerchrome::Hit hit, int index);

  // Frosted backdrop: the stored clean page, frosted, under a card (ui::frost). False: no memory or
  // switched off; the card then sits over the page as it is.
  bool frostBackdrop();
  bool frostedCard() const {
    return overlay == Overlay::Contents || overlay == Overlay::More || overlay == Overlay::Text;
  }
  bool frostShown_ = false;     // the glass shows a frosted backdrop (leaving it needs a HALF refresh)
  bool backdropDirty_ = true;   // the framebuffer holds the clean page: a frosted card frosts it first
  bool overlayHalf_ = false;    // the next overlay push is a HALF refresh (the whole backdrop changed)
  // Repaint the open overlay from the clean page (backdrop and all), one refresh.
  void repaintOverlayFromPage();
  // Confirm released after a hold: the button boards' long press.
  bool confirmHeld() const;
  // Persist the reader text settings, (re)load the selected SD font, and
  // re-paginate the current chapter so changes apply without re-opening the book.
  void applyReaderTextSettings();
  // 更多: its rows (what this book offers) and what one does.
  void buildMoreActions();
  void activateMore(MoreAction action);
  void openFootnoteSelect(bool reopenMenuOnCancel);
  unsigned long confirmLongPressThreshold() const;
  void toggleAutoPageTurn(uint8_t selectedPageTurnOption);
  void loadCachedBookmarks();
  void addBookmark();
  // addBookmark() plus the added/removed confirmation popup.
  void toggleBookmarkWithMessage();
  void updateBookmarkFlag();
  // Drops the laid-out section and any page prefetched from it.
  void resetSection();

  void navigateToHref(const std::string& href, bool savePosition = false);
  void restoreSavedPosition();

  // Loads or builds the current spine item's section and resolves the pending
  // jump onto it; false after a build failure (error already shown).
  bool openSection(const ReaderRenderSpec& renderSpec);
  // Builds a partial / still-building section until it covers the current page.
  bool buildToCurrentPage(const ReaderRenderSpec& renderSpec);
  void showBuildError();
  void renderContents(std::unique_ptr<Page> page, int orientedMarginTop, int orientedMarginRight,
                      int orientedMarginBottom, int orientedMarginLeft);
  void renderStatusBar() const;
  void applyOrientation(uint8_t orientation);
  void applyInitialOrientation() override;
  // The orientation the current layout was built for. The control center's
  // orientation tile can move SETTINGS.orientation while this reader sits on
  // the activity stack, and Pop restores it without onEnter(), so the drift has
  // to be noticed here rather than assumed away.
  uint8_t appliedOrientation = 0;

  int grantPercent() const override {
    const auto position = chapterPosition();
    return isAtEndOfBook() ? 100 : epub && epub->getBookSize() && position.hasTotal() ? bookPercentFor(position) : -1;
  }
  bool loadBook() override;
  std::string getBookTitle() const override { return epub ? epub->getTitle() : ""; }
  std::string getBookAuthor() const override { return epub ? epub->getAuthor() : ""; }
  std::string getBookThumbBmpPath() const override;
  std::string statsBookKey() const override {
    return highlights_.bookId().empty() ? ReaderActivity::statsBookKey()
                                        : readingstats::bookKeyForWeRead(highlights_.bookId().c_str());
  }
  void renderBook() override;
  void onEndOfBookRendered() override;

 public:
  // 2.5.5 MEM4 (SiFli): takes the ink canvas every reader shares now - at boot, before the fonts and the first book
  // fragment PSRAM. A later page reuses it; without this call the first 16-level page takes it.
  static void reserveInkCanvas(GfxRenderer& renderer);
  // BoBo阅读's book page (目录 / 笔记): the next reader opened on `path` shows
  // this panel over its first page. A panel the book cannot show is dropped.
  enum class StartPanel : uint8_t { None, Contents, Bookmarks };
  static void openPanelOnStart(const std::string& path, StartPanel panel);

  explicit EpubReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string bookPath,
                              bool allowFastInitialRefresh)
      : ReaderActivity("EpubReader", renderer, mappedInput, std::move(bookPath), allowFastInitialRefresh) {}
  ~EpubReaderActivity() override;
  bool isReadingTextVisible() const override { return !borrowed() && overlay == Overlay::None && missingChapter_.load() < 0; }
  void setInitialHighlightLocation(HighlightLocationResult location) { initialHighlight_ = location; }

  void loop() override;

  bool pageTurn(bool isForward) override;
  bool skipPages(int amount) override;
  bool isAtEndOfBook() const override;
  void onReturnFromEndOfBook() override;

  bool skipLoopDelay() override;

  ScreenshotInfo getScreenshotInfo() const override;
};
