// Conversion between CF_DIB bytes and PNG bytes using WIC. The calling
// thread must have initialized COM.
#pragma once

#include <string>

#include "util.h"

// Converts a packed DIB (BITMAPINFOHEADER + optional masks/palette + pixels,
// as found in CF_DIB) to PNG. Alpha is discarded.
bool dib_to_png(const Bytes& dib, Bytes& png, std::string* err);

// Converts PNG to a 24-bit bottom-up packed DIB suitable for CF_DIB.
// Transparent pixels are composited onto white.
bool png_to_dib(const Bytes& png, Bytes& dib, std::string* err);
