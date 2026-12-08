#pragma once

#include <ArduinoJson.h>
#include <bobo/text.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bobo::svc {
enum class Result : int32_t;
}
namespace media::sources::detail {
struct Destination;
}

// BoBo 云服务客户端（协议见 bobo-cloud/docs/API.md）。
// - 设备令牌保存在 NVS（命名空间 "bobo"），整片擦除前一直有效，SD 卡更换不影响。
// - 后台上报开一次联网窗口：开机时，之后醒着每 14 分钟一次；Wi-Fi 因别的事连着时提前上报（tick()）。
// - 所有网络调用都是阻塞的，只能在工作任务或 Activity 的回调里调用，不要在渲染任务里调用；Wi-Fi 没连时
//   先连上（最多等 15 秒）。
namespace bobocloud {

struct Status {
  bool registered = false;     // 已拿到设备令牌
  bool bound = false;          // 已绑定 BoBo 账号（离线时取上次上报的结果）
  // Uses the existing alignment gap before ownerName. Never persisted: distinguishes an explicit
  // current owner ID in an authenticated response from setOwnerIds' legacy username fallback.
  bool liveOwnerId = false;
  std::string ownerName;       // 账号昵称
  std::string ownerAvatarUrl;  // 账号头像地址，没有为空
  std::string ownerId;         // 账号 id（新版云端随上报、登录下发），未知为空
  std::string ownerUsername;   // 账号用户名
  std::string deviceName;      // 网页上设置的设备名
  std::string channel;         // 当前更新通道：stable / beta / dev
  uint8_t channelMask = 0;     // 允许的通道：bit0 stable、bit1 beta、bit2 dev
  bool lastCheckinOk = false;
  uint32_t lastCheckinMs = 0;
  bool updateAvailable = false;
  std::string updateVersion;
  int updateBuild = 0;
};

struct UpdateInfo {
  std::string releaseId, version, title, notes, channel, url, sha256;
  int build = 0;
  size_t size = 0;
  bool mandatory = false;
};

// 历史版本列表里的一项（不含下载地址；回退时再用 fetchRelease 取）。
struct ReleaseInfo {
  std::string releaseId, version, title, notes, channel, publishedAt;
  int build = 0;
  size_t size = 0;
  bool installed = false;
};

// 账号管理网页（设备上显示二维码引导用户打开）。
constexpr const char* kAccountPath = "/account";

struct DeviceCode {
  std::string deviceCode, userCode, verifyUrl;
  int interval = 5;
  int expiresIn = 600;
};

enum class PollResult { Pending, SlowDown, Approved, Denied, Expired, Error };

const char* hardwareId();  // bobo-<12 位小写 STA MAC>
const char* firmwareVersion();
int firmwareBuild();

// 主循环里调用：上报到时间就开联网窗口（在线模式），Wi-Fi 连着时顺带提前上报。开销极小。
void tick();

// 当前状态快照（线程安全）。
Status status();

// One coalesced, single-consumer signal for a serial sync executor, not a network call.
// Only a successful bound check-in with an explicit server owner id may publish it.
// Pass openedAtMs (esp_timer monotonic clock), not the time of consumption, to Window::onCheckin.
// Recheck accountGeneration before dispatch/application; the journal session also fences SD/USB changes.
// Off in 2.6: src/sync/SyncFeature.h (BOBO_SYNC_V1 = 0); takeSyncCheckin() then always answers false.
#include "../sync/SyncFeature.h"
struct SyncCheckin {
  uint64_t openedAtMs;
  uint32_t generation;
  char ownerId[37];
};
bool takeSyncCheckin(SyncCheckin& out);

// 同步上报一次（kind: "boot" | "online" | "heartbeat"）。返回是否成功。
bool checkin(const char* kind);
// 小智激活码：设备等待绑定小智时随上报带上（state.xiaozhiActivation），BoBo 网页“小智”里
// 就能一键把这台设备绑到用户的智能体。传空字符串表示不再等待。只改内存并请求一次后台上报，
// 任何任务都能调用（包括 PSRAM 栈上的语音任务）。
void setXiaozhiActivation(const char* code);

// OTA：查询分配给本设备的更新。返回 -1 网络/服务错误，0 无更新，1 有更新（填充 out）。
int checkUpdate(UpdateInfo& out);
// 本设备可见的历史版本（按构建号从新到旧）。失败返回 false。
bool listReleases(std::vector<ReleaseInfo>& out, std::string& currentChannel);
// 取指定版本的下载信息（可以比当前版本旧，用于回退）。返回 -1 失败，0 不可用，1 成功。
int fetchRelease(const std::string& releaseId, UpdateInfo& out);
// 切换更新通道。返回 1 成功，0 无权限（例如内测版需要内测资格），-1 网络错误。
int setChannel(const char* channel);
// 账号管理网页的完整地址。
std::string accountUrl();
void reportOta(const std::string& releaseId, const char* status, int toBuild, const char* error = "");
// 设备任务的结果：POST /api/device/v1/tasks/<id>，body {"status": "done" | "failed", "result"}（result 不超过 300 字）。
// 签到时没能当场做完的任务（install_app，apps/InstallTaskRunner.h）做完后用它回报；在回报之前云端每次签到都会重发。
// 阻塞（Wi-Fi 没连时先连上），只能在工作任务里调用。返回 true：云端已收下，或这次回报永远不会被收下（任务已不在）；
// false：网络错误、5xx、429，稍后再报。
bool reportTask(const char* id, bool ok, const char* result);

// 设备端登录（RFC 8628）。
bool requestDeviceCode(DeviceCode& out);
PollResult pollDeviceCode(const std::string& deviceCode, std::string& userName);
bool logout();

// Support-only HTTPS transport: validates certificates, never redirects, never
// registers/checks in implicitly, never logs payload/response. Worker task only.
// Returns HTTP code, -1 on transport failure, 401 if no bound device token.
int supportRequest(bool upload, const uint8_t* body, size_t bodySize, char* response, size_t responseCapacity,
                   const std::atomic<bool>& cancelled);

// AI 网关：小智以外的 AI 对话按 BoBo 账号余额计费（协议见 bobo-cloud docs/API.md §6.5）。
// 网关地址（wss://…/api/ai/v1/realtime）与握手用的 Authorization 值；设备尚未登记时返回 false。
// 只读缓存的设备令牌，不联网、不阻塞（在 UI 任务里调用）。
bool aiGateway(std::string& url, std::string& authorization);
// 本模块以外发往 BoBo 云端的请求（应用商店目录：带上它，云端才会给出账号自己的「我的应用」）用的 Authorization 值：
// "Bearer <设备令牌>"；设备尚未登记时为空。只读缓存的设备令牌，不联网、不阻塞，任何任务都能调用。只能发给 BOBO_CLOUD_URL。
std::string authorization();
struct AiVoice {
  std::string id;
  std::string name;
};
// 管理员开放的一项实时语音服务（阶跃星辰、MOSS Live……）。
struct AiService {
  std::string slug;  // 连接网关时的 ?provider=
  std::string name;
  bool voices = false;     // 有官方音色可选（voiceList）
  bool webSearch = false;  // 服务自带联网搜索
  bool tools = false;      // 支持设备工具与应用工具
  std::vector<AiVoice> voiceList;
};
struct AiAccount {
  bool canStart = false;            // 余额够开始一次对话
  std::string balance;              // 例如 "¥12.30"
  std::vector<AiService> services;  // 可用的语音服务（顺序同网站）
};
// 查询 AI 余额（工作任务里调用）。返回 HTTP 状态：200 成功，403 设备未登录账号；-1 网络错误。
int aiAccount(AiAccount& out);

// 云端应用（协议见 bobo-cloud docs/API.md「设备端应用」）：用户在 BoBo 网站「应用与连接」里添加的应用，
// 工具在云端执行。两个调用都会阻塞（单次工具调用最长约 35 秒），只能在工作任务里调用。
// 响应放进 PSRAM（最多 96 KB），不受 call() 的 16 KB 上限约束。
struct AppCallResult {
  bool ok = false;         // 工具执行成功（HTTP 200 且 "ok": true）
  bool truncated = false;  // text 在 maxChars 处被截断（不再是合法 JSON）
  std::string text;        // 工具返回的文本；ok 为 false 时是原始错误文本
  std::string error;       // 非 200 时的错误码：not_bound、unknown_tool、auth_required、rate_limited……
  std::string message;     // 简短的错误说明
};
// GET /api/device/v1/apps/cloud<query>。query 为 "" 或 "?tools=0"、"?id=<连接 id>"。
// 返回 HTTP 状态（200 时填充 out；403 未绑定账号），-1 为网络错误。
int appsList(const char* query, JsonDocument& out);
// POST /api/device/v1/apps/call。argsJson 是 JSON 对象文本，selectJson 是点路径数组的 JSON 文本或空，
// maxChars 为 0 时用服务器默认值。返回 HTTP 状态，-1 为网络错误。
int appCall(const std::string& tool, const std::string& argsJson, const std::string& selectJson, size_t maxChars,
            AppCallResult& out);

// 规划（事项、提醒卡、手账、记忆、胶囊仓，协议见 bobo-cloud docs/API.md「设备端规划」）：
// method + /api/device/v1/planner/<path>，body 为空时不带请求体。阻塞，只能在工作任务里调用；
// 响应放进 PSRAM（最大 96 KB）。返回 HTTP 状态（200 成功，403 未绑定账号，400 时 out["message"]
// 是给用户看的说明），-1 为网络错误。
int plannerRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out,
                   const std::atomic<bool>* cancelled = nullptr);

// 闪念胶囊录音：POST planner/capture-audio，请求体是 SD 上的 BCAP 文件 `file`（2 KB 一块流式读出，
// Content-Length 为文件大小，超时 45 秒）。captureId 让重传幂等。阻塞，只能在工作任务里调用；cancelled
// 在发送请求体时逐块检查。返回 HTTP 状态（200 成功，out 是 {id, status, text?}；400/413/415 永久失败），
// -1 为网络错误或已取消，kUploadUnreadable 为文件打不开。
// 文件名以 .jcap 结尾（“瞬间”的旁白）时多带 X-Capture-Intent: journal。
// 文件名是 `...@<胶囊 id>.bcap`（在胶囊页 / 对话页长按胶囊键录的，见 ai/CapsuleRecorder.h）时多带
// X-Capture-Ref: <胶囊 id>（胶囊仓的 capture id 或事项 id），云端把这段话追加到那条胶囊的对话里。
constexpr int kUploadUnreadable = -2;
int plannerUpload(const char* file, const char* captureId, uint64_t startedAtMs, uint32_t durationMs, JsonDocument& out,
                  const std::atomic<bool>* cancelled = nullptr);
// 胶囊的照片：POST planner/capture-image，请求体是 SD 上的 JPEG `file`（≤ 2 MiB，image/jpeg）。target 是胶囊 id（UUID，
// 在胶囊仓里补的，发 X-Capture-Ref）或那段录音的上传 ID（发 X-Capture-Id）。plannerUpload 遇到 .jpg 文件就转到这里
// （胶囊队列的照片走同一个工作任务）。返回 HTTP 状态（任何 2xx 记为 200，out 是 {id, linked}；400/409/413 永久失败），
// -1 为网络错误或已取消，kUploadUnreadable 为文件打不开。
int plannerPhotoUpload(const char* file, const char* target, JsonDocument& out,
                       const std::atomic<bool>* cancelled = nullptr);

// 天气（协议见 bobo-cloud docs/API.md「设备端天气」）：method + /api/device/v1/weather<path>，path 为 "" 或
// "/cities"。阻塞，只能在工作任务里调用；响应放进 PSRAM。返回 HTTP 状态（200 成功，403 未绑定账号，400/404 时
// out["message"] 是给用户看的说明），-1 为网络错误。只有 GET 在 401 后重新上报再试一次。
int weatherRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out,
                   const std::atomic<bool>* cancelled = nullptr);

// 我的地址（协议见 bobo-cloud docs/API.md「我的地址」）：GET /api/device/v1/places →
// {"places":[{id,label,kind,address,city,lat,lng,default}]}（坐标 GCJ-02）。阻塞，只能在工作任务里调用；响应放进
// PSRAM。返回 HTTP 状态（200 成功，403 未绑定账号），-1 为网络错误。401 后重新上报再试一次。
int placesRequest(JsonDocument& out, const std::atomic<bool>* cancelled = nullptr);

// 画报：method + /api/device/v1/posters<path>，path 为 "" 或 "/<id>"。阻塞，只能在
// 工作任务里调用；响应放进 PSRAM。timeoutMs 是单次网络操作的超时。不会为此登记设备：还没有设备令牌时返回 401。
// 返回 HTTP 状态，-1 为网络错误或已取消。
int posterRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out,
                  int timeoutMs, const std::atomic<bool>* cancelled = nullptr);
// 下载一张画报图片：url 是 https 地址或以 / 开头的云端路径，只有发往 BoBo 云端的请求带设备令牌。onData 返回 false
// 中止。返回 HTTP 状态，-1 为网络错误、中止或已取消。
int posterDownload(const std::string& url, const std::function<bool(const uint8_t*, size_t)>& onData, int timeoutMs,
                   const std::atomic<bool>* cancelled = nullptr);

// 微信读书 Skill（协议见 bobo-cloud docs/API.md「设备端微信读书」）：API Key 只保存在 BoBo 云端。
// wereadSkill：POST /api/device/v1/weread/skill，body 为 {"api_name":"/book/info","params":{…}}；200 时 out 是网关回包原文
// （最多 maxBytes，超过按失败处理）；非 200 时 out 为空、error 是服务器的错误码（weread_key_missing、weread_key_rejected、
// unknown_api……）。只读转发，401 后重新上报再试一次。
// wereadRequest：method + /api/device/v1/weread<path>（GET /skill 查云端是否已有 Key；POST /key 迁移旧 Key），JSON 进 out。
// 都会阻塞，只能在工作任务里调用。返回 HTTP 状态，-1 为网络错误。
int wereadSkill(const std::string& body, String& out, size_t maxBytes, std::string& error);
int wereadRequest(const char* method, const std::string& path, const std::string& body, JsonDocument& out);
// wereadStream：服务端裁剪好的精简接口（GET /underlines、GET /readdata、POST /books，见 docs/API.md §6.8），
// method + /api/device/v1/weread<path>。200 的回包按块交给 onData，不整段缓存（onData 返回 false 中止）。
// etag 非空时带 If-None-Match：304 时不调用 onData；200 时换成新的 ETag。非 200 时 error 是服务器的错误码。
// 只读，401 后重新上报再试一次。阻塞，只能在工作任务里调用。返回 HTTP 状态，-1 为网络错误或中止。
int wereadStream(const char* method, const std::string& path, const std::string& body, std::string* etag,
                 const std::function<bool(const uint8_t*, size_t)>& onData, std::string& error);

// 设备上按账号保存的数据（阅读统计）用的账号键："id:<账号 id>"；云端还没下发 id 时为 "user:<小写用户名>"；
// 没登录账号时为空。legacy 非空时填入同一账号的 "user:" 键（用来迁移 id 下发之前的数据）。任何任务都能调用。
std::string accountKey(std::string* legacy = nullptr);
// 登录的账号可能变了（上报、登录、退出）时加一。无锁。
uint32_t accountGeneration();
// 账号主人真的变了（绑定、解绑、换号、首次得知账号 id）时才加一；普通上报不变。
// 宠物、AI 设置页、语音奖励用它来防“迟到的回包记给别人”。无锁。见 OwnerEpoch.h。
uint32_t ownerEpoch();
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
// 开发版：模拟一次主人不变的上报（只加 accountGeneration），返回累计次数。
uint32_t devTouchAccountFields();
#endif

// Worker-only transport for media::sources::resolve. One fixed-origin authenticated GET. No
// implicit registration, redirect, cached fallback or media connection. Not exported to apps.
bobo::svc::Result requestMediaSource(const std::string& id, uint32_t generation, media::sources::detail::Destination out);

// 阅读统计（协议见 bobo-cloud docs/API.md「阅读统计」）：POST /api/device/v1/reading-stats，
// body 为 {account, days:[{date, seconds, sessions, hours[24]}], books:[{key, title, seconds, lastReadAt}]}。
// 都是绝对值，重复上传无害，所以 401 后重新上报再试一次。阻塞，只能在工作任务里调用。
// 返回 HTTP 状态（200 成功，403 未绑定账号，409 账号已不是这台设备的主人，400 内容不合法），-1 为网络错误或已取消。
int readingStatsUpload(const std::string& body, JsonDocument& out, const std::atomic<bool>* cancelled = nullptr);

// 云端调用的互斥：OTA 下载期间暂停后台上报。
void setBusy(bool busy);

}  // namespace bobocloud
