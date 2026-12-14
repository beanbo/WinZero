#pragma once

#include "winzero/canvas.h"

#include <cstdint>
#include <filesystem>
#include <vector>
#include <functional>
#include <memory>

namespace wz {

// Delay-loaded WIC image codecs (call only after Frame 0 or on background threads!)
bool DecodeImageFile(const std::filesystem::path& path, RgbaImage& out, bool premultiplyAlpha = true);
bool DecodeImageMemory(const uint8_t* bytes, size_t len, RgbaImage& out, bool premultiplyAlpha = true);
bool EncodeJpegMemory(const RgbaImage& img, int quality, std::vector<uint8_t>& out, uint32_t background = 0xffffff);
bool EncodePngMemory(const RgbaImage& img, std::vector<uint8_t>& out);

// Crisp CPU image resize: exact area-box filter for downscaling, bilinear for upscaling
RgbaImage ResizeBgra(const RgbaImage& src, int dstW, int dstH);

enum class ResizeFilter { Nearest, Smooth };
RgbaImage ResizeBgra(const RgbaImage&, int width, int height, ResizeFilter filter);

struct PreviewKey {
    std::string source;
    uint64_t revision;
    int width, height, dpi;
    ResizeFilter filter = ResizeFilter::Smooth;
    bool premultiply = true;
    bool operator==(const PreviewKey&) const = default;
};
struct PreviewStats {
    size_t resident = 0, peak_work = 0, requests = 0, hits = 0, evicted = 0, merged = 0;
};
class PreviewCache {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    using Loader = std::function<RgbaImage(std::stop_token)>;
    explicit PreviewCache(size_t bytes = 64u<<20);
    ~PreviewCache();
    // Worker-only. Coalesce identical requests. The UI checks the generation before publishing.
    std::shared_ptr<const RgbaImage> Prepare(const PreviewKey&, const Loader&, std::stop_token cancel = {});
    PreviewStats Stats() const;
};

}  // namespace wz
