#pragma once
#include "crypto.h"

struct Config {
    Mode mode = Mode::Unset;
    std::string server;
    Keys keys;
};

void init_config();
Config load_config();
