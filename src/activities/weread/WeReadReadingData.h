#pragma once
#include <ArduinoJson.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>

namespace WeReadSkill {
struct ReadingBook {
  std::string title;
  uint32_t seconds = 0;
};

struct Stats {
  uint32_t totalReadTime = 0;  // seconds
  uint32_t readDays = 0;
  uint32_t monthReadTime = 0;  // seconds
  uint32_t monthReadDays = 0;
  uint32_t userRank = 0;  // Legacy cache only; rankText is the weekly friend rank.
  uint32_t monthAverage = 0;
  bool monthValid = false;
  bool weekValid = false;
  std::string rankText;
  std::string avatarUrl;
  std::string preferTime;
  std::string preferAuthor;
  std::string readCount;
  std::string finishedCount;
  std::string notesText;
  std::array<ReadingBook, 12> longest;
  uint32_t notesCount = 0;
  std::string nickname;
  std::string preferCategory;
  bool valid = false;
};

// BoBo Cloud's reading-data summary (GET /api/device/v1/weread/readdata): the
// cloud already picked what the Me page shows out of the three /readdata/detail
// answers (overall / monthly / weekly, ~60 KB each). overall is required;
// monthly and weekly are null when WeRead had none.
inline bool parseReadSummary(JsonVariantConst root, Stats& out) {
  const JsonVariantConst overall = root["overall"];
  if (!overall.is<JsonObjectConst>() || !overall["totalReadTime"].is<uint32_t>()) return false;
  out.totalReadTime = overall["totalReadTime"] | 0U;
  out.readDays = overall["readDays"] | 0U;
  out.preferCategory = overall["preferCategory"] | "";
  out.preferTime = overall["preferTime"] | "";
  out.preferAuthor = overall["preferAuthor"] | "";
  out.readCount = overall["readCount"] | "";
  out.finishedCount = overall["finishedCount"] | "";
  out.notesText = overall["notesText"] | "";
  size_t index = 0;
  for (JsonObjectConst book : overall["longest"].as<JsonArrayConst>()) {
    if (index >= out.longest.size()) break;
    out.longest[index].title = book["title"] | "";
    out.longest[index++].seconds = book["seconds"] | 0U;
  }
  out.valid = true;
  const JsonVariantConst month = root["monthly"];
  if (month.is<JsonObjectConst>()) {
    out.monthReadTime = month["totalReadTime"] | 0U;
    out.monthReadDays = month["readDays"] | 0U;
    out.monthAverage = month["dayAverageReadTime"] | 0U;
    out.monthValid = true;
  }
  const JsonVariantConst week = root["weekly"];
  if (week.is<JsonObjectConst>()) {
    out.rankText = week["rankText"] | "";
    out.weekValid = true;
  }
  return true;
}

}  // namespace WeReadSkill
