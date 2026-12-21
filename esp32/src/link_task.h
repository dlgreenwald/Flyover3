// link_task.h — the core-1 link slave (SPEC §4/§5/§12): owns the SPI
// peripheral and nothing else. No network I/O, no flash writes — NVS
// work is delegated to the fetcher via queues. One task owns the
// peripheral; the READY line (GPIO33, active-high) is raised when a
// response is preloaded and lowered when the transaction lands.
#pragma once

namespace dev {

void link_task_start();

}  // namespace dev
