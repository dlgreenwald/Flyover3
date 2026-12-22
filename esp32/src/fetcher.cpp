// fetcher.cpp — the core-0 pipeline (see fetcher.h). Ports matrix2's
// proven fetch discipline: transport hard rules, the truncation
// classification (a short/unclosed body is a FAILED poll, never "no
// traffic"), the throttle shapes, the quota pacer, radius widening,
// and the branch-and-bound picker — now free-running in a real task
// instead of matrix2's sliced cooperative poller.
// TAG before any Arduino include: the IDF-style log_x path (USE_ESP_
// IDF_LOG) resolves it as a macro in this TU.
#define TAG "fetch"
#include "fetcher.h"

#include <cmath>
#include <cstring>
#include <cstdlib>

#include "Arduino.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "WiFi.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "time.h"

#include "clock_esp.h"
#include "core/cfg.h"
#include "core/circling.h"
#include "core/compose.h"
#include "core/http.h"
#include "core/pick.h"
#include "core/quota.h"
#include "core/roster.h"
#include "core/routes.h"
#include "core/routescan.h"
#include "core/target.h"
#include "nvs_kv.h"
#include "snapshot.h"
#include "socket_esp.h"
#include "status.h"

namespace dev {

using namespace m3;

// ---- module state ----------------------------------------------------------

static ClockEsp* g_clock = nullptr;
static EspSocket* g_sock = nullptr;
static HttpClient* g_http = nullptr;
static Quota* g_quota = nullptr;
static CirclingWatch* g_watch = nullptr;
static RouteCache* g_rcache = nullptr;
static StreamedRoster* g_roster = nullptr;
static RouteScanner* g_rscan = nullptr;
static HttpClient* g_route_http = nullptr;

// configuration (normalized tl_cfg; NVS-persisted)
static tl_cfg g_cfg{};
static uint32_t g_cfg_crc = 0;

// target/track state
static uint32_t g_cur_hex = 0;
static double g_cur_dist = NaN;
static uint16_t g_seq = 0;
static bool g_has_target = false;
static double g_last_good_epoch = NaN;     // last successful fetch (wall)
static double g_last_good_mono = -1;       // ...and its monotonic stamp
static bool g_last_failed = false;         // last cycle ended in failure
static int g_last_fail_http = 0;           // the non-OK status (0 = OK)
static bool g_auth_park = false;
static double g_backoff_until_mono = 0;    // quota/backoff park deadline
static int g_last_backoff_status = 0;
static bool g_force_refresh = false;
static bool g_immediate_fetch = false;     // one out-of-band after cfg
static double g_next_fetch_mono = 0;
static double g_cur_radius = 0;
static uint16_t g_fetch_ok = 0, g_fetch_fail = 0;
static bool g_wifi_rejoin = false;
static double g_wifi_next_try_mono = 0;
static bool g_sntp_started = false;

// freeRTOS plumbing
struct CfgResult {
    uint32_t crc;
    uint8_t status;
};

static QueueHandle_t g_cfg_q = nullptr;
static QueueHandle_t g_cfg_result_q = nullptr;
static QueueHandle_t g_refresh_q = nullptr;

// ---- NVS persistence -------------------------------------------------------

static void cfg_defaults(tl_cfg* c) {
    memset(c, 0, sizeof(*c));
    c->version = TL_CFG_VER;
    c->flags = 0x01 | 0x04;        // routes enabled, LOG_LINK on
    c->range_nm = 50;
    c->max_range_nm = 250;
    c->poll_s = 60;
    c->min_interval_s = 30;
    c->daily_budget = 500;
}


static void quota_persist() {
    nvs().put_u32("qday", (uint32_t)g_quota->day());
    nvs().put_u32("qud", (uint32_t)g_quota->used());
}

static void quota_restore() {
    uint32_t d = 0, u = 0;
    if (nvs().get_u32("qday", &d) && nvs().get_u32("qud", &u)) {
        long cur_day = (long)std::floor(g_clock->epoch() / 86400.0);
        if ((long)d == cur_day && ClockEsp::sntp_valid()) {
            g_quota->set_day((long)d);
            g_quota->set_used((long)u);
        }
        // a stale day (or a dead clock) just means a fresh count
    }
}

// ---- helpers ---------------------------------------------------------------

static void wdt_feed() { esp_task_wdt_reset(); }

static void set_state_publish(uint8_t st);

static double pacer_min_interval() {
    return g_cfg.min_interval_s ? g_cfg.min_interval_s : 30.0;
}

static bool cfg_ready() {
    // a config with no observer position cannot fetch anywhere
    return !(g_cfg.lat_e5 == 0 && g_cfg.lon_e5 == 0);
}

static double obs_lat() { return g_cfg.lat_e5 / 100000.0; }
static double obs_lon() { return g_cfg.lon_e5 / 100000.0; }

static bool wifi_up() {
    return WiFi.status() == WL_CONNECTED;
}

static std::string route_key(const Aircraft& ac) {
    return upper(strip(ac.flight[0] ? std::string(ac.flight)
                                    : std::string(ac.reg)));
}

// One route lookup for a callsign: primary then fallback host, the
// streamed scanner for the shape that served. Returns a valid route or
// Route{} (cached, 6 h TTL — negative results too).
static Route fetch_route_cached(const std::string& cs) {
    Route r{};
    const Route* cached = nullptr;
    if (g_rcache->peek(cs, &cached)) return *cached;
    bool have = false;
    for (int pass = 0; pass < 2 && !have; ++pass) {
        RouteHost rh = route_host(cs, pass == 1);
        g_rscan->reset();
        bool full = false;
        g_route_http->set_drop_non_200(true);
        g_route_http->set_max_s(60.0);
        g_route_http->set_on_body([&full](const uint8_t* d, int n) {
            if (!g_rscan->feed(d, n)) full = true;
        });
        if (g_route_http->start(rh.host, rh.path.c_str()) != 0) break;
        wdt_feed();
        for (;;) {
            int res = g_route_http->step();
            if (res == -1) break;
            if (res == 0) vTaskDelay(pdMS_TO_TICKS(2));
            wdt_feed();
        }
        int st = g_route_http->result().status;
        g_route_http->close();
        ESP_LOGD(TAG, "route %s host=%s st=%d", cs.c_str(), rh.host, st);
        if (!full && st == 200) {
            Route p{};
            if (g_rscan->finish(rh.kind, &p)) {
                std::string src = rh.kind;   // "standing" | "hexdb" | "adsbdb"
                Route n = normalize_route(src, p.origin, p.destination,
                                          p.airline);
                if (n.valid) {
                    r = n;
                    have = true;
                }
            }
        }
    }
    g_rcache->store(cs, have ? &r : nullptr);
    return r;
}

// ---- fetch classification (the matrix2 ladder, ESP form) -------------------

struct FetchOutcome {
    bool connected = false;
    bool whole = false;          // response framing completed cleanly
    int status = 0;
    long read_total = 0, content_length = -1;
    bool truncated = false;
    bool has_candidates = false; // usable aircraft parsed
    std::vector<Aircraft> ranked;
    double backoff_s = 0;        // >0: park until +wait (429/401/throttle)
    int backoff_status = 0;
};

static FetchOutcome do_fetch(double radius) {
    FetchOutcome o;
    g_roster->reset(radius);
    g_last_failed = false;

    if (!wifi_up()) {
        o.status = 0;
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = 0;
        return o;
    }

    std::string key((const char*)g_cfg.key, g_cfg.key_len);
    double t0 = g_clock->mono();
    if (!g_roster->connect(g_sock, g_http, g_clock, obs_lat(), obs_lon(),
                           radius, key.c_str())) {
        // whole open failed: the http client already retried once
        ESP_LOGW(TAG, "roster open failed r=%.0f", radius);
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = 0;
        o.backoff_s = 5.0;       // the fresh-open rule, floored so a
                                 // hard-down TLS path cannot hot-loop
        o.backoff_status = 0;
        return o;
    }
    for (;;) {
        int r = g_roster->step();
        if (r == -1) break;
        if (r == 0) vTaskDelay(pdMS_TO_TICKS(2));
        wdt_feed();
    }
    double t1 = g_clock->mono();

    // the wall clock fallback: the roster response carries the server's
    // Date header; SNTP stays primary once valid
    if (!ClockEsp::sntp_valid()) {
        std::string date;
        if (g_roster->header("date", &date))
            sync_clock_from_date(g_clock, date);
    }

    // every COMPLETED request bills one unit (matrix2 discipline: the
    // 503 bills, the 429 bills; connect failures do not)
    g_quota->spend();
    quota_persist();

    int st = g_roster->status();
    long rd = g_roster->read_total();
    long ct = g_roster->content_length();
    o.status = st;
    o.read_total = rd;
    o.content_length = ct;
    o.truncated = g_roster->truncated();
    ESP_LOGI(TAG, "roster r=%.0f st=%d rd=%ld ct=%ld tr=%d %.1fs", radius,
             st, rd, ct, (int)o.truncated, t1 - t0);

    // ---- truncation classification: a short/unclosed body is a FAILED
    // poll, never "no traffic" (the 165-byte bug rule)
    if (ct > 0 && (double)rd < 0.9 * (double)ct) {
        ESP_LOGE(TAG, "TRUNCATED roster %ld/%ld bytes", rd, ct);
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = st > 0 ? st : 0;
        return o;
    }
    if (o.truncated) {
        ESP_LOGE(TAG, "TRUNCATED roster (%ld bytes, no length)", rd);
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = st > 0 ? st : 0;
        return o;
    }
    o.whole = true;

    if (st == 200 && rd == 0) {
        // the peer closed after the headers: the mildest throttle shape
        o.backoff_s = 120.0;
        o.backoff_status = 200;
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = 200;
        return o;
    }

    // parse whatever streamed (the top-8 candidate buffer holds the
    // usable filter survivors)
    std::vector<Aircraft> list = g_roster->result();

    if (st == 200 && rd >= 2048 && list.empty()) {
        // a full-size body with zero aircraft: never a legit empty sky
        // without the diagnostic (the JUNK-HEAD evidence)
        const AircraftScanner& sc = g_roster->scanner();
        ESP_LOGE(TAG,
                 "JUNK-HEAD dropped=%d rd=%ld saw=%d got=%d done=%d",
                 sc.dropped(), rd, sc.saw(), sc.got(), (int)sc.done());
        ESP_LOGE(TAG, "JUNK-HEAD head=%.*s", g_roster->head160_n(),
                 g_roster->head160());
        std::string rej = sc.reject();
        if (!rej.empty()) ESP_LOGE(TAG, "JUNK-HEAD reject=%s", rej.c_str());
        o.backoff_s = 120.0;
        o.backoff_status = 200;
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = 200;
        return o;
    }
    if (st == 200 && rd >= 40 && rd < 2048 && list.empty()) {
        // short bodies get the head dump too (the genuine empty rosters
        // are 40-600 B; a few head lines is the price of diagnosis)
        const AircraftScanner& sc = g_roster->scanner();
        ESP_LOGW(TAG, "JUNK-HEAD? dropped=%d rd=%ld saw=%d got=%d", sc.dropped(),
                 rd, sc.saw(), sc.got());
        ESP_LOGW(TAG, "JUNK-HEAD? head=%.*s", g_roster->head160_n(),
                 g_roster->head160());
    }

    if (st == 429 || st == 503 || st == 401) {
        double wait = NaN;
        if (st != 401) {
            std::string ra;
            if (g_roster->header("retry-after", &ra)) {
                double v = num(ra);
                if (isnum(v)) wait = v < 6 * 3600.0 ? v : 6 * 3600.0;
            }
        }
        if (!isnum(wait)) {
            // 401 IS the key suspension: wait out the daily reset
            // itself (+5 s past it); hammering only extends suspension
            wait = (st == 401) ? day_reset_s(g_clock->epoch()) + 5.0 : 120.0;
        }
        if (st == 401) g_auth_park = true;
        o.backoff_s = wait;
        o.backoff_status = st;
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = (uint8_t)st;
        // the 401 body is small; dump its head — the API's reason is the
        // difference between an exhausted key, a suspended key and a
        // revoked one (2026-12-21 bench session)
        ESP_LOGW(TAG, "throttle st=%d wait=%.0fs head=%.*s", st, wait,
                 g_roster->head160_n(), g_roster->head160());
        return o;
    }
    if (st != 200) {
        // any other non-200 on a well-formed request: back off 120 s
        o.backoff_s = 120.0;
        o.backoff_status = st;
        ++g_fetch_fail;
        g_last_failed = true;
        g_last_fail_http = (uint8_t)st;
        return o;
    }

    // a good response: quota headers — AUTO mode adopts the server's
    // window budget + remaining (the config BUDGET, when set, pins the
    // local count instead)
    ++g_fetch_ok;
    g_last_fail_http = 0;
    if (g_quota->auto_budget()) {
        std::string lim, rem;
        if (g_roster->header("x-ratelimit-limit", &lim) &&
            g_roster->header("x-ratelimit-remaining", &rem)) {
            // limit arrives as "500, 500;w=86400" — leading int wins
            int L = (int)strtoul(lim.c_str(), nullptr, 10);
            int R = (int)strtoul(rem.c_str(), nullptr, 10);
            if (L > 0 && R >= 0) g_quota->adopt(L, R);
        }
    }

    // circling watch: accrue dwell / ban loiterers BEFORE the pick
    double now = g_clock->mono();
    for (const BanFired& b : g_watch->update(list, now)) {
        ESP_LOGW(TAG, "circling: %s banned %.0fm (offense %d)",
                 b.tail.c_str(), b.span_s / 60.0, b.offense);
    }
    std::vector<Aircraft> allowed = g_watch->allowed(list, now);
    if (!list.empty() && allowed.empty())
        ESP_LOGW(TAG, "circling ban filters all %d local aircraft",
                 (int)list.size());

    o.ranked = ranked(allowed, radius);   // usable filter BEFORE ranking
    o.has_candidates = !o.ranked.empty();
    if (radius > 50.0 && !o.has_candidates)
        ESP_LOGW(TAG, "EMPTY-WIDE r=%.0f rd=%ld", radius, rd);
    return o;
}

// ---- cycle: widening + pick + hysteresis + compose -------------------------

static void compose_and_publish(uint8_t st, const Aircraft* ac,
                                const Route* route) {
    ComposeInputs in;
    in.state = st;
    in.seq = g_seq;
    in.ac = ac;
    in.route = route;
    in.obs_lat = obs_lat();
    in.obs_lon = obs_lon();
    in.now_epoch = (uint32_t)g_clock->epoch();
    in.last_fetch_epoch = g_last_good_epoch;
    in.quota_rem = (uint16_t)g_quota->remaining();
    in.poll_next_s = 0;
    in.http_code = (uint8_t)g_last_fail_http;
    in.query_range_nm10 =
        (uint16_t)(isnum(g_cur_radius) && g_cur_radius > 0.0
                       ? g_cur_radius * 10.0 + 0.5
                       : 0);
    Telemetry t = status_read();
    in.rssi = t.rssi;
    tl_track_data rec;
    compose_track(in, &rec);
    snapshot().publish(rec);
}

// The cycle picks the target, walks its route, composes and publishes.
// Returns false when the sky was empty (widening decides what's next).
// Last-known identity FIELDS for the tracked target: adsb.lol drops
// the flight/t/desc fields between updates (paid on hardware
// 2026-12-21 — the display blanked callsign+type while the cached
// route survived). Per-field memos: a thin record must never erase a
// previously known value (a4fb81 published two typeless cycles).
static char g_memo_flight[13], g_memo_type[13], g_memo_desc[49],
    g_memo_reg[17];

static void memo_keep(char* dst, size_t cap, const char* src) {
    if (!dst[0] && src[0]) snprintf(dst, cap, "%s", src);
}

static void carry_forward_identity(Aircraft* ac) {
    memo_keep(ac->flight, sizeof(ac->flight), g_memo_flight);
    memo_keep(ac->type, sizeof(ac->type), g_memo_type);
    memo_keep(ac->desc, sizeof(ac->desc), g_memo_desc);
    memo_keep(ac->reg, sizeof(ac->reg), g_memo_reg);
}

static bool run_pick_and_publish(double radius,
                                 const std::vector<Aircraft>& ranked) {
    // 1) hysteresis + watch_cs
    int idx = pick_target(ranked, g_cur_hex, g_cur_dist,
                          (const char*)g_cfg.watch_cs);
    if (idx < 0) return false;
    const Aircraft* target = &ranked[(size_t)idx];

    // 2) route walk
    Route route{};
    bool route_done = false;
    uint32_t target_hex = ac_hex_id(*target);
    if (g_has_target && target_hex == g_cur_hex) {
        // keep-current path: the cache usually answers (6 h TTL);
        // otherwise one lookup keeps the display route fresh. The
        // refreshed record may have dropped identity fields — carry
        // the last-known ones forward before composing.
        Aircraft ac = *target;
        carry_forward_identity(&ac);
        target = &ac;
        route = fetch_route_cached(route_key(*target));
        route_done = true;
    } else {
        // fresh selection: matrix2's branch-and-bound over the
        // shortlist, route lookups gated by the bound
        RoutePicker picker(ranked, radius, (const char*)g_cfg.country);
        picker.set_time_budget(15.0);
        const Aircraft* cand;
        while ((cand = picker.next_candidate()) != nullptr) {
            Aircraft c = *cand;
            Route r = fetch_route_cached(route_key(c));
            picker.visit(c, r.valid ? &r : nullptr);
            if (picker.budget_exhausted()) break;
            wdt_feed();
        }
        const Aircraft* w = picker.winner();
        const Route* wr = picker.best_route();
        if (!w) return false;
        target = w;
        target_hex = ac_hex_id(*target);
        if (wr) route = *wr;
        route_done = true;
    }

    // the hysteresis state carries THIS poll's distance into the next
    g_cur_dist = isnum(target->dst) ? target->dst : NaN;

    // 3) seq bumps only when the tracked target changes
    if (!g_has_target || target_hex != g_cur_hex) {
        ++g_seq;   // u16 wrap is fine (the display keys off changes)
        ESP_LOGI(TAG, "[track] pick hex=%s cs=%s dist=%.0fnm route=%s",
                 target->hex, target->flight,
                 isnum(target->dst) ? target->dst : -1.0,
                 route.valid ? route.destination.icao : "-");
        g_cur_hex = target_hex;
        g_has_target = true;
    }

    // 4) compose + publish (+ per-publish human summary line)
    uint8_t st = route.valid ? TL_ST_TRACKING : TL_ST_NO_ROUTE;
    // per-field memo: only a PRESENT value updates its memo
    memo_keep(g_memo_flight, sizeof(g_memo_flight), target->flight);
    memo_keep(g_memo_type, sizeof(g_memo_type), target->type);
    memo_keep(g_memo_desc, sizeof(g_memo_desc), target->desc);
    memo_keep(g_memo_reg, sizeof(g_memo_reg), target->reg);
    compose_and_publish(st, target, route.valid ? &route : nullptr);
    ESP_LOGI(TAG, "[pub] %s %s %s %s>%s alt=%d route=%s qr=%d",
             target->hex, target->flight,
             target->type[0] ? target->type : "?",
             route.valid ? route.origin.icao : "-",
             route.valid ? route.destination.icao : "-",
             isnum(target->alt) ? (int)target->alt : -32768,
             route.valid ? route.source : "-",
             (int)(isnum(g_cur_radius) && g_cur_radius > 0.0
                       ? g_cur_radius * 10.0 + 0.5
                       : 0));
    return true;
}

static void run_cycle() {
    g_cur_radius = g_cfg.range_nm ? g_cfg.range_nm : 50;
    double max_radius = g_cfg.max_range_nm ? g_cfg.max_range_nm : 250;
    double radius = g_cur_radius;
    FetchOutcome o;

    for (int round = 0; round < 3; ++round) {
        o = do_fetch(radius);
        g_cur_radius = radius;
        if (o.has_candidates) break;
        // widening (D11): empty sky ×4 toward the ceiling, at most 2
        // rounds past the base; each round bills quota (it already did)
        if (o.whole && o.status == 200 && !o.backoff_s && !g_last_failed &&
            radius < max_radius) {
            radius = radius * 4.0;
            if (radius > max_radius) radius = max_radius;
            ESP_LOGI(TAG, "widening to r=%.0f", radius);
            continue;
        }
        break;
    }

    // parks / backoffs
    double now = g_clock->mono();
    if (o.backoff_s > 0) {
        g_backoff_until_mono = now + o.backoff_s;
        g_last_backoff_status = o.backoff_status;
        if (o.backoff_status == 401) g_auth_park = true;
    }

    if (o.has_candidates && run_pick_and_publish(radius, o.ranked)) {
        g_last_good_epoch = g_clock->epoch();
        g_last_good_mono = g_clock->mono();
        g_last_failed = false;
        g_next_fetch_mono = now + g_quota->delay(pacer_min_interval());
    } else if (o.whole && o.status == 200 && !o.backoff_s && !g_last_failed) {
        // a legit empty sky (post-widening or not): losing the tracked
        // target is a target change — seq bumps (SPEC §8.4)
        if (g_has_target) {
            ++g_seq;
            g_has_target = false;
            g_cur_hex = 0;
            g_cur_dist = NaN;
        }
        compose_and_publish(TL_ST_NONE, nullptr, nullptr);
        g_next_fetch_mono = now + g_quota->delay(pacer_min_interval());
    } else {
        g_next_fetch_mono = now + (o.backoff_s > 0 ? o.backoff_s
                                                   : pacer_min_interval());
    }
}

// ---- per-state snapshot refresh -------------------------------------------

static uint8_t compute_state() {
    if (!cfg_ready()) return TL_ST_SEARCHING;
    if (!wifi_up()) return TL_ST_NO_WIFI;
    if (g_auth_park) return TL_ST_AUTH;
    double now = g_clock->mono();
    if (g_backoff_until_mono > now) {
        // QUOTA state = 429 or budget exhausted (SPEC §8.4); other
        // throttle shapes (503, 400, junk/zero-body 200) show HTTP
        if (g_last_backoff_status == 429) return TL_ST_QUOTA;
        return TL_ST_HTTP;
    }
    if (g_quota->remaining() <= 0 && ClockEsp::sntp_valid()) {
        // budget exhausted: the pacer parks until reset
        if (g_quota->delay(pacer_min_interval()) >
            pacer_min_interval() + 1.0)
            return TL_ST_QUOTA;
    }
    if (g_last_failed) return TL_ST_HTTP;
    tl_track_data rec;
    snapshot().read(&rec);
    if (g_has_target) {
        double age = isnum(g_last_good_epoch)
                         ? g_clock->epoch() - g_last_good_epoch
                         : 0;
        if (age > 600.0) return TL_ST_STALE;   // old data with a target
        if (rec.state == TL_ST_TRACKING || rec.state == TL_ST_NO_ROUTE)
            return rec.state;
        return TL_ST_TRACKING;
    }
    if (isnum(g_last_good_epoch)) return TL_ST_NONE;
    return TL_ST_SEARCHING;
}

static void refresh_state() {
    tl_track_data rec;
    snapshot().read(&rec);
    uint8_t st = compute_state();
    if (rec.state != st) {
        rec.state = st;
        snapshot().publish(rec);
    }
    Telemetry t = status_read();
    t.track_state = st;
    t.rssi = wifi_up() ? (int8_t)WiFi.RSSI() : 0;
    t.http_code = (uint8_t)g_last_fail_http;
    t.fetch_ok = g_fetch_ok;
    t.fetch_fail = g_fetch_fail;
    t.quota_rem = (uint16_t)g_quota->remaining();
    double now = g_clock->mono();
    t.poll_next_s = (uint16_t)(g_next_fetch_mono > now
                                   ? (g_next_fetch_mono - now)
                                   : 0.0);
    t.next_fetch_mono = g_next_fetch_mono;
    t.last_fetch_mono = g_last_good_mono;
    t.heap_free = ESP.getFreeHeap();
    t.uptime_s = (uint32_t)(millis() / 1000);
    t.ip = (uint32_t)WiFi.localIP();
    t.cfg_crc = g_cfg_crc;
    t.fetch_in_flight = false;
    status_publish(t);
}

// ---- config application ---------------------------------------------------

static void apply_cfg(const CfgReq& req) {
    uint8_t status = TL_S_OK;
    if (!nvs().put_blob("cfg", &req.cfg, sizeof(req.cfg)))
        status = TL_S_ERR_NO_MEMORY;
    if (status == TL_S_OK) {
        bool creds_changed =
            g_cfg.wifi_ssid_len != req.cfg.wifi_ssid_len ||
            g_cfg.wifi_pass_len != req.cfg.wifi_pass_len ||
            memcmp(g_cfg.wifi_ssid, req.cfg.wifi_ssid,
                   req.cfg.wifi_ssid_len) != 0 ||
            memcmp(g_cfg.wifi_pass, req.cfg.wifi_pass,
                   req.cfg.wifi_pass_len) != 0;
        g_cfg = req.cfg;
        g_cfg_crc = req.crc;
        g_quota->set_budget(g_cfg.daily_budget ? (int)g_cfg.daily_budget
                                               : 500);
        // re-join only when the credentials changed; one immediate
        // out-of-band fetch after any accepted config change (§12)
        g_wifi_rejoin = creds_changed;
        g_immediate_fetch = true;
        g_next_fetch_mono = 0;   // due now (the pipeline gate decides)
        ESP_LOGI(TAG, "cfg applied crc=%08lx flags=%02x budget=%u range=%u",
                 (unsigned long)req.crc, req.ack_flags,
                 (unsigned)g_cfg.daily_budget, (unsigned)g_cfg.range_nm);
    }
    CfgResult r{req.crc, status};
    xQueueSend(g_cfg_result_q, &r, 0);
}

// ---- wifi -----------------------------------------------------------------

static void wifi_maintenance() {
    double now = g_clock->mono();
    if (wifi_up()) {
        if (!g_sntp_started) {
            g_sntp_started = true;
            configTime(0, 0, "pool.ntp.org", "time.google.com");
            ESP_LOGI(TAG, "sntp started");
        }
        Telemetry t = status_read();
        if (t.wifi_state != 2 || t.rssi != (int8_t)WiFi.RSSI()) {
            t.wifi_state = 2;   // has IP
            t.rssi = (int8_t)WiFi.RSSI();
            status_publish(t);
        }
        // a pre-join fetch attempt labels the state NO_WIFI; once the
        // join completes that label is stale and would sit on the panel
        // until the next fetch attempt (up to the pacer interval) —
        // republish as SEARCHING so the display matches the radio
        if (t.track_state == TL_ST_NO_WIFI) {
            t.track_state = TL_ST_SEARCHING;
            status_publish(t);
        }
        return;
    }
    Telemetry t = status_read();
    if (t.wifi_state != 0) {
        t.wifi_state = 0;       // association lost
        t.rssi = 0;
        status_publish(t);
    }
    g_sntp_started = false;
    if (now < g_wifi_next_try_mono) return;
    g_wifi_next_try_mono = now + 5.0;   // retry backoff (fixed 5 s: the
                                        // wifi drops are rare and the
                                        // pacer gates the expensive path)
    const char* ssid = (const char*)g_cfg.wifi_ssid;
    if (g_cfg.wifi_ssid_len == 0 || !ssid[0]) return;
    if (g_wifi_rejoin) {
        WiFi.disconnect(false, false);
        g_wifi_rejoin = false;
    }
    WiFi.mode(WIFI_STA);
    std::string pass((const char*)g_cfg.wifi_pass, g_cfg.wifi_pass_len);
    WiFi.begin(ssid, pass.c_str());
    ESP_LOGI(TAG, "wifi begin ssid_len=%d", (int)g_cfg.wifi_ssid_len);
    // the fetch path re-checks wifi_up(); the credentials are NEVER
    // logged
}

// ---- task -----------------------------------------------------------------

static void fetcher_task(void*) {
    esp_task_wdt_add(nullptr);

    // NVS state
    size_t len = 0;
    if (!nvs().get_blob("cfg", &g_cfg, sizeof(g_cfg), &len) ||
        len != sizeof(g_cfg) || g_cfg.version != TL_CFG_VER) {
        cfg_defaults(&g_cfg);   // absent or unknown stored version
    }
    quota_restore();
    g_cur_radius = g_cfg.range_nm ? g_cfg.range_nm : 50;

    Telemetry t = status_read();
    t.wifi_state = 0;
    status_publish(t);

    for (;;) {
        wdt_feed();
        CfgReq creq;
        if (xQueueReceive(g_cfg_q, &creq, 0)) apply_cfg(creq);
        uint8_t dummy;
        if (xQueueReceive(g_refresh_q, &dummy, 0)) g_force_refresh = true;

        wifi_maintenance();

        // an AUTH park lifts when its wait expires; a fresh 401 on the
        // next cycle re-parks (never fast-retry a suspended key)
        double now_mono = g_clock->mono();
        if (g_auth_park && g_backoff_until_mono <= now_mono)
            g_auth_park = false;
        bool parked = g_auth_park || g_backoff_until_mono > now_mono;
        bool due = g_clock->mono() >= g_next_fetch_mono;
        if (g_immediate_fetch) {
            // one immediate out-of-band fetch after a config change —
            // never into an active throttle (hammering a parked quota
            // or a suspended key only extends the pain)
            if (!parked && wifi_up() && cfg_ready()) {
                due = true;
                g_immediate_fetch = false;
            } else if (parked) {
                g_immediate_fetch = false;   // the pacer will fetch
            }
        }
        if (g_force_refresh) {
            // the link task already policy-gated this request; a park
            // may still have started between accept and run
            if (!parked && wifi_up() && cfg_ready()) {
                due = true;
                g_force_refresh = false;
            }
        }
        if (due && !parked && wifi_up() && cfg_ready()) {
            Telemetry tt = status_read();
            tt.fetch_in_flight = true;
            status_publish(tt);
            run_cycle();
            g_force_refresh = false;
        }
        refresh_state();
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// ---- service surface ------------------------------------------------------

void fetcher_start() {
    // the pipeline owns these for the task's lifetime (static storage,
    // no heap churn after boot)
    static ClockEsp s_clock;
    static EspSocket s_sock;
    static HttpClient s_http(&s_sock);
    static HttpClient s_route_http(&s_sock);
    static Quota s_quota(500, &s_clock);
    static CirclingWatch s_watch;
    static RouteCache s_rcache(6 * 3600.0, 8);
    static StreamedRoster s_roster;
    static RouteScanner s_rscan;

    g_clock = &s_clock;
    g_sock = &s_sock;
    g_http = &s_http;
    g_route_http = &s_route_http;
    g_quota = &s_quota;
    g_watch = &s_watch;
    g_rcache = &s_rcache;
    g_roster = &s_roster;
    g_rscan = &s_rscan;

    g_cfg_q = xQueueCreate(2, sizeof(CfgReq));
    g_cfg_result_q = xQueueCreate(2, sizeof(CfgResult));
    g_refresh_q = xQueueCreate(2, sizeof(uint8_t));
    xTaskCreatePinnedToCore(fetcher_task, "fetch", 16384, nullptr, 8,
                            nullptr, 0);
}

bool fetcher_submit_cfg(const CfgReq& req) {
    return g_cfg_q && xQueueSend(g_cfg_q, &req, 0) == pdTRUE;
}

bool fetcher_wait_cfg(uint32_t crc, uint8_t* status, uint32_t timeout_ms) {
    if (!g_cfg_result_q) return false;
    // single CFG in flight (the link task is synchronous), but a
    // timed-out request can leave a LATE result queued; results carry
    // their crc so a stale one is discarded instead of answering the
    // next CFG_SET
    CfgResult r;
    TickType_t wait = pdMS_TO_TICKS(timeout_ms);
    while (xQueueReceive(g_cfg_result_q, &r, wait) == pdTRUE) {
        if (r.crc == crc) {
            if (status) *status = r.status;
            return true;
        }
        wait = 0;   // keep draining without further blocking
    }
    return false;
}

void fetcher_request_refresh() {
    uint8_t dummy = 1;
    if (g_refresh_q) xQueueSend(g_refresh_q, &dummy, 0);
}

bool fetcher_log_link() { return (g_cfg.flags & 0x04) != 0; }

uint16_t fetcher_min_interval_s() {
    return g_cfg.min_interval_s ? g_cfg.min_interval_s : 30;
}

}  // namespace dev
