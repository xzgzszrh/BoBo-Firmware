// bobo-hal ESP32 backend for <bobo/net_download.h>: Downloader is the firmware's HttpDownloader
// (src/network/HttpDownloader, over SecureNet's fetchResumable), unchanged. Included at the end of
// <bobo/net_download.h>; reaches a src/ header, so firmware sources only.
#pragma once

#include <network/HttpDownloader.h>

#include <type_traits>

namespace bobo::net {
using Downloader = ::HttpDownloader;
}  // namespace bobo::net

static_assert(std::is_same_v<bobo::net::Downloader, HttpDownloader>, "Downloader is HttpDownloader");
