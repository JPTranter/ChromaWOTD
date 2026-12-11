// wake_schedule.h — daily refresh schedule for ChromaWOTD.
//
// PURE (no ESP32/Arduino headers): given the current local time, return the
// number of seconds until the next scheduled refresh. Host-testable; the
// deep-sleep glue (esp_sleep_enable_timer_wakeup) lives in main.cpp.
//
// The device refreshes at three fixed local slots — morning, midday, evening —
// and stays asleep through the night, so a full ~25 s pigment sweep happens
// 3×/day instead of continuously.

#pragma once
#include <time.h>

struct WakeSlot { int hour; int minute; };

// Scheduled refresh slots, local time (order matters: ascending).
extern const WakeSlot kCcWakeSlots[];
extern const int      kCcWakeSlotCount;

// Seconds from `now` to the next scheduled slot. Always > 0: if `now` is at or
// past the last slot of the day, it rolls over to tomorrow's first slot.
int cc_secondsUntilNextWake(const struct tm& now);

// A wake that lands shortly BEFORE a slot is that slot, not an extra refresh.
//
// RTC drift (and the 100 ms getLocalTime probe in armSleepAndSleep) can wake the device
// a few seconds early; without tolerance the device renders, sees the coming slot as still
// ahead, sleeps the minimum interval, and renders a second time ~60 s later for the same slot
// (Claude review 1.2/2.2). 120 s is comfortably larger than the drift seen on hardware and far
// smaller than the gap between slots.
static constexpr int CC_WAKE_SLOT_TOLERANCE_SEC = 120;

// cc_secondsUntilNextWake, but a `now` within `toleranceSec` before a slot counts as that slot.
int cc_secondsUntilNextWakeTolerant(const struct tm& now, int toleranceSec);

// Is this wake serving an upcoming slot? If so `out` receives that slot, and the CALLER must evaluate
// content policy at the SLOT time, not at the wake time: a 17:58:30 wake serves 18:00, so the evening
// rules (word of the day, tomorrow's forecast) apply even though the clock still reads 17:58.
// Missing this was a real defect - the panel kept "today's" weather all night.
bool cc_servesNextSlot(const struct tm& now, int toleranceSec, WakeSlot* out);
