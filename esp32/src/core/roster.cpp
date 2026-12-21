// roster.cpp — port of matrix/scan.AircraftScanner + fetch.StreamedRoster
// + fetch._CandidateBuffer: the streaming roster poll.
//
// Buffer discipline (carried over from the GC-constrained device): the
// 4KB scanner window, the 512B chunk and the candidate slots are
// allocated once and reused across polls; compaction is in place.
#include "roster.h"

#include <cstdlib>
#include <cstring>

namespace m3 {

namespace {

constexpr size_t kNpos = (size_t)-1;

// scan.py's buf.find(pattern, from, end)
long find_seq(const uint8_t* buf, size_t from, size_t end, const char* pat) {
    size_t plen = strlen(pat);
    if (plen == 0 || from > end || end - from < plen) return -1;
    for (size_t i = from; i + plen <= end; ++i)
        if (memcmp(buf + i, pat, plen) == 0) return (long)i;
    return -1;
}

// The scan.py WHITELIST (order here maps to the apply switch below).
const char* const kAcKeys[] = {
    "hex", "r", "t", "desc", "flight", "lat", "lon", "alt_baro",
    "gs", "ias", "tas", "baro_rate", "geom_rate", "dst", "seen_pos",
};
constexpr int kAcKeysN = (int)(sizeof(kAcKeys) / sizeof(kAcKeys[0]));
enum {
    K_HEX, K_R, K_T, K_DESC, K_FLIGHT, K_LAT, K_LON, K_ALT, K_GS,
    K_IAS, K_TAS, K_BRATE, K_GRATE, K_DST, K_SEEN
};

// Python state._num: bool -> None; int/float -> value; str ->
// float(strip) or None. The JVal Num path already folds null/true/false
// to NaN (json_number); numeric strings parse via the same semantics.
void set_num(double* dst, const JVal& v) {
    if (v.type == JVal::Type::Num) {
        *dst = v.num;
    } else if (v.type == JVal::Type::Str) {
        std::string s = v.str();
        *dst = json_number((const uint8_t*)s.data(), 0, s.size());
    } else {
        *dst = NaN;
    }
}

void apply_field(Aircraft* ac, int key_idx, const JVal& v) {
    switch (key_idx) {
        case K_HEX:
            if (v.type == JVal::Type::Str)
                set_str(ac->hex, sizeof(ac->hex), v.str());
            break;
        case K_R:
            if (v.type == JVal::Type::Str)
                set_str(ac->reg, sizeof(ac->reg), v.str());
            break;
        case K_T:
            if (v.type == JVal::Type::Str)
                set_str(ac->type, sizeof(ac->type), v.str());
            break;
        case K_DESC:
            if (v.type == JVal::Type::Str)
                set_str(ac->desc, sizeof(ac->desc), v.str());
            break;
        case K_FLIGHT:
            if (v.type == JVal::Type::Str)
                set_str(ac->flight, sizeof(ac->flight), v.str());
            break;
        case K_LAT: set_num(&ac->lat, v); break;
        case K_LON: set_num(&ac->lon, v); break;
        case K_ALT:
            // alt_baro "ground" raises ground=true; alt stays the
            // _num() value (NaN for the string — the golden-fixture
            // convention; pick's ac_alt maps ground -> 0 downstream)
            if (v.type == JVal::Type::Str && std::string(v.s) == "ground")
                ac->ground = true;
            set_num(&ac->alt, v);
            break;
        case K_GS: set_num(&ac->gs, v); break;
        case K_IAS: set_num(&ac->ias, v); break;
        case K_TAS: set_num(&ac->tas, v); break;
        case K_BRATE: set_num(&ac->baro_rate, v); break;
        case K_GRATE: set_num(&ac->geom_rate, v); break;
        case K_DST: set_num(&ac->dst, v); break;
        case K_SEEN: set_num(&ac->seen_pos, v); break;
        default: break;
    }
}

}  // namespace

// ---- AircraftScanner ---------------------------------------------------

AircraftScanner::AircraftScanner() = default;

void AircraftScanner::reset() {
    pos_ = end_ = 0;
    seeking_ = true;
    done_ = false;
    dropped_ = saw_ = got_ = 0;
    reject_.clear();
}

void AircraftScanner::compact() {
    size_t n = end_ - pos_;
    if (pos_ && n) memmove(buf_, buf_ + pos_, n);   // in place
    pos_ = 0;
    end_ = n;
}

void AircraftScanner::drop_unmatched() {
    // Keep only a straddle-safe tail while hunting for '"ac"'.
    compact();
    size_t keep = end_ < 4 ? end_ : 4;               // len('"ac"') minus 1
    if (end_ > keep) {
        memmove(buf_, buf_ + (end_ - keep), keep);
        end_ = keep;
    }
}

void AircraftScanner::feed(const uint8_t* data, int n,
                           std::vector<Aircraft>* out) {
    if (done_ || n <= 0) return;
    if (end_ + (size_t)n > kScanBufSize) compact();
    if (end_ + (size_t)n > kScanBufSize) {
        // an object larger than the window is mid-parse: every further
        // chunk drops and the stream parses 0 aircraft (JUNK-HEAD
        // diagnostics count it)
        ++dropped_;
        return;
    }
    memcpy(buf_ + end_, data, (size_t)n);
    end_ += (size_t)n;
    while (!done_) {
        if (seeking_) {
            long i = find_seq(buf_, pos_, end_, "\"ac\"");
            if (i < 0) {
                drop_unmatched();
                break;
            }
            pos_ = (size_t)i;
            seeking_ = false;
        }
        size_t j = json_skip_ws(buf_, pos_, end_);
        if (j >= end_) {
            pos_ = end_;
            break;
        }
        if (buf_[j] == ']') {            // "ac":[] or end of array
            done_ = true;
            pos_ = end_;
            break;
        }
        if (buf_[j] != '{') {
            pos_ = j + 1;                // tolerate noise between items
            continue;
        }
        long e = (long)json_structure_end(buf_, j, end_);
        if (e < 0) break;                // object incomplete: wait
        ++saw_;                          // a complete object reached parsing
        Aircraft ac;
        ac.clear();
        bool ok = true;
        for (int k = 0; k < kAcKeysN && ok; ++k) {
            JVal v;
            int r = json_parse_object(buf_, j, (size_t)e + 1, &kAcKeys[k],
                                      1, &v, 1);
            if (r < 0) {
                ok = false;
            } else if (r > 0) {
                apply_field(&ac, k, v);
            }
        }
        pos_ = (size_t)e + 1;
        if (ok) {
            ++got_;
            out->push_back(ac);
        } else if (reject_.empty()) {
            // the first rejected record's actual bytes: the definitive
            // schema-vs-pollution evidence (scan.py: buf[j:min(end,j+160)])
            size_t stop = (size_t)e < j + 160 ? (size_t)e : j + 160;
            reject_.assign((const char*)buf_ + j, stop - j);
        }
    }
    compact();
}

// ---- CandidateBuffer (fetch._CandidateBuffer) ---------------------------

CandidateBuffer::CandidateBuffer(double radius, int keep)
    : radius_(radius), keep_(keep) {}

void CandidateBuffer::reset(double radius) {
    slots_.clear();
    n_ = 0;
    rejected_ = 0;
    has_reject_ = false;
    first_reject_ = Aircraft{};
    radius_ = radius;
}

void CandidateBuffer::insert_sorted(const Slot& s) {
    // slots_ stay DESCENDING by (score, order); on equal score the
    // earlier offer (lower order) sits first (the fixed contract).
    size_t i = 0;
    while (i < slots_.size() &&
           (slots_[i].score > s.score ||
            (slots_[i].score == s.score && slots_[i].order < s.order)))
        ++i;
    slots_.insert(slots_.begin() + (long)i, s);
}

void CandidateBuffer::offer(const Aircraft& ac) {
    // The filter runs BEFORE ranking: the cheap score favors low, close
    // traffic, which without the filter evicts all usable candidates.
    if (!usable(ac)) {
        ++rejected_;
        if (!has_reject_) {
            first_reject_ = ac;          // JUNK-HEAD evidence
            has_reject_ = true;
        }
        return;
    }
    ++n_;
    Slot s;
    s.ac = ac;
    s.score = cheap_score(ac, radius_);
    s.order = n_;
    insert_sorted(s);
    if ((int)slots_.size() > keep_) slots_.pop_back();   // evict the worst
}

std::vector<Aircraft> CandidateBuffer::top() const {
    // best-first copy-out: the descending slot list read head-first
    std::vector<Aircraft> out;
    out.reserve(slots_.size());
    for (const Slot& s : slots_) out.push_back(s.ac);
    return out;
}

// ---- StreamedRoster (fetch.StreamedRoster, raw mode) --------------------

StreamedRoster::StreamedRoster() : best_(0.0, 8) {
    head_[0] = '\0';
}

bool StreamedRoster::connect(ISocket* sock, HttpClient* http, IClock* clock,
                             double lat, double lon, double radius_nm,
                             const char* api_key, bool plain) {
    plain_ = plain;
    sock_ = sock;
    http_ = http;
    clock_ = clock;
    radius_nm_ = radius_nm;
    // the candidate buffer binds the scoring radius here (the C++ ctor
    // has no radius parameter; fetch.StreamedRoster.__init__ did)
    best_.reset(radius_nm);
    char path[96];
    snprintf(path, sizeof(path), "/v2/point/%.5f/%.5f/%.0f", lat, lon,
             radius_nm);
    std::vector<std::pair<std::string, std::string>> extra;
    if (api_key && api_key[0]) extra.emplace_back("x-api-key", api_key);
    http->set_on_body([this](const uint8_t* d, int n) { feed_chunk(d, n); });
    http->set_max_s(60.0);
    double t0 = clock_ ? clock_->mono() : 0.0;
    // plain_ : the wifi-burn-in ladder's middle step — the same
    // request over plain TCP (:80; the api answers a 301, which is a
    // complete HTTP round-trip for the test)
    int rc = plain_ ? http->start("api.adsb.lol", path, extra, false)
                    : http->start("api.adsb.lol", path, extra, true);
    double t1 = clock_ ? clock_->mono() : 0.0;
    t_connect = t1 - t0;
    last_data_ = t1;
    return rc == 0;
}

void StreamedRoster::feed_chunk(const uint8_t* data, int n) {
    // rd accounting: the raw path has no readinto() to bump read_total;
    // poller.result() classifies the zero-candidate cases on it.
    read_total_ += n;
    int hn = (int)sizeof(head_) - 1 - head_n_;   // first 160B held
    if (hn > n) hn = n;
    if (hn > 0) {
        memcpy(head_ + head_n_, data, (size_t)hn);
        head_n_ += hn;
    }
    std::vector<Aircraft> batch;
    scanner_.feed(data, n, &batch);
    for (const Aircraft& ac : batch) best_.offer(ac);
}

int StreamedRoster::step() {
    if (!http_) return -1;
    int r = http_->step();
    if (r == -1) {
        // keep status + Retry-After-able headers: the throttle responses
        // (429/503/401) carry Retry-After, and poller.result() must
        // honor it instead of a hard-coded retry
        const HttpResponse& resp = http_->result();
        status_ = resp.status;
        truncated_ = resp.truncated;
        content_length_ = -1;
        std::string cl;
        if (resp.header("content-length", &cl) && !cl.empty()) {
            bool digits = true;
            for (char c : cl) digits &= (c >= '0' && c <= '9');
            if (digits) content_length_ = strtol(cl.c_str(), nullptr, 10);
        }
        http_->close();
    }
    return r;
}

void StreamedRoster::reset(double radius_nm) {
    // keeps the 4KB scanner window + the candidate slots across polls
    read_total_ = 0;
    content_length_ = -1;
    status_ = 0;
    truncated_ = false;
    head_n_ = 0;
    last_data_ = 0;
    t_connect = t_read = t_parse = 0.0;
    http_ = nullptr;
    sock_ = nullptr;
    clock_ = nullptr;
    radius_nm_ = radius_nm;
    scanner_.reset();
    best_.reset(radius_nm);
}

bool StreamedRoster::header(const char* name, std::string* out) const {
    if (!http_) return false;
    return http_->result().header(name, out);
}

}  // namespace m3
