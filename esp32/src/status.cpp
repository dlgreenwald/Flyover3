#include "status.h"

namespace dev {

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static Telemetry s_tel;

void status_publish(const Telemetry& t) {
    portENTER_CRITICAL(&s_mux);
    s_tel = t;
    portEXIT_CRITICAL(&s_mux);
}

Telemetry status_read() {
    portENTER_CRITICAL(&s_mux);
    Telemetry t = s_tel;
    portEXIT_CRITICAL(&s_mux);
    return t;
}

}  // namespace dev
