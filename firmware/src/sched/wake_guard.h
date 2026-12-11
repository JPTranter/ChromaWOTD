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

// A "storm" is five wakes WITHIN this window. Five taps spread over an afternoon are a user, not a
// fault, and must not cost them their buttons for the next sleep interval (which can be 12 hours).
static constexpr uint32_t CC_EXT1_STREAK_WINDOW_SEC = 600;

struct WakeArmDecision {
    bool armButtons;     // false => sleep with the timer alone, for this cycle only
    bool suppressed;     // true => THIS cycle is the suppressed one (log it)
    uint32_t nextStreak; // what the caller stores back into RTC memory
};

// `streak` is the counter as stored; `buttonWake` is whether this wake came from ext1;
// `secondsSincePrevButtonWake` is how long ago the previous button wake happened (UINT32_MAX when
// there is no previous one in this power cycle). A timer wake always clears the counter, and a gap
// longer than the window restarts it, so normal use can never accumulate into a suppression.
inline WakeArmDecision cc_wakeArmDecision(uint32_t streak, bool buttonWake,
                                          uint32_t secondsSincePrevButtonWake) {
    if (!buttonWake)
        return WakeArmDecision{true, false, 0};
    const uint32_t carried =
        (secondsSincePrevButtonWake > CC_EXT1_STREAK_WINDOW_SEC) ? 0u : streak;
    const uint32_t next = carried + 1;
    if (next >= CC_EXT1_STREAK_LIMIT)
        return WakeArmDecision{false, true, 0};
    return WakeArmDecision{true, false, next};
}
