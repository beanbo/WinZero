#pragma once

#include "winzero/canvas.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace wz {

// Delay-loaded WIC image codecs (call only after Frame 0 or on background threads!)
bool DecodeImageFile(const std::filesystem::path& path, RgbaImage& out, bool premultiplyAlpha = true);
bool DecodeImageMemory(const uint8_t* bytes, size_t len, RgbaImage& out, bool premultiplyAlpha = true);
bool EncodeJpegMemory(const RgbaImage& img, int quality, std::vector<uint8_t>& out);

// Crisp CPU image resize: exact area-box filter for downscaling, bilinear for upscaling
RgbaImage ResizeBgra(const RgbaImage& src, int dstW, int dstH);

}  // namespace wz
