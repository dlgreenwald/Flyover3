// quota.h — port of matrix/fetch.py Quota + the HTTP-Date clock sync.
// The pacer and its shapes are matrix2's, verbatim in behavior.
// Persistence of day+used lives in the fetcher (NVS), not here.
#pragma once

#include <functional>
#include <string>

#include "common.h"

namespace m3 {

// Seconds until the epoch-aligned daily bucket resets.
double day_reset_s(double epoch);

// Set the software clock from an HTTP Date header. Returns true when
// the clock was set. The clock-setter hook is installed once at boot
// (device/clock_esp); unset -> not set.
bool sync_clock_from_date(IClock* clock, const std::string& date_hdr);
void set_epoch_setter(std::function<void(double)> fn);

// Parse 'Tue, 17 Dec 2026 22:10:11 GMT' (RFC 1123). Same validation as
// the Python port: day 1..31, month in table, hour 0..23, minute 0..59;
// the weekday name and seconds go unvalidated.
bool parse_http_date(const std::string& hdr, double* epoch_out);

// Metering mirrors the POC's Pacer. budget == 0 means AUTO: the
// budget (and remaining) adopt the server's x-ratelimit-limit /
// x-ratelimit-remaining headers on every good response — the config
// BUDGET key, when set, is an override and pins the local count.
// Until the first headers land, auto runs on the 500/day default.
// The fetcher persists day+used in NVS across reboots.
class Quota {
public:
    Quota(int budget, IClock* clock);

    // AUTO mode: adopt the server's window budget + remaining.
    // ignored in override mode (budget >= 1).
    void adopt(int limit, int remaining);

    int remaining();
    void spend();
    double seconds_to_reset() const;
    double base_interval() const;
    // The pacer: max(min_interval, base, seconds_to_reset/remaining);
    // at <=2 remaining, park until the reset (+5s).
    double delay(double min_interval = 30.0);

    int budget() const { return budget_; }
    long day() const { return day_; }
    long used() const { return used_; }
    void set_used(long used) { used_ = used; }   // NVS restore
    void set_budget(int b) { budget_ = b; }      // 0 = AUTO
    void set_budget(int b) {                    // 0 = AUTO (cfg apply path)
        auto_ = b < 1;
        budget_ = auto_ ? 500 : b;              // pre-headers default
    }
    bool auto_budget() const { return auto_; }
    void set_day(long day) { day_ = day; }

private:
    int budget_;
    bool auto_ = false;   // cfg daily_budget == 0: adopt the headers
    IClock* clock_;
    long day_;
    long used_;
};

// The API asked us to wait (429 / Retry-After / over budget / the
// zero-body and junk-body throttle shapes). Carries the wait and the
// HTTP status for the state/countdown.
struct QuotaBackoff {
    double wait_s;
    int status;
    QuotaBackoff() : wait_s(1.0), status(0) {}
    QuotaBackoff(double w, int s) : wait_s(w), status(s) {}
};

}  // namespace m3
