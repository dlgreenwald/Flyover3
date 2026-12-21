// jsonscan.cpp — port of matrix/scan.py's JSON primitives: a streaming
// object scanner over a preallocated window. No tree is built: every
// wire shape is walked raw, keeping only whitelisted fields.
//
// Python parity notes:
//   - the primitives return -1/npos where scan.py returns -1
//   - _unquote folds non-ASCII to '?' (Python's replace decoder) and
//     drops unknown escapes (\uXXXX: the backslash pair vanishes)
//   - _number returns NaN where scan.py returns None
#include "jsonscan.h"

#include <cstdlib>
#include <cstring>

namespace m3 {

namespace {

constexpr uint8_t kQuote = 34, kColon = 58, kComma = 44;
constexpr uint8_t kLbrace = 123, kRbrace = 125, kLbracket = 91,
                  kRbracket = 93, kBackslash = 92;
constexpr size_t kNpos = (size_t)-1;

bool is_ws(uint8_t c) {
    return c == 32 || c == 10 || c == 13 || c == 9;   // space \n \r \t
}

// The raw ASCII with non-ASCII folded to '?' (Python decode replace).
std::string ascii_fold(const uint8_t* buf, size_t start, size_t end) {
    std::string s;
    s.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        uint8_t c = buf[i];
        s.push_back(c < 128 ? (char)c : '?');
    }
    return s;
}

}  // namespace

size_t json_skip_ws(const uint8_t* buf, size_t i, size_t end) {
    while (i < end && is_ws(buf[i])) ++i;
    return i;
}

size_t json_string_end(const uint8_t* buf, size_t start, size_t end) {
    // Fast path: first quote after the opening one. Escaped quotes are
    // rare in roster data; when the candidate close follows a
    // backslash, fall back to the escape-aware walk.
    size_t i = start + 1;
    while (i < end && buf[i] != kQuote) ++i;
    if (i >= end) return kNpos;
    if (buf[i - 1] != kBackslash) return i;
    // possible escape: walk escape-aware from the start
    size_t j = start + 1;
    while (j < end) {
        uint8_t c = buf[j];
        if (c == kBackslash) {
            j += 2;
            continue;
        }
        if (c == kQuote) return j;
        ++j;
    }
    return kNpos;
}

size_t json_structure_end(const uint8_t* buf, size_t start, size_t end) {
    // Closer matching the { or [ at `start`; quote-aware (braces inside
    // strings never count).
    int depth = 0;
    size_t i = start;
    while (i < end) {
        uint8_t c = buf[i];
        if (c == kQuote) {
            size_t e = json_string_end(buf, i, end);
            if (e == kNpos) return kNpos;
            i = e + 1;
            continue;
        }
        if (c == kLbrace || c == kLbracket) {
            ++depth;
        } else if (c == kRbrace || c == kRbracket) {
            --depth;
            if (depth == 0) return i;
        }
        ++i;
    }
    return kNpos;
}

void json_unquote(const uint8_t* buf, size_t start, size_t end,
                  char* out, int cap) {
    if (!out || cap <= 0) return;
    int n = 0;
    size_t i = start;
    bool has_esc = false;
    for (size_t k = start; k < end; ++k)
        if (buf[k] == kBackslash) { has_esc = true; break; }
    if (!has_esc) {
        // no escapes: decode utf-8 with replace — a VALID multi-byte
        // sequence folds to ONE '?' (Python U+FFFD), invalid bytes to
        // '?' each; escape path below stays per-byte (chr(c<128) else '?')
        while (i < end && n < cap - 1) {
            uint8_t c = buf[i];
            if (c < 0x80) {
                out[n++] = (char)c;
                ++i;
                continue;
            }
            int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 ? 2 : 0;
            bool valid = len > 0 && i + len <= end;
            if (valid)
                for (int k = 1; k < len && valid; ++k)
                    valid = (buf[i + k] & 0xC0) == 0x80;
            // reject surrogates / overlongs cheaply: lead 0xED + 0xA0..
            // (U+D800-DFFF) and 2-byte lead 0xC0/0xC1 never valid
            if (valid && len == 3 && c == 0xED && buf[i + 1] >= 0xA0)
                valid = false;
            out[n++] = '?';
            i += valid ? (size_t)len : 1;
        }
    } else {
        while (i < end && n < cap - 1) {
            uint8_t c = buf[i];
            if (c == kBackslash && i + 1 < end) {
                // minimal escape map: " \ / n t r; unknown (\uXXXX, \b,
                // \f) drops BOTH bytes (Python's .get(nxt, ""))
                switch (buf[i + 1]) {
                    case 34: out[n++] = '"'; break;
                    case kBackslash: out[n++] = '\\'; break;
                    case 47: out[n++] = '/'; break;
                    case 110: out[n++] = '\n'; break;
                    case 116: out[n++] = '\t'; break;
                    case 114: out[n++] = '\r'; break;
                    default: break;
                }
                i += 2;
            } else {
                out[n++] = c < 128 ? (char)c : '?';
                ++i;
            }
        }
    }
    out[n] = '\0';
}

double json_number(const uint8_t* buf, size_t start, size_t end) {
    // Python: int(s) first, then float(s), else None. null/true/false
    // and garbage -> NaN.
    std::string s = ascii_fold(buf, start, end);
    // Python str.strip()
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return NaN;
    size_t e = s.find_last_not_of(" \t\r\n");
    s = s.substr(b, e - b + 1);
    if (s.empty() || s == "null" || s == "true" || s == "false") return NaN;
    // int(s): base-10 integer literal, whole string consumed. ("0x10"
    // is NOT an int in Python — the hex-float path below is guarded.)
    {
        size_t k = 0;
        if (k < s.size() && (s[k] == '+' || s[k] == '-')) ++k;
        if (s.find_first_not_of("0123456789", k) == std::string::npos) {
            errno = 0;
            char* endp = nullptr;
            long long v = strtoll(s.c_str(), &endp, 10);
            if (endp && *endp == '\0' && endp != s.c_str() && errno == 0)
                return (double)v;
        }
    }
    // float(s): Python's float() rejects hex ("0x.."), accepts
    // inf/nan spellings like C.
    if (s.find('x') != std::string::npos || s.find('X') != std::string::npos)
        return NaN;
    errno = 0;
    char* endp = nullptr;
    double v = strtod(s.c_str(), &endp);
    if (endp && *endp == '\0' && endp != s.c_str()) return v;
    return NaN;
}

int json_parse_object(const uint8_t* buf, size_t start, size_t end,
                      const char* const* keys, int nkeys, JVal* out,
                      int out_max) {
    if (start >= end || buf[start] != kLbrace) return -1;
    int written = 0;
    size_t i = start + 1;                       // past the opening '{'
    while (i < end) {
        i = json_skip_ws(buf, i, end);
        if (i >= end || buf[i] == kRbrace) break;
        if (buf[i] != kQuote || i + 1 >= end) {
            ++i;                                // tolerate noise
            continue;
        }
        size_t key_end = json_string_end(buf, i, end);
        if (key_end == kNpos) return -1;
        std::string key = ascii_fold(buf, i + 1, key_end);
        i = json_skip_ws(buf, key_end + 1, end);
        if (i >= end || buf[i] != kColon) return -1;   // missing colon
        i = json_skip_ws(buf, i + 1, end);
        if (i >= end) return -1;
        int idx = -1;
        for (int k = 0; k < nkeys; ++k)
            if (keys[k] && key == keys[k]) { idx = k; break; }
        uint8_t c = buf[i];
        if (c == kQuote) {
            size_t vend = json_string_end(buf, i, end);
            if (vend == kNpos) return -1;
            if (idx >= 0 && written < out_max) {
                JVal& v = out[written];
                v.type = JVal::Type::Str;
                v.num = NaN;
                json_unquote(buf, i + 1, vend, v.s, kJValStrCap);
                ++written;
            }
            i = vend + 1;
        } else if (c == kLbrace || c == kLbracket) {
            // whitelisted keys are flat; structures are walked over
            size_t vend = json_structure_end(buf, i, end);
            if (vend == kNpos) return -1;
            i = vend + 1;
        } else {
            size_t j = i;
            while (j < end && buf[j] != kComma && buf[j] != kRbrace &&
                   !is_ws(buf[j]))
                ++j;
            if (j >= end) return -1;
            if (idx >= 0 && written < out_max) {
                JVal& v = out[written];
                v.type = JVal::Type::Num;
                v.num = json_number(buf, i, j);
                v.s[0] = '\0';
                ++written;
            }
            i = j;
        }
    }
    return written;
}

}  // namespace m3
