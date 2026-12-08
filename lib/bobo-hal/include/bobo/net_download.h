// bobo-hal: downloads to the card and small fetches.
// Built on <bobo/net_http.h>'s fetch() rules (Range
// resume, redirects, credentials only on the starting origin); the security behaviour listed there applies.
//
// Downloader (from the backend, <bobo_backend/net_download.h>), static functions:
//   downloadToFile(url, path, progress, cancelFlag, user, password, headers, downgradeRedirects) ->
//                  Downloader::OK / HTTP_ERROR / FILE_ERROR / ABORTED / UNAUTHORIZED (401/403: the caller may
//                  refresh its credential and retry). Holds a Lease (waits 15 s for the link) and a Transfer;
//                  streams to <path>.part (no whole-file RAM buffer), replaceFile() onto path on success, removes the
//                  part file on any failure; 60 s per socket operation.
//   fetchUrl(url, onData | Stream&, user, password)  the body streamed to a callback or an Arduino Stream.
//   MIN_TLS_FREE_HEAP / MIN_TLS_MAX_ALLOC  pre-flight floor (40000 / 20000 B) a caller checks before a TLS
//                  transfer: below it the TLS session or its record buffer fails mid-stream.
// Backends
//   ESP32: src/network/HttpDownloader itself (Downloader = HttpDownloader).
//   SiFli: the same src/network/HttpDownloader.cpp compiled on the SiFli fetch()/storage backends (it only uses
//          bobo::net::fetch, bobo::net::Lease/Transfer and bobo::storage).
#pragma once

#include <bobo/hal.h>

#include <bobo_backend/net_download.h>
