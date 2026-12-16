#include "winzero/images.h"
#include <algorithm>
#include <cmath>

namespace wz {
RgbaImage ResizeBgra(const RgbaImage& src, int dstW, int dstH) {
    RgbaImage dst;
    if (src.Empty() || dstW <= 0 || dstH <= 0) return dst;
    if ((uint64_t)dstW*dstH>33554432 || dstW>16384 || dstH>16384) return dst;
    dst.premultiplied = src.premultiplied;
    dst.opaque = src.opaque;
    if (src.w == dstW && src.h == dstH) return src;
    dst.w = dstW;
    dst.h = dstH;
    dst.bgra.resize((size_t)dstW * dstH * 4);

    const float sx = (float)src.w / (float)dstW;
    const float sy = (float)src.h / (float)dstH;
    const bool downscale = sx >= 1.0f && sy >= 1.0f;

    if (downscale) {
        // Keep the original accumulation order. Adjacent columns can share a source pixel.
        struct Column { int first,last; size_t offset; };
        std::vector<Column> columns;
        std::vector<float> weights;
        columns.reserve(dstW);
        weights.reserve((size_t)src.w+2u*dstW);
        for (int x=0;x<dstW;++x) {
            const float left=x*sx,right=std::min((float)src.w,(x+1)*sx);
            const int first=(int)std::floor(left),last=std::min(src.w-1,(int)std::ceil(right)-1);
            columns.push_back({first,last,weights.size()});
            for (int xx=first;xx<=last;++xx)
                weights.push_back(std::min(right,(float)(xx+1))-std::max(left,(float)xx));
        }
        for (int y = 0; y < dstH; y++) {
            float fy0 = y * sy, fy1 = std::min((float)src.h, (y + 1) * sy);
            int iy0 = (int)std::floor(fy0), iy1 = std::min(src.h - 1, (int)std::ceil(fy1) - 1);
            uint8_t* outRow = dst.bgra.data() + (size_t)y * dstW * 4;
            for (int x = 0; x < dstW; x++) {
                const auto& col=columns[x];
                float sum[4] = {}, wsum = 0.0f;
                for (int yy = iy0; yy <= iy1; yy++) {
                    float wy = std::min(fy1, (float)(yy + 1)) - std::max(fy0, (float)yy);
                    if (wy <= 0.0f) continue;
                    const uint8_t* srow = src.bgra.data() + (size_t)yy * src.w * 4;
                    const float* wxs=weights.data()+col.offset;
                    for (int xx=col.first;xx<=col.last;++xx) {
                        const float wx=*wxs++;
                        float w = wx * wy;
                        if (w <= 0.0f) continue;
                        const uint8_t* sp = srow + (size_t)xx * 4;
                        sum[0] += sp[0] * w;
                        sum[1] += sp[1] * w;
                        sum[2] += sp[2] * w;
                        sum[3] += sp[3] * w;
                        wsum += w;
                    }
                }
                float inv = wsum > 0.0f ? (1.0f / wsum) : 0.0f;
                uint8_t* dp = outRow + (size_t)x * 4;
                for (int c = 0; c < 4; c++) {
                    dp[c] = (uint8_t)std::clamp((int)std::lround(sum[c] * inv), 0, 255);
                }
            }
        }
    } else {
        struct Sample { int left,right; float t; };
        std::vector<Sample> samples;
        samples.reserve(dstW);
        for (int x=0;x<dstW;++x) {
            const float fx=(x+0.5f)*sx-0.5f;
            const int left=std::clamp((int)std::floor(fx),0,src.w-1);
            samples.push_back({left,std::min(src.w-1,left+1),std::clamp(fx-left,0.0f,1.0f)});
        }
        for (int y = 0; y < dstH; y++) {
            float fy = (y + 0.5f) * sy - 0.5f;
            int y0 = std::clamp((int)std::floor(fy), 0, src.h - 1);
            int y1 = std::min(src.h - 1, y0 + 1);
            float ty = std::clamp(fy - y0, 0.0f, 1.0f);
            uint8_t* outRow = dst.bgra.data() + (size_t)y * dstW * 4;
            for (int x = 0; x < dstW; x++) {
                const auto& [x0,x1,tx]=samples[x];
                const uint8_t* p00 = src.bgra.data() + ((size_t)y0 * src.w + x0) * 4;
                const uint8_t* p10 = src.bgra.data() + ((size_t)y0 * src.w + x1) * 4;
                const uint8_t* p01 = src.bgra.data() + ((size_t)y1 * src.w + x0) * 4;
                const uint8_t* p11 = src.bgra.data() + ((size_t)y1 * src.w + x1) * 4;
                uint8_t* dp = outRow + (size_t)x * 4;
                for (int c = 0; c < 4; c++) {
                    float a = p00[c] + (p10[c] - p00[c]) * tx;
                    float b = p01[c] + (p11[c] - p01[c]) * tx;
                    dp[c] = (uint8_t)std::clamp((int)std::lround(a + (b - a) * ty), 0, 255);
                }
            }
        }
    }
    return dst;
}

RgbaImage ResizeBgra(const RgbaImage& src,int w,int h,ResizeFilter filter) {
    if (filter==ResizeFilter::Smooth) return ResizeBgra(src,w,h);
    if (src.Empty() || w<=0 || h<=0 || w>16384 || h>16384 || (uint64_t)w*h>33554432) return {};
    RgbaImage result{w,h,std::vector<uint8_t>((size_t)w*h*4),src.premultiplied,src.opaque};
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        size_t sx=(2ull*x+1)*src.w/(2*w),sy=(2ull*y+1)*src.h/(2*h);
        memcpy(result.bgra.data()+((size_t)y*w+x)*4,src.bgra.data()+(sy*src.w+sx)*4,4);
    }
    return result;
}

}  // namespace wz
