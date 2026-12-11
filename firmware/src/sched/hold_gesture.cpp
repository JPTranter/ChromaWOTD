// hold_gesture.cpp — see hold_gesture.h.
#include "sched/hold_gesture.h"

void cc_holdBegin(HoldState* st) {
    if (!st)
        return;
    st->lowMs = 0;
    st->decided = false;
    st->firedShort = false;
    st->armedReset = false;
    st->abandoned = false;
}

HoldGesture cc_holdFeed(HoldState* st, bool pressed, uint32_t dtMs) {
    if (!st || st->decided)
        return HoldGesture::None;

    if (pressed)
        st->lowMs += dtMs;

    if (!pressed) {
        st->decided = true;
        // A hold that reached the Reset threshold commits the wipe HERE, on release - but only if
        // the release came inside the window; an abandoned (stuck) gesture never wipes.
        if (st->armedReset && !st->abandoned)
            return HoldGesture::Reset;
        // Otherwise it is a Tap only if the hold never reached the ShortHold threshold;
        // after a reported ShortHold the release simply ends the gesture.
        if (st->firedShort || st->lowMs >= CC_HOLD_SHORT_MS)
            return HoldGesture::None;
        return HoldGesture::Tap;
    }

    if (st->lowMs >= CC_HOLD_RESET_MAX_MS) {
        // Stuck pad: end the gesture so the caller can sleep, and refuse the wipe for good.
        st->decided = true;
        st->armedReset = false;
        st->abandoned = true;
        return HoldGesture::None;
    }

    if (st->lowMs >= CC_HOLD_RESET_MS) {
        // Armed, not fired: a stuck pad must not wipe the configuration while it is down.
        st->armedReset = true;
        return HoldGesture::None;
    }

    if (!st->firedShort && st->lowMs >= CC_HOLD_SHORT_MS) {
        st->firedShort = true;
        return HoldGesture::ShortHold;
    }

    return HoldGesture::None;
}

void cc_holdSessionBegin(HoldSession* s) {
    if (!s)
        return;
    cc_holdBegin(&s->st);
    s->pending = HoldGesture::None;
    s->havePending = false;
}

HoldGesture cc_holdSessionFeed(HoldSession* s, bool pressed, uint32_t dtMs) {
    if (!s)
        return HoldGesture::None;
    const HoldGesture g = cc_holdFeed(&s->st, pressed, dtMs);
    if (g == HoldGesture::ShortHold) {
        // Reported while still held: LATCH it and keep watching for a Reset.
        s->pending = g;
        s->havePending = true;
        return HoldGesture::None;
    }
    if (g != HoldGesture::None)
        return g; // Tap or Reset: final
    if (s->st.decided)
        return s->st.abandoned ? HoldGesture::None
                               : (s->havePending ? s->pending : HoldGesture::None);
    return HoldGesture::None;
}

int cc_holdProgress(const HoldState& st) {
    if (CC_HOLD_RESET_MS == 0)
        return 100;
    const uint32_t pct = (st.lowMs * 100u) / CC_HOLD_RESET_MS;
    return pct > 100u ? 100 : (int)pct;
}
