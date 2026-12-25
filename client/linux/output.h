#pragma once

#include "info.h"
#include <stdexcept>

struct CliError : std::runtime_error {
    int status;
    CliError(int code, const std::string& msg) : std::runtime_error(msg), status(code) {}
};

struct Feedback {
    bool verbose = false;
    bool interactive = false;
};

bool valid_field(const std::string& name);
std::string format_info(const ClipInfo& info, bool json, const std::string& field);
