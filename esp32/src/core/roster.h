// roster.h — port of matrix/scan.AircraftScanner + fetch.StreamedRoster
// + fetch._CandidateBuffer: the streaming roster poll.
//
// Buffer discipline (carried over, now by design rather than GC
// survival): the 4KB scanner window, the 512B chunk and the candidate
// slots are allocated once and reused across polls.
#pragma once

#include <functional>
#include <vector>

#include "common.h"
#include "http.h"
#include "jsonscan.h"
#include "pick.h"

namespace m3 {

// ---- AircraftScanner (matrix/scan.py) --------------------------------------
class AircraftScanner {
public:
    AircraftScanner();

    // Feed a byte chunk (any size, may split anywhere); complete
    // aircraft are appended to out. Scanning stops after the "ac"
    // array ends.
    void feed(const uint8_t* data, int n, std::vector<Aircraft>* out);

    void reset();                      // keeps the preallocated window

    // diagnostics (the JUNK-HEAD evidence on device)
    int dropped() const { return dropped_; }
    int saw() const { return saw_; }
    int got() const { return got_; }
    bool done() const { return done_; }
    std::string reject() const { return reject_; }

private:
    void compact();
    void drop_unmatched();

    uint8_t buf_[kScanBufSize];
    size_t pos_ = 0, end_ = 0;
    bool seeking_ = true;
    bool done_ = false;
    int dropped_ = 0, saw_ = 0, got_ = 0;
    std::string reject_;               // first rejected record's bytes
};

// ---- CandidateBuffer (fetch._CandidateBuffer) -------------------------------
// Top-`keep` usable candidates by cheap score, filtered WHILE streaming
// (the filter runs before ranking: without it the approach/ground
// traffic evicts every usable candidate).
class CandidateBuffer {
public:
    explicit CandidateBuffer(double radius, int keep = 8);

    void reset(double radius);         // drops the previous poll's slots
    void offer(const Aircraft& ac);
    // Best-first copy-out (slots kept descending by (score, order); the
    // head wins — matches fetch._CandidateBuffer's reversed top()).
    std::vector<Aircraft> top() const;
    int n_offered() const { return n_; }
    int n_rejected() const { return rejected_; }
    const Aircraft* first_reject() const {
        return has_reject_ ? &first_reject_ : nullptr;
    }

private:
    struct Slot {
        Aircraft ac;
        double score;
        int order;
    };
    void insert_sorted(const Slot& s);

    std::vector<Slot> slots_;          // descending (score, order)
    double radius_;
    int keep_, n_ = 0, rejected_ = 0;
    Aircraft first_reject_{};
    bool has_reject_ = false;
};

// ---- StreamedRoster (fetch.StreamedRoster, raw mode only) -------------------
// The C++ device drives the raw sliced path only — the CP "blocking
// requests" branch has no counterpart. connect() is the one blocking
// phase (~0.5-6s DNS+TCP+TLS); step() streams 512B slices.
class StreamedRoster {
public:
    StreamedRoster();

    // Starts the metered poll (one quota unit when the body completes,
    // in poller — spend() stays in the poller like fetch.py).
    // Returns true when the request is on the wire.
    bool connect(ISocket* sock, HttpClient* http, IClock* clock,
                 double lat, double lon, double radius_nm,
                 const char* api_key, bool plain = false);

    // One slice: 1 = progressed, 0 = nothing ready (yield), -1 = done.
    int step();

    void reset(double radius_nm);      // keeps buffers across polls

    // Call at completion; hands out the top candidates (best-first).
    std::vector<Aircraft> result() const { return best_.top(); }

    // response facts for poller.result()'s classification
    int status() const { return status_; }
    long read_total() const { return read_total_; }
    long content_length() const { return content_length_; }
    // framing broke mid-stream (HttpClient's truncated flag): the
    // response is not a whole roster even if the scanner recovered
    // candidates
    bool truncated() const { return truncated_; }
    bool header(const char* name, std::string* out) const;
    const char* head160() const { return head_; }   // JUNK-HEAD evidence
    int head160_n() const { return head_n_; }
    AircraftScanner& scanner() { return scanner_; }
    const AircraftScanner& scanner() const { return scanner_; }
    const CandidateBuffer& best() const { return best_; }

    double t_connect = 0.0, t_read = 0.0, t_parse = 0.0;

private:
    void feed_chunk(const uint8_t* data, int n);   // body -> scanner

    AircraftScanner scanner_;
    CandidateBuffer best_;
    double radius_nm_ = 0;
    int keep_ = 8;

    HttpClient* http_ = nullptr;
    IClock* clock_ = nullptr;
    ISocket* sock_ = nullptr;

    uint8_t chunk_[512];
    long read_total_ = 0;
    long content_length_ = -1;
    int status_ = 0;
    bool truncated_ = false;
    bool plain_ = false;
    char head_[161];                   // first 160B, JUNK-HEAD evidence
    int head_n_ = 0;
    double last_data_ = 0;
};

}  // namespace m3
