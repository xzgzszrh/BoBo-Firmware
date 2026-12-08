#pragma once

#include <ComicBook.h>
#include <ComicPageDecoder.h>
#include <HalMemory.h>

#include <atomic>
#include <memory>
#include <string>

#include "ComicPageCache.h"
#include "ReaderActivity.h"
#include "ReaderChromeUi.h"
#include "ReaderToolbarUi.h"

// Comic books (lib/Comic): a .cbz or a folder of images, one image per page,
// fitted to the screen in four grays (the reader's image-page sequence: B/W
// base, then the gray planes) or black and white (a fast refresh). The next
// page decodes in the background (ComicPageCache). Opened by
// ReaderActivity::create through the normal open-book route; the place, the
// tone and the rotation are kept in the book's progress.bin
// (reading/ComicBooks.h); reading time goes to 阅读统计 like any book.
//
// The menu is the EPUB reader's (ReaderChromeUi): a tap on the page's
// centre (or Confirm) puts the chrome over the page -- ✕ and the title over "12 / 214" on top, 跳转 /
// the track over the pages / ⋯ below. 跳转 and ⋯ open a card over the frosted page: 跳转到 (a page
// number on the keypad) and 更多 (灰阶显示, 从右往左翻页, 旋转 90°, 回到第一页).
class ComicReaderActivity final : public ReaderActivity {
 public:
  ComicReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string path,
                      bool allowFastInitialRefresh);
  ~ComicReaderActivity() override;

  void loop() override;
  void onExit() override;
  ScreenshotInfo getScreenshotInfo() const override;
  // 阅读统计 counts while a page is on screen (main.cpp readingstats::tick), not under the chrome or a card.
  bool isReadingTextVisible() const override {
    return !borrowed() && book_ && firstPageShown() && overlay_ == Overlay::None;
  }

 protected:
  int grantPercent() const override {
    return isAtEndOfBook() ? 100 : (book_ && pageCount_ > 0 ? int(int64_t(currentPage_) * 100 / pageCount_) : -1);
  }
  bool loadBook() override;
  std::string getBookTitle() const override;
  std::string getBookThumbBmpPath() const override;
  bool pageTurn(bool isForward) override;
  bool skipPages(int amount) override;
  bool isAtEndOfBook() const override;
  void onReturnFromEndOfBook() override;
  void onEndOfBookRendered() override;
  void renderBook() override;
  void applyInitialOrientation() override;

 private:
  // The chrome over the page, or a card over the frosted page.
  enum class Overlay : uint8_t { None, Chrome, Jump, More };
  // 更多's rows.
  enum class MoreAction : uint8_t { Tone, Rtl, Rotate, FirstPage };

  comic::Tone tone() const;
  void applyOrientation();
  void reconfigure();
  void pagePosition(const comic::PageRaster& raster, int& x, int& y) const;
  void show(const comic::PageRaster& raster);
  // The page into the framebuffer, no refresh: its B/W base, or ordered-dithered (a backdrop: what the
  // grays look like in black and white).
  void paintPage(const comic::PageRaster& raster, bool dithered);
  void grayPass(const comic::PageRaster& raster, int x, int y);
  void drawPageNumber(const comic::PageRaster& raster, int x, int y);
  void showError();
  void noteMoved(int direction);
  void saveProgress(bool finished = false);
  // A page of the book, 0-based: from the overlay (the chrome's track, 跳转到, 回到第一页).
  void goToPage(int page);
  int pageAtPermille(int permille) const;
  int pagePermille(int page) const;

  // --- The overlay (ComicReaderActivity.cpp, after the page code) ---
  void openOverlay(Overlay target);
  // Back on the page as it was: the stored page (black and white) or the page shown again (its grays);
  // HALF after a frosted card.
  void closeOverlay();
  // Leave the overlay for a page that changes under it (a jump, the tone, the rotation): drawn anew.
  void leaveOverlay();
  void dropOverlayState();
  void discardOverlayPage();
  void pushOverlayRefresh();
  void settleOverlayRefresh();
  // The clean page back in the framebuffer for the overlay: the stored copy, or (a gray page whose glass
  // is about to change all over) the page dithered, stored as the new clean page. True when the page was
  // painted anew (the push is then a HALF).
  bool restoreCleanPage(bool wholeGlass);
  bool frostBackdrop();
  void renderOverlay();
  void redrawOverlay();
  void handleOverlayInput();
  void handleChromeInput(const ReaderToolbarUi::Routed& routed);
  void runChromeButton(int focus);
  void runCardTarget(readerchrome::Hit hit, int index, int permille);
  bool stepCardFocus(bool up, bool down, bool left, bool right);
  void buildMoreRows();
  void activateMore(MoreAction action);
  void jumpKey(int key);

  std::unique_ptr<comic::ComicBook> book_;
  ComicPageCache cache_;
  HalMemory::PsramBuffer plane_;  // one gray plane, for the panels that take strips
  size_t planeBytes_ = 0;
  // The viewable area pages are fitted into (inside the bezel).
  int boxX_ = 0, boxY_ = 0, boxW_ = 0, boxH_ = 0;
  int pageCount_ = 0;
  int currentPage_ = 0;
  int direction_ = 1;
  uint8_t flags_ = 0;
  uint8_t appliedOrientation_ = 0;
  bool grayOnPanel_ = false;
  bool pageGray_ = false;  // the page on screen has gray planes (closing the overlay shows it again)
  bool progressDirty_ = false;
  uint32_t movedAt_ = 0;

  // Set and left by the loop task under the RenderLock; the render task draws it over a page it renders.
  Overlay overlay_ = Overlay::None;
  // The render task drew a page it cannot put the overlay over (the end page, an error): the loop drops it.
  std::atomic<bool> overlayLost_{false};
  std::unique_ptr<ReaderToolbarUi> toolbarUi_;  // tap targets and touch routing, only while open
  bool overlayPageStored_ = false;  // the renderer holds the clean page (storeBwBuffer)
  bool storedDithered_ = false;     // ... a gray page dithered (the glass shows it so after a HALF)
  bool overlayRefreshPending_ = false;
  bool overlayHalf_ = false;   // the next overlay push is a HALF refresh (the whole backdrop changed)
  bool frostShown_ = false;    // the glass shows a frosted backdrop (leaving it needs a HALF refresh)
  bool backdropDirty_ = true;  // the framebuffer holds the clean page: a card frosts it first
  bool bandsDirty_ = true;     // the chrome measures its band edges on the clean page
  bool cursorShown_ = false;   // the button cursor (button boards from the start)
  int chromeFocus_ = 2;        // the chrome's cursor: 0 ✕, 2 跳转, 3 ⋯ (readerchrome::ChromeModel::focus)
  readerchrome::Hit focusHit_ = readerchrome::Hit::None;  // a card's cursor
  int focusIndex_ = 0;
  int jumpPage_ = 1;  // 跳转到: the page typed (1-based; 0 after 清空)
  bool jumpTyped_ = false;
  static constexpr int kMoreActions = 4;
  MoreAction moreRows_[kMoreActions] = {};
  int moreRowCount_ = 0;
  readerchrome::MoreModel moreModel_;  // ~0.4 KB: off the stack
};
