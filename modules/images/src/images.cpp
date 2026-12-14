#include "winzero/decoder.h"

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

struct ImageDecoder::State {
    ScopedCom apartment;
    IWICImagingFactory* factory=nullptr;
    State() {
        if (apartment.Ok()) CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    }
    ~State() { if (factory) factory->Release(); }
};
ImageDecoder::ImageDecoder():state_(std::make_unique<State>()) {}
ImageDecoder::~ImageDecoder()=default;
bool ImageDecoder::Decode(const std::filesystem::path& path,RgbaImage& out,bool premultiplyAlpha) {
    auto* fac=state_->factory;
    if (!fac || state_->apartment.Owner()!=GetCurrentThreadId()) return false;
    IWICBitmapDecoder* dec = nullptr;
    bool ok = false;
    if (SUCCEEDED(fac->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                 WICDecodeMetadataCacheOnDemand, &dec))) {
        ok = DecodeWicFrame(fac, dec, out, premultiplyAlpha);
        dec->Release();
    }
    return ok;
}

bool ImageDecoder::Decode(const uint8_t* bytes,size_t len,RgbaImage& out,bool premultiplyAlpha) {
    auto* fac=state_->factory;
    if (!fac || state_->apartment.Owner()!=GetCurrentThreadId() || !bytes || !len || len>UINT32_MAX) return false;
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
    return ok;
}

bool DecodeImageFile(const std::filesystem::path& path,RgbaImage& out,bool premultiplyAlpha) {
    return ImageDecoder{}.Decode(path,out,premultiplyAlpha);
}
bool DecodeImageMemory(const uint8_t* bytes,size_t len,RgbaImage& out,bool premultiplyAlpha) {
    if (!bytes || !len || len>UINT32_MAX) return false;
    return ImageDecoder{}.Decode(bytes,len,out,premultiplyAlpha);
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

}  // namespace wz
