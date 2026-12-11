// wake_schedule.cpp — see wake_schedule.h.
#include "sched/wake_schedule.h"

const WakeSlot kCcWakeSlots[] = {
    { 6,  0},   // morning
    {12, 30},   // midday
    {18,  0},   // evening
};
const int kCcWakeSlotCount = sizeof(kCcWakeSlots) / sizeof(kCcWakeSlots[0]);

int cc_secondsUntilNextWake(const struct tm& now) {
    const int nowSec = now.tm_hour * 3600 + now.tm_min * 60 + now.tm_sec;

    for (int i = 0; i < kCcWakeSlotCount; i++) {
        const int slotSec = kCcWakeSlots[i].hour * 3600 + kCcWakeSlots[i].minute * 60;
        if (slotSec > nowSec) return slotSec - nowSec;   // strictly next slot
    }

    // Past the last slot of the day -> roll over to tomorrow's first slot.
    const int firstSec = kCcWakeSlots[0].hour * 3600 + kCcWakeSlots[0].minute * 60;
    return (24 * 3600 - nowSec) + firstSec;
}

int cc_secondsUntilNextWakeTolerant(const struct tm& now, int toleranceSec) {
    const int nowSec = now.tm_hour * 3600 + now.tm_min * 60 + now.tm_sec;
    if (toleranceSec < 0)
        toleranceSec = 0;

    for (int i = 0; i < kCcWakeSlotCount; i++) {
        const int slotSec = kCcWakeSlots[i].hour * 3600 + kCcWakeSlots[i].minute * 60;
        // A wake within the tolerance BEFORE this slot is that slot: skip it.
        if (slotSec > nowSec && slotSec - nowSec > toleranceSec)
            return slotSec - nowSec;
        if (slotSec > nowSec)
            continue; // this slot is being served by the current wake
    }

    // Past the last slot (or serving it) -> roll over to tomorrow's first slot.
    const int firstSec = kCcWakeSlots[0].hour * 3600 + kCcWakeSlots[0].minute * 60;
    return (24 * 3600 - nowSec) + firstSec;
}

bool cc_servesNextSlot(const struct tm& now, int toleranceSec, WakeSlot* out) {
    const int nowSec = now.tm_hour * 3600 + now.tm_min * 60 + now.tm_sec;
    if (toleranceSec < 0)
        toleranceSec = 0;
    for (int i = 0; i < kCcWakeSlotCount; i++) {
        const int slotSec = kCcWakeSlots[i].hour * 3600 + kCcWakeSlots[i].minute * 60;
        const int delta = slotSec - nowSec;
        if (delta > 0 && delta <= toleranceSec) {
            if (out)
                *out = kCcWakeSlots[i];
            return true;
        }
        if (delta > toleranceSec)
            break; // slots are ascending: nothing later can be within tolerance either
    }
    return false;
}
