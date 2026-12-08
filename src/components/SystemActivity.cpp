#include "SystemActivity.h"
#include "apps/WeReadInstall.h"

#include <I18n.h>
#include <bobo/net_wifi.h>

#include <cstdio>

#include <bobo/net.h>
#include "activities/reader/WeReadStreamer.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadJobRunner.h"
#include "ai/CapsuleQueue.h"
#include "setup/WebSetupService.h"
namespace SystemActivity {
bool text(char* output, size_t size) {
  if (!output || !size) return false;
  output[0] = 0;
  const char* label = nullptr;
  const bool installed = weread::installed();
  if (WebSetupService::busy())
    label = tr(STR_CC_SETUP);
  else if (bobo::net::userConnecting())  // background windows stay quiet
    label = tr(STR_CC_CONNECTING);
  else if (const auto transfer = installed ? WeReadStreamer::transfer() : WeReadStreamer::Transfer{};
           transfer.active || (installed && WeReadStreamer::activeDownload()))
    label = transfer.wholeBook ? tr(STR_CC_DOWNLOADING) : tr(STR_CC_CHAPTER);
  else if (const auto job = installed ? WeReadJobRunner::activeJob() : WeReadJobRunner::Job::None;
           job != WeReadJobRunner::Job::None) {
    switch (job) {
      case WeReadJobRunner::Job::Login:
        label = tr(STR_CC_LOGIN);
        break;
      case WeReadJobRunner::Job::DownloadBook:
        label = tr(STR_CC_DOWNLOADING);
        break;
      case WeReadJobRunner::Job::SyncShelf:
        label = tr(STR_CC_SHELF);
        break;
      default:
        label = tr(STR_CC_LOADING);
        break;
    }
  } else if (const auto& worker = WeReadBackground::instance();
             worker.busy() && (installed || worker.activeJob() == WeReadBackground::Job::LocalCovers)) {
    using Job = WeReadBackground::Job;
    switch (worker.activeJob()) {
      case Job::ReadingSync:
        label = tr(STR_CC_SYNCING);
        break;
      case Job::Highlights:
      case Job::Thoughts:
        label = tr(STR_CC_COMMUNITY);
        break;
      case Job::Search:
        label = tr(STR_CC_SEARCH);
        break;
      case Job::AddToShelf:
        label = tr(STR_CC_ADD_SHELF);
        break;
      case Job::Covers:
      case Job::LocalCovers:
        label = tr(STR_CC_COVERS);
        break;
      default:
        label = tr(STR_CC_LOADING);
        break;
    }
  } else if (voice::capsule::uploading()) {
    label = tr(STR_CC_CAPSULE_UPLOAD);
  }
  if (label) snprintf(output, size, "%s", label);
  return label != nullptr;
}
}  // namespace SystemActivity
