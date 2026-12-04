// The GUI link: commands in, replies / stream / touch events out over the
// vendor HID interface (protocol in proto.h).
#ifndef HOST_LINK_H
#define HOST_LINK_H

#include <stdbool.h>

#include "proto.h"

void host_link_init(const kt_config_t *cfg);

// Call from the main loop: runs queued commands and sends what is due.
void host_link_task(void);

// Call when touch_poll() produced a new frame (queues a stream report).
void host_link_frame_ready(void);

#endif  // HOST_LINK_H
