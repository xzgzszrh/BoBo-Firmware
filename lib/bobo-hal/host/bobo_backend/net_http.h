// bobo-hal host backend for <bobo/net_http.h> (PC unit tests): the firmware's own header-only HTTP code
// (freeink-sdk SecureNet SecureHttpClient.h / ResumableFetch.h) when the test puts it on the include path together
// with its Arduino and transport stand-ins (test/bobo_net_host does: a scripted server behind WiFiClient and a
// SecureClient stand-in). Nothing is defined otherwise.
#pragma once

#if __has_include(<ResumableFetch.h>)
#include <ResumableFetch.h>

#include <functional>
#include <string>

namespace bobo::net {
using TlsClient = ::freeink::SecureClient;
using HttpClient = ::freeink::SecureHttpClient;
using FetchOptions = ::freeink::FetchOptions;
using FetchSink = ::freeink::FetchSink;
using FetchResult = ::freeink::FetchResult;
inline FetchResult fetch(const std::string& startUrl, const FetchOptions& options,
                         const std::function<void(HttpClient&, bool sameOrigin)>& configure, const FetchSink& sink,
                         const HttpClient::AbortCallback& shouldAbort = nullptr) {
  return ::freeink::fetchResumable(startUrl, options, configure, sink, shouldAbort);
}
inline std::string fetchOrigin(const std::string& url) { return ::freeink::fetchOrigin(url); }
}  // namespace bobo::net
#endif
