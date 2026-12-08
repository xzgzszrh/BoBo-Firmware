#pragma once

#include <cstddef>
#include <cstdint>

// Curated IANA-style timezone list for the clock. Each entry carries the POSIX
// TZ rule newlib applies in localtime_r(), so zones with daylight saving get
// the correct wall time year-round from a UTC-keeping RTC — the old biased
// quarter-hour UTC offset could not represent DST at all.
//
// APPEND ONLY: CrossPointSettings::clockTimezone persists an index into this
// table, so reordering or removing entries retargets users' saved zones.
struct TimezoneInfo {
  const char* name;     // shown in the picker; city/region names stay untranslated
  const char* posixTz;  // POSIX TZ rule, e.g. "CET-1CEST,M3.5.0,M10.5.0/3"
  int16_t stdOffsetQ;   // standard (non-DST) offset in quarter hours, for display
                        // and for migrating the legacy clockUtcOffsetQ setting
};

namespace timezones {

const TimezoneInfo* table();
size_t count();

// SETTINGS.clockTimezone when valid; otherwise the legacy clockUtcOffsetQ
// mapped to the first entry with the same standard offset, falling back to
// autoIndex(). 255 in the setting means "never chosen".
uint8_t activeIndex();

// The zone used while none was ever chosen: the BoBo account's zone (the cloud's
// planner time zone, which GET /api/device/v1/posters reports as "tz"; kept in
// state.json), else China Standard Time (UTC+8) for a Chinese UI, else UTC.
// Before this a device nobody had set showed UTC (14:40 at 22:40 in China).
uint8_t autoIndex();

// The account's zone as the cloud reports it (an IANA name, e.g. "Asia/Shanghai";
// names outside the table are ignored). Any task; tick() applies it.
void noteCloudZone(const char* iana);

// Main loop: saves a newly reported account zone and re-applies the clock when
// it, or the UI language, changes the automatic zone.
void tick();

// Format an entry's standard offset as "UTC+HH:MM" / "UTC-H:MM" / "UTC".
void formatOffset(uint8_t index, char* buf, size_t bufSize);

// Push the active zone's TZ rule into HalClock. Call once at boot after
// settings load, and again whenever clockTimezone changes.
void applyToClock();

}  // namespace timezones
