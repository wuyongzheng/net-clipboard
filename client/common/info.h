#pragma once
#include "payload.h"

struct ClipInfo {
    struct Item {
        std::string name;
        bool directory;
    };
    struct Format {
        uint8_t id;
        uint32_t size;
        const char* label() const;
    };
    std::string revision, host;
    uint64_t created_ms = 0;
    uint32_t original_size = 0, packed_size = 0, files = 0, directories = 0;
    std::vector<Item> names;
    std::vector<Format> formats;
    bool names_truncated = false;

    // Server-reported Unix seconds. Zero means no expiration was advertised.
    uint64_t expires = 0;
    bool has_string() const;
    bool has_files() const { return files || directories; }
};

uint64_t age_seconds(uint64_t created_ms);
std::string format_age(uint64_t created_ms);
Bytes serialize_info(const Payload& p, size_t packed_size);
bool parse_info(const Bytes& in, ClipInfo& info);
std::string describe_info(const ClipInfo& info);
