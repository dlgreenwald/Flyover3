// http.h — port of matrix/rawhttp.py: one HTTP/1.1 GET, sliced.
//
// start() is the one blocking phase (connect + write); step() polls
// data between animation frames. Headers parse in place; body slices
// stream to on_body as they arrive, so a large response never
// accumulates. Scope guard (unchanged from rawhttp.py): GET only, no
// redirects, no compression; chunked IS handled incrementally (the
// standing-data CDN answers chunked).
//
// The CP allocation-tripwire history (shared window, in-place header
// parse, drop-non-200 at header finish) carries over as design, since
// the same pattern keeps SRAM behavior deterministic.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "common.h"

namespace m3 {

// Pet-the-watchdog hook: HttpClient::start()'s establish-verify loop
// can run ~15s (two full connect attempts); the main loop injects
// Watchdog.reset here so the connect never trips the 15s window.
// No-op on the host (tests).
void set_http_heartbeat(std::function<void()> fn);

// Device-injected seams (tests override; device sets at boot):
// the inter-phase beat sleep (default no-op) and the wall clock.
extern std::function<void(double)> http_set_sleep;
extern std::function<double()> http_now;

constexpr int kHttpBufSize = 2048;   // one receive window, reused
constexpr int kHttpChunk = 512;
constexpr double kHttpStallS = 20.0; // no bytes at all -> give up

struct HttpHeader {
    char name[24];
    char value[48];
};
constexpr int kHttpHeadersMax = 16;

struct HttpResponse {
    int status = 0;
    HttpHeader headers[kHttpHeadersMax];
    int header_n = 0;
    bool chunked = false;
    bool timed_out = false;          // the soft max-duration cap hit
    bool truncated = false;          // framing broke: bytes dropped
                                     // mid-stream, a known-framing close
                                     // before completion, or chunked
                                     // framing garbage (RFC 9112 §6.3
                                     // rule 6 / §7.1). The scanner may
                                     // still have parsed SOME aircraft
                                     // — but the response is not
                                     // trustworthy as "whole"
    // Accumulated ONLY in accumulate mode (set_on_body(nullptr)); the
    // streaming consumers take the body via the callback and this stays
    // empty. Bounded at 8KB (the type-lookup bodies are ~300B).
    std::string body;

    bool header(const char* name, std::string* out) const;
};

class HttpClient {
public:
    HttpClient(ISocket* sock);

    // Behavior knobs (defaults mirror RawRequest's route-chain usage)
    void set_on_body(std::function<void(const uint8_t*, int)> cb) {
        on_body_ = cb;
    }
    void set_drop_non_200(bool v) { drop_non_200_ = v; }
    void set_max_s(double s) { max_s_ = s; }

    // Blocking connect + request write. socket_open issues DNS+TCP+TLS
    // in one firmware call; the CP open-early-returns wedge is guarded
    // the same way: verify establishment, one full retry (close, beat,
    // re-open) before raising. Returns 0 on success, -1 on failure.
    int start(const char* host, const char* path,
              const std::vector<std::pair<std::string, std::string>>& extra = {},
              bool tls = true);

    // One poll slice: 1 = progressed, 0 = nothing ready (yield),
    // -1 = complete (call result()).
    int step();

    // status + headers; streaming mode (on_body set) delivers no body
    // here — it went to the consumer as it arrived.
    const HttpResponse& result() const { return resp_; }

    void close();

    // diagnostics
    int dropped() const { return dropped_; }

private:
    void decode_chunked();
    void finish_headers();
    bool complete() const;

    ISocket* sock_;
    uint8_t buf_[kHttpBufSize];
    size_t pos_ = 0, end_ = 0;       // the receive window [_pos, _end)
    long received_ = 0, consumed_ = 0;  // body-relative accounting
    long content_length_ = -1;

    bool open_ = false;
    bool headers_done_ = false;      // resp_.status parsed (rawhttp's
                                     // "_headers is None" gate)
    bool drop_non_200_ = false;
    double max_s_ = -1.0;
    HttpResponse resp_;
    std::function<void(const uint8_t*, int)> on_body_;

    // chunked framing state
    bool chunked_ = false, chunked_done_ = false;
    long chunk_left_ = 0, crlf_left_ = 0;
    std::string decoded_;            // per-response (CP memoryview rule)

    bool closed_ = false;
    double last_ = 0, t0_ = 0;
    int dropped_ = 0;
};

}  // namespace m3
