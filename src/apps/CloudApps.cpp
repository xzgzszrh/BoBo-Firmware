#include "CloudApps.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>

#include <cstring>
#include <mutex>

#include "network/BoBoCloud.h"
#include "network/CloudLinks.h"
#include "util/PsramJson.h"
#include <bobo/time.h>
namespace apps::cloud {
namespace {

std::mutex cacheMutex;
SnapshotPtr cache;

void copyText(mcp::PsramString& to, const char* from) { to.assign(from ? from : ""); }

bool looksLikeJson(const char* text, const size_t len) {
  for (size_t i = 0; i < len; ++i) {
    const char c = text[i];
    if (c == ' ' || c == '\n' || c == '\r' || c == '\t') continue;
    return c == '{' || c == '[';
  }
  return false;
}

}  // namespace

const Tool* Connection::tool(const std::string& name) const {
  for (const auto& t : tools)
    if (name == t.name.c_str()) return &t;
  return nullptr;
}

const Connection* Snapshot::forApp(const std::string& appId) const {
  for (const auto& c : connections)
    if (!c.app.empty() && c.app == appId) return &c;
  return nullptr;
}

Status parseStatus(const char* status) {
  if (!status) return Status::Error;
  if (!strcmp(status, "ready")) return Status::Ready;
  if (!strcmp(status, "needs_setup")) return Status::NeedsSetup;
  if (!strcmp(status, "auth_required")) return Status::AuthRequired;
  if (!strcmp(status, "disabled")) return Status::Disabled;
  return Status::Error;
}

const char* statusText(const Status status) {
  switch (status) {
    case Status::Ready:
      return tr(STR_CLOUD_STATUS_READY);
    case Status::NeedsSetup:
      return tr(STR_CLOUD_STATUS_SETUP);
    case Status::AuthRequired:
      return tr(STR_CLOUD_STATUS_AUTH);
    case Status::Disabled:
      return tr(STR_CLOUD_STATUS_DISABLED);
    case Status::Missing:
      return tr(STR_CLOUD_STATUS_MISSING);
    case Status::Error:
      break;
  }
  return tr(STR_CLOUD_STATUS_ERROR);
}

std::string addUrlFor(const Snapshot& snapshot, const std::string& appId) {
  std::string url = snapshot.addUrl.empty() ? bobocloud::accountUrl() : snapshot.addUrl;
  if (!cloudlinks::enabled || !cloudlinks::absoluteHttps(url)) return {};
  url += url.find('?') == std::string::npos ? "?app=" : "&app=";
  return url + appId;
}

std::string fullToolName(const std::string& prefix, const std::string& tool) {
  if (prefix.empty() || tool.compare(0, prefix.size() + 1, prefix + "_") == 0) return tool;
  return prefix + "_" + tool;
}

bool isBuiltinTool(const std::string& tool) {
  const size_t n = strlen(kBuiltinToolPrefix);
  return tool.size() > n && tool.compare(0, n, kBuiltinToolPrefix) == 0;
}

SnapshotPtr cached() {
  std::lock_guard<std::mutex> lock(cacheMutex);
  return cache;
}

ListOutcome refresh(SnapshotPtr& out) {
  JsonDocument doc(psramJson());
  const int status = bobocloud::appsList("", doc);
  if (status == 403) return ListOutcome::NotBound;
  if (status < 0) return ListOutcome::Offline;
  if (status != 200) return ListOutcome::Failed;

  auto snapshot = std::make_shared<Snapshot>();
  snapshot->addUrl = cloudlinks::publicLink(doc["addUrl"] | "");
  snapshot->fetchedMs = bobo::time::millis();
  JsonArrayConst list = doc["connections"].as<JsonArrayConst>();
  snapshot->connections.reserve(list.size());
  for (JsonObjectConst c : list) {
    Connection conn;
    conn.id = c["id"] | "";
    conn.app = c["app"] | "";
    conn.name = c["name"] | "";
    conn.prefix = c["prefix"] | "";
    conn.manageUrl = cloudlinks::publicLink(c["manageUrl"] | "");
    conn.remote = !strcmp(c["kind"] | "", "remote");
    conn.enabled = c["enabled"] | true;
    conn.status = parseStatus(c["status"] | "");
    if (!conn.enabled && conn.status == Status::Ready) conn.status = Status::Disabled;
    JsonArrayConst tools = c["tools"].as<JsonArrayConst>();
    conn.tools.reserve(tools.size());
    for (JsonObjectConst t : tools) {
      Tool tool;
      copyText(tool.name, t["name"] | "");
      if (tool.name.empty()) continue;
      copyText(tool.description, t["description"] | "");
      if (!t["inputSchema"].isNull()) {
        std::string schema;
        serializeJson(t["inputSchema"], schema);
        tool.schema.assign(schema.c_str(), schema.size());
      }
      conn.tools.push_back(std::move(tool));
    }
    snapshot->connections.push_back(std::move(conn));
  }
  LOG_INF("CLOUDAPP", "%u connections", static_cast<unsigned>(snapshot->connections.size()));
  out = snapshot;
  std::lock_guard<std::mutex> lock(cacheMutex);
  cache = out;
  return ListOutcome::Ok;
}

Result::Result() : json(psramJson()) {}

ResultPtr makeResult(const char* text, const size_t len, const bool truncated) {
  auto result = std::make_shared<Result>();
  result->truncated = truncated;
  if (!truncated && looksLikeJson(text, len) &&
      deserializeJson(result->json, text, len, DeserializationOption::NestingLimit(32)) == DeserializationError::Ok) {
    result->isJson = true;
  } else {
    result->json.clear();
    result->text.assign(text, len);
  }
  return result;
}

CallOutcome call(const std::string& tool, const std::string& argsJson, const std::string& selectJson) {
  CallOutcome outcome;
  bobocloud::AppCallResult r;
  const int status = bobocloud::appCall(tool, argsJson, selectJson, 0, r);
  outcome.message = r.message;
  if (status < 0) {
    outcome.error = CallError::Offline;
  } else if (status == 200 && r.ok) {
    outcome.result = makeResult(r.text.c_str(), r.text.size(), r.truncated);
  } else if (status == 200) {
    outcome.error = CallError::ToolFailed;
    // At most 300 bytes, cut on a character boundary (server text, usually Chinese).
    if (outcome.message.empty())
      outcome.message = r.text.size() > 300 ? r.text.substr(0, utf8SafeTruncateBuffer(r.text.c_str(), 300)) : r.text;
  } else if (status == 403 || status == 401) {
    outcome.error = CallError::NotBound;
  } else if (status == 404) {
    outcome.error = CallError::NotConfigured;
  } else if (status == 409) {
    outcome.error = CallError::AuthRequired;
  } else if (status == 429) {
    outcome.error = CallError::RateLimited;
  } else {
    outcome.error = CallError::Failed;
  }
  return outcome;
}

const char* errorText(const CallError error) {
  switch (error) {
    case CallError::None:
      return "";
    case CallError::Offline:
      return tr(STR_CLOUD_ERR_OFFLINE);
    case CallError::NotBound:
      return tr(STR_CLOUD_ERR_NOT_BOUND);
    case CallError::NotConfigured:
      return tr(STR_CLOUD_ERR_NOT_CONFIGURED);
    case CallError::AuthRequired:
      return tr(STR_CLOUD_STATUS_AUTH);
    case CallError::RateLimited:
      return tr(STR_CLOUD_ERR_RATE);
    case CallError::ToolFailed:
      return tr(STR_CLOUD_ERR_TOOL);
    case CallError::Failed:
      break;
  }
  return tr(STR_CLOUD_ERR_FAILED);
}

}  // namespace apps::cloud
