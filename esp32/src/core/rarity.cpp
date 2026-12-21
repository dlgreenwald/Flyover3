// rarity.cpp — port of matrix/rarity_data.py: lookup-only rarity tiers
// and watched-identity specials, against the generated blobs.
//
// The rarity blob is CODE+TIER char pairs. A find() can match across a
// pair boundary, so the hit needs: the preceding char = a tier digit,
// the char after the code = a digit, and the char after that = the next
// code letter or the end.
#include "rarity.h"

#include <cstring>

#include "data/tables.h"

namespace m3 {

static bool isdig(char c) { return c >= '0' && c <= '9'; }
static bool isalp(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

int rarity_index(const std::string& t) {
    const char* R = kRarityBlob;
    size_t L = std::strlen(R);
    size_t n = t.size();
    if (n == 0) return 0;
    size_t start = 0;
    while (start + n <= L) {
        // next occurrence of t at or after `start`
        size_t i = L;
        for (size_t s = start; s + n <= L; ++s) {
            if (std::memcmp(R + s, t.data(), n) == 0) {
                i = s;
                break;
            }
        }
        if (i == L) break;
        char c = i ? R[i - 1] : '0';
        char after = (i + n < L) ? R[i + n] : '.';
        char nxt = (i + n + 1 < L) ? R[i + n + 1] : 'A';
        if (isdig(c) && isdig(after) && isalp(nxt)) return after - '0';
        start = i + 1;
    }
    return 0;
}

// The match = the EXACT uppercase identity per pipe token (the code
// wins over the docstring's "prefix" wording: the code says ==).
static bool hit_in_blob(const std::string& ident, const char* s) {
    const char* p = s;
    size_t n = ident.size();
    while (*p) {
        const char* bar = std::strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : std::strlen(p);
        if (len == n && std::memcmp(p, ident.data(), n) == 0) return true;
        if (!bar) break;
        p = bar + 1;
    }
    return false;
}

bool special_hit(const std::string& hex, const std::string& reg,
                 const std::string& callsign) {
    const std::string idents[3] = {hex, reg, callsign};
    for (const std::string& raw : idents) {
        if (raw.empty()) continue;
        std::string ident = upper(raw);  // the feed's hex is lowercase
        if (hit_in_blob(ident, kSpecialsBlob)) return true;
    }
    return false;
}

}  // namespace m3
