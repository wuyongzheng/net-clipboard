#pragma once
#include "config.h"

// Immutable process role, checked again in the sole transport function.
void net_lock_mode(Mode mode);
Bytes net_get_clip(const Config& cfg, bool verbose);
void net_put_clip(const Config& cfg, const Bytes& blob, bool verbose);
