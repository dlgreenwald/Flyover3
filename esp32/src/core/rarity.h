// rarity.h — port of matrix/rarity_data.py: lookup-only rarity tiers
// and watched-identity specials. The blobs are generated data
// (generated/rarity_blob.h, from rarity.txt + specials.txt); the
// device never computes rarity from observations.
//
// The rarity blob is CODE+TIER char pairs. A find() can match across
// a pair boundary, so the hit needs: the preceding char = a tier
// digit, the char after the code = a digit, and the char after that
// = the next code letter or the end.
#pragma once

#include <string>

namespace m3 {

// Tier digit for a type code: 0 when absent.
int rarity_index(const std::string& type_code);

// True when any identity (hex / reg / callsign) matches a watched one.
bool special_hit(const std::string& hex, const std::string& reg,
                 const std::string& callsign);

}  // namespace m3
