// track_state.h — tl_track_data → FlightState adapter (pure logic).
//
// The matrix2 display stack (compose/layout/icons) consumes the
// FlightState; the link delivers tl_track_data. This adapter is the
// seam: matrix3 retargets the type-label resolution per the Main
// steering — tiers are drive types/<CODE> → compiled-in generated
// table → raw designator; CAP_TYPE_LABEL and TRACK_DATA.type_label
// were removed (the record is the 160-byte revision).
#pragma once
#include <string>

#include "tb_link/link.h"
#include "core/common.h"

namespace m2 {

// Search-range context: TRACK_DATA carries no range field, so the
// no-route "rising distance line" scales against the provisioned
// base radius (the ESP's ×4 widening is invisible to the M4).
struct TrackMeta {
    double base_radius_nm = 10.0;
};

// Build the display state from one TRACK_DATA snapshot. Always
// succeeds (a snapshot always carries a state); `fresh_seq` reports
// the record's seq so the caller can reset animation keys.
void track_to_state(const tl_track_data& td, const TrackMeta& meta,
                    FlightState* out);

// Blank non-display-text string fields (see track_state.cpp). True
// when something was blanked; `report` carries the field names + hex
// of the first offender.
bool sanitize_track(tl_track_data* td, char* report, size_t cap);

// The operator code for the icon slot: carrier_icao when
// HAS_CARRIER, else the 3-letter alphabetic callsign head (§18).
std::string track_operator_code(const tl_track_data& td);

// The type LABEL for the scroller, per the three tiers:
//   drive types/<CODE> → compiled-in table → raw designator
// (the drive + table tiers live in typecache_get; empty → raw code;
// an empty code → "" so compose renders its sentinel).
std::string track_type_label(const tl_track_data& td);

}  // namespace m2
