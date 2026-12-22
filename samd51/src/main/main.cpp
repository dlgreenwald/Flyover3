// main.cpp — the matrix3 M4 app: display + settings drive + SPI link
// master + ESP flash bridge (SPEC §10/§11/§13/§14/§18).
//
// The flat, time-gated actor loop carried over from matrix2's
// main.cpp, retargeted: the ESP owns WiFi/API/routes; this side
// renders TRACK snapshots, pushes CFG_SET live, drains the ESP log
// and bridges the USB ROM loader when the host flashes the ESP.
#include <Arduino.h>
#include <Adafruit_SleepyDog.h>
#include <SPI.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "core/cfg_map.h"
#include "core/common.h"
#include "core/compose.h"
#include "core/gate.h"
#include "core/icons.h"
#include "core/link_master.h"
#include "core/status_page.h"
#include "core/track_state.h"
#include "device/bridge.h"
#include "device/ilog.h"
#include "device/linkdev.h"
#include "device/log_out.h"
#include "device/qspi_settings.h"
#include "device/renderer.h"

using namespace m2;

// ---- buttons (§ D7): UP = view cycle, DOWN = TRACK_REFRESH -----------
// MatrixPortal M4: UP = Arduino pin 2, DOWN = pin 3, pressed = LOW,
// no external pulls (INPUT_PULLUP).
constexpr uint8_t kPinBtnUp = 2;
constexpr uint8_t kPinBtnDown = 3;

// ---- app state -------------------------------------------------------
enum class AppState : uint8_t { Starting = 0, Running = 1 };
static AppState g_app = AppState::Starting;

static Renderer g_renderer;
static tlm::LinkDev g_link;
static FlightState g_flight;
static TrackMeta g_meta;
static std::vector<DrawCmd> g_cmds;   // capacity reused across frames

static bool g_status_view = false;
static int g_status_page = 0;
static uint16_t g_last_seq = 0;

// the DEBUG_BAR countdown: the ESP's own fetch cadence
static double g_poll_total = 0.0;
static double g_poll_next = 0.0;

// ---- master hooks -> log_out -----------------------------------------
static void h_log_rec(void*, uint16_t seq, uint32_t ts, uint8_t level,
                      const char* tag, uint8_t tag_n, const char* msg,
                      uint8_t msg_n) {
    tlm::link_log_rec(seq, ts, level, tag, tag_n, msg, msg_n);
}
static void h_log_gap(void*, uint16_t a, uint16_t b, uint16_t lost) {
    tlm::link_log_gap(a, b, lost);
}
static void h_banner(void*, const tl_hello_resp& hh) {
    tlm::link_banner(hh);
}
static void h_refresh_ack(void*, uint8_t status) {
    if (status != TL_S_OK)
        Log.printf("TRACK_REFRESH declined (status %u)\n", status);
}
static tlm::TlMaster g_master(tlm::MasterHooks{
    h_log_rec, h_log_gap, h_refresh_ack, h_banner, nullptr});

// ---- bridge ----------------------------------------------------------
static int cdc_read(uint8_t* buf, int cap) {
    if (!Serial.dtr()) return 0;             // port closed: nothing
    int n = 0;
    while (n < cap && Serial.available() > 0) buf[n++] = Serial.read();
    return n;
}
static int cdc_write(const uint8_t* buf, int n) {
    if (!Serial.dtr()) return 0;             // gated: drop, never retry
    return (int)Serial.write(buf, (size_t)n);
}
static const tlm::BridgeIo kBridgeIo = {cdc_read, cdc_write};
static tlm::Bridge g_bridge(kBridgeIo);

static void bridge_enter_hw(void*) {
    Log.println("bridge: entering (ESP -> download mode)");
    g_link.end();                            // drop the SPI link
    // ESP32 into its ROM serial loader — the tronbyt-matrixportal-m4
    // sequence, proven on this board: GPIO0 LOW, reset pulse, then the
    // strap pin back to INPUT ("the strap is only sampled at reset").
    pinMode(29, OUTPUT);
    digitalWrite(29, LOW);
    digitalWrite(30, LOW);
    delay(100);
    Watchdog.reset();
    digitalWrite(30, HIGH);
    delay(100);
    Watchdog.reset();
    pinMode(29, INPUT);                      // strap sampled at reset only
    g_renderer.stage("BDL enter");           // panel breadcrumb
}

// ---- local telemetry -------------------------------------------------
// the linker's heap end (PROVIDE(end = .), past bss); the asm label
// binds the C++ name to the literal `end` symbol whatever the headers
// declare
extern "C" char ld_end __asm__("end");

static uint32_t free_ram() {
    return (uint32_t)__get_MSP() - (uint32_t)(uintptr_t)&ld_end;
}

static double mono() { return (double)millis() / 1000.0; }

static tlm::LocalState local_state() {
    tlm::LocalState l;
    l.uptime_s = millis() / 1000u;
    l.display_state = (uint8_t)g_app;
    if (g_status_view) l.display_state = 2;
    if (g_bridge.active()) l.display_state = 3;
    l.brightness = 255;
    l.free_ram = free_ram();
    l.last_track_seq = g_last_seq;
    return l;
}

// ---- buttons ---------------------------------------------------------
static bool btn_edge(uint8_t pin, bool* last) {
    bool now = digitalRead(pin) == LOW;
    bool edge = now && !*last;
    *last = now;
    return edge;
}
static bool g_btn_up = false, g_btn_down = false;

// ---- display ---------------------------------------------------------
static void overlay_from_track(const tl_track_data& td, double now,
                               double* until, int* code,
                               const char** label) {
    *until = 0.0;
    *code = 0;
    *label = nullptr;
    switch (td.state) {
        case TL_ST_QUOTA:
            *label = "QUOTA";
            break;
        case TL_ST_AUTH:
            *label = "AUTH";
            break;
        case TL_ST_NO_WIFI:
            *label = "NO WIFI";
            break;
        case TL_ST_HTTP:
            break;  // "HTTP %d" from the code
        default:
            return;  // normal track states render the track screen
    }
    int wait = td.poll_next_s > 0 ? td.poll_next_s : 60;
    *until = now + (double)wait;
    *code = td.http_code;
}

// the flight-metric slot: compose cycles alt/GSP/… one per 5s frame;
// reset to the first metric when the tracked target changes (§18)
static int g_data_slot = 0;

static void render_frame() {
    double now = mono();

    g_cmds.clear();
    if (g_status_view) {
        PageTelemetry t;
        t.m4_version = TL_M4_VERSION;
        t.gate = g_master.gate();
        t.en_pulses = g_master.ladder().en_pulses();
        t.xfer_fails = g_master.stats().xfer_fails;
        t.stale_frames = g_master.stats().stale_frames;
        t.free_ram = free_ram();
        const tl_hello_resp& hh = g_master.hello();
        char ver[25];
        memcpy(ver, hh.fw_semver, 24);
        ver[24] = 0;
        t.esp_semver = ver;
        t.esp_build = hh.build_id;
        t.proto_major = hh.proto_major;
        t.proto_minor = hh.proto_minor;
        const tl_status_resp& st = g_master.status();
        t.wifi_state = st.wifi_state;
        t.rssi = st.rssi;
        t.ip = st.ip;
        t.quota_rem = st.quota_rem;
        t.http_code = st.last_http_code;
        t.heap_free = st.heap_free;
        t.fetch_ok = st.fetch_ok;
        t.fetch_fail = st.fetch_fail;
        compose_status(g_status_page, t, &g_cmds);
    } else if (g_master.has_track()) {
        tl_track_data td;
        memcpy(&td, &g_master.track(), sizeof(td));
        // trust boundary: the marquee renders these strings verbatim;
        // blank anything that is not display text (paid on hardware
        // 2026-12-21 — stale log text reached td.type)
        char srep[160];
        if (sanitize_track(&td, srep, sizeof(srep)))
            Log.printf("track: dirty fields:%s\n", srep);
        track_to_state(td, g_meta, &g_flight);
        if (td.seq != g_last_seq) {   // the target changed: new
            g_last_seq = td.seq;      // animation key (§18)
            g_renderer.reset_scroll();
            g_data_slot = 0;          // start its metrics from the top
        }
        double until;
        int code;
        const char* label;
        overlay_from_track(td, now, &until, &code, &label);
        compose(&g_flight, g_data_slot, now, until, code, label, &g_cmds);
        Log.printf("disp: range=%.1f dist=%.1f slot=%d\n", g_flight.range,
                   g_flight.dist, g_data_slot);
    } else {
        // no snapshot yet: the reserved empty display
        compose(nullptr, 0, now, 0.0, 0, nullptr, &g_cmds);
    }

    // the scroller re-packs on a new type label (render.py behavior)
    for (const DrawCmd& c : g_cmds)
        if (c.kind == DrawCmd::Kind::Scroll)
            g_renderer.set_scroll_text(c.text);
    g_renderer.render(g_cmds);
}

static void status_bar_tick() {
    // DEBUG_BAR: the countdown through the ESP's current fetch cycle
    if (g_poll_total <= 0.0) return;
    double frac = 1.0 - g_poll_next / g_poll_total;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    g_renderer.bar(frac);
}

static void observe_poll_cadence(uint16_t poll_next_s) {
    // STATUS's poll_next_s counts down through the ESP's current fetch
    // cycle; a bigger value than last seen = the next cycle began, so
    // it becomes the new bar length (the DEBUG_BAR denominator)
    if (poll_next_s == 0) return;
    double next = (double)poll_next_s;
    if (next > g_poll_next + 1.0 || g_poll_total <= 0.0)
        g_poll_total = next;
    g_poll_next = next;
}

// ---- running loop ----------------------------------------------------
static void start_running() {
    g_meta.base_radius_nm = drive_settings().radius_nm();
    tl_cfg c;
    tlm::build_cfg(drive_settings(), &c);
    g_master.set_cfg(c);   // dirty: CFG_SET flows after HELLO (§8.3)
    g_renderer.set_show_bar(drive_settings().debug_bar());
    Log.println("matrix3 running");
}

void setup() {
    Serial.begin(115200);
    Log.println("matrix3 boot");
    Log.flush();

    Watchdog.enable(16000);
    Watchdog.reset();

    // proven init order (matrix2): flash+MSC BEFORE Protomatter
    if (!drive_begin()) {
        Log.println("qspi drive failed");
        Log.flush();
        delay(2000);
        NVIC_SystemReset();
    }
    if (!g_renderer.begin(true)) {   // populate progress bar first
        Log.println("matrix init failed");
        Log.flush();
        delay(2000);
        NVIC_SystemReset();
    }
    g_renderer.stage("S1");
    tlm::log_out_begin();            // Serial2 115200 (relay + loader)
    set_icon_trace([](const char* msg) { Log.printf("%s\n", msg); });
    g_link.begin();

    pinMode(kPinBtnUp, INPUT_PULLUP);
    pinMode(kPinBtnDown, INPUT_PULLUP);

    Log.println("matrix3 starting");
}

void loop() {
    // the hardware watchdog is fed HERE ONLY (§11): any wedged wait —
    // a link_xfer stall, a CDC block, a wedged FS pass — resets the chip
    Watchdog.reset();
    tlm::log_out_pass_begin();           // reset the per-pass CDC budget

    drive_task();   // the TinyUSB pass (MSC + CDC), single-threaded rule

    if (g_app == AppState::Starting) {
        if (drive_fs_failed()) {
            g_renderer.stage("FS Error");
            delay(50);
            return;
        }
        int r = drive_fs_step();     // one FS task per pass
        g_renderer.stage("Starting");
        g_renderer.bar(drive_fs_progress());
        if (r == 2) {
            start_running();
            g_app = AppState::Running;
        }
        return;
    }

    // ---- Running -----------------------------------------------------
    drive_fs_step();                 // idempotent no-op once ready

    // settings.json poll (15s cadence lives in qspi_settings):
    // every key applies live — CFG-affecting changes push CFG_SET
    std::string serr;
    int sc = drive_settings_poll(&serr);
    if (sc < 0) {
        Log.println(serr.c_str());   // previous settings stay
    } else if (sc & 1) {
        tl_cfg c;
        tlm::build_cfg(drive_settings(), &c);
        g_master.set_cfg(c);
        g_meta.base_radius_nm = drive_settings().radius_nm();
        Log.printf("settings: cfg push (budget=%u range=%u max=%u)",
                   (unsigned)c.daily_budget, (unsigned)c.range_nm,
                   (unsigned)c.max_range_nm);
    }
    if (sc & 2) g_renderer.set_show_bar(drive_settings().debug_bar());

    // ---- the flash bridge takes the whole pass when active (§14) ----
    if (!g_bridge.active() && g_bridge.check_trigger()) {
        g_bridge.enter(bridge_enter_hw, nullptr);
    }
    if (g_bridge.active()) {
        if (!g_bridge.task(millis())) {
            // clean exit: re-arm the link, re-run HELLO (§10)
            g_link.rebegin();
            g_master.request_hello();
            Log.println("bridge: link re-armed");
        }
        return;
    }

    // ---- the failure ladder's actions (§11) --------------------------
    tlm::LadderAction act = g_master.ladder().action(millis());
    if (act == tlm::LadderAction::ChipReset) {
        Log.println("ladder: 5 EN resets failed; board reset");
        Log.flush();
        delay(100);
        NVIC_SystemReset();
    }
    if (act == tlm::LadderAction::PulseEN) {
        g_master.ladder().on_en_pulsed(millis());
        g_link.pulse_en_start();
        g_master.request_hello();    // link re-establishment
    }
    if (g_link.pulse_en_step()) return;   // wait the ~100ms pulse out

    // ---- one link transaction per pass (§11) -------------------------
    tlm::LocalState l = local_state();
    g_master.set_local(l);
    tlm::Req req;
    g_master.step(millis(), &req);
    if (!req.skip) {
        static uint8_t tx[TL_FRAME_SIZE], rx[TL_FRAME_SIZE];
        int n = tl_frame_encode(tx, sizeof(tx), req.type, TL_S_OK, req.seq,
                                req.len ? req.payload : nullptr, req.len);
        bool ok = n == (int)TL_FRAME_SIZE &&
                  g_link.xfer(tx, rx, req.ready_1000);
        g_master.on_xfer(millis(), ok, ok ? rx : nullptr);
        // heartbeat: human-readable state of both chips (link counters
        // live on the status page; the debug ring fields are gone)
        static const char* kGate[] = {"DOWN", "NOT_TL", "INCOMPAT",
                                      "TOO_OLD", "OK"};
        static const char* kTs[] = {"NONE", "SEARCH", "TRACK", "STALE",
                                    "NOROUTE", "NOWIFI", "QUOTA", "AUTH",
                                    "HTTP"};
        static uint32_t hb_next = 0;
        if ((int32_t)(millis() - hb_next) >= 0) {
            hb_next = millis() + 5000;
            const tl_status_resp& stt = g_master.status();
            int q = stt.quota_rem, pn = stt.poll_next_s;
            int fok = stt.fetch_ok, ff = stt.fetch_fail;
            int g = (int)g_master.gate();
            int t = (int)stt.track_state;
            Log.printf("hb t=%lus esp=%s wifi=%d state=%s q=%d pn=%d "
                       "fetch=%d/%d http=%d rssi=%d\n",
                       (unsigned long)(millis() / 1000),
                       (g >= 0 && g <= 4) ? kGate[g] : "?",
                       (int)stt.wifi_state,
                       (t >= 0 && t <= 8) ? kTs[t] : "?", q, pn, fok, ff,
                       (int)stt.last_http_code, (int)stt.rssi);
        }
    }
    observe_poll_cadence(g_master.status().poll_next_s);

    // ---- buttons ------------------------------------------------------
    if (btn_edge(kPinBtnDown, &g_btn_down)) g_master.request_refresh();
    if (btn_edge(kPinBtnUp, &g_btn_up)) {
        g_status_view = !g_status_view;
        g_renderer.reset_scroll();
        render_frame();   // the view switches immediately
        return;
    }

    // ---- display cadence ----------------------------------------------
    static double next_frame = 0.0, next_bar = 0.0, next_scroll = 0.0;
    static double next_status_page = 0.0;
    double now = mono();
    if (g_status_view) {
        if (now >= next_status_page) {
            g_status_page ^= 1;   // two alternating panels
            next_status_page = now + 5.0;
            render_frame();
        }
    } else if (now >= next_frame) {
        render_frame();
        ++g_data_slot;            // the next frame shows the next metric
        next_frame = now + 5.0;
    }
    if (now >= next_bar) {
        status_bar_tick();
        next_bar = now + 0.3;
    }
    // the type marquee: one pixel per frame at the animation rate
    if (now >= next_scroll) {
        g_renderer.scroll_step();
        next_scroll = now + 0.04;   // 25 fps
    }

    // the UART relay + link sink drain: one small chunk per pass
    tlm::uart_poll();

    delay(10);
}
