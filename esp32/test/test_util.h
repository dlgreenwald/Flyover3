// test_util.h — the shared native test harness (no external deps).
// Each test file wraps its checks in TEST_MAIN and builds with:
//   g++ -std=gnu++17 -Isrc -Isrc/core -DTEST_MAIN test_x.cpp
//       src/core/x.cpp ... -o /tmp/test_x && /tmp/test_x
#pragma once

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace t {

inline int fails = 0;
inline int checks = 0;
inline std::string first_fail;

inline void record(const char* file, int line, const std::string& msg) {
    ++checks;
    ++fails;
    if (first_fail.empty())
        first_fail = std::string(file) + ":" + std::to_string(line) + "  " + msg;
    fprintf(stderr, "FAIL %s:%d  %s\n", file, line, msg.c_str());
}

inline void ok() { ++checks; }

inline int done(const char* name) {
    if (fails == 0)
        printf("%s: %d checks passed\n", name, checks);
    else
        printf("%s: %d checks, %d FAILURES\n", name, checks, fails);
    return fails == 0 ? 0 : 1;
}

}  // namespace t

#define CHECK(cond)                                                     \
    do {                                                                \
        if (cond) {                                                     \
            ++t::checks;                                                \
        } else {                                                        \
            t::record(__FILE__, __LINE__, "CHECK failed: " #cond);      \
        }                                                               \
    } while (0)

#define CHECK_MSG(cond, msg)                                            \
    do {                                                                \
        if (cond) {                                                     \
            ++t::checks;                                                \
        } else {                                                        \
            t::record(__FILE__, __LINE__, msg);                         \
        }                                                               \
    } while (0)

#define CHECK_STREQ(a, b)                                               \
    do {                                                                \
        ++t::checks;                                                    \
        std::string _sa(a), _sb(b);                                     \
        if (_sa != _sb) {                                               \
            t::record(__FILE__, __LINE__,                               \
                      _sa + " != " + _sb);                              \
        }                                                               \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                           \
    do {                                                                \
        ++t::checks;                                                    \
        double _va = (a), _vb = (b);                                    \
        bool _nan_a = std::isnan(_va), _nan_b = std::isnan(_vb);        \
        bool _eq = (_nan_a && _nan_b) ||                                \
                   (!_nan_a && !_nan_b && std::fabs(_va - _vb) <= (tol)); \
        if (!_eq) {                                                     \
            t::record(__FILE__, __LINE__,                               \
                      std::to_string(_va) + " !~ " +                    \
                      std::to_string(_vb));                             \
        }                                                               \
    } while (0)

#define CHECK_NAN(v)                                                    \
    do {                                                                \
        ++t::checks;                                                    \
        if (!std::isnan(v)) {                                           \
            t::record(__FILE__, __LINE__,                               \
                      "expected NaN, got " + std::to_string(v));         \
        }                                                               \
    } while (0)

#define CHECK_EQ_INT(a, b)                                              \
    do {                                                                \
        ++t::checks;                                                    \
        long long _ia = (long long)(a), _ib = (long long)(b);           \
        if (_ia != _ib) {                                               \
            t::record(__FILE__, __LINE__,                               \
                      std::to_string(_ia) + " != " +                    \
                      std::to_string(_ib));                             \
        }                                                               \
    } while (0)

#define TEST_MAIN                                                       \
    int main() {                                                        \
        test_all();                                                     \
        return t::done(__FILE__);                                       \
    }
