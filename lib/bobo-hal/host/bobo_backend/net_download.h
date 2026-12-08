// bobo-hal host backend for <bobo/net_download.h> (PC unit tests): the test's HttpDownloader
// (src/network/HttpDownloader.h, or a test's stand-in of that header) when it is on the include path.
#pragma once

#if __has_include(<network/HttpDownloader.h>)
#include <network/HttpDownloader.h>
namespace bobo::net {
using Downloader = ::HttpDownloader;
}  // namespace bobo::net
#endif
