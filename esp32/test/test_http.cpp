// test_http.cpp — the HttpClient port over a scripted fake socket:
// Content-Length completion, the truncated classification (short body
// + close, mid-stream garbage), chunked decoding, header capture
// (Retry-After), drop-non-200 at header finish, and the write-0 /
// partial-write transport rules.
#include "test_util.h"

#include <cstring>
#include <string>
#include <vector>

#include "http.h"

using namespace m3;

namespace {

double g_now = 0.0;
std::vector<double> g_sleeps;

class FakeSocket : public ISocket {
public:
    std::string to_send;      // what the server "streams"
    bool open = false;
    int fail_writes = 0;      // writes that return 0 (dead session)
    std::string last_request;
    bool requested = false;   // the request was accepted

    bool connect_tls(const char*, uint16_t) override {
        open = true;
        return true;
    }
    int available() override {
        return open && requested ? (int)to_send.size() : 0;
    }
    int read(uint8_t* out, int n) override {
        if (!open || !requested) return 0;
        size_t take = (size_t)n < to_send.size() ? (size_t)n
                                                 : to_send.size();
        memcpy(out, to_send.data(), take);
        to_send.erase(0, take);
        return (int)take;
    }
    int write(const uint8_t* data, int n) override {
        last_request.append((const char*)data, (size_t)n);
        if (fail_writes > 0) {
            --fail_writes;
            return 0;
        }
        requested = true;
        return n;
    }
    // the server holds the connection until its response is drained
    bool connected() override {
        return open && (!requested || !to_send.empty());
    }
    void stop() override {
        open = false;
        requested = false;
    }
};

void reset_time() {
    g_now = 0.0;
    g_sleeps.clear();
    http_now = []() { return g_now; };
    http_set_sleep = [](double s) { g_sleeps.push_back(s); };
}

// Drive to completion.
void drain(HttpClient& h, FakeSocket& s) {
    for (int i = 0; i < 100000; ++i) {
        int r = h.step();
        g_now += 0.01;
        if (r == -1) break;
    }
}

}  // namespace

void test_all() {
    // 1) request shape: no Accept-Encoding, Connection: close, SNI by
    // hostname (the Host header), x-api-key passthrough
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        std::vector<std::pair<std::string, std::string>> extra;
        extra.emplace_back("x-api-key", "sekrit");
        s.to_send =
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\n{}";
        CHECK_EQ_INT(h.start("api.adsb.lol", "/v2/point/1/2/50", extra), 0);
        CHECK(s.last_request.find("GET /v2/point/1/2/50 HTTP/1.1") == 0);
        CHECK(s.last_request.find("Host: api.adsb.lol") != std::string::npos);
        CHECK(s.last_request.find("Connection: close") !=
              std::string::npos);
        CHECK(s.last_request.find("Accept-Encoding") ==
              std::string::npos);
        CHECK(s.last_request.find("x-api-key: sekrit") !=
              std::string::npos);
    }

    // 2) Content-Length completion + body streaming
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        std::string body;
        h.set_on_body([&body](const uint8_t* d, int n) {
            body.append((const char*)d, (size_t)n);
        });
        s.to_send = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
        CHECK_EQ_INT(h.start("api.adsb.lol", "/x"), 0);
        drain(h, s);
        CHECK_EQ_INT(h.result().status, 200);
        CHECK_STREQ(body.c_str(), "hello");
        CHECK(!h.result().truncated);
    }

    // 3) the 165-byte rule: peer closes before Content-Length is met
    //    => truncated, never a whole response
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        std::string body;
        h.set_on_body([&body](const uint8_t* d, int n) {
            body.append((const char*)d, (size_t)n);
        });
        s.to_send = "HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\nshort";
        CHECK_EQ_INT(h.start("api.adsb.lol", "/x"), 0);
        drain(h, s);
        CHECK(h.result().truncated);
        CHECK_STREQ(body.c_str(), "short");
    }

    // 4) chunked decode (the standing-data CDN's shape) incl. a chunk
    //    boundary split mid-frame
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        std::string body;
        h.set_on_body([&body](const uint8_t* d, int n) {
            body.append((const char*)d, (size_t)n);
        });
        s.to_send = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                    "4\r\nhell\r\n1\r\no\r\n0\r\n\r\n";
        CHECK_EQ_INT(h.start("vrs-standing-data.adsb.lol", "/x"), 0);
        drain(h, s);
        CHECK_EQ_INT(h.result().status, 200);
        CHECK_STREQ(body.c_str(), "hello");
        CHECK(!h.result().truncated);
    }

    // 5) chunked framing garbage => truncated
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        h.set_on_body([](const uint8_t*, int) {});
        s.to_send = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                    "zzzz\r\n";
        CHECK_EQ_INT(h.start("vrs-standing-data.adsb.lol", "/x"), 0);
        drain(h, s);
        CHECK(h.result().truncated);
    }

    // 6) headers captured (Retry-After), last-wins
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        h.set_on_body([](const uint8_t*, int) {});
        s.to_send = "HTTP/1.1 429 Too Many Requests\r\nRetry-After: 42\r\n"
                    "Content-Length: 0\r\n\r\n";
        CHECK_EQ_INT(h.start("api.adsb.lol", "/x"), 0);
        drain(h, s);
        std::string v;
        CHECK(h.result().header("retry-after", &v));
        CHECK_STREQ(v.c_str(), "42");
        CHECK_EQ_INT(h.result().status, 429);
        CHECK(!h.result().truncated);   // zero-length CL body is whole
    }

    // 7) drop_non_200 completes at header-finish (the 404's error page
    //    never decodes)
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        std::string body;
        h.set_on_body([&body](const uint8_t* d, int n) {
            body.append((const char*)d, (size_t)n);
        });
        h.set_drop_non_200(true);
        s.to_send = "HTTP/1.1 404 Not Found\r\nContent-Length: 100\r\n\r\n"
                    "<html>...error page...</html>";
        CHECK_EQ_INT(h.start("hexdb.io", "/x"), 0);
        drain(h, s);
        CHECK_EQ_INT(h.result().status, 404);
        CHECK_STREQ(body.c_str(), "");
    }

    // 8) write 0 = whole open failed: one full retry, then failure
    {
        reset_time();
        FakeSocket s;
        s.fail_writes = 2;   // both attempts dead
        HttpClient h(&s);
        CHECK_EQ_INT(h.start("api.adsb.lol", "/x"), -1);
    }
    {
        reset_time();
        FakeSocket s;
        s.fail_writes = 1;   // first dead, second lives
        HttpClient h(&s);
        s.to_send = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        CHECK_EQ_INT(h.start("api.adsb.lol", "/x"), 0);
        CHECK(s.last_request.size() >= 40);   // the request went out
    }

    // 9) partial write fails outright (no resend — RFC 9112 §9.5)
    {
        reset_time();
        FakeSocket s;
        // simulate partial: the socket accepts half then dies — drive
        // via a subclass
        class PartialSock : public FakeSocket {
        public:
            int write(const uint8_t* data, int n) override {
                last_request.append((const char*)data, (size_t)n / 2);
                return n / 2 > 0 ? (int)(n / 2) : 0;
            }
        } p;
        HttpClient h(&p);
        CHECK_EQ_INT(h.start("api.adsb.lol", "/x"), -1);
        CHECK(p.last_request.size() > 0 && p.last_request.size() < 96);
        // ^ partial delivered once, no resend
    }

    // 10) the 20 s stall watchdog
    {
        reset_time();
        FakeSocket s;
        HttpClient h(&s);
        h.set_on_body([](const uint8_t*, int) {});
        // server never sends: headers incomplete, stall clock runs
        s.to_send = "HTTP/1.1 200 OK\r\n";   // header block unfinished
        CHECK_EQ_INT(h.start("api.adsb.lol", "/x"), 0);
        for (int i = 0; i < 100000 && h.step() != -1; ++i) g_now += 1.0;
        CHECK_EQ_INT(h.result().status, -1);   // gave up
    }
}

TEST_MAIN
