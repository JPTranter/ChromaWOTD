// wake_guard.h — should the next sleep arm the button wake?
//
// PURE (no Arduino/ESP32 headers): the decision is arithmetic on a counter kept in RTC memory,
// so it is unit-testable without hardware. main.cpp keeps the counter and does the arming.
//
// Why this exists (Claude review 2026-12-10, finding 1.1): the original guard logged
// "suppressed ... timer only" and then set the streak to 0 BEFORE the arming loop, whose guard
// re-read that cleared counter. The loop therefore armed all three pads anyway. A pad that floats
// or is intermittently shorted would wake the device forever and flatten the pack, while the log
// claimed the opposite.

#pragma once

#include <cstdint>

// Consecutive button wakes tolerated before one cycle is forced to be timer-only.
static constexpr uint32_t CC_EXT1_STREAK_LIMIT = 5;

struct WakeArmDecision {
    bool armButtons;     // false => sleep with the timer alone, for this cycle only
    bool suppressed;     // true => THIS cycle is the suppressed one (log it)
    uint32_t nextStreak; // what the caller stores back into RTC memory
};

// `streak` is the counter as stored; `buttonWake` is whether this wake came from ext1.
// A timer wake always clears the counter, so a single scheduled cycle restores normal button
// behaviour even after a storm.
inline WakeArmDecision cc_wakeArmDecision(uint32_t streak, bool buttonWake) {
    const uint32_t next = buttonWake ? streak + 1 : 0;
    if (next >= CC_EXT1_STREAK_LIMIT)
        return WakeArmDecision{false, true, 0};
    return WakeArmDecision{true, false, next};
}
