// jsonscan.h — port of matrix/scan.py's primitives: a streaming JSON
// object scanner over a preallocated window. The app NEVER materializes
// a JSON tree: every wire shape (roster, the three route records, the
// NVM flight record) is scanned with whitelisted field extraction.
#pragma once

#include <string>
#include <vector>

#include "common.h"

namespace m3 {

constexpr int kScanBufSize = 4096;
constexpr int kJValStrCap = 48;

// One whitelisted field's value: string (unescaped, non-ASCII '?') or
// number. Python's true/false/null map to num=NaN unless noted.
struct JVal {
    enum class Type : uint8_t { Null, Str, Num, Bool };
    Type type = Type::Null;
    char s[kJValStrCap] = {};   // NUL-terminated (type Str)
    double num = NaN;           // (type Num; Bool stores 0/1)

    bool is_null() const { return type == Type::Null; }
    std::string str() const { return type == Type::Str ? std::string(s) : ""; }
    double number() const {
        return (type == Type::Num || type == Type::Bool) ? num : NaN;
    }
};

// Parse ONE complete JSON object in buf[start..end) keeping only the
// whitelisted keys. Returns fields written (<= out_max); non-whitelisted
// keys/values are walked over but dropped. -1 on malformed input.
int json_parse_object(const uint8_t* buf, size_t start, size_t end,
                      const char* const* keys, int nkeys, JVal* out,
                      int out_max);

// scan.py primitives (shared with the route/NVM record scanners)
size_t json_skip_ws(const uint8_t* buf, size_t i, size_t end);
// Index of the closing quote of the string opening at `start`, or npos.
size_t json_string_end(const uint8_t* buf, size_t start, size_t end);
// Index of the closer matching the { or [ at `start`, or npos.
size_t json_structure_end(const uint8_t* buf, size_t start, size_t end);
// Decode a JSON string body (without quotes) into out (cap respected).
void json_unquote(const uint8_t* buf, size_t start, size_t end,
                  char* out, int cap);
// JSON number token -> double (NaN for null/true/false/garbage).
double json_number(const uint8_t* buf, size_t start, size_t end);

}  // namespace m3
