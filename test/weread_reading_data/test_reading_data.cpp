#include <cassert>
#include <iostream>

#include "src/activities/reader/PageTurnBackpressure.h"
#include "src/activities/weread/WeReadPageWindow.h"
#include "src/activities/weread/WeReadReadingData.h"

int main() {
  PageTurnBackpressure turns;
  assert(!turns.enqueue(1, 100));
  assert(turns.enqueue(1, 120));
  for (uint32_t i = 121; i < 500; ++i) assert(!turns.enqueue(1, i));
  assert(turns.take() == 1 && !turns.pending());
  assert(turns.take() == 0);
  assert(!turns.enqueue(1, 600));
  assert(!turns.enqueue(-1, 650));
  assert(turns.take() == -1);  // Most recent direction wins; no runaway backlog.
  turns.enqueue(1, 2200);
  assert(turns.enqueue(1, 2250));
  turns.clear();
  assert(turns.take() == 0);

  for (size_t count : {0U, 1U, 4U, 5U, 10U, 12U, 17U}) {
    size_t offset = 0, seen = 0;
    do {
      seen += std::min(size_t(4), count - offset);
    } while (WeReadUi::advanceBatchPage(count, offset));
    assert(seen == count);
    assert(!WeReadUi::advanceBatchPage(count, offset));
  }
  // BoBo Cloud's summary (GET /api/device/v1/weread/readdata); the gateway's three answers are trimmed and
  // tested on the server (bobo-cloud src/lib/weread/compact.ts).
  WeReadSkill::Stats out;
  JsonDocument doc;
  assert(
      deserializeJson(
          doc,
          R"({"overall":{"totalReadTime":3661,"readDays":2,"preferCategory":"文学","preferTime":"深夜","preferAuthor":"A","readCount":"12本","finishedCount":"3本","notesText":"21条","longest":[{"title":"Book","seconds":1000},{"title":"Audio","seconds":900}]},"monthly":{"totalReadTime":120,"readDays":1,"dayAverageReadTime":20},"weekly":null})") ==
      DeserializationError::Ok);
  assert(WeReadSkill::parseReadSummary(doc.as<JsonVariantConst>(), out));
  assert(out.totalReadTime == 3661 && out.readDays == 2 && out.valid);
  assert(out.notesText == "21条" && out.readCount == "12本" && out.finishedCount == "3本");
  assert(out.preferCategory == "文学" && out.preferTime == "深夜" && out.preferAuthor == "A");
  assert(out.longest[0].title == "Book" && out.longest[1].title == "Audio" && out.longest[0].seconds == 1000);
  assert(out.monthValid && out.monthReadTime == 120 && out.monthAverage == 20);
  assert(out.rankText.empty() && !out.weekValid);  // no weekly answer: no rank
  deserializeJson(doc, R"({"overall":{"totalReadTime":0,"readDays":0},"weekly":{"rankText":"朋友中排第3名"}})");
  WeReadSkill::Stats week;
  assert(WeReadSkill::parseReadSummary(doc.as<JsonVariantConst>(), week) && week.weekValid && !week.monthValid);
  assert(week.rankText == "朋友中排第3名");
  for (const char* bad : {"{}", "[]", R"({"error":"weread_key_missing"})", R"({"overall":{"totalReadTime":"123"}})"}) {
    deserializeJson(doc, bad);
    WeReadSkill::Stats none;
    assert(!WeReadSkill::parseReadSummary(doc.as<JsonVariantConst>(), none) && !none.valid);
  }
  std::cout << "Reading data contracts passed\n";
}
