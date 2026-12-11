// test_net.cpp — network parse + WMO mapping + HTML entity decoding tests.
//
// Covers the SHARED pure functions (cc_wmoCondition, cc_alertFromWmo,
// cc_htmlDecode) that both host and device run, plus — when networking is
// available — the real cc_fetchWeather / cc_fetchVerse against the live
// endpoints through the curl hook. The live-fetch tests are skipped if curl
// isn't present / the network is down, so the suite stays green offline.
#include "net/net.h"
#include "verse_display.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <gtest/gtest.h>

namespace {
// Count occurrences of a character (used to assert the date shape is YYYY-MM-DD).
int countChar(const char* s, char c) {
    int n = 0;
    for (; s && *s; ++s)
        if (*s == c)
            n++;
    return n;
}
} // namespace

// ---------------------------------------------------------------------------
// WMO mapping (pure, always run) --------------------------------------------
// ---------------------------------------------------------------------------
TEST(Wmo, Clear_Is_Sun_NoAlert) {
    char b[16];
    bool alert = true;
    EXPECT_EQ(cc_wmoCondition(0, b, sizeof(b), &alert), (int)strlen("Clear"));
    EXPECT_STREQ(b, "Clear");
    EXPECT_FALSE(alert);
}

TEST(Wmo, PartlyCloudy_1_2_3) {
    for (int c : {1, 2, 3}) {
        char b[16];
        bool alert = true;
        EXPECT_EQ(cc_wmoCondition(c, b, sizeof(b), &alert), (int)strlen("Partly cloudy"));
        EXPECT_STREQ(b, "Partly cloudy");
        EXPECT_FALSE(alert);
    }
}

TEST(Wmo, RainCodes_Give_Rain_NoAlert) {
    for (int c : {61, 63, 65, 66, 67, 80, 81, 82}) {
        char b[16];
        bool alert = true;
        EXPECT_EQ(cc_wmoCondition(c, b, sizeof(b), &alert), (int)strlen("Rain"));
        EXPECT_STREQ(b, "Rain");
        EXPECT_FALSE(alert);
    }
}

TEST(Wmo, Thunderstorm_Sets_Alert) {
    char b[16];
    bool alert = false;
    EXPECT_EQ(cc_wmoCondition(95, b, sizeof(b), &alert), (int)strlen("Thunderstorm"));
    EXPECT_STREQ(b, "Thunderstorm");
    EXPECT_TRUE(alert);
}

TEST(Wmo, Missing_Alert_Returns_Empty_String) {
    char b[8];
    EXPECT_EQ(cc_alertFromWmo(0, b, sizeof(b)), 0);
    EXPECT_STREQ(b, "");
}

TEST(Wmo, Thunderstorm_Alert_Text) {
    char b[64];
    EXPECT_GT(cc_alertFromWmo(95, b, sizeof(b)), 0);
    EXPECT_STREQ(b, "Severe weather warning");
}

// ---------------------------------------------------------------------------
// HTML entity decoding (pure, always run) -----------------------------------
// ---------------------------------------------------------------------------
TEST(HtmlDecode, CurlyAndEntityQuotes_Become_AsciiQuotes) {
    char s[] = "&ldquo;Rejoice&rdquo; &amp; &mdash; &ndash;";
    cc_htmlDecode(s);
    EXPECT_STREQ(s, "\"Rejoice\" & - -");
}

TEST(HtmlDecode, NumericEntities) {
    char s[] = "&#8220;hi&#8221; &#8212; &#160;x";
    cc_htmlDecode(s);
    EXPECT_STREQ(s, "\"hi\" -  x");
}

TEST(HtmlDecode, UnknownEntity_Keeps_Text) {
    char s[] = "a &bogus; z";
    cc_htmlDecode(s);
    EXPECT_STREQ(s, "a &bogus; z");
}

// ---------------------------------------------------------------------------
// Section-heading strip (pure, always run) ----------------------------------
// ---------------------------------------------------------------------------
TEST(StripBracket, QuotedHeading_Removed_Quotes_Kept) {
    char s[] = "\"[Final Exhortations]  Rejoice in the Lord always.\"";
    cc_stripLeadingBracket(s);
    EXPECT_STREQ(s, "\"Rejoice in the Lord always.\"");
}

TEST(StripBracket, BareHeading_Removed) {
    char s[] = "[Heading] Body text here";
    cc_stripLeadingBracket(s);
    EXPECT_STREQ(s, "Body text here");
}

TEST(StripBracket, NoHeading_Unchanged_Quotes_Kept) {
    char s[] = "\"Rejoice in the Lord always.\"";
    cc_stripLeadingBracket(s);
    EXPECT_STREQ(s, "\"Rejoice in the Lord always.\"");
}

TEST(StripBracket, UnclosedBracket_Unchanged) {
    char s[] = "\"[unclosed heading and no close";
    cc_stripLeadingBracket(s);
    EXPECT_STREQ(s, "\"[unclosed heading and no close");
}

namespace {
// Is the network reachable? Used to DISTINGUISH a genuine offline skip from a
// malformed request: a fetch failure with a reachable endpoint is a bug, not a skip.
// The probe deliberately hits a URL with no query string — a URL containing '&' is
// mangled by cmd.exe on Windows, which made an earlier version of this check report
// "offline" while the endpoint was fine, silently skipping exactly the failure it was
// meant to catch.
bool networkReachable() {
#ifdef _WIN32
    return system("curl -sS -o nul -m 15 https://api.open-meteo.com") == 0;
#else
    return system("curl -sS -o /dev/null -m 15 https://api.open-meteo.com") == 0;
#endif
}

// One retry before treating a failure as a defect. A live-fetch test sees transient
// timeouts (curl 28) as well as real problems, and the two must not be confused: the
// first version of these tests called ANY failure with a reachable endpoint a bug,
// which made the suite fail intermittently on a slow link and would have trained us to
// ignore it. A genuine malformed request (the HTTP 400 this guards against) fails
// deterministically on both attempts.
template <typename F>
bool fetchWithRetry(F fetch) {
    if (fetch())
        return true;
    return fetch();
}
} // namespace

// ---------------------------------------------------------------------------
// Live fetch (skipped when offline) -----------------------------------------
// ---------------------------------------------------------------------------
TEST(Fetch, Weather_Live_Today) {
    WeatherData w;
    if (!fetchWithRetry([&] { return cc_fetchWeather(&w, false); })) {
        // A fetch failure here used to be silent: Open-Meteo answered HTTP 400 for
        // every request because the URL sent a POSIX TZ string as `timezone`, and the
        // only symptom was a "No reading" column. Failing loudly (rather than skipping)
        // when the endpoint IS reachable is what turns that into a caught regression.
        if (!networkReachable())
            GTEST_SKIP() << "network unavailable (no curl)";
        FAIL() << "open-meteo reachable but cc_fetchWeather failed twice - check the URL "
                  "(a POSIX timezone string is rejected with HTTP 400; use timezone=auto)";
    }
    ASSERT_TRUE(w.valid) << "a successful fetch must produce a valid reading";
    // Sanity: a real temperature and a condition string from the WMO map; alert
    // may be null (no severe weather right now).
    EXPECT_GT(w.temp, -50.0f);
    EXPECT_LT(w.temp, 60.0f);
    EXPECT_TRUE(w.condition && w.condition[0]);
}

TEST(Fetch, Weather_Live_Tomorrow) {
    WeatherData w;
    if (!fetchWithRetry([&] { return cc_fetchWeather(&w, true); })) {
        if (!networkReachable())
            GTEST_SKIP() << "network unavailable (no curl)";
        FAIL() << "open-meteo reachable but the tomorrow forecast failed twice";
    }
    EXPECT_GT(w.temp, -50.0f);
    EXPECT_LT(w.temp, 60.0f);
    EXPECT_TRUE(w.condition && w.condition[0]);
}

TEST(Fetch, Verse_Live) {
    VerseData v;
    if (!cc_fetchVerse(&v)) {
        GTEST_SKIP() << "network unavailable (no curl)";
    }
    EXPECT_TRUE(v.verse && v.verse[0]);
    EXPECT_TRUE(v.reference && v.reference[0]);
    EXPECT_TRUE(v.date && v.date[0]);
    // The date must be a real "YYYY-MM-DD" assembly, not a malformed or
    // partially-overwritten buffer. This is the assertion that would have caught
    // the aliased-snprintf bug: date was passed as both an input and the
    // destination, so a wrong/truncated value was possible while a mere
    // "is it non-empty?" check still passed.
    ASSERT_TRUE(v.date);
    const size_t dlen = strlen(v.date);
    EXPECT_GE(dlen, 8u) << "date too short: '" << v.date << "'";
    EXPECT_LE(dlen, 10u) << "date too long: '" << v.date << "'";
    EXPECT_EQ(countChar(v.date, '-'), 2) << "date is not YYYY-MM-DD: '" << v.date << "'";
    for (const char* p = v.date; *p; ++p)
        EXPECT_TRUE((*p >= '0' && *p <= '9') || *p == '-')
            << "unexpected character '" << *p << "' in date '" << v.date << "'";
    // The rendered verse must be ASCII-safe (the renderer expects it).
    for (const unsigned char* p = (const unsigned char*)v.verse; *p; ++p)
        EXPECT_LT(*p, 0x80) << "non-ASCII byte 0x" << std::hex << (int)*p << " reached the renderer";
    EXPECT_TRUE(v.highlight == nullptr); // not set this phase
}

// ---------------------------------------------------------------------------
// Word of the Day (A.Word.A.Day parser) -------------------------------------
// ---------------------------------------------------------------------------
// A trimmed but structurally faithful slice of wordsmith.org/words/today.html:
// each section is <div style="...">LABEL:</div>\n<div ...>\nVALUE\n</div><br>.
static const char kAwadPage[] = R"HTML(<html><head>
<TITLE>A.Word.A.Day --breviloquent</TITLE>
<meta property="og:title" content="breviloquent" />
</head><body>
<h3>
breviloquent
</h3>
<p>

<div style="font-family:Verdana; color:#555555; font-size:13px;">PRONUNCIATION:</div>
<div style="margin-left: 20px;">
(bre-VIL-uh-kwuhnt)
<a href="https://wordsmith.org/words/breviloquent.mp3"><img src="x.png"></a>
</div><br>

<div style="font-family:Verdana; color:#555555; font-size:13px;">MEANING:</div>
<div style="margin-left: 20px;">
<i>adjective</i>: Using few words.
</div><br>

<div style="font-family:Verdana; color:#555555; font-size:13px;">ETYMOLOGY:</div>
<div style="margin-left: 20px;">
 From Latin brevis (short) + loqui (to speak).
</div><br>

<div style="font-family:Verdana; color:#555555; font-size:13px;">USAGE:</div>
<div style="margin-left: 20px;">
&#8220;[The driver] raised his hands from the wheel.&#8221;<br>
Tara Gallagher; Town &amp; Country; Nov 2012.
</div><br>

</body></html>)HTML";

TEST(AwadParse, ExtractsAllFields) {
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(kAwadPage, &w));
    EXPECT_STREQ(w.word, "breviloquent");
    EXPECT_STREQ(w.pronunciation, "(bre-VIL-uh-kwuhnt)");
    EXPECT_STREQ(w.definition, "adjective: Using few words.");
}

TEST(AwadParse, ExampleIsTheQuotedSentence_AttributionDropped) {
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(kAwadPage, &w));
    ASSERT_NE(w.example, nullptr);
    EXPECT_STREQ(w.example, "\"[The driver] raised his hands from the wheel.\"");
    // The attribution that follows the closing quote must not leak in.
    EXPECT_EQ(strstr(w.example, "Tara Gallagher"), nullptr);
}

TEST(AwadParse, RenderedFieldsArePrintableAscii) {
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(kAwadPage, &w));
    // Not merely < 0x80: control characters (newlines from the source HTML)
    // would pass that check yet render as garbage on the panel.
    for (const char* f : {w.word, w.pronunciation, w.definition, w.example}) {
        ASSERT_NE(f, nullptr);
        for (const unsigned char* p = (const unsigned char*)f; *p; ++p)
            EXPECT_GE(*p, 0x20) << "control char 0x" << std::hex << (int)*p << " in '" << f << "'";
        for (const unsigned char* p = (const unsigned char*)f; *p; ++p)
            EXPECT_LE(*p, 0x7E) << "non-ASCII byte 0x" << std::hex << (int)*p << " in '" << f << "'";
    }
}

TEST(AwadParse, HeadwordEntitiesAreDecoded) {
    // The real page is HTML: a headword with an apostrophe arrives as &#8217;.
    // The definition and example have always been decoded; the word and the
    // pronunciation were not, so the panel printed the entity itself:
    // "Peck&#8217;s bad boy" (seen on the device 2026-12-11).
    static const char kPage[] = R"HTML(
<h3>
Peck&#8217;s bad boy
</h3>
<div>PRONUNCIATION:</div>
<div style="margin-left: 20px;">
(PECK&#8217;S bad boy) &amp; more
</div><br>
<div>MEANING:</div>
<div style="margin-left: 20px;">
<i>noun</i>: A person whose behavior embarrasses or annoys.
</div><br>
<div>USAGE:</div>
<div style="margin-left: 20px;">
&#8220;He was the Peck&#8217;s Bad Boy of the industry.&#8221;
</div><br>
)HTML";
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(kPage, &w));
    EXPECT_STREQ(w.word, "Peck's bad boy");
    EXPECT_STREQ(w.pronunciation, "(PECK'S bad boy)");
    // No field may reach the panel with an undecoded entity in it.
    for (const char* f : {w.word, w.pronunciation, w.definition, w.example}) {
        ASSERT_NE(f, nullptr);
        EXPECT_EQ(strstr(f, "&#"), nullptr) << "undecoded numeric entity in '" << f << "'";
        EXPECT_EQ(strstr(f, "&amp;"), nullptr) << "undecoded named entity in '" << f << "'";
    }
}

TEST(AwadParse, NewlinesInSourceAreCollapsedToSpaces) {
    // The real page wraps long sections across lines; the value must come out as
    // one normalised line, not with embedded newlines.
    static const char kPage[] = R"HTML(
<h3>
wordy
</h3>
<div style="x">MEANING:</div>
<div style="margin-left: 20px;">
adjective: Spread
across
lines.
</div><br>
)HTML";
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(kPage, &w));
    EXPECT_STREQ(w.definition, "adjective: Spread across lines.");
    EXPECT_EQ(strchr(w.definition, '\n'), nullptr);
}

TEST(AwadParse, MalformedPageFails) {
    WordData w{};
    EXPECT_FALSE(cc_parseAwad("<html><body>no sections here</body></html>", &w));
}

// The source stamps each page with its OWN edition date, and that is the only way to tell
// "today's word" from "yesterday's edition, still the newest one published" (A.Word.A.Day
// publishes at 00:01 US Eastern, which is 14:01 AEST — AFTER the device's 12:30 slot).
TEST(AwadParse, EditionDateComesFromThePage_NotFromTheDeviceClock) {
    static const char kPage[] = R"HTML(
<h3>
testword
</h3>
<div style="color:#AAAAAA; text-align:right; font-size:11px;">Sep 22, 2026</div>
<a href="https://wordsmith.org/jigsaw/?date=2026-09-22">Jigsaw Riddle</a>
<div style="x">MEANING:</div>
<div>noun: A test.</div><br>
)HTML";
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(kPage, &w));
    ASSERT_NE(w.editionDate, nullptr);
    EXPECT_STREQ(w.editionDate, "2026-09-22");
}

TEST(AwadParse, EditionDateIsNullWhenThePageCarriesNone) {
    // Never invented: a page with no date means the caller does not know the edition, and
    // must behave as it did before rather than assume "today".
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(kAwadPage, &w));
    EXPECT_EQ(w.editionDate, nullptr);
}

// The usage example is a WHOLE PARAGRAPH, not one sentence: measured 855 chars for
// `misgiving` (2026-09-22). The 230-byte field cap used to cut it mid-sentence and, because
// the shortened text then FIT the panel, no overflow marker was drawn either — the panel
// looked like a complete example that simply stopped. This test fails on that cap.
TEST(AwadParse, LongUsageExampleIsKeptWhole) {
    static char page[4096];
    std::string usage;
    for (int i = 0; i < 10; i++)
        usage += "sentence number " + std::to_string(i) + " of a long usage example. ";
    snprintf(page, sizeof(page),
             "<h3>testword</h3>\n"
             "<div style=\"x\">MEANING:</div>\n<div>noun: A test.</div><br>\n"
             "<div style=\"x\">USAGE:</div>\n<div>&#8220;%s&#8221;<br>Someone; Somewhere; 2026.</div><br>\n",
             usage.c_str());
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(page, &w));
    ASSERT_NE(w.example, nullptr);
    EXPECT_GT(strlen(w.example), 230u) << "the example must not be cut at the network text cap";
    EXPECT_NE(strstr(w.example, "sentence number 9"), nullptr) << "the whole example must survive";
    EXPECT_EQ(strstr(w.example, "Someone; Somewhere; 2026."), nullptr) << "attribution is still dropped";
}

// The example is bounded by WORD_FIELD_MAX, not NET_TEXT_MAX. The bound is deliberate (it
// lives in a static BSS buffer, and the panel cannot show 4 KB of text anyway) — what
// matters is that it is an ORDER OF MAGNITUDE larger than the old cap, so the renderer, not
// snprintf, decides what the panel shows and marks its own cut.
TEST(AwadParse, UsageExampleIsBoundedByTheWordFieldCapNotTheNetworkCap) {
    static std::string page;
    std::string usage;
    for (int i = 0; i < 80; i++)
        usage += std::string("this is filler sentence number ") + std::to_string(i) + ". ";
    page = "<h3>testword</h3>\n<div style=\"x\">MEANING:</div>\n<div>noun: A test.</div><br>\n"
           "<div style=\"x\">USAGE:</div>\n<div>&#8220;" + usage + "&#8221;<br>A; B; 2026.</div><br>\n";
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(page.c_str(), &w));
    ASSERT_NE(w.example, nullptr);
    EXPECT_LT(strlen(w.example), (size_t)WORD_FIELD_MAX);
    // The tail of the source text is beyond the cap, so it must NOT be present...
    EXPECT_EQ(strstr(w.example, "sentence number 79"), nullptr);
    // ...but the field still holds far more than the old 230-byte cap ever did.
    EXPECT_GT(strlen(w.example), 900u);
}

TEST(AwadParse, ComposedBodyKeepsDefinitionAndExampleWhole) {
    static char page[4096];
    std::string usage;
    for (int i = 0; i < 40; i++)
        usage += "word" + std::to_string(i) + " ";
    snprintf(page, sizeof(page),
             "<h3>testword</h3>\n"
             "<div style=\"x\">MEANING:</div>\n<div>noun: A test.</div><br>\n"
             "<div style=\"x\">USAGE:</div>\n<div>&#8220;%s&#8221;<br>Someone; Somewhere; 2026.</div><br>\n",
             usage.c_str());
    WordData w{};
    ASSERT_TRUE(cc_parseAwad(page, &w));
    static char body[WORD_BODY_MAX];
    const int n = cc_composeWordBody(w, body, sizeof(body));
    EXPECT_EQ(n, (int)strlen(body));
    EXPECT_EQ(strstr(body, "noun: A test."), body) << "the definition leads the body";
    EXPECT_GT(strlen(body), 230u);
    EXPECT_NE(strstr(body, "word39"), nullptr) << "the example reaches the body in full";
}

TEST(AwadParse, ComposedBodyWithoutExampleIsJustTheDefinition) {
    WordData w{};
    w.definition = "noun: A test.";
    w.example = nullptr;
    char body[64];
    cc_composeWordBody(w, body, sizeof(body));
    EXPECT_STREQ(body, "noun: A test.");
}

TEST(Fetch, Word_Live) {
    WordData w{};
    if (!cc_fetchWord(&w)) {
        GTEST_SKIP() << "network unavailable (no curl) / page shape changed";
    }
    EXPECT_TRUE(w.word && w.word[0]);
    EXPECT_TRUE(w.definition && w.definition[0]);
}
