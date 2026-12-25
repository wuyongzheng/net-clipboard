#pragma once
#include "crypto.h"
#include "payload.h"

// Supplying a dropped list opts into Windows format selection. Never drop
// files, directories, byte strings or the last remaining entry.
// On failure, packed holds the last serialization tried (empty if invalid).
bool fit_payload(Payload& p, size_t limit, Bytes& packed, std::vector<std::string>* dropped);

// Encode the final selection and its matching metadata in a single blob.
// The caller can inspect the retained entries for a notification.
bool encode_clip(const Keys& keys, Payload& p, Bytes& blob, std::string* err,
                 std::vector<std::string>* dropped = nullptr);

// Publish a payload only after both sections and all entries have been checked.
bool decode_clip(const Keys& keys, const Bytes& blob, Payload& p, std::string* err);
