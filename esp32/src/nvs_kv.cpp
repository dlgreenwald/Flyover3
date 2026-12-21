#include "nvs_kv.h"

#include <Preferences.h>

namespace dev {

static Preferences s_prefs;

bool NvsKv::begin(const char* ns) { return s_prefs.begin(ns, false); }
void NvsKv::end() { s_prefs.end(); }

bool NvsKv::get_blob(const char* key, void* out, size_t cap,
                     size_t* len_out) {
    size_t got = s_prefs.getBytesLength(key);
    if (got == 0 || got > cap) return false;
    if (s_prefs.getBytes(key, out, got) != got) return false;
    if (len_out) *len_out = got;
    return true;
}

bool NvsKv::put_blob(const char* key, const void* data, size_t len) {
    return s_prefs.putBytes(key, data, len) == len;
}

bool NvsKv::get_u32(const char* key, uint32_t* out) {
    if (!s_prefs.isKey(key)) return false;
    *out = s_prefs.getULong(key, 0);
    return true;
}

bool NvsKv::put_u32(const char* key, uint32_t v) {
    return s_prefs.putULong(key, v) != 0;
}

NvsKv& nvs() {
    static NvsKv g;
    return g;
}

}  // namespace dev
