#pragma once
#include "config.h"
#include "output.h"

// Immutable process role, checked again in the sole transport function.
void net_lock_mode(Mode mode);
Bytes net_get_clip(const Config& cfg, Feedback feedback);
ClipInfo net_get_info(const Config& cfg, Feedback feedback);
void net_put_clip(const Config& cfg, const Bytes& blob, Feedback feedback);
