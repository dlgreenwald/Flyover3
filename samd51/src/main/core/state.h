// state.h — port of matrix/state.py: build the display state.
#pragma once

#include <string>

#include "common.h"
#include "layout.h"

namespace m2 {

// Python _num: tolerant numeric parse; NaN when absent/invalid.
double num(const std::string& v);
// overload for direct doubles (must be inline: header definition)
inline double num(double v) { return v; }

// "'USAF'/'USN'/'USMC'/'ARMY'/'USCG'" for a DoD airframe, else "".
std::string mil_branch(const std::string& tail, const std::string& type);

// Display state for one roster candidate + its (optional) route.
// Returns false when the aircraft carries no usable position.
bool from_closest(const Aircraft& ac, const Route* route, double range_nm,
                  FlightState* out);

}  // namespace m2
