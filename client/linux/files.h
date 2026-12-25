#pragma once
#include "payload.h"

void add_paths(const std::vector<std::string>& paths, Payload& p);
void extract_files(const Payload& p, const std::string& destination, bool force);
