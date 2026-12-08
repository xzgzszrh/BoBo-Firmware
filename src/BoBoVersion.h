#pragma once

// BoBoOS 发布版本。云端 OTA 只比较构建号（单调递增），版本字符串用于显示。
// 发布新固件时两项一起改，也可以用编译参数 -DBOBO_FIRMWARE_BUILD=… 覆盖。
// 2.5.0：内测 build 200，最终版 build 210。2.5.1：build 211（4.7 寸界面 ×1.12）。
// 2.5.5：build 212（应用平台 API 8、胶囊提问与应用原地更新、商店版微信读书、轻应用 SDK）。
// 2.5.6：build 214（阅读器新界面、白色立体控制中心、出版方字体、系统抗锯齿、系统动画；E39P1 的 2.5.5 已用到 213）。
// 2.5.7：build 215（Metalio Plus 待机与关机）；统一源码预览沿用此编号，不代表所有目标均已发版。
// SiFli uses the same version and build (the app store asks the catalog for &build=…&api=8 and filters with
// apps::kApiLevel and this build); its cloud OTA compares the image number instead (bobo-sifli app/SConscript
// CLOUD_DEFS: BoBoCloud.cpp's BOBO_FIRMWARE_BUILD = v19xx).
#ifndef BOBO_FIRMWARE_VERSION
#define BOBO_FIRMWARE_VERSION "2.5.7"
#endif
#ifndef BOBO_FIRMWARE_BUILD
#define BOBO_FIRMWARE_BUILD 215
#endif

// Device builds must consume the generated header. Standalone host tests default to offline.
#if defined(BOBO_CLOUD_URL) || defined(BOBO_CLOUD_HOST) || defined(BOBO_CLOUD_PORT) || \
    defined(BOBO_CLOUD_KV_NAMESPACE) || defined(BOBO_CLOUD_MEDIA_RESOLVE)
#error "Configure the device cloud via the firmware env file, not compiler flags"
#endif
#if defined(BOBO_REQUIRE_CLOUD_CONFIG) || __has_include(<BoboCloudConfig.h>)
#include <BoboCloudConfig.h>
#else
#define BOBO_CLOUD_URL ""
#define BOBO_CLOUD_HOST ""
#define BOBO_CLOUD_PORT 443
#define BOBO_CLOUD_KV_NAMESPACE "bobo-off"
#define BOBO_CLOUD_MEDIA_RESOLVE 0
#endif
