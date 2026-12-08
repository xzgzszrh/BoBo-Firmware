#pragma once

// The one-time "下载阅读字体？" prompt: the first time the device is on Wi-Fi
// with Home in front (after onboarding), it offers the cloud library's
// recommended fonts (FontDownloadActivity on 推荐). Optional extra families
// only: the system font has its own mandatory step (SystemFontActivity).
namespace fontguide {

// The prompt has not been shown (NVS), onboarding is done, Wi-Fi (not the 4G
// link) is joined, and the card holds no extra family yet. Cheap once shown.
bool due();
// Shown (or no longer useful): never again.
void markShown();

}  // namespace fontguide
