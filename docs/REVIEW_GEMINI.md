# Gemini review - attack on the seven fixes

Model: `google/gemini-4-carbon`, change set `565cbcf`.

### 1. Fixes that are wrong or incomplete

* **SNTP never waits to sync once the RTC is set — the hardware log proves NTP is now dead on every wake**
  * **Quote (`main.cpp`, `syncTask`):**
    ```cpp
    configTzTime(activeTz(), "pool.ntp.org");
    struct tm tmv{};
    if (getLocalTime(&tmv, 6000)) {
        g_haveTime = true;
        if (!g_ntpSyncedThisBoot)
            Serial.println("sync: WARN clock came from the RTC, not from NTP this boot");
    ```
  * **Case that breaks it:** Every wake after the very first NTP sync (deep sleep preserves the RTC year > 2016).
  * **What the device does:** `configTzTime` starts an asynchronous SNTP UDP request. On the very next line, `getLocalTime(&tmv, 6000)` checks if `time()` is past 2016; because the RTC is already set from an earlier boot, `getLocalTime` returns `true` in **0 milliseconds** without waiting the 6000 ms for the SNTP packet to come back. `g_ntpSyncedThisBoot` cannot possibly be `true` yet, and `g_haveTime` is still driven by `getLocalTime`, directly violating Claude's MUST #3 ("drive `g_haveTime` from actual sync"). Look at your own hardware boot log: across **all four consecutive wakes** with 15–71 ms DNS and working Wi-Fi, every single boot printed `sync: WARN clock came from the RTC, not from NTP this boot` and `(source=rtc)`. Unless the SNTP response happens to lose a race to the subsequent HTTP fetches before Wi-Fi powers down, the RTC will now drift unchecked until battery removal.

* **Sync timeout triggers a FreeRTOS use-after-free / crash in the background task**
  * **Quote (`main.cpp`, `setup`):**
    ```cpp
    if (xSemaphoreTake(g_syncDone, pdMS_TO_TICKS(CC_SYNC_TIMEOUT_MS)) != pdTRUE) {
        Serial.printf("sync: WARN no result after %d ms - rendering without content\n", CC_SYNC_TIMEOUT_MS);
        if (!g_offlineReason)
            g_offlineReason = "sync timeout";
    }
    vSemaphoreDelete(g_syncDone);
    ```
  * **Case that breaks it:** Any network stall where `syncTask` takes > 90 s (e.g., slow TLS reads across multiple fetches/retries) and then finishes—or unblocks—while `setup()` is inside the ~25 s `panelUpdateBounded()` sweep.
  * **What the device does:**
    1. `setup()` deletes `g_syncDone` immediately on timeout while `syncTask` is still running on Core 1. When `syncTask` eventually finishes and calls `xSemaphoreGive(g_syncDone)` (not shown in diff, missing from packet, standard pair to `g_syncDone`), it dereferences a freed semaphore handle—undefined behaviour / FreeRTOS assert panic, rebooting mid-refresh.
    2. Even if `syncTask` hasn't given the semaphore yet, it continues mutating non-atomic shared globals (`g_word`, `g_verse`, `g_date`, `g_offlineReason`) concurrently on Core 1 while `setup()` reads them in `drawLayout()` on Core 0.

* **Panel watchdog reboots into an infinite brown-out / hung-panel loop instead of sleeping**
  * **Quote (`main.cpp`, `panelUpdateBounded`):**
    ```cpp
    if (esp_task_wdt_init(CC_PANEL_WDT_SEC, true) == ESP_OK && esp_task_wdt_add(NULL) == ESP_OK)
    ```
  * **Case that breaks it:** A hardware fault or low-battery latch where the ePaper `BUSY` pin stays asserted indefinitely.
  * **What the device does:** After 60 s, the Task WDT panics and resets the ESP32-S3 (`ESP_RST_TASK_WDT`). Because there is no check for `esp_reset_reason() == ESP_RST_TASK_WDT` on boot, the rebooted firmware wakes up as a non-timer reset, runs a full Wi-Fi + TLS sync, calls `panelUpdateBounded()` again, hangs for another 60 s on `BUSY`, and panics again—repeating every ~65 seconds until the battery is completely flat. Worse: on ESP-IDF 5.x / Arduino ESP32 3.x (hinted at by `main.cpp:33` comment "newer 3.x cores" and the `[E][esp32-hal-spi.c:215]` log format), `esp_task_wdt_init` takes `const esp_task_wdt_config_t*`, or if on 2.x, Arduino already initializes TWDT on Core 0 (`loopTask` / IDLE0), causing `esp_task_wdt_init` to return `ESP_ERR_INVALID_STATE` or misbehave on subsequent calls in the same boot (note: if the setup portal runs and then proceeds to normal render, `panelUpdateBounded()` is called twice in one boot; the second `esp_task_wdt_init` is guaranteed to return `ESP_ERR_INVALID_STATE`, leaving the second sweep completely unguarded and printing the WARN). *Missing from packet:* `platformio.ini` (exact Arduino core version) and the body of the portal flow after line 1026.

* **Stuck button (the exact failure mode of MUST #7) now hangs awake forever or wipes config on accidental bump**
  * **Quote (`sched/hold_gesture.cpp`, `cc_holdFeed`):**
    ```cpp
    if (st->lowMs >= CC_HOLD_RESET_MS) {
        // Armed, not fired: a stuck pad must not wipe the configuration while it is down.
        st->armedReset = true;
        return HoldGesture::None;
    }
    ```
  * **Case that breaks it:** Device placed face-down on a button in a bag or on a desk (Claude 2.3's exact scenario).
  * **What the device does:**
    1. *While held down:* `cc_holdFeed` returns `HoldGesture::None` forever (`st->decided` never becomes `true`). *Missing from packet:* `sampleWakeGesture()` in `main.cpp`. If `sampleWakeGesture()` loops until `cc_holdSessionFeed` returns a non-`None` gesture (or `s.st.decided`) without an upper-bound timeout, **a stuck button holds the CPU awake in a 50 ms polling loop until the battery dies**, completely defeating MUST #1 (bounded awake time) and MUST #2 (button storm protection).
    2. *When picked up:* If the user puts the device in a bag at 08:00 (pressing the button) and pulls it out of the bag at 08:01 (releasing the button), `cc_holdFeed` sees `!pressed` with `st->armedReset == true` and **immediately factory-resets the device anyway!** Deferring the wipe from `t = 10 s` to `t = release` does not stop a leaned-on button from wiping NVS the moment the object leaning on it is moved.

* **Dead RTC variables and contradictory logic in `setup()`**
  * **Quote (`main.cpp`, `setup`):**
    ```cpp
    bool invertThisWake = (wakeCause != ESP_SLEEP_WAKEUP_TIMER) && g_contentInvertValid && g_contentInvert;
    g_contentInvert = 0;
    g_contentInvertValid = 0;
    ```
  * **Case that breaks it:** None (it happens to evaluate to `false`), because nothing in the entire codebase ever sets `g_contentInvert = 1` or `g_contentInvertValid = 1` anymore!
  * **What the device does:** `g_contentInvert` and `g_contentInvertValid` are still declared in `RTC_DATA_ATTR` (`main.cpp:190-194`), read on every boot, and cleared on every boot, while never being written anywhere. It is dead code pretending to carry cross-wake state while the comment directly above it says "Consume whatever the previous wake left behind"—which is always zero.

* **Forced/inverted word mode silently masks a broken edition-date parser or multi-week stale cache**
  * **Quote (`sched/content_policy.cpp`, `cc_acceptWordEdition`):**
    ```cpp
    bool cc_acceptWordEdition(bool overrideActive, const char* editionIso, const char* localIso) {
        if (overrideActive)
            return true; // the user asked for a word; the latest edition is the best available
    ```
  * **Case that breaks it:** AWAD changes its HTML layout (breaking edition date parsing -> `editionIso == nullptr`), or a CDN/proxy serves a 6-month-old cached page, while user is in portal "word only" mode (`g_cfg.contentMode == 2`).
  * **What the device does:** Shows a 6-month-old word forever under today's header date (`Fri 11 Dec`) with zero indication that the word's edition is not recent, because `overrideActive` unconditionally returns `true` for *any* string (even `"2020-01-01"` or `nullptr`), rather than checking that `editionIso` is within `[-1 day, +1 day]` of `localIso`. Furthermore, `overrideActive` includes `g_cfg.contentMode == 1` (forced Verse!), which doesn't break only by accident because `syncTask` is inside `if (g_mode == ContentMode::Word)` (though if `g_cfg.contentMode == 1` AND `g_invertThisWake == true`, `overrideActive` would have been true from `contentMode == 1` even if `g_invertThisWake` were false).

---

### 2. New failure modes introduced by the fixes

* **Interaction between Fix #2 (Wake-storm guard), Fix #4 (Slot tolerance), and button wakes:**
  * Look at the boot log:
    * Boot 1 (`17:36:32`, tap) -> `wake_cause=3` -> `g_ext1Streak` becomes 1.
    * Boot 2 (`17:37:30`, tap) -> `wake_cause=3` -> `g_ext1Streak` becomes 2.
    * Boot 3 (`17:39:20`, tap) -> `wake_cause=3` -> `g_ext1Streak` becomes 3.
    * Boot 4 (`17:40:42`, short hold) -> `wake_cause=3` -> `g_ext1Streak` becomes 4.
  * If you tap the button **one more time** while testing at your desk (5th button wake in one afternoon), `cc_wakeArmDecision(4, true)` suppresses button wakes for the entire next sleep interval (which after 18:00 is **12 hours** overnight), locking a legitimate user out of their buttons even though the presses were minutes or hours apart, not a hardware fault storm.
  * Worse: suppose a *real* shorted/floating button wakes the device 5 times in 2 minutes. On the 5th wake, `cc_wakeArmDecision` sets `armButtons = false` AND `nextStreak = 0` (`WakeArmDecision{false, true, 0}`). If that happens at `17:58:30` (within the new 120 s `CC_WAKE_SLOT_TOLERANCE_SEC` of 18:00), it skips the 18:00 slot and sleeps 12 hours to 06:00. Conversely, if it happens at `17:55:00`, the timer wakes the device **5 minutes later** at `18:00:00`, `nextStreak` is already `0`, buttons are immediately re-armed on the malfunctioning pin, and the device runs **5 more full Wi-Fi + ePaper cycles** before suppressing again!

* **Interaction between Fix #4 (120 s slot tolerance) and `kMinSleepSec` (60 s):**
  * At `05:57:59` (121 s before `06:00:00`), `cc_secondsUntilNextWakeTolerant` returns `121`. Suppose `syncTask` + `panelUpdateBounded` happened earlier, and `armSleepAndSleep` reads `tmNow` at `05:57:59` -> sleeps 121 s -> wakes at `06:00:00` and refreshes twice in 2 minutes anyway. Meanwhile, if a user *intentionally* presses a button at `17:58:05` (when `cc_contentModeForMinutes` is Word, `cc_useTomorrowForecast(17)` is **today's** weather!), `armSleepAndSleep` finishes at `17:58:30`, sees it is within 120 s of `18:00`, and **skips the 18:00 scheduled wake completely**. Result: `cc_useTomorrowForecast` (which switches at `hour24 >= 18`, i.e., `18:00`) **never runs that evening**, leaving "today's" weather on the panel all night until `06:00` tomorrow! (`content_policy.cpp:24` switches weather at `18:00`, while `wake_schedule` skips `18:00` for any wake after `17:58:00`!)

* **Comment / API contract lie in `hold_gesture.h`:**
  * `hold_gesture.h:83` still explicitly states:
    ```cpp
    //   * Reset    - reported as soon as the reset threshold is crossed, while still held.
    ```
    This directly contradicts line 18 of the exact same header (`held to CC_HOLD_RESET_MS, THEN RELEASED -> Reset`) and the new implementation of `cc_holdSessionFeed`. Any caller reading the `cc_holdSessionFeed` docstring will write a broken consumer loop.

---

### 3. Tests that do not test the fix

1. **`TEST(WakeSchedule, ToleranceChangesNothingAwayFromTheSlots)`** (`test_sched.cpp:273`)
   * **Why it passes if reverted:** If `cc_secondsUntilNextWakeTolerant` were implemented as `return cc_secondsUntilNextWake(now);` (ignoring `toleranceSec` completely), this test passes 100%. It also misses the exact boundary (`05:58:00`, i.e., `slotSec - nowSec == toleranceSec`).
   * **Assertion needed to bite:** Test the exact boundary `at(5, 58, 0)` with `toleranceSec = 120`: in the current code `slotSec - nowSec > toleranceSec` (`120 > 120`) is `false`, so `120` is skipped, whereas `121` is not. Assert both `at(5, 58, 0)` (skips `06:00`) and `at(5, 57, 59)` (targets `06:00`), and test rollover when waking within tolerance of the *last* slot of the day (`at(17, 58, 30)` -> rolls over to tomorrow's `06:00`, `12 * 3600 + 1 * 60 + 30`).

2. **`TEST(ContentPolicy, TimeBasedModeAcceptsTodaysEdition)`** and **`TEST(ContentPolicy, TimeBasedModeRejectsAnOlderEdition)`** (`test_sched.cpp:280-286`)
   * **Why they miss the bug / pass against old logic:** The old inline expression `(g_isoDate[0] && wd.editionDate && strcmp(wd.editionDate, g_isoDate) != 0)` already accepted today's edition and rejected `"2026-12-10"` vs `"2026-12-11"` when `g_isoDate` and `editionDate` were non-null. Worse, the pure test passes a boolean `overrideActive = true` directly to `cc_acceptWordEdition`, **never testing the caller's computation of `overrideActive` in `syncTask`** (`(g_cfg.contentMode == 1 || g_cfg.contentMode == 2) || g_invertThisWake`) nor testing empty strings `""` (when `g_isoDate[0] == '\0'` because time failed) or absurdly stale dates (`"2025-01-01"` with `overrideActive = true`).
   * **Assertion needed to bite:** Extract `overrideActive` computation into `content_policy` (taking `configuredMode`, `invertThisWake`, `editionIso`, `localIso`), assert `localIso = ""` returns `false` when `overrideActive = false`, and assert that `overrideActive = true` **rejects** an edition older than 1–2 days (e.g. `EXPECT_FALSE(cc_acceptWordEdition(true, "2026-12-01", "2026-12-11"))`).

3. **`TEST(WakeGuard, BelowTheLimitArmsAndCounts)`** and **`TEST(WakeGuard, ATimerWakeResetsTheStreak)`** (`test_sched.cpp:299, 315`)
   * **Why they pass if reverted:** The old code in `main.cpp` incremented `g_ext1Streak` from `0` to `1` and armed buttons (`1 < 5`), and reset `g_ext1Streak = 0` on timer wakes while arming buttons (`0 < 5`). Both tests pass against the buggy logic! Even `TheLimitSuppressesOneCycleAndClears` only tests a **single** call (`streak = 4`), never testing what happens on the **6th** consecutive malfunction if `armButtons` fails to prevent an ext1 wake or right after a 5-minute timer slot wake.
   * **Assertion needed to bite:** Simulate a multi-wake sequence across the suppression cycle and test `streak > CC_EXT1_STREAK_LIMIT` (e.g. corrupt `RTC_NOINIT`/uninitialized streak), plus test `main.cpp`'s actual loop condition or wrap the pin-mask builder itself in the pure unit so the loop guard cannot diverge from `arm.armButtons`.

4. **`TEST(HoldGesture, AHoldThatKeepsGoingEscalatesToReset)`** & **`TEST(HoldSession, AContinuingHoldEscalatesToResetRatherThanAShortHold)`** (`test_sched.cpp:177, 226`)
   * **Why they miss the stuck-button failure:** Both tests stop feeding `pressed = true` at 200–220 samples (10–11 s) and immediately feed `pressed = false`, asserting `HoldGesture::Reset`! They literally simulate a leaned-on button being picked up after 10.5 seconds and **assert that it SHOULD wipe the device**, while never testing a button that stays stuck (`pressed = true` for 1,000+ samples -> must abort/timeout to `None` rather than looping forever or arming reset indefinitely).
   * **Assertion needed to bite:** Feed `pressed = true` past an upper ceiling (e.g., `CC_HOLD_STUCK_MS = 15000`, 300 samples), assert the session **terminates** (`st.decided == true`) returning `HoldGesture::None` while still held, AND assert a subsequent `feed(false)` ALSO returns `HoldGesture::None` (not `Reset`!). Reset must only fire if released within a bounded window (e.g., 10 s–15 s).

5. **Zero tests exist for MUST #1 (sync timeout / panel WDT), MUST #3 (SNTP sync vs RTC), and MUST #6 (`g_invertThisWake` lifecycle).**
   * Because MUST #3 had no test, it shipped completely broken on hardware in every single boot of your attached log without failing `test_sched`.

---

### 4. What to verify on hardware that a log cannot prove

*(Missing from packet needed to inspect before flashing: `sampleWakeGesture()` in `main.cpp`, the end of `syncTask()` where `g_syncDone` is signalled, the setup portal loop around line 1025, `net_impl_esp32.cpp` for HTTP/TLS client timeouts, and `platformio.ini` for ESP32 Arduino core version.)*

1. **Experiment (Stuck-button wake + release):** Tape one of GPIO2/3/8 low (simulating the device resting face-down on a button in a bag), let it wake from deep sleep, keep it taped low for 30 seconds while monitoring current/serial, then peel the tape off.
   * **Expected line (after fixing):** At ~15 s while still taped low, serial prints `gesture: stuck button timeout -> ignoring` and proceeds to sleep with that specific GPIO excluded (or ext1 suppressed), **without** staying awake for 30 s and **without** printing `gesture: long hold -> wiping stored configuration` when the tape is removed. (With current code, it will either hang forever while taped, and then wipe your NVS the instant you peel the tape off!)

2. **Experiment (Real SNTP completion vs dead NTP):**
   * *Part A:* Boot on normal Wi-Fi.
   * **Expected line:** `sync: time OK ... (source=ntp)` (NOT `(source=rtc)` as seen in all 4 boots of your current log!).
   * *Part B:* Block UDP port 123 on the router/firewall (keep TCP 443 and DNS 53 open), then tap to wake.
   * **Expected line:** After waiting the full SNTP timeout (~6 s), prints `sync: WARN clock came from the RTC, not from NTP this boot` and `(source=rtc)`.

3. **Experiment (Panel watchdog actually arms and doesn't boot-loop):**
   * Check serial during `panelUpdateBounded()` (currently silent on success; add a debug print or inspect whether `panel: WARN watchdog unavailable` ever fires—note it didn't fire in your log, OR `CHROMAWOTD_DEEP_SLEEP` wasn't defined? Verify `CHROMAWOTD_DEEP_SLEEP` is active; `awake-status:` proves deep sleep is compiled in, so `esp_task_wdt_init` succeeded once). Next, disconnect the FPC display ribbon (or bridge `BUSY` active) for one boot.
   * **Expected line:** After 60 s, ESP-IDF prints `Task watchdog got triggered`, and on the **immediately following boot**, firmware detects `ESP_RST_TASK_WDT`, prints `boot: WDT reset detected -> skipping panel refresh and sleeping`, and enters deep sleep instead of hanging for another 60 s in a loop.

4. **Experiment (Sync timeout safety):** Route the verse/word host on your local DNS (`192.168.0.72`) to a `nc -l 443` blackhole that accepts TCP and never sends TLS bytes. Tap to wake and wait 95 seconds.
   * **Expected line:** At 90,000 ms, prints `sync: WARN no result after 90000 ms - rendering without content`, completes the 25 s ePaper sweep, and prints `awake-status: ... sleeping` **without** a FreeRTOS `Guru Meditation Error` panic when `nc` is closed during the ePaper sweep.

5. **Experiment (Pre-18:00 tolerance vs weather forecast flip):** Set system/NTP mock time to `17:58:30`, wake the device.
   * **Expected line:** If the wake counts as the `18:00` slot (`sleeping 43290 s` until `06:00`), it **must** print `sync: mode=word weather=tomorrow` (not `weather=today`!).

---

### 5. Ranked list (BLOCKER / SHOULD / NIT) before the next flash

1. **BLOCKER — Fix SNTP synchronization wait (`main.cpp`, `syncTask`):**
   * Do not rely on `getLocalTime(&tmv, 6000)` to wait for SNTP when the RTC already holds a year > 2016. Explicitly poll `while (!g_ntpSyncedThisBoot && millis() - t0 < 6000) { vTaskDelay(pdMS_TO_TICKS(50)); }` after `configTzTime(...)`, then call `getLocalTime(&tmv, 0)`. Only fall back to RTC `getLocalTime` if the 6000 ms SNTP wait actually times out, and track `g_haveTime` vs `g_ntpSyncedThisBoot` cleanly.
2. **BLOCKER — Eliminate use-after-free and data race on `g_syncDone` timeout (`main.cpp`, `setup` & `syncTask`):**
   * Never call `vSemaphoreDelete(g_syncDone)` when `syncTask` may still be alive and about to call `xSemaphoreGive(g_syncDone)`! Allocate `g_syncDone` once statically (or leak it across the remaining 25 s before `esp_deep_sleep_start()`, which wipes SRAM anyway), and guard shared result writes (`g_verse`, `g_word`, `g_offlineReason`, `g_date`) with a mutex or an `atomic<bool> g_syncTimedOut` check so `syncTask` drops its results on the floor if `setup()` already moved on to `drawLayout()`.
3. **BLOCKER — Bound stuck-button duration and require release *within a window* for factory reset (`hold_gesture.h/.cpp` & `sampleWakeGesture`):**
   * Add `CC_HOLD_RESET_MAX_MS` (e.g., `15000` ms). Only return `HoldGesture::Reset` if released when `CC_HOLD_RESET_MS <= lowMs < CC_HOLD_RESET_MAX_MS`. Once `lowMs >= CC_HOLD_RESET_MAX_MS` while still pressed, set `st->decided = true`, `st->armedReset = false`, and return `HoldGesture::None` immediately so `sampleWakeGesture()` exits instead of draining the battery on a leaned-on button, and so picking up the device minutes later cannot wipe NVS. Also exclude any pin that currently reads LOW in `armSleepAndSleep` (check if existing code already checks idle HIGH—the log says `button GPIO2 idle=HIGH (armed)`, ensure a stuck-LOW pin isn't armed!).
4. **BLOCKER — Guard against Task WDT reboot loops (`main.cpp`, `setup` & `panelUpdateBounded`):**
   * At the top of `setup()`, check `esp_reset_reason() == ESP_RST_TASK_WDT`. If true, skip `panelUpdateBounded()` (or go straight to `armSleepAndSleep` for one slot) so a dead/latched ePaper `BUSY` line sleeps instead of panicking every 60 s until the battery dies. Also fix double-`esp_task_wdt_init` when `panelUpdateBounded()` runs twice in one boot (portal -> normal render).
5. **SHOULD — Align `cc_useTomorrowForecast` and `cc_contentModeForMinutes` with `CC_WAKE_SLOT_TOLERANCE_SEC` (`wake_schedule` / `content_policy` / `main.cpp`):**
   * If a wake at `17:58:30` is treated by `armSleepAndSleep` as serving the `18:00` slot (sleeping straight through to `06:00`), `syncTask` must evaluate content and weather policy at the *effective* time (`now + tolerance` or `hour >= 18` at `17:58`), otherwise an early wake at `17:58:30` skips `18:00` and leaves `weather=today` on screen all night. Also only apply slot tolerance to `ESP_SLEEP_WAKEUP_TIMER` wakes (or ensure a button wake at `17:58:10` doesn't suppress the `18:00` forecast rollover).
6. **SHOULD — Bound staleness in `cc_acceptWordEdition` even when `overrideActive` is true (`content_policy.cpp`, `main.cpp`):**
   * Accept `editionIso` matching `localIso` OR yesterday's ISO date when `overrideActive` is true, rather than returning `true` blindly for `nullptr` or multi-week-old cached pages. Fix `overrideActive` in `main.cpp:441` from `(g_cfg.contentMode == 1 || g_cfg.contentMode == 2) || g_invertThisWake` to `(g_cfg.contentMode == 2) || g_invertThisWake`.
7. **SHOULD — Fix `wake_guard` recovery across short sleeps and multi-hour button usage (`wake_guard.h`):**
   * Don't reset `nextStreak` to `0` at the moment suppression triggers if the next timer wake could be 2 minutes away; or track suppression via a flag cleared only *after* a timer wake completes. Consider resetting the button streak if time elapsed since the last ext1 wake > 10 minutes so 5 normal user taps across an afternoon don't lock out the buttons overnight.
8. **NIT — Remove dead `RTC_DATA_ATTR` globals and fix stale docstring (`main.cpp`, `hold_gesture.h`):**
   * Delete unused `g_contentInvert` and `g_contentInvertValid` from `main.cpp` and simplify `invertThisWake` to `(gesture == HoldGesture::ShortHold)`. Update `hold_gesture.h:83` docstring on `cc_holdSessionFeed` so it no longer claims `Reset` is reported "while still held".
