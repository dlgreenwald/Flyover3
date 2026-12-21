// nvs_kv.h — thin NVS wrapper (Preferences). The only persistent store
// on the ESP side: the CFG_SET blob and the quota day+used counters.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace dev {

class NvsKv {
public:
    bool begin(const char* ns);
    void end();

    bool get_blob(const char* key, void* out, size_t cap, size_t* len_out);
    bool put_blob(const char* key, const void* data, size_t len);
    bool get_u32(const char* key, uint32_t* out);
    bool put_u32(const char* key, uint32_t v);
};

NvsKv& nvs();

}  // namespace dev
