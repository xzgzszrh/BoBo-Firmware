#include "WeReadClient.h"
#include <bobo/time.h>
#ifdef ENABLE_CHINESE_VERSION

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <SdPaths.h>
#include <StreamingJsonParser.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../../src/activities/weread/WeReadNativeRead.h"
#include "../../../src/activities/weread/WeReadSkillClient.h"
#include "WeReadClientInternal.h"

namespace WeReadClient {
namespace {

constexpr const char* kHost = "https://weread.qq.com";

enum class SimpleField : uint8_t {
  None,
  Uid,
  Succeed,
  Vid,
  Token,
  LogicCode,
  LoginCode,
  Success,
};

struct SimpleJsonContext {
  StreamingJsonParser* parser = nullptr;
  SimpleField field = SimpleField::None;
  char uid[128] = {};
  char vid[128] = {};
  char token[384] = {};
  char logicCode[64] = {};
  char loginCode[128] = {};
  bool succeed = false;
  bool rootClosed = false;
  int depth = 0;
};

void simpleKey(void* raw, const char* key, size_t) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  if (strcmp(key, "uid") == 0) {
    ctx.field = SimpleField::Uid;
  } else if (strcmp(key, "succeed") == 0) {
    ctx.field = SimpleField::Succeed;
  } else if (strcmp(key, "webLoginVid") == 0 || strcmp(key, "vid") == 0 || strcmp(key, "userVid") == 0 ||
             strcmp(key, "user_vid") == 0) {
    ctx.field = SimpleField::Vid;
  } else if ((strcmp(key, "accessToken") == 0 || strcmp(key, "skey") == 0)) {
    ctx.field = SimpleField::Token;
  } else if (strcmp(key, "code") == 0 || strcmp(key, "webLoginCode") == 0) {
    ctx.field = SimpleField::LoginCode;
  } else if (strcmp(key, "logicCode") == 0) {
    ctx.field = SimpleField::LogicCode;
  } else if (strcmp(key, "succ") == 0) {
    ctx.field = SimpleField::Success;
  } else {
    ctx.field = SimpleField::None;
  }
}

void simpleString(void* raw, const char* value, const size_t len) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  switch (ctx.field) {
    case SimpleField::Uid:
      copyDecoded(value, len, ctx.uid, sizeof(ctx.uid));
      break;
    case SimpleField::Vid:
      copyDecoded(value, len, ctx.vid, sizeof(ctx.vid));
      break;
    case SimpleField::Token:
      copyDecoded(value, len, ctx.token, sizeof(ctx.token));
      break;
    case SimpleField::LoginCode:
      copyDecoded(value, len, ctx.loginCode, sizeof(ctx.loginCode));
      break;
    case SimpleField::LogicCode:
      copyDecoded(value, len, ctx.logicCode, sizeof(ctx.logicCode));
      break;
    case SimpleField::Succeed:
    case SimpleField::Success:
      ctx.succeed = strcmp(value, "1") == 0 || strcmp(value, "true") == 0;
      break;
    case SimpleField::None:
      break;
  }
  ctx.field = SimpleField::None;
}

void simpleNumber(void* raw, const char* value, const size_t len) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  if (ctx.field == SimpleField::LoginCode) {
    copyDecoded(value, len, ctx.loginCode, sizeof(ctx.loginCode));
  } else if (ctx.field == SimpleField::Uid) {
    copyDecoded(value, len, ctx.uid, sizeof(ctx.uid));
  } else if (ctx.field == SimpleField::Vid) {
    copyDecoded(value, len, ctx.vid, sizeof(ctx.vid));
  } else if (ctx.field == SimpleField::Succeed || ctx.field == SimpleField::Success) {
    ctx.succeed = atoi(value) != 0;
  }
  ctx.field = SimpleField::None;
}

void simpleBool(void* raw, const bool value) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  if (ctx.field == SimpleField::Succeed || ctx.field == SimpleField::Success) ctx.succeed = value;
  ctx.field = SimpleField::None;
}

void simpleObjectStart(void* raw) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  ++ctx.depth;
  ctx.field = SimpleField::None;
}

void simpleObjectEnd(void* raw) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  if (ctx.depth == 1) ctx.rootClosed = true;
  if (ctx.depth > 0) --ctx.depth;
  ctx.field = SimpleField::None;
}

void simpleArrayStart(void* raw) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  ++ctx.depth;
  ctx.field = SimpleField::None;
}

void simpleArrayEnd(void* raw) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  if (ctx.depth > 0) --ctx.depth;
  ctx.field = SimpleField::None;
}

JsonCallbacks simpleCallbacks(SimpleJsonContext* ctx) {
  return {ctx,     simpleKey,         simpleString,    simpleNumber,     simpleBool,
          nullptr, simpleObjectStart, simpleObjectEnd, simpleArrayStart, simpleArrayEnd,
          nullptr};
}

bool resetSimple(void* raw) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  ctx.field = SimpleField::None;
  ctx.uid[0] = '\0';
  ctx.vid[0] = '\0';
  ctx.token[0] = '\0';
  ctx.logicCode[0] = '\0';
  ctx.loginCode[0] = '\0';
  ctx.succeed = false;
  ctx.rootClosed = false;
  ctx.depth = 0;
  ctx.parser->reset();
  return true;
}

bool feedSimple(void* raw, const uint8_t* data, const size_t len) {
  auto& ctx = *static_cast<SimpleJsonContext*>(raw);
  ctx.parser->feed(reinterpret_cast<const char*>(data), len);
  return !ctx.parser->hasError();
}

}  // namespace

unsigned long Operation::loginElapsedMs() const { return loginStartedAt_ > 0 ? bobo::time::millis() - loginStartedAt_ : 0; }

void Operation::startLogin(const Phase resume) {
  memcpy(previousVid_, session_.vid, sizeof(previousVid_));
  previousVid_[sizeof(previousVid_) - 1] = '\0';
  session_.clear();
  loginUid_[0] = '\0';
  cookie_[0] = '\0';
  url_[0] = '\0';
  loginConfirmed_ = false;
  loginStartedAt_ = bobo::time::millis();
  nextActionAt_ = 0;
  requestAttempt_ = 0;
  resumePhase_ = resume;
  phase_ = Phase::LoginUid;
}

void Operation::requestAuthentication(const Phase resume) {
  bookSession_.reset();
  resumePhase_ = resume;
  requestAttempt_ = 0;
  if (session_.rt[0] && !renewalAttempted_) {
    renewalAttempted_ = true;
    phase_ = Phase::Renew;
    return;
  }
  if (kind_ == Kind::ProgressSync) {
    error_ = Error::SessionExpired;
    phase_ = Phase::Failed;
    return;
  }
  if (!loginRecoveryAttempted_) {
    loginRecoveryAttempted_ = true;
    startLogin(resume);
    return;
  }
  error_ = Error::SessionExpired;
  phase_ = Phase::Failed;
}

Operation::Event Operation::reauthenticate(const Phase resume) {
  requestAuthentication(resume);
  return phase_ == Phase::Failed ? fail(error_) : Event::None;
}

Error Operation::fetchLoginUid() {
  SimpleJsonContext context;
  StreamingJsonParser parser(simpleCallbacks(&context));
  context.parser = &parser;
  ResponseSink sink{&context, resetSimple, feedSimple, noOpFinish, Error::Protocol};
  const Error error = apiRequest("GET", "/web/getuid?platform=desktop", nullptr, 0, sink);
  if (error != Error::Ok) {
    LOG_ERR("WR", "fetchLoginUid network error: %u", static_cast<unsigned>(error));
    return error;
  }
  if (responseStatus_ != 200) {
    LOG_ERR("WR", "fetchLoginUid HTTP %u", static_cast<unsigned>(responseStatus_));
    return Error::LoginFailed;
  }
  if (!context.rootClosed) {
    LOG_ERR("WR", "fetchLoginUid incomplete JSON");
    return Error::Protocol;
  }
  if (!context.uid[0]) {
    LOG_ERR("WR", "fetchLoginUid empty UID");
    return Error::LoginFailed;
  }
  const size_t uidLen = strlen(context.uid);
  if (uidLen >= sizeof(loginUid_)) {
    LOG_ERR("WR", "fetchLoginUid UID too long: %u", static_cast<unsigned>(uidLen));
    return Error::Protocol;
  }
  memcpy(loginUid_, context.uid, uidLen + 1);
  const int len = snprintf(url_, sizeof(url_), "%s/web/confirm?pf=2&uid=%s", kHost, loginUid_);
  if (len <= 0 || static_cast<size_t>(len) >= sizeof(url_)) {
    LOG_ERR("WR", "fetchLoginUid QR URL overflow");
    return Error::Protocol;
  }
  LOG_DBG("WR", "fetchLoginUid OK: uidLen=%u qrLen=%d", static_cast<unsigned>(uidLen), len);
  return Error::Ok;
}

Error Operation::pollLogin() {
  SimpleJsonContext context;
  StreamingJsonParser parser(simpleCallbacks(&context));
  context.parser = &parser;
  ResponseSink sink{&context, resetSimple, feedSimple, noOpFinish, Error::Protocol};
  // loginUid_ is under 128 bytes, so the body always fits.
  char loginBody[160];
  const int bodyLength = snprintf(loginBody, sizeof(loginBody), "{\"uid\":\"%s\"}", loginUid_);
  const Error error = apiRequest("POST", "/web/getlogininfo?platform=desktop",
                                 reinterpret_cast<const uint8_t*>(loginBody), static_cast<size_t>(bodyLength), sink);
  if (error == Error::Network && WeReadHttpClient::networkReady()) return Error::Ok;
  if (error != Error::Ok) {
    LOG_DBG("WR", "pollLogin network error: %u", static_cast<unsigned>(error));
    return error;
  }
  if (responseStatus_ != 200) {
    LOG_ERR("WR", "pollLogin HTTP %u", static_cast<unsigned>(responseStatus_));
    return Error::Network;
  }
  if (!context.rootClosed) {
    LOG_ERR("WR", "pollLogin incomplete JSON");
    return Error::Protocol;
  }
  if (context.vid[0] && context.token[0] && context.loginCode[0]) context.succeed = true;
  if (!context.succeed) {
    if (context.logicCode[0]) {
      if (strcmp(context.logicCode, "LOGIN_TIMEOUT") == 0) {
        LOG_DBG("WR", "pollLogin timeout (awaiting scan)");
      } else {
        LOG_ERR("WR", "pollLogin rejected: logicCode=%s", context.logicCode);
        return Error::LoginFailed;
      }
    }
    return Error::Ok;
  }
  // Login confirmed
  if (!context.vid[0]) {
    LOG_ERR("WR", "pollLogin missing vid");
    return Error::LoginFailed;
  }
  if (!context.token[0]) {
    LOG_ERR("WR", "pollLogin missing token");
    return Error::LoginFailed;
  }
  const size_t vidLen = strlen(context.vid);
  const size_t tokenLen = strlen(context.token);
  if (!session_.setCookie("wr_vid", context.vid, vidLen)) {
    LOG_ERR("WR", "pollLogin failed to set wr_vid");
    return Error::LoginFailed;
  }
  if (!session_.setCookie("wr_skey", context.token, tokenLen)) {
    LOG_ERR("WR", "pollLogin failed to set wr_skey");
    return Error::LoginFailed;
  }
  if (!context.loginCode[0]) return Error::LoginFailed;
  const auto nativeResult = WeReadNativeRead::completeWebLogin(session_, context.loginCode);
  LOG_INF("WR", "Native reader login result=%u", unsigned(nativeResult));
  if (nativeResult != WeReadNativeRead::Result::Ok || !WeReadStore::loadSession(session_)) return Error::LoginFailed;
  const bool accountChanged = !previousVid_[0] || strcmp(previousVid_, session_.vid) != 0;
  if (accountChanged) {
    LOG_INF("WR", "pollLogin account changed, clearing shelf/browse");
    bobo::storage::remove(BOBO_SD_WEREAD_DIR "/stats_cache.json");
    WeReadSkill::Client::getInstance().invalidateStats();
    const bool shelfCleared = WeReadStore::clearShelf();
    const bool browseCachesCleared = WeReadBrowse::clearAllCaches();
    if (!shelfCleared || !browseCachesCleared) {
      LOG_ERR("WR", "pollLogin cache clear failed: shelf=%d browse=%d", shelfCleared, browseCachesCleared);
      return Error::SdCard;
    }
  }
  if (accountChanged && kind_ == Kind::Browse) {
    browseCacheActive_ = false;
    browseManifest_ = {};
    resumePhase_ = Phase::PrepareBrowseCache;
  }
  loginConfirmed_ = true;
  LOG_INF("WR", "pollLogin confirmed: vidLen=%u tokenLen=%u accountChanged=%d", static_cast<unsigned>(vidLen),
          static_cast<unsigned>(tokenLen), accountChanged);
  return Error::Ok;
}

Error Operation::refreshStoredSession() {
  reset();
  if (!WeReadStore::loadSession(session_) || !session_.valid()) return Error::SessionExpired;
  return renewSession();
}

Error Operation::renewSession() {
  const auto result = WeReadNativeRead::renewStoredSession();
  if (result == WeReadNativeRead::Result::Ok && WeReadStore::loadSession(session_)) return Error::Ok;
  return result == WeReadNativeRead::Result::Network ? Error::Network : Error::SessionExpired;
}

}  // namespace WeReadClient

#endif
