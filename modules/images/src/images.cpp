#include "winzero/images.h"

#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>

namespace wz {

namespace {

bool DecodeWicFrame(IWICImagingFactory* fac, IWICBitmapDecoder* dec, RgbaImage& out, bool premul) {
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    bool ok = false;
    RgbaImage image;
    if (SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(fac->CreateFormatConverter(&conv))) {
        const GUID fmt = premul ? GUID_WICPixelFormat32bppPBGRA : GUID_WICPixelFormat32bppBGRA;
        if (SUCCEEDED(conv->Initialize(frame, fmt, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            UINT w = 0, h = 0;
            if (SUCCEEDED(conv->GetSize(&w,&h)) && w && h && w<=16384 && h<=16384 && (uint64_t)w*h<=33554432) {
                unsigned orient = 1;
                IWICMetadataQueryReader* meta = nullptr;
                if (SUCCEEDED(frame->GetMetadataQueryReader(&meta))) {
                    PROPVARIANT value{};
                    if (SUCCEEDED(meta->GetMetadataByName(L"/app1/ifd/{ushort=274}",&value)) &&
                        value.vt==VT_UI2 && value.uiVal>=1 && value.uiVal<=8) orient=value.uiVal;
                    PropVariantClear(&value);
                    meta->Release();
                }
                // WIC composes the flip before the rotation. EXIF 5 transposes, 7 transverses.
                constexpr WICBitmapTransformOptions transforms[] = {
                    WICBitmapTransformRotate0,WICBitmapTransformFlipHorizontal,WICBitmapTransformRotate180,
                    WICBitmapTransformFlipVertical,
                    (WICBitmapTransformOptions)(WICBitmapTransformRotate90|WICBitmapTransformFlipVertical),
                    WICBitmapTransformRotate90,
                    (WICBitmapTransformOptions)(WICBitmapTransformRotate270|WICBitmapTransformFlipVertical),
                    WICBitmapTransformRotate270};
                IWICBitmapFlipRotator* rotate = nullptr;
                IWICBitmapSource* source = conv;
                if (orient>1) {
                    source = nullptr;
                    if (SUCCEEDED(fac->CreateBitmapFlipRotator(&rotate)) &&
                        SUCCEEDED(rotate->Initialize(conv,transforms[orient-1]))) source=rotate;
                }
                if (source && SUCCEEDED(source->GetSize(&w,&h))) {
                    image.w=(int)w;
                    image.h=(int)h;
                    image.premultiplied=premul;
                    image.bgra.resize((size_t)w*h*4);
                    ok=SUCCEEDED(source->CopyPixels(nullptr,w*4,(UINT)image.bgra.size(),image.bgra.data()));
                    if (ok) {
                        image.opaque = true;
                        for (size_t i=3;i<image.bgra.size();i+=4) if (image.bgra[i]!=255) { image.opaque=false; break; }
                        out=std::move(image);
                    }
                }
                if (rotate) rotate->Release();
            }
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    return ok;
}

}  // namespace

bool DecodeImageFile(const std::filesystem::path& path, RgbaImage& out, bool premultiplyAlpha) {
    ScopedCom com(COINIT_MULTITHREADED);
    if (!com.Ok()) return false;
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac)))) {
        return false;
    }
    IWICBitmapDecoder* dec = nullptr;
    bool ok = false;
    if (SUCCEEDED(fac->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                 WICDecodeMetadataCacheOnDemand, &dec))) {
        ok = DecodeWicFrame(fac, dec, out, premultiplyAlpha);
        dec->Release();
    }
    fac->Release();
    return ok;
}

bool DecodeImageMemory(const uint8_t* bytes, size_t len, RgbaImage& out, bool premultiplyAlpha) {
    if (!bytes || len == 0 || len > UINT32_MAX) return false;
    ScopedCom com(COINIT_MULTITHREADED);
    if (!com.Ok()) return false;
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac)))) {
        return false;
    }
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    bool ok = false;
    if (SUCCEEDED(fac->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory((WICInProcPointer)bytes, (DWORD)len)) &&
        SUCCEEDED(fac->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &dec))) {
        ok = DecodeWicFrame(fac, dec, out, premultiplyAlpha);
    }
    if (dec) dec->Release();
    if (stream) stream->Release();
    fac->Release();
    return ok;
}

static bool Encode(const RgbaImage& img, int quality, std::vector<uint8_t>& out, uint32_t bg, bool png) {
    if (img.Empty() || (uint64_t)img.w*img.h>33554432) return false;
    ScopedCom com(COINIT_MULTITHREADED);
    if (!com.Ok()) return false;
    IWICImagingFactory* fac = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac)))) {
        return false;
    }
    IStream* mem = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    bool ok = false;
    if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &mem)) &&
        SUCCEEDED(fac->CreateEncoder(png ? GUID_ContainerFormatPng : GUID_ContainerFormatJpeg, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(mem, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frame, &props))) {
        if (!png && props) {
            PROPBAG2 opt{};
            opt.pstrName = (LPOLESTR)L"ImageQuality";
            VARIANT v{};
            v.vt = VT_R4;
            v.fltVal = std::clamp(quality / 100.0f, 0.1f, 1.0f);
            props->Write(1, &opt, &v);
        }
        if (SUCCEEDED(frame->Initialize(props)) && SUCCEEDED(frame->SetSize((UINT)img.w, (UINT)img.h))) {
            const auto format = png ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
            WICPixelFormatGUID pf = format;
            if (SUCCEEDED(frame->SetPixelFormat(&pf)) && pf==format) {
                const UINT channels = png ? 4 : 3;
                std::vector<uint8_t> pixels((size_t)img.w * img.h * channels);
                for (size_t i=0; i<(size_t)img.w*img.h; ++i) {
                    unsigned alpha = img.bgra[4*i+3];
                    if (png) pixels[4*i+3] = (uint8_t)alpha;
                    for (int c=0; c<3; ++c) {
                        unsigned v = img.bgra[4*i+c];
                        if (png) {
                            if (img.premultiplied) v = alpha ? (255*v+alpha/2)/alpha : 0;
                        } else {
                            if (!img.premultiplied) v = (v*alpha+127)/255;
                            v += (((bg>>(8*c))&255)*(255-alpha)+127)/255;
                        }
                        pixels[channels*i+c] = (uint8_t)std::min(v,255u);
                    }
                }
                if (SUCCEEDED(frame->WritePixels((UINT)img.h,img.w*channels,(UINT)pixels.size(),pixels.data())) &&
                    SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit())) {
                    HGLOBAL hg = nullptr;
                    if (SUCCEEDED(GetHGlobalFromStream(mem, &hg)) && hg) {
                        STATSTG st{};
                        if (SUCCEEDED(mem->Stat(&st, STATFLAG_NONAME))) {
                            size_t sz = (size_t)st.cbSize.QuadPart;
                            void* ptr = GlobalLock(hg);
                            if (ptr && sz > 0) {
                                out.assign((const uint8_t*)ptr, (const uint8_t*)ptr + sz);
                                ok = true;
                            }
                            if (ptr) GlobalUnlock(hg);
                        }
                    }
                }
            }
        }
    }
    if (props) props->Release();
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (mem) mem->Release();
    fac->Release();
    return ok;
}

bool EncodeJpegMemory(const RgbaImage& img,int quality,std::vector<uint8_t>& out,uint32_t background) {
    return Encode(img,quality,out,background,false);
}
bool EncodePngMemory(const RgbaImage& img,std::vector<uint8_t>& out) {
    return Encode(img,0,out,0,true);
}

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
        for (int y = 0; y < dstH; y++) {
            float fy0 = y * sy, fy1 = std::min((float)src.h, (y + 1) * sy);
            int iy0 = (int)std::floor(fy0), iy1 = std::min(src.h - 1, (int)std::ceil(fy1) - 1);
            uint8_t* outRow = dst.bgra.data() + (size_t)y * dstW * 4;
            for (int x = 0; x < dstW; x++) {
                float fx0 = x * sx, fx1 = std::min((float)src.w, (x + 1) * sx);
                int ix0 = (int)std::floor(fx0), ix1 = std::min(src.w - 1, (int)std::ceil(fx1) - 1);
                float sum[4] = {}, wsum = 0.0f;
                for (int yy = iy0; yy <= iy1; yy++) {
                    float wy = std::min(fy1, (float)(yy + 1)) - std::max(fy0, (float)yy);
                    if (wy <= 0.0f) continue;
                    const uint8_t* srow = src.bgra.data() + (size_t)yy * src.w * 4;
                    for (int xx = ix0; xx <= ix1; xx++) {
                        float wx = std::min(fx1, (float)(xx + 1)) - std::max(fx0, (float)xx);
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
        for (int y = 0; y < dstH; y++) {
            float fy = (y + 0.5f) * sy - 0.5f;
            int y0 = std::clamp((int)std::floor(fy), 0, src.h - 1);
            int y1 = std::min(src.h - 1, y0 + 1);
            float ty = std::clamp(fy - y0, 0.0f, 1.0f);
            uint8_t* outRow = dst.bgra.data() + (size_t)y * dstW * 4;
            for (int x = 0; x < dstW; x++) {
                float fx = (x + 0.5f) * sx - 0.5f;
                int x0 = std::clamp((int)std::floor(fx), 0, src.w - 1);
                int x1 = std::min(src.w - 1, x0 + 1);
                float tx = std::clamp(fx - x0, 0.0f, 1.0f);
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
