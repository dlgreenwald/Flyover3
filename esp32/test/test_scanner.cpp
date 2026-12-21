// test_scanner.cpp — the streaming roster scanner port: whitelist
// extraction, ground folding, chunk-boundary straddling, oversize
// object drops, candidate buffer usable-filter.
#include "test_util.h"

#include <cstring>
#include <string>
#include <vector>

#include "roster.h"

using namespace m3;

namespace {

void feed_all(AircraftScanner& sc, const std::string& body,
              std::vector<Aircraft>* out, size_t chunk) {
    for (size_t i = 0; i < body.size(); i += chunk) {
        size_t n = body.size() - i < chunk ? body.size() - i : chunk;
        sc.feed((const uint8_t*)body.data() + i, (int)n, out);
    }
}

Aircraft make(double lat, double lon, double dst, const char* hex) {
    Aircraft a;
    a.clear();
    set_str(a.hex, sizeof(a.hex), hex);
    a.lat = lat;
    a.lon = lon;
    a.dst = dst;
    a.alt = 25000;
    a.gs = 420;
    a.seen_pos = 5;
    return a;
}

}  // namespace

void test_all() {
    // 1) whitelist extraction + ground folding
    {
        AircraftScanner sc;
        std::vector<Aircraft> out;
        const char* body =
            "{\"ac\":[{\"hex\":\"a1b2c3\",\"r\":\"N123AB\","
            "\"t\":\"B738\",\"desc\":\"BOEING 737-800\",\"flight\":\"DAL1\","
            "\"lat\":40.5,\"lon\":-73.9,\"alt_baro\":35000,\"gs\":430,"
            "\"seen_pos\":3,\"dst\":12.5},"
            "{\"hex\":\"ff0001\",\"alt_baro\":\"ground\",\"gs\":0,"
            "\"lat\":1,\"lon\":2}]}";
        feed_all(sc, body, &out, 17);
        CHECK_EQ_INT(out.size(), 2);
        CHECK_STREQ(out[0].hex, "a1b2c3");
        CHECK_STREQ(out[0].reg, "N123AB");
        CHECK_STREQ(out[0].type, "B738");
        CHECK_STREQ(out[0].flight, "DAL1");
        CHECK_NEAR(out[0].lat, 40.5, 1e-9);
        CHECK_NEAR(out[0].dst, 12.5, 1e-9);
        CHECK_NEAR(out[0].alt, 35000, 1e-9);
        CHECK(!out[0].ground);
        // ground aircraft: alt NaN + ground flag (pick maps it to 0)
        CHECK_NAN(out[1].alt);
        CHECK(out[1].ground);
        CHECK_EQ_INT(sc.saw(), 2);
        CHECK_EQ_INT(sc.got(), 2);
        CHECK(sc.done());
    }

    // 2) chunk-boundary straddling: the '"ac"' literal and every
    // object must survive ANY chunk split
    {
        AircraftScanner sc1, sc2;
        std::vector<Aircraft> a, b;
        const char* body =
            "{\"now\":1,\"ac\":[{\"hex\":\"aaaaaa\",\"lat\":1,\"lon\":2,"
            "\"alt_baro\":10000,\"gs\":300,\"seen_pos\":1},{\"hex\":"
            "\"bbbbbb\",\"lat\":3,\"lon\":4,\"alt_baro\":20000,"
            "\"seen_pos\":2,\"dst\":8}]}";
        feed_all(sc1, body, &a, 1);
        feed_all(sc2, body, &b, 7);
        CHECK_EQ_INT(a.size(), 2);
        CHECK_EQ_INT(b.size(), 2);
        CHECK_STREQ(a[0].hex, "aaaaaa");
        CHECK_STREQ(b[1].hex, "bbbbbb");
    }

    // 3) noise between items is tolerated; empty array completes
    {
        AircraftScanner sc;
        std::vector<Aircraft> out;
        feed_all(sc, "{\"ac\":[], \"x\":1}", &out, 5);
        CHECK_EQ_INT(out.size(), 0);
        CHECK(sc.done());
    }

    // 4) oversize mid-stream object: dropped + counted, stream ends
    {
        AircraftScanner sc;
        std::vector<Aircraft> out;
        std::string big = "{\"ac\":[{\"hex\":\"cccccc\",\"junk\":\"" +
                          std::string(kScanBufSize + 64, 'z') + "\"}]}";
        feed_all(sc, big, &out, 256);
        CHECK_EQ_INT(out.size(), 0);
        CHECK(sc.dropped() > 0);
    }

    // 5) candidate buffer: usable filter BEFORE ranking; desc by score
    {
        CandidateBuffer cb(50.0, 8);
        Aircraft close_low = make(1, 1, 2, "a00001");   // close + low
        Aircraft far_high = make(1, 1, 45, "a00002");   // far + high
        Aircraft grounded = make(1, 1, 1, "a00003");
        grounded.ground = true;                          // not usable
        Aircraft stale = make(1, 1, 3, "a00004");
        stale.seen_pos = 999;                            // not usable
        cb.offer(far_high);
        cb.offer(grounded);
        cb.offer(stale);
        cb.offer(close_low);
        CHECK_EQ_INT(cb.n_rejected(), 2);
        CHECK_EQ_INT(cb.n_offered(), 2);
        auto top = cb.top();
        CHECK_EQ_INT(top.size(), 2);
        // best-first: close+low outranks far+high
        CHECK_STREQ(top[0].hex, "a00001");
        CHECK_STREQ(top[1].hex, "a00002");
        CHECK(cb.first_reject() != nullptr);
        CHECK_STREQ(cb.first_reject()->hex, "a00003");
    }
}

TEST_MAIN
