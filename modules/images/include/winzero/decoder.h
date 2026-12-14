#pragma once
#include "winzero/images.h"

namespace wz {
// One non-copyable decoder per MTA worker. Construct, use and release on that worker.
// A directory scan can share one factory without retaining COM state after the worker exits.
class ImageDecoder final {
public:
    ImageDecoder();
    ~ImageDecoder();
    ImageDecoder(const ImageDecoder&)=delete;
    ImageDecoder& operator=(const ImageDecoder&)=delete;
    bool Decode(const std::filesystem::path&,RgbaImage&,bool premultiply=true);
    bool Decode(const uint8_t*,size_t,RgbaImage&,bool premultiply=true);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace wz
