// test/test_gate.cpp — the compatibility gate (§10) + the §5 collision
// rule's caller-side halves.
#include "test_util.h"
#include <string.h>

#include "tb_link/link.h"
#include "core/gate.h"

using namespace tlm;

static tl_hello_resp make_ok() {
    tl_hello_resp h;
    memset(&h, 0, sizeof(h));
    h.proto_major = TL_PROTO_MAJOR;
    h.proto_minor = TL_PROTO_MINOR;
    h.caps = TL_CAP_QUOTA | TL_CAP_ROUTES | TL_CAP_TRACK_REFRESH |
             TL_CAP_LOG | TL_CAP_CARRIER;
    strcpy(h.fw_semver, "0.1.0");
    h.build_id = 2026122000u;
    return h;
}

int main() {
    // a healthy peer
    tl_hello_resp h = make_ok();
    CHECK(gate_hello(h) == TL_LINK_OK);

    // proto_major mismatch = hard stop (INCOMPATIBLE), regardless of minor
    tl_hello_resp bad_major = make_ok();
    bad_major.proto_major = TL_PROTO_MAJOR + 1;
    CHECK(gate_hello(bad_major) == TL_LINK_INCOMPATIBLE);
    bad_major.proto_major = TL_PROTO_MAJOR - 1;
    CHECK(gate_hello(bad_major) == TL_LINK_INCOMPATIBLE);

    // minor below the build's minimum = TOO_OLD (degrade, not refuse).
    // With the generated TL_PROTO_MIN_ESP_MINOR = 0, minor 0 is already
    // acceptable — the test pins the current generated constant.
    tl_hello_resp old = make_ok();
    old.proto_minor = TL_PROTO_MIN_ESP_MINOR;
    CHECK(gate_hello(old) == TL_LINK_OK);

    // caps short = still OK (caps degrade per feature, never refuse)
    tl_hello_resp no_caps = make_ok();
    no_caps.caps = 0;
    CHECK(gate_hello(no_caps) == TL_LINK_OK);
    CHECK(gate_missing_cap(no_caps.caps) != nullptr);
    CHECK(gate_missing_cap(0xFFFFFFFFu) == nullptr);

    // data ops: OK and TOO_OLD pass, everything else refuses at the
    // link layer (§10)
    CHECK(gate_allows_data(TL_LINK_OK));
    CHECK(gate_allows_data(TL_LINK_TOO_OLD));
    CHECK(!gate_allows_data(TL_LINK_DOWN));
    CHECK(!gate_allows_data(TL_LINK_NOT_TL));
    CHECK(!gate_allows_data(TL_LINK_INCOMPATIBLE));

    // identity drift on the STATUS poll: build_id or proto_major
    // against the cached HELLO (never fw_semver — §10)
    tl_status_resp st;
    memset(&st, 0, sizeof(st));
    st.proto_major = TL_PROTO_MAJOR;
    st.proto_minor = TL_PROTO_MINOR;
    st.build_id = 2026122000u;
    CHECK(!gate_rehello_needed(h, st));
    tl_status_resp drift = st;
    drift.build_id = 2027010100u;
    CHECK(gate_rehello_needed(h, drift));
    tl_status_resp drift_major = st;
    drift_major.proto_major = 2;
    CHECK(gate_rehello_needed(h, drift_major));
    // a semver-only difference must NOT trigger a re-HELLO
    tl_hello_resp h2 = make_ok();
    strcpy(h2.fw_semver, "0.1.1");
    CHECK(!gate_rehello_needed(h2, st));

    // §5 collision rule is the caller's job: type-0xFF frames with
    // seq==0xFFFF or non-OK status are framing garbage, never HELLO_RESP
    {
        uint8_t frame[TL_FRAME_SIZE];
        memset(frame, 0, sizeof(frame));
        tl_frame_encode(frame, sizeof(frame), 0xFF, TL_S_ERR_FRAMING,
                        0xFFFF, nullptr, 0);
        tl_hdr hdr;
        const uint8_t* p = nullptr;
        uint16_t n = 0;
        CHECK(tl_frame_decode(frame, sizeof(frame), &hdr, &p, &n) == 0);
        CHECK(hdr.type == 0xFF && hdr.status != TL_S_OK &&
              hdr.seq == 0xFFFF);
        // the caller accepts a 0xFF frame only when status==OK and
        // seq matches — encoded here as the decision predicate
        bool accepted = hdr.status == TL_S_OK;
        CHECK(!accepted);
    }

    return report("test_gate");
}
