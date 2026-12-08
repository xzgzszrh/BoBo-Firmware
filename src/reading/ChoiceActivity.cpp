#include "ChoiceActivity.h"

#include <HalDisplay.h>

#include <algorithm>
#include <utility>

ChoiceActivity::ChoiceActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title,
                               std::string message, std::vector<std::string> options, const int defaultIndex)
    : Activity("Choice", renderer, mappedInput),
      title_(std::move(title)),
      message_(std::move(message)),
      options_(std::move(options)),
      defaultIndex_(defaultIndex) {}

void ChoiceActivity::onEnter() {
  Activity::onEnter();
  const int selected = std::clamp(defaultIndex_, 0, std::max(0, static_cast<int>(options_.size()) - 1));
  page_ = options_.size() > 4 ? selected / 3 : 0;
  showPage(selected);
  requestUpdate(true);
}

void ChoiceActivity::showPage(const int selected) {
  const bool paged = options_.size() > 4;
  const int first = paged ? page_ * 3 : 0;
  const int n = std::min(paged ? 3 : 4, static_cast<int>(options_.size()) - first);
  const char* labels[4] = {};
  for (int i = 0; i < n; ++i) labels[i] = options_[first + i].c_str();
  if (paged) labels[n] = tr(STR_TOOL_MORE);
  popup_.showMessage(title_.c_str(), message_.c_str(), labels, n + paged, std::max(0, selected - first),
                     [this, first, n, paged](const int index) {
                       if (paged && index == n) {
                         nextPage_ = true;
                         return;
                       }
                       ActivityResult result{MenuResult{first + index, 0, 0}};
                       result.isCancelled = index < 0;
                       setResult(std::move(result));
                       finish();
                     });
}

void ChoiceActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (popup_.processRender(renderer, mappedInput)) return;
  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}

void ChoiceActivity::loop() {
  if (nextPage_) {
    RenderLock lock;
    page_ = (page_ + 1) % ((static_cast<int>(options_.size()) + 2) / 3);
    nextPage_ = false;
    showPage(page_ * 3);
    requestUpdate();
    return;
  }
  if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) return;
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}
