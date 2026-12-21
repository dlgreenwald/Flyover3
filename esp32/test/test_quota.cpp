// test_quota.cpp — pacer math, epoch-aligned day reset, 401/429 wait
// shapes, HTTP-Date parsing.
#include "test_util.h"

#include <cmath>
#include <string>

#include "quota.h"

using namespace m3;

namespace {

class FakeClock : public IClock {
public:
    double now = 0;
    double epoch() const override { return now; }
    double mono() const override { return now; }
};

}  // namespace

void test_all() {
    // day reset: 86400 - (epoch mod 86400)
    CHECK_NEAR(day_reset_s(0.0), 86400.0, 1e-9);
    CHECK_NEAR(day_reset_s(86399.0), 1.0, 1e-9);
    CHECK_NEAR(day_reset_s(86400.0 * 3), 86400.0, 1e-9);

    // pacer: min interval floor
    {
        FakeClock c;
        c.now = 1000.0;
        Quota q(500, &c);
        CHECK_NEAR(q.delay(30.0), 172.8, 1e-9);  // base = 86400/500 dominates
        CHECK_NEAR(q.delay(300.0), 300.0, 1e-9); // floor wins at high min
        // base = 172.8 s at 500/day
        CHECK_NEAR(q.base_interval(), 172.8, 1e-9);
        // per-remaining grows as the day runs out
        q.set_used(498);   // remaining 2 -> park until reset (+5 s)
        CHECK_NEAR(q.delay(30.0), 86400.0 - 1000.0 + 5.0, 1e-6);
        // mid-day: seconds_to_reset / remaining dominates
        Quota q2(500, &c);
        q2.set_used(250);  // remaining 250 -> per = (86400-1000)/250
        CHECK_NEAR(q2.delay(30.0), (86400.0 - 1000.0) / 250.0, 1e-6);
    }

    // AUTO budget (cfg daily_budget == 0): pre-headers default 500,
    // then adopt the server's limit + remaining on every good response
    {
        FakeClock c;
        c.now = 1000.0;
        Quota q(0, &c);
        CHECK_EQ_INT(q.budget(), 500);          // pre-headers default
        CHECK(q.auto_budget());                 // stays AUTO
        q.adopt(7200, 7100);                    // keyed feeder tier
        CHECK_EQ_INT(q.budget(), 7200);
        CHECK_EQ_INT(q.remaining(), 7100);      // = the header's remaining
        CHECK(q.auto_budget());                 // still auto: re-adopts
        q.adopt(500, 499);                      // the server lowered it
        CHECK_EQ_INT(q.budget(), 500);
        CHECK_EQ_INT(q.remaining(), 499);
        // the pacer: adopted remaining ÷ time to UTC midnight dominates
        CHECK_NEAR(q.delay(30.0), 172.8, 1e-9);  // base 172.8 > per 171.1
    }

    // override budget (cfg BUDGET set): adopt() is ignored, local count
    {
        FakeClock c;
        Quota q(300, &c);
        CHECK(!q.auto_budget());
        q.adopt(7200, 7100);
        CHECK_EQ_INT(q.budget(), 300);          // pinned
        CHECK_EQ_INT(q.remaining(), 300);
        q.spend();
        CHECK_EQ_INT(q.remaining(), 299);       // local accounting
    }


    // HTTP Date parsing (RFC 1123)
    double ep = 0;
    CHECK(parse_http_date("Tue, 17 Dec 2026 22:10:11 GMT", &ep));
    CHECK_NEAR(ep, 1797545411.0, 1e-6);
    CHECK(!parse_http_date("garbage", &ep));
    CHECK(!parse_http_date("Tue, 32 Dec 2026 22:10:11 GMT", &ep));
    CHECK(!parse_http_date("Tue, 17 Xyz 2026 22:10:11 GMT", &ep));
    CHECK(!parse_http_date("Tue, 17 Dec 2026 25:10:11 GMT", &ep));
    CHECK(!parse_http_date("", &ep));

    // the clock-setter hook (unset -> false; set -> applied)
    CHECK(!sync_clock_from_date(nullptr, "Tue, 17 Dec 2026 22:10:11 GMT"));
    double got = 0;
    set_epoch_setter([&got](double e) { got = e; });
    CHECK(sync_clock_from_date(nullptr, "Tue, 17 Dec 2026 22:10:11 GMT"));
    CHECK_NEAR(got, 1797545411.0, 1e-6);
}

TEST_MAIN
