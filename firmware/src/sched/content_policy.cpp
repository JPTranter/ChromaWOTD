// content_policy.cpp — see content_policy.h.
#include "sched/content_policy.h"

#include <cstring>

ContentMode cc_contentModeForMinutes(int minutesOfDay) {
    return (minutesOfDay < kCcWordOfDayStartMinutes) ? ContentMode::Verse : ContentMode::Word;
}

ContentMode cc_resolveContentMode(uint8_t configuredMode, bool haveTime, int minutesOfDay) {
    // A forced mode from the setup portal overrides the time-of-day rule entirely.
    if (configuredMode == 1)
        return ContentMode::Verse;
    if (configuredMode == 2)
        return ContentMode::Word;
    return haveTime ? cc_contentModeForMinutes(minutesOfDay) : ContentMode::Verse;
}

ContentMode cc_invertContentMode(ContentMode m) {
    return (m == ContentMode::Verse) ? ContentMode::Word : ContentMode::Verse;
}

bool cc_useTomorrowForecast(int hour24) {
    return hour24 >= 18;
}

// Days since 1970-01-01 for a "YYYY-MM-DD" string (Howard Hinnant's civil-days algorithm). Returns -1
// when the string is not a date, so a malformed edition cannot pass as "today".
static long isoDays(const char* iso) {
    if (!iso || strlen(iso) < 10)
        return -1;
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) {
            if (iso[i] != '-')
                return -1;
        } else if (iso[i] < '0' || iso[i] > '9') {
            return -1;
        }
    }
    const int y = (iso[0] - '0') * 1000 + (iso[1] - '0') * 100 + (iso[2] - '0') * 10 + (iso[3] - '0');
    const int m = (iso[5] - '0') * 10 + (iso[6] - '0');
    const int d = (iso[8] - '0') * 10 + (iso[9] - '0');
    if (m < 1 || m > 12 || d < 1 || d > 31)
        return -1;
    const long yy = y - (m <= 2 ? 1 : 0);
    const long era = (yy >= 0 ? yy : yy - 399) / 400;
    const long yoe = yy - era * 400;
    const long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

bool cc_acceptWordEdition(bool overrideActive, const char* editionIso, const char* localIso) {
    const long local = isoDays(localIso);
    if (local < 0)
        return false; // no trustworthy local date: accept nothing rather than guess
    const long edition = isoDays(editionIso);
    if (edition < 0)
        return false; // unknown or malformed edition
    const long age = local - edition;
    if (age == 0)
        return true;
    if (!overrideActive)
        return false; // time-based mode shows today's edition or the verse
    return age > 0 && age <= CC_WORD_EDITION_MAX_DAYS_BACK;
}
