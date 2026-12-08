// <img>/<image> handling: resolves the source, probes its dimensions (deferring
// extraction to first render), sizes it from CSS and places an ImageBlock, or
// falls back to the alt text.
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <string>

#include "ChapterHtmlSlimParser.h"
#include "Epub.h"
#include "Epub/Page.h"
#include "Epub/converters/ImageDecoderFactory.h"
#include "Epub/converters/ImageDimsProbe.h"
#include "Epub/converters/ImageToFramebufferDecoder.h"
#include <bobo/time.h>
namespace {
// Display size for an image of intrinsic size `dims`: CSS width/height when set (percentages
// resolve against the container width / viewport height), otherwise the intrinsic size scaled
// down to fit. The aspect ratio is preserved whenever a dimension has to be clamped.
void computeImageDisplaySize(const ImageDimensions& dims, const CssStyle& imgStyle, const float emSize,
                             const int containerWidth, const int viewportHeight, int& displayWidth,
                             int& displayHeight) {
  const bool hasCssHeight = imgStyle.hasImageHeight();
  const bool hasCssWidth = imgStyle.hasImageWidth();

  if (hasCssHeight && hasCssWidth && dims.width > 0 && dims.height > 0) {
    // Both CSS height and width set: resolve both, then clamp to viewport preserving requested ratio
    displayHeight = static_cast<int>(imgStyle.imageHeight.toPixels(emSize, static_cast<float>(viewportHeight)) + 0.5f);
    displayWidth = static_cast<int>(imgStyle.imageWidth.toPixels(emSize, static_cast<float>(containerWidth)) + 0.5f);
    if (displayHeight < 1) displayHeight = 1;
    if (displayWidth < 1) displayWidth = 1;
    if (displayWidth > containerWidth || displayHeight > viewportHeight) {
      float scaleX = (displayWidth > containerWidth) ? static_cast<float>(containerWidth) / displayWidth : 1.0f;
      float scaleY = (displayHeight > viewportHeight) ? static_cast<float>(viewportHeight) / displayHeight : 1.0f;
      float scale = (scaleX < scaleY) ? scaleX : scaleY;
      displayWidth = static_cast<int>(displayWidth * scale + 0.5f);
      displayHeight = static_cast<int>(displayHeight * scale + 0.5f);
      if (displayWidth < 1) displayWidth = 1;
      if (displayHeight < 1) displayHeight = 1;
    }
    LOG_DBG("EHP", "Display size from CSS height+width: %dx%d", displayWidth, displayHeight);
  } else if (hasCssHeight && !hasCssWidth && dims.width > 0 && dims.height > 0) {
    // Use CSS height (resolve % against viewport height) and derive width from aspect ratio
    displayHeight = static_cast<int>(imgStyle.imageHeight.toPixels(emSize, static_cast<float>(viewportHeight)) + 0.5f);
    if (displayHeight < 1) displayHeight = 1;
    displayWidth = static_cast<int>(displayHeight * (static_cast<float>(dims.width) / dims.height) + 0.5f);
    if (displayHeight > viewportHeight) {
      displayHeight = viewportHeight;
      // Rescale width to preserve aspect ratio when height is clamped
      displayWidth = static_cast<int>(displayHeight * (static_cast<float>(dims.width) / dims.height) + 0.5f);
      if (displayWidth < 1) displayWidth = 1;
    }
    if (displayWidth > containerWidth) {
      displayWidth = containerWidth;
      // Rescale height to preserve aspect ratio when width is clamped
      displayHeight = static_cast<int>(displayWidth * (static_cast<float>(dims.height) / dims.width) + 0.5f);
      if (displayHeight < 1) displayHeight = 1;
    }
    if (displayWidth < 1) displayWidth = 1;
    LOG_DBG("EHP", "Display size from CSS height: %dx%d", displayWidth, displayHeight);
  } else if (hasCssWidth && !hasCssHeight && dims.width > 0 && dims.height > 0) {
    // Use CSS width (resolve % against container width) and derive height from aspect ratio
    displayWidth = static_cast<int>(imgStyle.imageWidth.toPixels(emSize, static_cast<float>(containerWidth)) + 0.5f);
    if (displayWidth > containerWidth) displayWidth = containerWidth;
    if (displayWidth < 1) displayWidth = 1;
    displayHeight = static_cast<int>(displayWidth * (static_cast<float>(dims.height) / dims.width) + 0.5f);
    if (displayHeight > viewportHeight) {
      displayHeight = viewportHeight;
      // Rescale width to preserve aspect ratio when height is clamped
      displayWidth = static_cast<int>(displayHeight * (static_cast<float>(dims.width) / dims.height) + 0.5f);
      if (displayWidth < 1) displayWidth = 1;
    }
    if (displayHeight < 1) displayHeight = 1;
    LOG_DBG("EHP", "Display size from CSS width: %dx%d", displayWidth, displayHeight);
  } else {
    // Scale to fit container while maintaining aspect ratio
    int maxWidth = containerWidth;
    int maxHeight = viewportHeight;
    float scaleX = (dims.width > maxWidth) ? (float)maxWidth / dims.width : 1.0f;
    float scaleY = (dims.height > maxHeight) ? (float)maxHeight / dims.height : 1.0f;
    float scale = (scaleX < scaleY) ? scaleX : scaleY;
    if (scale > 1.0f) scale = 1.0f;

    displayWidth = (int)(dims.width * scale);
    displayHeight = (int)(dims.height * scale);
    LOG_DBG("EHP", "Display size: %dx%d (scale %.2f)", displayWidth, displayHeight, scale);
  }
}
}  // namespace

bool ChapterHtmlSlimParser::handleImageElement(const XML_Char** atts, const CssStyle& cssStyle,
                                               const BlockStyle& centeredBlockStyle) {
  // No attributes at all: not handled here; startElement continues as for any other tag.
  if (atts == nullptr) {
    return false;
  }
  ++layoutWork_;  // a probe (ZIP lookup, partial inflate): a place for a background step to pause

  std::string src;
  std::string alt;
  for (int i = 0; atts[i]; i += 2) {
    if (strcmp(atts[i], "src") == 0) {
      src = atts[i + 1];
    } else if (src.empty() && (strcmp(atts[i], "href") == 0 || strcmp(atts[i], "xlink:href") == 0)) {
      src = atts[i + 1];
    } else if (strcmp(atts[i], "alt") == 0) {
      alt = atts[i + 1];
    }
  }

  const size_t fragmentPos = src.find('#');
  if (fragmentPos != std::string::npos) {
    src.resize(fragmentPos);
  }
  // An absolute image URL (WeRead chapters reference their CDN) resolves to
  // a locally cached copy named after the URL's file name; a CDN query such
  // as "?imageView2/..." would hide the extension the decoder is chosen by.
  if (src.starts_with("http://") || src.starts_with("https://") || src.starts_with("//")) {
    const size_t queryPos = src.find('?');
    if (queryPos != std::string::npos) src.resize(queryPos);
  }

  // imageRendering: 0=display, 1=placeholder (alt text only), 2=suppress entirely
  if (imageRendering == 2) {
    skipUntilDepth = depth;
    depth += 1;
    return true;
  }

  if (!src.empty() && imageRendering != 1) {
    LOG_DBG("EHP", "Found image: src=%s", src.c_str());

    // Resolve the image path relative to the HTML file
    std::string resolvedPath = FsHelpers::normalisePath(FsHelpers::decodeUriEscapes(contentBase + src));

    if (ImageDecoderFactory::isFormatSupported(resolvedPath)) {
      // Create a unique filename for the cached image
      std::string ext;
      size_t extPos = resolvedPath.rfind('.');
      if (extPos != std::string::npos) {
        ext = resolvedPath.substr(extPos);
      }
      std::string cachedImagePath = imageBasePath + std::to_string(imageCounter++) + ext;

      // Probe the dimensions from the entry's first bytes (early-aborted
      // inflate, a few KB) instead of extracting the whole image now —
      // extraction is deferred to the first render of the page (see
      // ImageBlock's lazy extractor). This is what keeps first-open of an
      // image-heavy chapter from stalling for seconds per image.
      ImageDimensions dims = {0, 0};
      ImageDimsProbe headerProbe;
      epub->readItemContentsToStream(resolvedPath, headerProbe, 1024, /*allowEarlyStop=*/true);
      bool gotDimensions = headerProbe.getDimensions(dims);

      if (!gotDimensions) {
        // Retry with framebuffer scratch when the heap cannot fit the inflate window.
        GfxRenderer::FrameBufferLoan probeLoan(renderer);
        ImageDimsProbe retryProbe;
        epub->readItemContentsToStream(resolvedPath, retryProbe, 1024, /*allowEarlyStop=*/true);
        gotDimensions = retryProbe.getDimensions(dims);
      }

      if (!gotDimensions) {
        // No header within the stream (rare) — fall back to extracting the
        // whole image and probing the file. That can take seconds, so
        // surface the indexing popup first (single-shot per parser).
        if (popupFn && !imagePopupFired) {
          imagePopupFired = true;
          popupFn();
        }
        bobo::storage::File cachedImageFile;
        bool extractSuccess = false;
        if (bobo::storage::openFileForWrite("EHP", cachedImagePath, cachedImageFile)) {
          {
            // Same 32 KB inflate window as the probe; the popup is already up.
            GfxRenderer::FrameBufferLoan extractLoan(renderer);
            extractSuccess = epub->readItemContentsToStream(resolvedPath, cachedImageFile, 4096);
          }
          cachedImageFile.flush();
          cachedImageFile.close();
        }
        if (extractSuccess) {
          // Retry to absorb SD-card sync latency on slow cards, and to close
          // the silent-drop bug where a single getDimensions failure was fatal.
          ImageToFramebufferDecoder* decoder = ImageDecoderFactory::getDecoder(cachedImagePath);
          for (int attempt = 0; attempt < 3 && !gotDimensions; attempt++) {
            if (attempt > 0) {
              bobo::time::delay(50);  // Give a slow SD card time to finish syncing before retrying
            }
            gotDimensions = decoder && decoder->getDimensions(cachedImagePath, dims);
          }
        } else {
          LOG_ERR("EHP", "Failed to extract image");
        }
      }

      if (gotDimensions) {
        LOG_DBG("EHP", "Image dimensions: %dx%d", dims.width, dims.height);

        // Compute effective container width for percentage-based image sizes.
        // If the image is inside a block with horizontal margins/padding (e.g.
        // <div style="margin: 1em 40%">), percentage widths like width:100%
        // should resolve against the container width, not the full viewport.
        int containerWidth = viewportWidth;
        if (currentTextBlock) {
          const int inset = currentTextBlock->getBlockStyle().totalHorizontalInset();
          if (inset > 0 && inset < viewportWidth) {
            containerWidth = viewportWidth - inset;
          }
        }

        int displayWidth = 0;
        int displayHeight = 0;
        const float emSize = static_cast<float>(renderer.getFontAscenderSize(fontId));
        computeImageDisplaySize(dims, cssStyle, emSize, containerWidth, viewportHeight, displayWidth, displayHeight);

        // Flush any pending text block so it appears before the image
        if (partWordBufferIndex > 0) {
          flushPartWordBuffer();
        }
        if (currentTextBlock && !currentTextBlock->isEmpty()) {
          const BlockStyle parentBlockStyle = currentTextBlock->getBlockStyle();
          startNewTextBlock(parentBlockStyle);
        }

        // Apply vertical margins from the container to the image.
        // Top margin lives on the empty text block (deposited via vertical merge
        // in startNewTextBlock). Bottom margin was stripped by withoutBottom() for
        // deferred application at element close, so read it from the stack.
        int16_t imageMarginTop = 0;
        int16_t imageMarginBottom = 0;
        if (currentTextBlock && currentTextBlock->isEmpty()) {
          const auto& bs = currentTextBlock->getBlockStyle();
          imageMarginTop = bs.topInset();
          if (blockStyleStack.size() > 1) {
            imageMarginBottom = blockStyleStack.back().bottomInset();
          }
        }

        // A contents entry opening on this image starts its page.
        if (breakBeforeBlock_) {
          breakBeforeBlock_ = false;
          breakPageBefore();
        }
        // Create page for image - only break if image won't fit remaining space
        if (currentPage && !currentPage->elements.empty() &&
            (currentPageNextY + imageMarginTop + displayHeight + imageMarginBottom > viewportHeight)) {
          completePageFn(std::move(currentPage), xpathParagraphIndex, xpathListItemIndex, currentPageVisibleOffset);
          completedPageCount++;
          currentPage.reset(new (std::nothrow) Page());
          if (!currentPage) {
            LOG_ERR("EHP", "Failed to create new page");
            return true;
          }
          currentPageNextY = 0;
          currentPageVisibleOffsetSet = false;
        } else if (!currentPage) {
          currentPage.reset(new (std::nothrow) Page());
          if (!currentPage) {
            LOG_ERR("EHP", "Failed to create initial page");
            return true;
          }
          currentPageNextY = 0;
          currentPageVisibleOffsetSet = false;
        }

        // Apply top margin from container block. Clamp it so the image never
        // overflows the page bottom: a full-viewport-height image leaves no room
        // for the margin, and the break above only fires on non-empty pages, so a
        // fresh page would otherwise place the image at y=marginTop and run
        // marginTop pixels past viewportHeight. A large bottom reserve (status
        // bar / big screen margin) absorbs that overflow silently, but with a
        // thin reserve it crosses the physical screen edge and fails
        // ImageBlock::render's bounds check, dropping the image entirely.
        if (currentPageNextY + imageMarginTop + displayHeight > viewportHeight) {
          const int room = viewportHeight - displayHeight - currentPageNextY;
          imageMarginTop = static_cast<int16_t>(room > 0 ? room : 0);
        }
        currentPageNextY += imageMarginTop;

        auto imageBlock = makeUniqueNoThrow<ImageBlock>(cachedImagePath, resolvedPath, displayWidth, displayHeight);
        if (!imageBlock) {
          LOG_ERR("EHP", "Failed to create ImageBlock");
          // upstream 3c42dfde (#4472): fail the build and keep depth balanced for endElement().
          layoutOom = true;
          depth += 1;
          return true;
        }
        int xPos = (viewportWidth - displayWidth) / 2;
        const int16_t imageY = currentPageNextY;
        auto pageImage = makeUniqueNoThrow<PageImage>(std::move(imageBlock), xPos, currentPageNextY);
        if (!pageImage) {
          LOG_ERR("EHP", "Failed to create PageImage");
          layoutOom = true;  // upstream 3c42dfde (#4472), as above
          depth += 1;
          return true;
        }
        currentPage->elements.push_back(std::move(pageImage));
        setCurrentPageVisibleOffset(visibleTextOffset);
        currentPageNextY += displayHeight + imageMarginBottom;
        // Inside a link the image is what to tap (多看-style note icons, illustration links); the
        // link is listed with the page's notes (endElement).
        if (insideFootnoteLink && currentFootnote.href[0] != '\0') {
          currentPage->addLink(currentFootnote.href, static_cast<int16_t>(xPos), imageY,
                               static_cast<int16_t>(displayWidth), static_cast<int16_t>(displayHeight));
          footnoteLinkHasImage_ = true;
        }
        // Ids on the image, or waiting for the empty block it took the place of: the image's page.
        flushPendingAnchor();
        placeAnchorsHere();

        // The image consumed the empty block's accumulated vertical spacing.
        // Reset the block so the Vertical merge in startNewTextBlock doesn't
        // re-apply the same margins to the next text paragraph.
        if (currentTextBlock && currentTextBlock->isEmpty()) {
          BlockStyle resetStyle;
          resetStyle.alignment = (paragraphAlignment == static_cast<uint8_t>(CssTextAlign::None))
                                     ? CssTextAlign::Justify
                                     : static_cast<CssTextAlign>(paragraphAlignment);
          currentTextBlock->setBlockStyle(resetStyle);
        }

        depth += 1;
        return true;
      }

      LOG_ERR("EHP", "Failed to get image dimensions");
      bobo::storage::remove(cachedImagePath.c_str());
    }  // isFormatSupported
  }

  // Fallback to alt text if image processing fails
  if (!alt.empty()) {
    alt = "[Image: " + alt + "]";
    startNewTextBlock(blockStyleStack.back()
                          .getCombinedBlockStyle(centeredBlockStyle, BlockStyle::CombineAxis::Horizontal)
                          .withoutBottom());
    italicUntilDepth = std::min(italicUntilDepth, depth);
    depth += 1;
    syntheticCharacterData = true;
    characterData(this, alt.c_str(), alt.length());
    syntheticCharacterData = false;
    // Skip any child content (skip until parent as we pre-advanced depth above)
    skipUntilDepth = depth - 1;
    return true;
  }

  // No alt text, skip
  skipUntilDepth = depth;
  depth += 1;
  return true;
}
