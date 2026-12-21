// http.cpp — port of matrix/rawhttp.py RawRequest: one HTTP/1.1 GET,
// sliced. start() is the one blocking phase (connect + request write);
// step() polls <=512B slices between animation frames; headers parse
// in place; the body streams to on_body (or accumulates in accumulate
// mode, bounded 8KB) so a large response never accumulates in the
// window.
//
// Host-injectable timing seams (declared extern by the native tests;
// defaults are the real clock/threads):
//   m3::http_set_sleep(seconds)  — the connect-discipline beats
//   m3::http_now()               — monotonic seconds (stall + max_s)
#include "http.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace m3 {

namespace {

std::function<void()> g_heartbeat = nullptr;   // Watchdog.reset on device

// accumulate-mode cap (HttpResponse::body; the streaming consumers
// never touch it)
constexpr long kBodyCap = 8192;

long find_seq(const uint8_t* buf, size_t from, size_t end, const char* pat,
              size_t plen) {
    if (plen == 0 || from > end || end - from < plen) return -1;
    for (size_t i = from; i + plen <= end; ++i)
        if (memcmp(buf + i, pat, plen) == 0) return (long)i;
    return -1;
}

// Python int(token): optional sign + digits, whole token consumed;
// 0 on failure (the status line's ValueError path).
int parse_int_token(const uint8_t* p, size_t n) {
    size_t i = 0;
    bool neg = false;
    if (i < n && (p[i] == '+' || p[i] == '-')) {
        neg = p[i] == '-';
        ++i;
    }
    if (i >= n) return 0;
    long v = 0;
    for (; i < n; ++i) {
        if (p[i] < '0' || p[i] > '9') return 0;
        v = v * 10 + (p[i] - '0');
    }
    return (int)(neg ? -v : v);
}

}  // namespace

// Host-injectable timing seams: the native tests declare these extern
// and swap in scripted clocks (stall/max_s) and no-op sleeps. Defaults
// are inert; device main.cpp injects Arduino delay()/millis() at boot.
std::function<void(double)> http_set_sleep = [](double) {};
std::function<double()> http_now = []() { return 0.0; };

void set_http_heartbeat(std::function<void()> fn) { g_heartbeat = std::move(fn); }

HttpClient::HttpClient(ISocket* sock) : sock_(sock) {}

int HttpClient::start(const char* host, const char* path,
                      const std::vector<std::pair<std::string, std::string>>& extra,
                      bool tls) {
    // tls=false: the wifi-burn-in ladder's plain-HTTP step — the
    // caller passes the plain port alongside the hostname.
    if (!sock_ || !host || !path) return -1;
    resp_ = HttpResponse{};
    pos_ = end_ = 0;
    received_ = consumed_ = 0;
    content_length_ = -1;
    headers_done_ = false;
    open_ = false;
    chunked_ = chunked_done_ = false;
    chunk_left_ = crlf_left_ = 0;
    decoded_.clear();
    dropped_ = 0;

    // The firmware silently rejects an open on a socket it has just
    // handed out (the allocation marks it busy until closed). Free the
    // TLS slot FIRST, then a beat, then open — this exact order is the
    // one sequence that establishes reliably on device.
    sock_->stop();
    http_set_sleep(0.3);

    std::string req;
    req.reserve(192 + extra.size() * 32);
    req += "GET ";
    req += path;
    req += " HTTP/1.1\r\nHost: ";
    req += host;
    req += "\r\nUser-Agent: overhead-matrix/0.1\r\nConnection: close\r\n";
    for (const auto& kv : extra) {
        req += kv.first;
        req += ": ";
        req += kv.second;
        req += "\r\n";
    }
    req += "\r\n";

    // One open attempt = connect + settle + request write. The
    // firmware kills the TLS session silently between handshake
    // success and the first write (burn-in 2026-12-19: write 0/110 ×3
    // then "route open failed"), so the CP reference's discipline
    // holds: a dead write means the WHOLE open failed — stop, 1s,
    // fresh open — not more writes into the same corpse.
    int sent = -1;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (g_heartbeat) g_heartbeat();      // pet the watchdog
        if (tls ? !sock_->connect_tls(host, 443)
                : !sock_->connect_plain(host, 80)) {
            if (attempt == 1) break;
            sock_->stop();                    // the full retry: close,
            http_set_sleep(1.0);              // 1s, re-open
            continue;
        }
        // the TLS record layer isn't writable the instant connected()
        // flips true (observed: a 6s handshake then write 0/120 — the
        // CP rawhttp polled the full established state and used settle
        // beats; mirror that here)
        http_set_sleep(0.5);
        if (g_heartbeat) g_heartbeat();
        sent = sock_->write((const uint8_t*)req.data(), (int)req.size());
        if (sent == (int)req.size()) break;
        if (sent > 0) {
            // PARTIAL: a resend would duplicate the delivered prefix
            // and the server reads two garbled requests. Fail, don't
            // retry (RFC 9112 §9.5 discipline).
            return -1;
        }
        // write 0: the session is dead before it wrote anything —
        // retry the whole open once, like the CP reference
        if (attempt == 1) break;
        sock_->stop();
        http_set_sleep(1.0);
    }
    if (sent != (int)req.size()) return -1;    // the request never went
                                              // out
    last_ = t0_ = http_now();
    open_ = true;
    return 0;
}

int HttpClient::step() {
    if (!open_) return -1;
    double now = http_now();
    // the soft duration cap: a connection may trickle bytes forever
    // (each one resets the 20s stall timer) and hold a poll cycle
    // hostage. Completing GRACEFULLY beats raising: the caller's
    // scanner parses whatever streamed.
    if (max_s_ > 0 && now - t0_ > max_s_) {
        resp_.timed_out = true;
        return -1;
    }
    int progressed = 0;
    int n = sock_->available();
    if (n > 0) {
        uint8_t tmp[kHttpChunk];
        int want = n < kHttpChunk ? n : kHttpChunk;
        int got = sock_->read(tmp, want);
        if (got > 0) {
            // in-place append into the fixed window (compact first when
            // the unconsumed tail would not fit; drop rather than
            // corrupt — the scan.py pattern)
            if (end_ + (size_t)got > kHttpBufSize) {
                size_t w = end_ - pos_;
                memmove(buf_, buf_ + pos_, w);
                end_ = w;
                pos_ = 0;
            }
            bool kept = true;
            if (end_ + (size_t)got > kHttpBufSize) {
                ++dropped_;               // the consumer stalled: give up
                kept = false;
                // bytes lost mid-stream: the body is corrupt from here
                // on — never trust this response as complete
                resp_.truncated = true;
            } else {
                memcpy(buf_ + end_, tmp, (size_t)got);
                end_ += (size_t)got;
            }
            if (headers_done_) {
                if (chunked_) {
                    decode_chunked();
                    received_ = (long)decoded_.size();
                } else {
                    // only kept bytes count (RFC 9112 §6.3 rule 6:
                    // framing must reflect octets actually held)
                    if (kept) received_ += got;
                }
            }
            if (kept) last_ = http_now();   // drops must not reset the
                                            // stall timer
            progressed = 1;
        }
    } else if (!headers_done_ && !sock_->connected()) {
        // peer closed mid-headers (RFC 9112 §8: a terminated header
        // section conveys nothing). Fail now instead of burning the
        // 20s stall timer on a dead socket.
        resp_.status = -1;
        return -1;
    } else if (headers_done_ && !sock_->connected()) {
        // peer closed. With KNOWN framing that did not complete
        // (Content-Length unmet, or the terminal 0-chunk missing),
        // RFC 9112 §6.3 rule 6: the message is INCOMPLETE — a short
        // body is never a whole response (the 165-byte read-with-200
        // bug). Flag it; the close-delimited case (no CL, no chunked)
        // keeps close-as-complete.
        if ((content_length_ >= 0 && received_ < content_length_) ||
            (chunked_ && !chunked_done_))
            resp_.truncated = true;
        return -1;
    } else if (now - last_ > kHttpStallS) {
        // 20s with no bytes at all -> give up. Represented as an error
        // status (resp_.status = -1): the poller treats non-2xx/error
        // results as a failed cycle, like the Python raise.
        resp_.status = -1;
        return -1;
    }

    if (!headers_done_) {
        finish_headers();
        if (!headers_done_) return progressed;   // headers still arriving
    }

    if (received_ > consumed_) {
        if (on_body_) {
            // streaming: deliver the new bytes as a window into the
            // buffer — no copy (the scanner copies in place immediately)
            if (chunked_) {
                on_body_((const uint8_t*)decoded_.data() + consumed_,
                         (int)(received_ - consumed_));
                // shed delivered bytes (the CP memoryview trim rule)
                decoded_.erase(0, (size_t)received_);
                received_ = (long)decoded_.size();
            } else {
                if (end_ > pos_)
                    on_body_(buf_ + pos_, (int)(end_ - pos_));
                pos_ = end_;
            }
            consumed_ = received_;
        } else {
            // accumulate mode (RawRequest's default): bounded at 8KB
            long avail = received_ - consumed_;
            long room = kBodyCap - (long)resp_.body.size();
            long take = avail < room ? avail : room;
            if (take > 0) {
                if (chunked_)
                    resp_.body.append(decoded_.data() + consumed_, (size_t)take);
                else
                    resp_.body.append((const char*)buf_ + pos_, (size_t)take);
            }
            if (chunked_) {
                decoded_.erase(0, (size_t)received_);
                received_ = (long)decoded_.size();
            } else {
                pos_ = end_;
            }
            consumed_ = received_;
        }
    }
    return complete() ? -1 : progressed;
}

void HttpClient::finish_headers() {
    if (headers_done_) return;
    // the header terminator "\r\n\r\n" in the window [pos_, end_)
    long i = find_seq(buf_, pos_, end_, "\r\n\r\n", 4);
    if (i < 0) return;                    // headers still arriving
    size_t hend = (size_t)i;
    // parse the header block IN PLACE: scan the line boundaries, slice
    // only the small fields.
    size_t line_start = pos_;
    resp_.status = 0;
    bool first = true;
    while (line_start < hend) {
        long lcr = find_seq(buf_, line_start, hend, "\r\n", 2);
        size_t line_end = lcr < 0 ? hend : (size_t)lcr;
        if (first) {
            // status line: split(" ", 2)[1]
            size_t sp1 = line_start;
            while (sp1 < line_end && buf_[sp1] != ' ') ++sp1;
            if (sp1 < line_end) {
                size_t sp2 = sp1 + 1;
                while (sp2 < line_end && buf_[sp2] != ' ') ++sp2;
                resp_.status = parse_int_token(buf_ + sp1 + 1, sp2 - sp1 - 1);
            }
            first = false;
        } else {
            long c = find_seq(buf_, line_start, line_end, ":", 1);
            if (c > 0) {
                std::string name = m3::lower(m3::strip(
                    std::string((const char*)buf_ + line_start, (size_t)c - line_start)));
                std::string value = m3::strip(
                    std::string((const char*)buf_ + (size_t)c + 1, line_end - (size_t)c - 1));
                // last wins (the Python dict); caps: name 24, value 48
                int slot = -1;
                for (int h = 0; h < resp_.header_n; ++h)
                    if (name == resp_.headers[h].name) { slot = h; break; }
                if (slot >= 0) {
                    set_str(resp_.headers[slot].value,
                            sizeof(resp_.headers[slot].value), value);
                } else if (resp_.header_n < kHttpHeadersMax &&
                           name.size() < sizeof(resp_.headers[0].name) &&
                           value.size() < sizeof(resp_.headers[0].value)) {
                    set_str(resp_.headers[resp_.header_n].name,
                            sizeof(resp_.headers[resp_.header_n].name), name);
                    set_str(resp_.headers[resp_.header_n].value,
                            sizeof(resp_.headers[resp_.header_n].value), value);
                    ++resp_.header_n;
                }
            }
        }
        line_start = line_end + 2;
    }
    if (resp_.status >= 100 && resp_.status < 200) {
        // 1xx interim (100 Continue, 103 Early Hints — RFC 9112 §9.2):
        // not THE response. Skip this whole block and wait for the
        // real status line that follows it.
        headers_done_ = false;
        resp_.status = 0;
        resp_.header_n = 0;
        pos_ = hend + 4;
        received_ = 0;
        consumed_ = 0;
        return;
    }
    headers_done_ = true;
    // the body starts after the header block: move the FRONTIER — the
    // dead header bytes are dropped by the next in-place compaction.
    pos_ = hend + 4;
    received_ = (long)(end_ - pos_);
    consumed_ = 0;

    if (drop_non_200_ && resp_.status != 200) {
        // the caller only wants success bodies: complete the request
        // NOW, before any body decode. The 404's 10.8KB error page
        // never gets decoded; content_length=0 makes complete() fire.
        pos_ = end_;
        received_ = 0;
        consumed_ = 0;
        content_length_ = 0;
        return;
    }

    std::string te;
    if (resp_.header("transfer-encoding", &te) && m3::lower(te) == "chunked") {
        // chunked framing: decode incrementally in step() (the
        // standing-data CDN always answers chunked)
        chunked_ = true;
        resp_.chunked = true;
        decoded_.clear();
        chunked_done_ = false;
        chunk_left_ = 0;
        crlf_left_ = 0;
        received_ = 0;
        // Bug A: the body co-arriving with the headers is FRAMED — it
        // must go through the decoder now, or a small response that
        // lands in one read sits undecoded while the peer closes.
        decode_chunked();
        received_ = (long)decoded_.size();
    }
    std::string cl;
    if (resp_.header("content-length", &cl) && !cl.empty()) {
        bool digits = true;
        for (char c : cl) digits &= (c >= '0' && c <= '9');
        if (digits) content_length_ = strtol(cl.c_str(), nullptr, 10);
    }
    // Bug B: for a chunked stream the co-arrived bytes are the FRAMING,
    // not the body. Non-chunked: the co-arrived body is a <=512B window
    // slice delivered now (no full-body copy).
    if (on_body_ && end_ > pos_ && !chunked_) {
        on_body_(buf_ + pos_, (int)(end_ - pos_));
        consumed_ = received_;
        pos_ = end_;                       // the window is delivered
    } else if (!on_body_ && end_ > pos_ && !chunked_) {
        // accumulate mode: the co-arrived body appends (bounded)
        long room = kBodyCap - (long)resp_.body.size();
        long take = received_ < room ? received_ : room;
        if (take > 0)
            resp_.body.append((const char*)buf_ + pos_, (size_t)take);
        consumed_ = received_;
        pos_ = end_;
    }
}

void HttpClient::decode_chunked() {
    // Consume the chunked framing from the window [pos_, end_) and
    // append the decoded body bytes to decoded_. Chunk DATA streams
    // incrementally: a chunk larger than the window is decoded as it
    // arrives. Trailer lines stay in the window and are ignored.
    size_t k = pos_;                       // the decode read frontier
    while (true) {
        if (chunk_left_ > 0) {             // mid-chunk: raw data mode
            size_t avail = end_ > k ? end_ - k : 0;
            size_t take = (size_t)chunk_left_ < avail ? (size_t)chunk_left_
                                                      : avail;
            if (take) {
                decoded_.append((const char*)buf_ + k, take);
                k += take;
                chunk_left_ -= (long)take;
            }
            if (chunk_left_ > 0) break;    // data still arriving
            crlf_left_ = 2;                // the chunk's trailing CRLF
        }
        if (crlf_left_ > 0) {
            size_t avail = end_ > k ? end_ - k : 0;
            size_t take = (size_t)crlf_left_ < avail ? (size_t)crlf_left_
                                                      : avail;
            // the chunk terminator must BE \r\n (RFC 9112 §7.1
            // chunk = ... CRLF): eating arbitrary bytes corrupts the
            // next size line (curl CHUNKE_BAD_CHUNK)
            for (size_t q = 0; q < take; ++q)
                if (buf_[k + q] != (q == 0 ? '\r' : '\n')) {
                    resp_.truncated = true;   // framing garbage
                    break;
                }
            k += take;
            crlf_left_ -= (long)take;
            if (crlf_left_ > 0) break;
        }
        size_t i = k;
        while (i + 1 < end_ && !(buf_[i] == '\r' && buf_[i + 1] == '\n'))
            ++i;
        if (i + 1 >= end_) break;          // size line still arriving
        // the size line IS terminated now: cap its length (RFC 9112
        // §7.1, curl CHUNKE_TOO_LONG_HEX) — a longer "line" is framing
        // garbage, not a pending numeral
        if (i - k > 16) {
            resp_.truncated = true;
            break;
        }
        // size = int(line.split(";")[0], 16); ValueError -> not a size
        // line (yet): stop and retry on the next poll
        long size = -1;
        {
            size_t a = k, b = i;
            while (b > a && (buf_[b - 1] == ' ' || buf_[b - 1] == '\t')) --b;
            size_t semi = a;
            while (semi < b && buf_[semi] != ';') ++semi;
            b = semi;
            std::string hexs;
            for (size_t t = a; t < b; ++t) {
                uint8_t c = buf_[t];
                hexs.push_back(c < 128 ? (char)c : '?');
            }
            // strip (Python int() tolerates surrounding whitespace)
            size_t hb = hexs.find_first_not_of(" \t\r\n");
            if (hb != std::string::npos) {
                size_t he = hexs.find_last_not_of(" \t\r\n");
                hexs = hexs.substr(hb, he - hb + 1);
                errno = 0;
                char* endp = nullptr;
                long long v = strtoll(hexs.c_str(), &endp, 16);
                if (endp && *endp == '\0' && endp != hexs.c_str() && errno == 0)
                    size = (long)v;
            }
        }
        if (size < 0) {
            // a TERMINATED non-hex line is framing garbage (curl
            // CHUNKE_ILLEGAL_HEX), never "still arriving" — no retry
            resp_.truncated = true;
            break;
        }
        k = i + 2;
        if (size == 0) {
            chunked_done_ = true;          // the terminating 0-chunk
            break;
        }
        chunk_left_ = size;
    }
    // drop everything consumed IN PLACE (the dead header bytes go too)
    size_t nn = end_ - k;
    if (k) memmove(buf_, buf_ + k, nn);
    end_ = nn;
    pos_ = 0;
}

bool HttpClient::complete() const {
    if (!headers_done_) return false;
    if (chunked_) {
        // complete at the terminal 0-chunk only; a close without it is
        // TRUNCATION now (the step() EOF branch flags it) — RFC 9112
        // §6.3 rule 6
        return chunked_done_;
    }
    if (content_length_ >= 0) return received_ >= content_length_;
    // no content-length: complete when the peer closed and drained
    return !sock_->connected();
}

void HttpClient::close() {
    if (sock_) sock_->stop();
    open_ = false;
}

bool HttpResponse::header(const char* name, std::string* out) const {
    std::string want = m3::lower(m3::strip(name ? std::string(name) : ""));
    for (int h = 0; h < header_n; ++h) {
        if (want == m3::lower(std::string(headers[h].name))) {
            if (out) *out = headers[h].value;
            return true;
        }
    }
    return false;
}

}  // namespace m3
