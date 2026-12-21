// quota.cpp — port of matrix/fetch.py's clock sync + Quota (matrix2
// math, verbatim in behavior). The event ring became the ESP log ring
// (device/log_ring); the quota counters persist in NVS (fetcher).
#include <cmath>
#include <cstdlib>
#include <functional>

#include "quota.h"

namespace m3 {

// ---- clock sync from an HTTP Date header -----------------------------------
//
// The quota pacer computes "seconds to reset" from the wall clock — a
// dead/garbage clock paced polls into 15+ minute parks (matrix2 lore).
// SNTP is primary on the ESP; the roster response's Date header is the
// fallback, delivered through the setter hook.

namespace {
std::function<void(double)> g_epoch_setter;
}

void set_epoch_setter(std::function<void(double)> fn) {
    g_epoch_setter = std::move(fn);
}

const char* const kHttpMonths[12] = {"jan", "feb", "mar", "apr", "may", "jun",
                                     "jul", "aug", "sep", "oct", "nov", "dec"};

bool parse_http_date(const std::string& hdr, double* epoch_out) {
    if (hdr.empty()) return false;
    // whitespace split
    std::string parts[6];
    int nparts = 0;
    size_t i = 0;
    while (i < hdr.size()) {
        while (i < hdr.size() &&
               (hdr[i] == ' ' || hdr[i] == '\t' || hdr[i] == '\r'))
            ++i;
        if (i >= hdr.size()) break;
        size_t b = i;
        while (i < hdr.size() && hdr[i] != ' ' && hdr[i] != '\t' &&
               hdr[i] != '\r')
            ++i;
        if (nparts < 6) parts[nparts] = hdr.substr(b, i - b);
        ++nparts;
    }
    if (nparts < 5) return false;          // parts[5] (GMT) is ignored
    // day
    const std::string& day_s = parts[1];
    char* end = nullptr;
    long day = strtol(day_s.c_str(), &end, 10);
    if (end != day_s.c_str() + day_s.size() || day_s.empty()) return false;
    // month (3-letter table, case-insensitive)
    std::string mon = lower(parts[2]);
    int month = 0;
    for (int k = 0; k < 12; ++k)
        if (mon == kHttpMonths[k]) month = k + 1;
    if (month == 0) return false;
    // year
    const std::string& year_s = parts[3];
    end = nullptr;
    long year = strtol(year_s.c_str(), &end, 10);
    if (end != year_s.c_str() + year_s.size() || year_s.empty()) return false;
    // time: exactly h:m:s
    const std::string& t = parts[4];
    int hh[3], nhi = 0;
    size_t p = 0;
    while (p < t.size()) {
        size_t b2 = p;
        while (p < t.size() && t[p] != ':') ++p;
        if (nhi >= 3) return false;
        std::string tok = t.substr(b2, p - b2);
        end = nullptr;
        long v = strtol(tok.c_str(), &end, 10);
        if (end != tok.c_str() + tok.size() || tok.empty()) return false;
        hh[nhi++] = (int)v;
        ++p;                               // skip ':'
    }
    if (nhi != 3) return false;
    if (!(1 <= day && day <= 31)) return false;
    if (!(0 <= hh[0] && hh[0] <= 23)) return false;
    if (!(0 <= hh[1] && hh[1] <= 59)) return false;
    // days-from-civil (Hinnant) -> epoch seconds (UTC)
    int y = (int)year;
    const int m = month;
    const long long d = day;
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy =
        (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long long days = era * 146097 + (long long)doe - 719468;
    long long epoch = days * 86400 + hh[0] * 3600 + hh[1] * 60 + hh[2];
    if (epoch_out) *epoch_out = (double)epoch;
    return true;
}

bool sync_clock_from_date(IClock* clock, const std::string& date_hdr) {
    (void)clock;                       // setter hook carries the clock
    double epoch = 0.0;
    if (!parse_http_date(date_hdr, &epoch)) return false;
    if (!g_epoch_setter) return false; // device must install the hook
    g_epoch_setter(epoch);
    return true;
}

// ---- Quota ------------------------------------------------------------------

double day_reset_s(double epoch) {
    return 86400.0 - std::fmod(epoch, 86400.0);
}

namespace {
// int(time.time() // 86400): floor (epoch is positive on any real clock)
long long epoch_day(double epoch) {
    return (long long)std::floor(epoch / 86400.0);
}
}  // namespace

Quota::Quota(int budget, IClock* clock)
    : budget_(budget < 1 ? 500 : budget), auto_(budget < 1), clock_(clock),
      day_(clock ? epoch_day(clock->epoch()) : 0), used_(0) {}

void Quota::adopt(int limit, int remaining) {
    if (!auto_) return;                 // config override pins the count
    if (limit < 1) return;
    budget_ = limit;
    used_ = limit - remaining;
    if (used_ < 0) used_ = 0;
}

int Quota::remaining() {
    long long rem = budget_ - used_;
    return rem < 0 ? 0 : (int)rem;
}


void Quota::spend() {
    ++used_;
}

double Quota::seconds_to_reset() const {
    return day_reset_s(clock_->epoch());
}

double Quota::base_interval() const {
    return 86400.0 / budget_;
}

double Quota::delay(double min_interval) {
    double base = base_interval();
    int rem = remaining();
    if (rem <= 2)
        return base > seconds_to_reset() + 5.0 ? base
                                               : seconds_to_reset() + 5.0;
    double per = seconds_to_reset() / rem;
    double m = min_interval;
    if (base > m) m = base;
    if (per > m) m = per;
    return m;
}

}  // namespace m3
