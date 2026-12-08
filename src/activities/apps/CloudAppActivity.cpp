#include "CloudAppActivity.h"

#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net_wifi.h>
#include <bobo/os.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "activities/apps/AppDetailActivity.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/AppRegistry.h"
#include "apps/AppState.h"
#include "components/HeaderBackTapTarget.h"
#include "util/PsramJson.h"
#include <bobo/time.h>
namespace cloud = apps::cloud;
namespace cui = apps::cloudui;

// One cloud request. The activity and the worker task each hold a reference,
// so leaving the app while a call runs lets the call finish on its own.
struct CloudAppJob {
  enum class Type : uint8_t { Connect, Load, Action };
  Type type = Type::Load;
  std::string tool;
  std::string args;
  std::string select;
  std::string loadKey;
  uint32_t ttlMs = 0;
  uint32_t frameSerial = 0;
  std::atomic<bool> done{false};
  cloud::ListOutcome listOutcome = cloud::ListOutcome::Failed;
  cloud::SnapshotPtr snapshot;
  cloud::CallOutcome call;
};

namespace {

constexpr uint32_t kWorkerStack = 12 * 1024;  // TLS, like the app store worker
constexpr uint32_t kWifiWaitMs = 15000;
constexpr size_t kManifestCap = 32 * 1024;
constexpr size_t kUiCap = 64 * 1024;
constexpr size_t kMaxCache = 12;
constexpr uint32_t kDefaultTtlMs = 5 * 60 * 1000;
constexpr uint32_t kSnapshotReuseMs = 5 * 60 * 1000;
constexpr size_t kMaxKeyboard = 512;

bool emptyJson(const cloud::ResultPtr& r) {
  if (!r || !r->isJson) return false;
  JsonVariantConst root = r->json.as<JsonVariantConst>();
  if (root.is<JsonObjectConst>()) return root.as<JsonObjectConst>().size() == 0;
  if (root.is<JsonArrayConst>()) return root.as<JsonArrayConst>().size() == 0;
  return root.isNull();
}

void runJob(void* arg) {
  auto* holder = static_cast<std::shared_ptr<CloudAppJob>*>(arg);
  std::shared_ptr<CloudAppJob> job = std::move(*holder);
  delete holder;
  for (uint32_t waited = 0; !bobo::net::online() && waited < kWifiWaitMs; waited += 100)
    bobo::os::sleep_ms(100);
  if (!bobo::net::online()) {
    job->listOutcome = cloud::ListOutcome::Offline;
    job->call.error = cloud::CallError::Offline;
  } else if (job->type == CloudAppJob::Type::Connect) {
    job->listOutcome = cloud::refresh(job->snapshot);
  } else {
    job->call = cloud::call(job->tool, job->args, job->select);
    // `select` names paths the result may not have: pruned to nothing, the
    // screen would be empty, so ask again for the whole result.
    if (job->call.error == cloud::CallError::None && !job->select.empty() && emptyJson(job->call.result)) {
      LOG_INF("CLOUDAPP", "%s: select matched nothing, retrying without it", job->tool.c_str());
      job->call = cloud::call(job->tool, job->args, std::string());
    }
  }
  job->done.store(true);
  job.reset();
  bobo::os::task_exit();
}

bool safeFileName(const char* name) {
  if (!name || !name[0] || strlen(name) > 64 || strstr(name, "..") || strchr(name, '/') || strchr(name, '\\'))
    return false;
  return true;
}

}  // namespace

CloudAppActivity::Kind CloudAppActivity::parseKind(const char* kind) {
  if (!kind) return Kind::Menu;
  if (!strcmp(kind, "list")) return Kind::List;
  if (!strcmp(kind, "detail")) return Kind::Detail;
  if (!strcmp(kind, "form")) return Kind::Form;
  if (!strcmp(kind, "text") || !strcmp(kind, "markdown")) return Kind::Text;
  if (!strcmp(kind, "json")) return Kind::Json;
  return Kind::Menu;
}

bool CloudAppActivity::hasAction(JsonVariantConst v) {
  return v.is<JsonObjectConst>() && (!v["open"].isNull() || !v["call"].isNull() || !v["set"].isNull() ||
                                     !v["back"].isNull() || !v["view"].isNull() || !v["url"].isNull());
}

CloudAppActivity::Frame::Frame()
    : params(psramJson()), input(psramJson()), options(psramJson()), tabParams(psramJson()) {}

CloudAppActivity::PendingAction::PendingAction() : item(psramJson()) {}

CloudAppActivity::CloudAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId)
    : UiListActivity("CloudApp", renderer, mappedInput),
      appId_(std::move(appId)),
      uiDoc_(psramJson()),
      stateDoc_(psramJson()),
      appDoc_(psramJson()) {}

CloudAppActivity::~CloudAppActivity() = default;

// --- lifecycle -----------------------------------------------------------------

void CloudAppActivity::onEnter() {
  UiListActivity::onEnter();
  app.on(ACTION_BUTTON, &CloudAppActivity::actionTrampoline, this);
  app.on(ACTION_CARD, &CloudAppActivity::actionTrampoline, this);
  app.on(ACTION_TAB, &CloudAppActivity::actionTrampoline, this);
  app.on(ACTION_FIELD, &CloudAppActivity::actionTrampoline, this);
  app.on(ACTION_STEP, &CloudAppActivity::actionTrampoline, this);

  loadManifest();
  apps::loadState(appId_, stateDoc_);
  appDoc_["id"] = appId_;
  appDoc_["name"] = appName_;
  wifi_.connect();
  if (hasUi_ && !loadUi()) {
    showFailed(tr(STR_CLOUD_BAD_UI), false);
    return;
  }
  const cloud::SnapshotPtr snapshot = cloud::cached();
  const cloud::Connection* conn = snapshot ? snapshot->forApp(appId_) : nullptr;
  if (conn && conn->status == cloud::Status::Ready && bobo::time::millis() - snapshot->fetchedMs < kSnapshotReuseMs) {
    applySnapshot(snapshot, cloud::ListOutcome::Ok);
  } else {
    retryConnect();
  }
}

void CloudAppActivity::onExit() {
  // A running call completes on its own task; nothing here waits for it.
  job_.reset();
  HeaderActionTapTarget::clear();
  wifi_.release();
  UiListActivity::onExit();
}

bool CloudAppActivity::loadManifest() {
  const apps::AppInfo* info = apps::registry().find(appId_);
  appName_ = info ? info->label() : appId_;
  std::string text;
  JsonDocument doc(psramJson());
  if (!bobo::storage::readFileToString("APPS", apps::appFile(appId_, "app.json"), kManifestCap, text) ||
      deserializeJson(doc, text)) {
    LOG_ERR("CLOUDAPP", "%s: app.json unreadable", appId_.c_str());
    return false;
  }
  const char* ui = doc["ui"] | "";
  hasUi_ = safeFileName(ui) && bobo::storage::exists(apps::appFile(appId_, ui).c_str());
  const char* mcp = doc["mcp"] | "";
  const bool mcpDeclared = mcp[0] != 0;  // `mcp` points into doc, cleared below
  if (safeFileName(mcp) && bobo::storage::readFileToString("APPS", apps::appFile(appId_, mcp), kManifestCap, text)) {
    doc.clear();
    if (!deserializeJson(doc, text)) prefix_ = doc["prefix"] | "";
  }
  builtinOnly_ = hasUi_ && !mcpDeclared && !bobo::storage::exists(apps::appFile(appId_, "mcp.json").c_str());
  return true;
}

bool CloudAppActivity::loadUi() {
  std::string name;
  {
    std::string text;
    JsonDocument doc(psramJson());
    if (!bobo::storage::readFileToString("APPS", apps::appFile(appId_, "app.json"), kManifestCap, text) ||
        deserializeJson(doc, text))
      return false;
    name = doc["ui"] | "";
  }
  std::string text;
  if (!safeFileName(name.c_str()) ||
      !bobo::storage::readFileToString("APPS", apps::appFile(appId_, name.c_str()), kUiCap, text))
    return false;
  uiDoc_.clear();
  const auto err = deserializeJson(uiDoc_, text, DeserializationOption::NestingLimit(24));
  if (err) {
    LOG_ERR("CLOUDAPP", "%s: %s is not valid JSON (%s)", appId_.c_str(), name.c_str(), err.c_str());
    return false;
  }
  const char* home = uiDoc_["home"] | "home";
  if (!uiDoc_["screens"][home].is<JsonObjectConst>()) {
    LOG_ERR("CLOUDAPP", "%s: %s has no home screen \"%s\"", appId_.c_str(), name.c_str(), home);
    return false;
  }
  return true;
}

// Without a ui.json: a menu of the connection's tools, each a form generated
// from its inputSchema whose result opens in the JSON viewer.
void CloudAppActivity::buildToolPanel(const cloud::Connection& conn) {
  uiDoc_.clear();
  uiDoc_["schema"] = 1;
  uiDoc_["home"] = "tools";
  JsonObject screens = uiDoc_["screens"].to<JsonObject>();
  JsonObject home = screens["tools"].to<JsonObject>();
  home["kind"] = "menu";
  home["title"] = appName_;
  JsonArray items = home["items"].to<JsonArray>();
  const std::string prefix = (conn.prefix.empty() ? prefix_ : conn.prefix) + "_";
  int index = 0;
  for (const auto& tool : conn.tools) {
    const std::string full = tool.name.c_str();
    const std::string shortName = full.compare(0, prefix.size(), prefix) == 0 ? full.substr(prefix.size()) : full;
    const std::string id = "tool" + std::to_string(index++);
    std::string summary = tool.description.c_str();
    const size_t newline = summary.find('\n');
    if (newline != std::string::npos) summary.resize(newline);
    JsonObject item = items.add<JsonObject>();
    item["label"] = shortName;
    item["subtitle"] = cui::truncateText(summary, 40);
    item["open"] = id;

    JsonObject form = screens[id].to<JsonObject>();
    form["kind"] = "form";
    form["title"] = shortName;
    form["description"] = tool.description.c_str();
    form["submitLabel"] = tr(STR_CLOUD_RUN);
    JsonObject submit = form["submit"].to<JsonObject>();
    submit["label"] = shortName;
    submit["confirm"] = std::string(tr(STR_CLOUD_RUN_TOOL)) + " " + shortName;
    submit["view"] = "result";
    JsonObject call = submit["call"].to<JsonObject>();
    call["tool"] = full;
    JsonObject args = call["args"].to<JsonObject>();
    JsonArray fields = form["fields"].to<JsonArray>();

    JsonDocument schema(psramJson());
    if (deserializeJson(schema, tool.schema.c_str(), tool.schema.size(), DeserializationOption::NestingLimit(24)))
      continue;
    JsonArrayConst required = schema["required"].as<JsonArrayConst>();
    for (JsonPairConst kv : schema["properties"].as<JsonObjectConst>()) {
      const char* key = kv.key().c_str();
      JsonVariantConst prop = kv.value();
      std::string type = prop["type"] | "";
      if (type.empty() && prop["type"].is<JsonArrayConst>()) type = prop["type"][0] | "";
      JsonArrayConst enums = prop["enum"].as<JsonArrayConst>();
      if (type.empty() && enums.size() > 0)
        type = enums[0].is<const char*>() ? "string" : enums[0].is<long long>() ? "integer" : "number";
      JsonObject field = fields.add<JsonObject>();
      field["key"] = key;
      field["label"] = prop["title"] | key;
      if (prop["description"].is<const char*>()) field["hint"] = prop["description"];
      bool isRequired = false;
      for (JsonVariantConst r : required)
        if (!strcmp(r | "", key)) isRequired = true;
      field["required"] = isRequired;
      const char* filter = "";
      if (enums.size() > 0) {
        field["type"] = "choice";
        JsonArray options = field["options"].to<JsonArray>();
        for (JsonVariantConst e : enums) {
          JsonObject option = options.add<JsonObject>();
          option["label"] = cui::scalarText(e);
          option["value"] = cui::scalarText(e);
        }
      } else if (type == "boolean") {
        field["type"] = "bool";
      } else if (type == "integer" || type == "number") {
        const bool bounded = prop["minimum"].is<double>() && prop["maximum"].is<double>() &&
                             prop["maximum"].as<double>() - prop["minimum"].as<double>() <= 100;
        field["type"] = bounded && type == "integer" ? "stepper" : "number";
        if (!prop["minimum"].isNull()) field["min"] = prop["minimum"];
        if (!prop["maximum"].isNull()) field["max"] = prop["maximum"];
      } else if (type == "array" || type == "object") {
        field["type"] = "text";
        field["placeholder"] = type == "array" ? "[...]" : "{...}";
      } else {
        field["type"] = "text";
      }
      if (type == "integer") filter = "|int";
      if (type == "number") filter = "|num";
      if (type == "boolean") filter = "|bool";
      if (type == "array" || type == "object") filter = "|parse";
      if (!prop["default"].isNull()) field["default"] = cui::scalarText(prop["default"]);
      args[key] = std::string("{{input.") + key + filter + "}}";
    }
  }
  if (conn.tools.empty()) {
    JsonObject item = items.add<JsonObject>();
    item["label"] = tr(STR_CLOUD_EMPTY);
  }
  uiFromTools_ = true;
}

void CloudAppActivity::retryConnect() {
  {
    RenderLock lock;
    phase_ = Phase::Connecting;
    qrPainted_ = false;
  }
  requestUpdate();
}

void CloudAppActivity::showSetup(const std::string& message, const std::string& url) {
  {
    RenderLock lock;
    phase_ = Phase::Setup;
    phaseMessage_ = message;
    phaseUrl_ = url;
    phaseSignIn_ = false;
    qrPainted_ = false;
  }
  LOG_INF("CLOUDAPP", "%s: setup needed (%s)", appId_.c_str(), message.c_str());
  requestUpdate();
}

void CloudAppActivity::showFailed(const std::string& message, const bool signIn) {
  {
    RenderLock lock;
    phase_ = Phase::Failed;
    phaseMessage_ = message;
    phaseUrl_.clear();
    phaseSignIn_ = signIn;
  }
  requestUpdate();
}

void CloudAppActivity::applySnapshot(const cloud::SnapshotPtr& snapshot, const cloud::ListOutcome outcome) {
  switch (outcome) {
    case cloud::ListOutcome::Offline:
      showFailed(tr(STR_CLOUD_ERR_OFFLINE), false);
      return;
    case cloud::ListOutcome::NotBound:
      showFailed(tr(STR_CLOUD_ERR_NOT_BOUND), true);
      return;
    case cloud::ListOutcome::Failed:
      showFailed(tr(STR_CLOUD_ERR_FAILED), false);
      return;
    case cloud::ListOutcome::Ok:
      break;
  }
  const cloud::Connection* conn = snapshot ? snapshot->forApp(appId_) : nullptr;
  {
    RenderLock lock;
    snapshot_ = snapshot;
    conn_ = conn;
    if (conn && !conn->prefix.empty()) prefix_ = conn->prefix;
  }
  if (!conn && !builtinOnly_) {
    showSetup(cloud::statusText(cloud::Status::Missing), cloud::addUrlFor(*snapshot, appId_));
    return;
  }
  if (conn && conn->status != cloud::Status::Ready) {
    showSetup(cloud::statusText(conn->status),
              conn->manageUrl.empty() ? cloud::addUrlFor(*snapshot, appId_) : conn->manageUrl);
    return;
  }
  // frames_ point into uiDoc_: build the tool panel only before the first screen.
  if (!hasUi_ && frames_.empty()) buildToolPanel(*conn);
  {
    RenderLock lock;
    phase_ = Phase::Ready;
  }
  if (frames_.empty()) {
    const cui::Scope scope{};
    openScreen(uiDoc_["home"] | "home", JsonVariantConst(), scope);
  } else {
    markAllDirty();
  }
  requestUpdate();
}

void CloudAppActivity::openInfo() {
  app.clearTapFlash();
  auto info = makeUniqueNoThrow<AppDetailActivity>(renderer, mappedInput, appId_);
  if (!info) return;
  startActivityForResult(std::move(info), [this](const ActivityResult&) {
    // Uninstalled from the info page: nothing left to show.
    if (!apps::registry().find(appId_)) finish();
  });
}

void CloudAppActivity::openSignIn() {
  app.clearTapFlash();
  auto account = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
  if (!account) return;
  startActivityForResult(std::move(account), [this](const ActivityResult&) { retryConnect(); });
}

// --- jobs ------------------------------------------------------------------------

bool CloudAppActivity::startJob(const std::shared_ptr<CloudAppJob>& job) {
  auto* holder = new (std::nothrow) std::shared_ptr<CloudAppJob>(job);
  if (!holder || !bobo::os::spawn({"cloud_app", kWorkerStack, 1, bobo::os::Core::Background}, runJob, holder)) {
    delete holder;
    LOG_ERR("CLOUDAPP", "cannot start worker");
    return false;
  }
  job_ = job;
  return true;
}

// Runs every loop pass; does work only when a job finished or the top screen
// changed (`dirty`: pushed, returned to, state/tab/page changed, reloaded).
void CloudAppActivity::pump() {
  if (job_ && job_->done.load()) finishJob();
  if (!job_ && phase_ == Phase::Connecting) {
    auto job = std::make_shared<CloudAppJob>();
    job->type = CloudAppJob::Type::Connect;
    if (!startJob(job)) showFailed(tr(STR_CLOUD_ERR_FAILED), false);
    return;
  }
  if (phase_ != Phase::Ready) return;
  Frame* frame = top();
  if (!frame || !frame->dirty) return;
  LoadSpec spec;
  // With a request running the check waits: finishJob() marks the top dirty.
  if (!job_ && frameNeedsLoad(*frame, spec)) {
    if (cloud::ResultPtr hit = cacheGet(spec.key)) {
      RenderLock lock;
      frame->data = hit;
      frame->loadKey = spec.key;
      frame->loadFailed = false;
    } else {
      startLoad(*frame, spec);
    }
  }
  rebuild(*frame);
  requestUpdate();
}

void CloudAppActivity::finishJob() {
  const std::shared_ptr<CloudAppJob> job = std::move(job_);
  // The screen on top may have skipped its load check while this ran.
  if (Frame* t = top()) t->dirty = true;
  switch (job->type) {
    case CloudAppJob::Type::Connect:
      applySnapshot(job->snapshot, job->listOutcome);
      return;
    case CloudAppJob::Type::Load: {
      Frame* frame = frameBySerial(job->frameSerial);
      if (job->call.error == cloud::CallError::None) {
        LoadSpec spec;
        spec.key = job->loadKey;
        spec.ttlMs = job->ttlMs;
        cachePut(spec, job->call.result);
      }
      if (!frame) return;
      {
        RenderLock lock;
        frame->loading = false;
        frame->loadKey = job->loadKey;
        frame->dirty = true;
        if (job->call.error == cloud::CallError::None) {
          frame->data = job->call.result;
          frame->loadFailed = false;
        } else {
          frame->loadFailed = true;
          frame->error = cloud::errorText(job->call.error);
          if (!job->call.message.empty()) frame->error += "\n" + cui::truncateText(job->call.message, 120);
        }
      }
      if (job->call.error != cloud::CallError::None) handleCallError(job->call.error, job->call.message);
      requestUpdate();
      return;
    }
    case CloudAppJob::Type::Action:
      if (job->call.error != cloud::CallError::None) {
        pending_.active = false;
        std::string text = cloud::errorText(job->call.error);
        if (!job->call.message.empty()) text += ": " + cui::truncateText(job->call.message, 120);
        setBanner(text);
        handleCallError(job->call.error, job->call.message);
        return;
      }
      finishAction(job->call.result);
      return;
  }
}

void CloudAppActivity::handleCallError(const cloud::CallError error, const std::string& message) {
  switch (error) {
    case cloud::CallError::NotBound:
      showFailed(tr(STR_CLOUD_ERR_NOT_BOUND), true);
      break;
    case cloud::CallError::AuthRequired:
      showSetup(cloud::statusText(cloud::Status::AuthRequired),
                conn_ && !conn_->manageUrl.empty() ? conn_->manageUrl
                                                   : (snapshot_ ? cloud::addUrlFor(*snapshot_, appId_) : ""));
      break;
    case cloud::CallError::NotConfigured:
      // The app was removed or reset on the website meanwhile: check again.
      // A connection that is still ready keeps the screens (the failed one
      // offers Retry), so a ui.json naming a missing tool cannot loop here.
      LOG_ERR("CLOUDAPP", "%s: unknown tool (%s)", appId_.c_str(), message.c_str());
      retryConnect();
      break;
    default:
      break;
  }
}

JsonVariantConst CloudAppActivity::frameLoadDef(const Frame& frame) const {
  switch (frame.kind) {
    case Kind::Menu:
    case Kind::List:
    case Kind::Detail:
    case Kind::Text:
    case Kind::Picker:
      return frame.def["load"];
    case Kind::Json:
      return frame.data ? JsonVariantConst() : frame.def["load"];
    default:
      return JsonVariantConst();
  }
}

bool CloudAppActivity::loadSpecFor(const Frame& frame, JsonVariantConst load, const cui::Scope& scope,
                                   LoadSpec& out) const {
  (void)frame;
  const std::string tool = cui::expand(load["tool"], scope);
  if (tool.empty()) return false;
  // "bobo.places_list" is one of BoBo's built-in tools: no app prefix.
  out.tool = cloud::isBuiltinTool(tool) ? tool : cloud::fullToolName(prefix_, tool);
  JsonDocument args(psramJson());
  JsonVariant root = args.to<JsonVariant>();
  if (!load["args"].isNull()) cui::expandValue(load["args"], scope, root);
  if (!args.is<JsonObject>()) args.to<JsonObject>();
  filterArgs(out.tool, args);
  out.args.clear();
  serializeJson(args, out.args);
  out.select.clear();
  if (load["select"].is<JsonArrayConst>()) {
    JsonDocument select(psramJson());
    JsonArray paths = select.to<JsonArray>();
    for (JsonVariantConst p : load["select"].as<JsonArrayConst>()) {
      const std::string path = cui::expand(p, scope);
      if (!path.empty()) paths.add(path);
    }
    if (paths.size() > 0) serializeJson(select, out.select);
  }
  out.ttlMs = (load["cache"] | (kDefaultTtlMs / 1000)) * 1000UL;
  out.key = out.tool + "\n" + out.args + "\n" + out.select;
  return true;
}

// Drops arguments the tool's inputSchema does not declare, so a ui.json can
// name alternatives for a parameter whose exact name it cannot know.
void CloudAppActivity::filterArgs(const std::string& tool, JsonDocument& args) const {
  if (!conn_) return;
  const cloud::Tool* t = conn_->tool(tool);
  if (!t || t->schema.empty()) return;
  JsonDocument schema(psramJson());
  if (deserializeJson(schema, t->schema.c_str(), t->schema.size(), DeserializationOption::NestingLimit(24))) return;
  JsonObjectConst props = schema["properties"].as<JsonObjectConst>();
  if (props.isNull()) return;
  JsonObject obj = args.as<JsonObject>();
  std::vector<std::string> unknown;
  for (JsonPair kv : obj)
    if (props[kv.key()].isNull()) unknown.emplace_back(kv.key().c_str());
  for (const auto& key : unknown) obj.remove(key);
}

bool CloudAppActivity::frameNeedsLoad(Frame& frame, LoadSpec& spec) {
  JsonVariantConst load = frameLoadDef(frame);
  if (!load.is<JsonObjectConst>() || frame.loading) return false;
  int failed = -1;
  if (!gateOpen(frame, failed)) return false;
  if (!loadSpecFor(frame, load, scopeFor(frame), spec)) return false;
  // Loaded (or failed: Retry clears it) with these arguments already.
  return !(frame.loadKey == spec.key && (frame.data || frame.loadFailed));
}

void CloudAppActivity::startLoad(Frame& frame, const LoadSpec& spec) {
  auto job = std::make_shared<CloudAppJob>();
  job->type = CloudAppJob::Type::Load;
  job->tool = spec.tool;
  job->args = spec.args;
  job->select = spec.select;
  job->loadKey = spec.key;
  job->ttlMs = spec.ttlMs;
  job->frameSerial = frame.serial;
  const bool started = startJob(job);
  RenderLock lock;
  frame.dirty = true;
  if (started) {
    frame.loading = true;
  } else {
    frame.loadFailed = true;
    frame.loadKey = spec.key;
    frame.error = tr(STR_CLOUD_ERR_FAILED);
  }
}

cloud::ResultPtr CloudAppActivity::cacheGet(const std::string& key) {
  for (auto it = cache_.begin(); it != cache_.end(); ++it) {
    if (it->key != key) continue;
    if (it->ttlMs == 0 || bobo::time::millis() - it->at > it->ttlMs) {
      cache_.erase(it);
      return nullptr;
    }
    CacheEntry entry = std::move(*it);
    cache_.erase(it);
    cache_.push_back(std::move(entry));  // most recently used last
    return cache_.back().result;
  }
  return nullptr;
}

void CloudAppActivity::cachePut(const LoadSpec& spec, const cloud::ResultPtr& result) {
  if (!result || spec.ttlMs == 0) return;
  cacheDrop(spec.key);
  if (cache_.size() >= kMaxCache) cache_.erase(cache_.begin());
  CacheEntry entry;
  entry.key = spec.key;
  entry.result = result;
  entry.at = bobo::time::millis();
  entry.ttlMs = spec.ttlMs;
  cache_.push_back(std::move(entry));
}

void CloudAppActivity::cacheDrop(const std::string& key) {
  cache_.erase(std::remove_if(cache_.begin(), cache_.end(), [&](const CacheEntry& e) { return e.key == key; }),
               cache_.end());
}

// --- frames -----------------------------------------------------------------------

CloudAppActivity::Frame* CloudAppActivity::frameBySerial(const uint32_t serial) const {
  for (const auto& f : frames_)
    if (f->serial == serial) return f.get();
  return nullptr;
}

std::unique_ptr<CloudAppActivity::Frame> CloudAppActivity::newFrame(const Kind kind) {
  auto frame = makeUniqueNoThrow<Frame>();
  if (!frame) return nullptr;
  frame->serial = nextSerial_++;
  frame->kind = kind;
  frame->params.to<JsonObject>();
  frame->input.to<JsonObject>();
  frame->title = appName_;
  return frame;
}

cui::Scope CloudAppActivity::scopeFor(const Frame& frame) const {
  cui::Scope s;
  s.params = frame.params.as<JsonVariantConst>();
  s.state = stateDoc_.as<JsonVariantConst>();
  s.stateDefaults = uiDoc_["state"];
  s.input = frame.input.as<JsonVariantConst>();
  if (frame.data && frame.data->isJson) s.result = frame.data->json.as<JsonVariantConst>();
  s.maps = uiDoc_["maps"];
  s.app = appDoc_.as<JsonVariantConst>();
  s.page = frame.page;
  return s;
}

bool CloudAppActivity::openScreen(const std::string& id, JsonVariantConst params, const cui::Scope& scope) {
  auto frame = makeScreen(id, params, scope);
  if (!frame) return false;
  pushFrame(std::move(frame));
  return true;
}

std::unique_ptr<CloudAppActivity::Frame> CloudAppActivity::makeScreen(const std::string& id, JsonVariantConst params,
                                                                      const cui::Scope& scope) {
  JsonVariantConst def = uiDoc_["screens"][id];
  if (!def.is<JsonObjectConst>()) {
    LOG_ERR("CLOUDAPP", "%s: no screen \"%s\"", appId_.c_str(), id.c_str());
    setBanner(tr(STR_CLOUD_BAD_UI));
    return nullptr;
  }
  auto frame = newFrame(parseKind(def["kind"] | "menu"));
  if (!frame) return nullptr;
  frame->screenId = id;
  frame->def = def;
  if (!params.isNull()) cui::expandValue(params, scope, frame->params.to<JsonVariant>());
  if (!frame->params.is<JsonObject>()) frame->params.to<JsonObject>();
  frame->page = def["page"]["start"] | 1;
  cui::Scope own = scopeFor(*frame);
  if (frame->kind == Kind::Form) {
    for (JsonVariantConst field : def["fields"].as<JsonArrayConst>()) {
      const char* key = field["key"] | "";
      if (!key[0] || field["default"].isNull()) continue;
      const std::string value =
          field["default"].is<const char*>() ? cui::expand(field["default"], own) : cui::scalarText(field["default"]);
      if (!value.empty()) frame->input[key] = value;
    }
  }
  // Static tabs start on the first one.
  JsonArrayConst tabs = def["tabs"].as<JsonArrayConst>();
  if (tabs.size() > 0) {
    frame->tab = 0;
    if (!tabs[0]["params"].isNull()) {
      JsonDocument tabParams(psramJson());
      cui::expandValue(tabs[0]["params"], own, tabParams.to<JsonVariant>());
      for (JsonPairConst kv : tabParams.as<JsonObjectConst>()) frame->params[kv.key()] = kv.value();
    }
  }
  return frame;
}

void CloudAppActivity::pushFrame(std::unique_ptr<Frame> frame) {
  if (!frame) return;
  app.clearTapFlash();
  {
    RenderLock lock;
    frames_.push_back(std::move(frame));
  }
  requestUpdate();
}

void CloudAppActivity::popFrames(int count) {
  app.clearTapFlash();
  {
    RenderLock lock;
    while (count-- > 0 && frames_.size() > 1) frames_.pop_back();
    if (Frame* f = top()) f->dirty = true;
  }
  requestUpdate();
}

void CloudAppActivity::markAllDirty() {
  RenderLock lock;
  for (auto& f : frames_) f->dirty = true;
}

std::unique_ptr<CloudAppActivity::Frame> CloudAppActivity::makeViewer(const std::string& title, JsonVariantConst node,
                                                                      const cloud::ResultPtr& owner) {
  auto frame = newFrame(Kind::Json);
  if (!frame) return nullptr;
  frame->title = title.empty() ? std::string(tr(STR_CLOUD_RESULT)) : title;
  if (node.isNull() && owner && !owner->isJson) {
    frame->data = owner;  // plain text result
  } else {
    // A copy: the node may live in a frame that is about to close.
    auto copy = std::make_shared<cloud::Result>();
    copy->json.set(node);
    copy->isJson = true;
    frame->data = copy;
  }
  frame->root = frame->data->isJson ? frame->data->json.as<JsonVariantConst>() : JsonVariantConst();
  return frame;
}

void CloudAppActivity::openText(const std::string& title, const std::string& text) {
  auto frame = newFrame(Kind::Text);
  if (!frame) return;
  frame->title = title;
  frame->text = text;
  pushFrame(std::move(frame));
}

std::unique_ptr<CloudAppActivity::Frame> CloudAppActivity::makeQr(const std::string& title, const std::string& url) {
  auto frame = newFrame(Kind::Qr);
  if (!frame) return nullptr;
  frame->title = title.empty() ? appName_ : title;
  frame->qrUrl = url;
  return frame;
}

void CloudAppActivity::openJsonChild(Frame& frame, const int ref) {
  JsonVariantConst node =
      frame.root.isNull() && frame.data && frame.data->isJson ? frame.data->json.as<JsonVariantConst>() : frame.root;
  JsonVariantConst child;
  std::string label;
  if (node.is<JsonObjectConst>()) {
    int i = 0;
    for (JsonPairConst kv : node.as<JsonObjectConst>()) {
      if (i++ != ref) continue;
      child = kv.value();
      label = kv.key().c_str();
      break;
    }
  } else if (node.is<JsonArrayConst>()) {
    child = node[static_cast<size_t>(ref)];
    label = cui::guessTitle(child);
    if (label.empty()) label = "#" + std::to_string(ref + 1);
  }
  if (child.is<const char*>()) {
    openText(label, cui::plainText(child.as<const char*>()));
    return;
  }
  if (!child.is<JsonObjectConst>() && !child.is<JsonArrayConst>()) return;
  auto next = newFrame(Kind::Json);
  if (!next) return;
  next->title = cui::truncateText(label, 24);
  next->data = frame.data;  // shared: the child points into it
  next->root = child;
  pushFrame(std::move(next));
}

void CloudAppActivity::choosePickerOption(Frame& frame, const int ref) {
  if (frames_.size() < 2 || frame.pickerField < 0) return;
  Frame& parent = *frames_[frames_.size() - 2];
  JsonVariantConst option = frame.options.as<JsonArrayConst>()[static_cast<size_t>(ref)];
  const char* key = parent.def["fields"][static_cast<size_t>(frame.pickerField)]["key"] | "";
  if (!key[0] || option.isNull()) return;
  {
    RenderLock lock;
    parent.input[key] = cui::scalarText(option["value"]);
    parent.dirty = true;
  }
  popFrames(1);
}

void CloudAppActivity::refreshTop() {
  app.clearTapFlash();
  if (phase_ == Phase::Setup || phase_ == Phase::Failed) {
    retryConnect();
    return;
  }
  Frame* frame = top();
  if (!frame || job_) return;
  cacheDrop(frame->loadKey);
  {
    RenderLock lock;
    frame->loadKey.clear();
    frame->loadFailed = false;
    frame->dirty = true;
  }
  requestUpdate();
}

// --- actions -------------------------------------------------------------------------

void CloudAppActivity::setBanner(const std::string& text) {
  {
    RenderLock lock;
    banner_ = text;
  }
  requestUpdate();
}

void CloudAppActivity::saveStateValue(const char* key, const std::string& value) {
  RenderLock lock;
  if (value.empty())
    stateDoc_.remove(key);
  else
    stateDoc_[key] = value;
}

void CloudAppActivity::runAction(Frame& frame, JsonVariantConst action, JsonVariantConst item, const int index) {
  app.clearTapFlash();
  if (!action.is<JsonObjectConst>()) return;
  if (pending_.active || (job_ && !action["call"].isNull())) {
    setBanner(tr(STR_CLOUD_BUSY));
    return;
  }
  if (!banner_.empty()) setBanner(std::string());
  pending_.frameSerial = frame.serial;
  pending_.action = action;
  pending_.item.clear();
  if (!item.isNull()) pending_.item.set(item);
  pending_.index = index;
  pending_.active = true;

  JsonVariantConst confirm = action["confirm"];
  if (!confirm.isNull()) {
    cui::Scope s = scopeFor(frame);
    s.item = pending_.item.as<JsonVariantConst>();
    s.index = index;
    std::string heading = cui::expand(action["label"], s);
    if (heading.empty()) heading = tr(STR_CONFIRM);
    auto dialog = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, heading, cui::expand(confirm, s));
    if (!dialog) {
      pending_.active = false;
      return;
    }
    startActivityForResult(std::move(dialog), [this](const ActivityResult& result) {
      if (result.isCancelled) {
        pending_.active = false;
        return;
      }
      continueAction();
    });
    return;
  }
  continueAction();
}

void CloudAppActivity::continueAction() {
  Frame* frame = frameBySerial(pending_.frameSerial);
  if (!frame || !pending_.active) {
    pending_.active = false;
    return;
  }
  JsonVariantConst call = pending_.action["call"];
  if (!call.is<JsonObjectConst>()) {
    finishAction(nullptr);
    return;
  }
  cui::Scope s = scopeFor(*frame);
  s.item = pending_.item.as<JsonVariantConst>();
  s.index = pending_.index;
  LoadSpec spec;
  if (job_ || !loadSpecFor(*frame, call, s, spec)) {
    pending_.active = false;
    setBanner(job_ ? tr(STR_CLOUD_BUSY) : tr(STR_CLOUD_BAD_UI));
    return;
  }
  auto job = std::make_shared<CloudAppJob>();
  job->type = CloudAppJob::Type::Action;
  job->tool = spec.tool;
  job->args = spec.args;
  job->select = spec.select;
  job->frameSerial = frame->serial;
  if (!startJob(job)) {
    pending_.active = false;
    setBanner(tr(STR_CLOUD_ERR_FAILED));
    return;
  }
  setBanner(tr(STR_CLOUD_BUSY));
}

void CloudAppActivity::finishAction(const cloud::ResultPtr& callResult) {
  pending_.active = false;
  Frame* frame = frameBySerial(pending_.frameSerial);
  if (!frame) return;
  JsonVariantConst action = pending_.action;
  cui::Scope s = scopeFor(*frame);
  s.item = pending_.item.as<JsonVariantConst>();
  s.index = pending_.index;
  if (callResult) s.result = callResult->isJson ? callResult->json.as<JsonVariantConst>() : JsonVariantConst();

  bool stateChanged = false;
  for (JsonPairConst kv : action["set"].as<JsonObjectConst>()) {
    JsonDocument value(psramJson());
    std::string text;
    if (cui::expandValue(kv.value(), s, value.to<JsonVariant>())) text = cui::scalarText(value.as<JsonVariantConst>());
    saveStateValue(kv.key().c_str(), text);
    stateChanged = true;
  }
  if (stateChanged) {
    apps::saveState(appId_, stateDoc_);
    markAllDirty();
  }

  if (callResult) {
    // The call may have changed what other screens show (claimed coupons).
    cache_.clear();
    RenderLock lock;
    for (auto& f : frames_) {
      f->loadKey.clear();
      f->dirty = true;
    }
  }

  std::string message = cui::expand(action["message"], s);
  if (message.empty() && callResult && action["view"].isNull() && action["open"].isNull())
    message = callResult->isJson ? std::string(tr(STR_CLOUD_DONE))
                                 : cui::truncateText(cui::plainText(callResult->text.c_str()), 80);

  // Everything that reads the scope happens before `back` closes its frame.
  std::string title = cui::expand(action["title"], s);
  if (title.empty()) title = cui::expand(action["label"], s);
  std::unique_ptr<Frame> next;
  if (action["open"].is<const char*>()) {
    next = makeScreen(cui::expand(action["open"], s), action["params"], s);
  } else if (action["view"].is<const char*>()) {
    const char* view = action["view"].as<const char*>();
    // A text result has no JSON node: the viewer shows the result itself.
    const cloud::ResultPtr owner = callResult ? callResult : frame->data;
    next = makeViewer(title, cui::resolveData(view, s), strncmp(view, "result", 6) == 0 ? owner : nullptr);
  } else if (!action["url"].isNull()) {
    next = makeQr(title, cui::expand(action["url"], s));
  }
  int back = 0;
  if (action["back"].is<bool>())
    back = action["back"].as<bool>() ? 1 : 0;
  else
    back = action["back"] | 0;

  setBanner(message);
  if (back > 0) popFrames(back);
  if (next) {
    qrPainted_ = false;
    pushFrame(std::move(next));
  }
  requestUpdate();
}

void CloudAppActivity::submitForm(Frame& frame) {
  const cui::Scope s = scopeFor(frame);
  for (const int16_t index : frame.formFields) {
    JsonVariantConst field = frame.def["fields"][static_cast<size_t>(index)];
    const char* key = field["key"] | "";
    if (!(field["required"] | false) || (frame.input[key] | "")[0]) continue;
    std::string label = cui::expand(field["label"], s);
    if (label.empty()) label = key;
    setBanner(std::string(tr(STR_CLOUD_REQUIRED_MISSING)) + label);
    return;
  }
  runAction(frame, frame.def["submit"], JsonVariantConst(), -1);
}

void CloudAppActivity::selectTab(Frame& frame, const int tab) {
  if (tab < 0 || tab >= static_cast<int>(frame.tabs.size()) || tab == frame.tab) return;
  JsonDocument params(psramJson());
  JsonArrayConst staticTabs = frame.def["tabs"].as<JsonArrayConst>();
  if (staticTabs.size() > 0) {
    cui::expandValue(staticTabs[static_cast<size_t>(tab)]["params"], scopeFor(frame), params.to<JsonVariant>());
  } else {
    params.set(frame.tabParams.as<JsonArrayConst>()[static_cast<size_t>(tab)]);
  }
  {
    RenderLock lock;
    frame.tab = tab;
    for (JsonPairConst kv : params.as<JsonObjectConst>()) frame.params[kv.key()] = kv.value();
    frame.page = frame.def["page"]["start"] | 1;
    frame.nav.reset();
    frame.dirty = true;
  }
  requestUpdate();
}

void CloudAppActivity::changePage(Frame& frame, const int delta) {
  const int start = frame.def["page"]["start"] | 1;
  const int next = std::max(start, frame.page + delta);
  if (next == frame.page) return;
  {
    RenderLock lock;
    frame.page = next;
    frame.nav.reset();
    frame.dirty = true;
  }
  requestUpdate();
}

// --- input -------------------------------------------------------------------------

void CloudAppActivity::loop() {
  pump();
  UiListActivity::loop();
}

void CloudAppActivity::actionTrampoline(const freeink::ui::ActionEvent& event, void* user) {
  auto* self = static_cast<CloudAppActivity*>(user);
  switch (event.action) {
    case ACTION_BUTTON:
      self->tapButton(event.value);
      break;
    case ACTION_CARD:
      self->tapCard(event.value);
      break;
    case ACTION_TAB:
      self->tapTab(event.value);
      break;
    case ACTION_FIELD:
      self->tapField(event.value);
      break;
    case ACTION_STEP:
      self->stepField(event.value / 2, event.value % 2 ? 1 : -1);
      break;
    default:
      break;
  }
}

std::vector<CloudAppActivity::Button> CloudAppActivity::phaseButtons() const {
  std::vector<Button> buttons;
  buttons.reserve(3);
  buttons.push_back({phase_ == Phase::Setup ? tr(STR_CLOUD_REFRESH) : tr(STR_RETRY), BtnRetry, -1, true});
  if (phaseSignIn_) buttons.push_back({tr(STR_CLOUD_SIGN_IN), BtnSignIn, -1, true});
  buttons.push_back({tr(STR_CLOUD_APP_INFO), BtnInfo, -1, true});
  return buttons;
}

void CloudAppActivity::tapButton(const int index) {
  app.clearTapFlash();
  if (phase_ == Phase::Setup || phase_ == Phase::Failed) {
    const auto buttons = phaseButtons();
    if (index < 0 || index >= static_cast<int>(buttons.size())) return;
    switch (buttons[index].kind) {
      case BtnRetry:
        if (phase_ == Phase::Failed && hasUi_ && !uiDoc_["screens"].is<JsonObjectConst>()) {
          if (!loadUi()) return;
        }
        retryConnect();
        break;
      case BtnSignIn:
        openSignIn();
        break;
      case BtnInfo:
        openInfo();
        break;
      default:
        break;
    }
    return;
  }
  Frame* frame = top();
  if (!frame) return;
  if (index < 0) {  // form pager
    const int pages = formPages_.load();
    const int next = std::clamp(frame->formPage + (index == -1 ? -1 : 1), 0, std::max(0, pages - 1));
    RenderLock lock;
    frame->formPage = next;
    requestUpdate();
    return;
  }
  if (index >= static_cast<int>(frame->buttons.size())) return;
  const Button button = frame->buttons[index];
  if (!button.enabled) return;
  switch (button.kind) {
    case BtnAction:
      runAction(*frame, frame->def["actions"][static_cast<size_t>(button.ref)], JsonVariantConst(), -1);
      break;
    case BtnSubmit:
      submitForm(*frame);
      break;
    case BtnPrevPage:
      changePage(*frame, -1);
      break;
    case BtnNextPage:
      changePage(*frame, 1);
      break;
    case BtnRetry: {
      RenderLock lock;
      frame->loadFailed = false;
      frame->loadKey.clear();
      frame->dirty = true;
      requestUpdate();
      break;
    }
    case BtnGate:
      runAction(*frame, frame->def["requires"][static_cast<size_t>(button.ref)], JsonVariantConst(), -1);
      break;
    case BtnInfo:
      openInfo();
      break;
    case BtnSignIn:
      openSignIn();
      break;
    default:
      break;
  }
}

void CloudAppActivity::tapCard(const int index) {
  Frame* frame = top();
  if (!frame) return;
  runAction(*frame, frame->def["summary"][static_cast<size_t>(index)], JsonVariantConst(), -1);
}

void CloudAppActivity::tapTab(const int index) {
  app.clearTapFlash();
  Frame* frame = top();
  if (!frame) return;
  if (index == -2) {  // "more": the next window of tabs
    RenderLock lock;
    frame->tabWindow += 3;
    if (frame->tabWindow >= static_cast<int>(frame->tabs.size())) frame->tabWindow = 0;
    requestUpdate();
    return;
  }
  selectTab(*frame, index);
}

void CloudAppActivity::tapField(const int index) {
  app.clearTapFlash();
  Frame* frame = top();
  if (!frame || frame->kind != Kind::Form) return;
  JsonVariantConst field = frame->def["fields"][static_cast<size_t>(index)];
  const char* keyText = field["key"] | "";
  if (!keyText[0]) return;
  const std::string key = keyText;
  const char* type = field["type"] | "text";
  const cui::Scope s = scopeFor(*frame);
  std::string label = cui::expand(field["label"], s);
  if (label.empty()) label = key;

  if (!strcmp(type, "bool")) {
    const bool on = cui::Value::ofText(frame->input[key] | "").truthy();
    RenderLock lock;
    frame->input[key] = on ? "false" : "true";
    frame->dirty = true;
    requestUpdate();
    return;
  }
  if (!strcmp(type, "choice")) {
    auto picker = newFrame(Kind::Picker);
    if (!picker) return;
    picker->title = label;
    picker->pickerField = index;
    JsonVariantConst from = field["optionsFrom"];
    if (from.is<JsonObjectConst>()) {
      picker->def = from;  // loads like a list; rebuild() fills options
    } else {
      JsonArray options = picker->options.to<JsonArray>();
      for (JsonVariantConst o : field["options"].as<JsonArrayConst>()) {
        JsonObject option = options.add<JsonObject>();
        if (o.is<JsonObjectConst>()) {
          option["label"] = cui::expand(o["label"], s);
          option["value"] = o["value"].is<const char*>() ? cui::expand(o["value"], s) : cui::scalarText(o["value"]);
        } else {
          option["label"] = cui::scalarText(o);
          option["value"] = cui::scalarText(o);
        }
      }
    }
    pushFrame(std::move(picker));
    return;
  }
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(
      renderer, mappedInput, label, std::string(frame->input[key] | ""), kMaxKeyboard,
      (field["secret"] | false) ? InputType::Password : InputType::Text);
  if (!keyboard) return;
  const uint32_t serial = frame->serial;
  startActivityForResult(std::move(keyboard), [this, serial, key](const ActivityResult& result) {
    if (result.isCancelled) return;
    Frame* f = frameBySerial(serial);
    if (!f) return;
    RenderLock lock;
    const std::string& text = std::get<KeyboardResult>(result.data).text;
    if (text.empty())
      f->input.remove(key);
    else
      f->input[key] = text;
    f->dirty = true;
  });
}

void CloudAppActivity::stepField(const int index, const int direction) {
  Frame* frame = top();
  if (!frame || frame->kind != Kind::Form) return;
  JsonVariantConst field = frame->def["fields"][static_cast<size_t>(index)];
  const char* key = field["key"] | "";
  if (!key[0]) return;
  const double step = field["step"] | 1.0;
  const double lo = field["min"] | -1e9;
  const double hi = field["max"] | 1e9;
  double value = lo > -1e9 ? lo : 0;
  const char* current = frame->input[key] | "";
  if (current[0]) value = strtod(current, nullptr);
  value = std::clamp(value + direction * step, lo, hi);
  char text[24];
  if (value == std::floor(value))
    snprintf(text, sizeof(text), "%lld", static_cast<long long>(value));
  else
    snprintf(text, sizeof(text), "%.2f", value);
  {
    RenderLock lock;
    frame->input[key] = text;
    frame->dirty = true;
  }
  requestUpdate();
}

bool CloudAppActivity::handleCustomInput() {
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y) && HeaderActionTapTarget::contains(x, y)) {
    refreshTop();
    return true;
  }
  Frame* frame = top();
  if (phase_ == Phase::Ready && frame && frame->kind == Kind::Form) {
    const auto swipe = mappedInput.wasSwipe();
    if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
      tapButton(swipe == MappedInputManager::SwipeDir::Up ? -2 : -1);
      return true;
    }
  }
  return false;
}

void CloudAppActivity::onBackButton() {
  if (phase_ == Phase::Ready && frames_.size() > 1) {
    if (!banner_.empty()) setBanner(std::string());
    popFrames(1);
    return;
  }
  finish();
}

void CloudAppActivity::navigateButtons() {
  Frame* frame = top();
  if (phase_ == Phase::Ready && frame && frame->kind == Kind::Form) {
    buttonNavigator.onNextPress([this] { tapButton(-2); });
    buttonNavigator.onPreviousPress([this] { tapButton(-1); });
    return;
  }
  if (phase_ == Phase::Ready && frame && (frame->kind == Kind::Text || frame->kind == Kind::Detail)) {
    // Read-only pages: the side keys turn pages.
    buttonNavigator.onNextPress([this] {
      activeNav().requestScroll(activeNav().inputPageRows());
      requestUpdate();
    });
    buttonNavigator.onPreviousPress([this] {
      activeNav().requestScroll(-activeNav().inputPageRows());
      requestUpdate();
    });
    return;
  }
  UiListActivity::navigateButtons();
}

freeink::ui::ListNav& CloudAppActivity::activeNav() {
  Frame* frame = top();
  return phase_ == Phase::Ready && frame ? frame->nav : idleNav_;
}

int CloudAppActivity::listCount() const {
  const Frame* frame = top();
  if (phase_ != Phase::Ready || !frame || frame->kind == Kind::Form || frame->kind == Kind::Qr) return 0;
  return static_cast<int>(frame->rows.size());
}

void CloudAppActivity::activateIndex(const int index) {
  app.clearTapFlash();
  Frame* frame = top();
  if (phase_ != Phase::Ready || !frame || index < 0 || index >= static_cast<int>(frame->rows.size())) return;
  const Row& row = frame->rows[static_cast<size_t>(index)];
  if (row.opensText) {
    openText(row.title.c_str(), row.subtitle.c_str());
    return;
  }
  if (!row.tappable) return;
  const int ref = row.ref;
  if (ref == kInfoRow) {
    openInfo();
    return;
  }
  switch (frame->kind) {
    case Kind::Menu:
      runAction(*frame, frame->def["items"][static_cast<size_t>(ref)], JsonVariantConst(), -1);
      break;
    case Kind::List: {
      std::string key;
      const JsonVariantConst item = listItemAt(*frame, ref, key);
      runAction(*frame, frame->def["tap"], item, ref);
      break;
    }
    case Kind::Detail: {
      const int section = ref / 1000;
      const int i = ref % 1000;
      JsonVariantConst sections = frame->def["sections"];
      JsonVariantConst sec = sections.is<JsonArrayConst>() ? sections[static_cast<size_t>(section)] : frame->def;
      cui::Scope s = scopeFor(*frame);
      JsonVariantConst items = cui::resolveData(sec["items"] | "", s);
      runAction(*frame, sec["tap"], items[static_cast<size_t>(i)], i);
      break;
    }
    case Kind::Json:
      openJsonChild(*frame, ref);
      break;
    case Kind::Picker:
      choosePickerOption(*frame, ref);
      break;
    default:
      break;
  }
}

const char* CloudAppActivity::headerTitle() const {
  const Frame* frame = top();
  if (phase_ == Phase::Ready && frame) return frame->title.c_str();
  return appName_.c_str();
}
