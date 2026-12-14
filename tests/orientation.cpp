#include "winzero/images.h"
#include <cstdio>

int wmain(int argc,wchar_t** argv) {
    if (argc==1) {
        wz::RgbaImage original{96,64,std::vector<uint8_t>(96*64*4,255)};
        for (int y=0;y<64;++y) for (int x=0;x<96;++x) {
            auto* p=original.bgra.data()+4*(y*96+x);
            p[0]=(uint8_t)(x/32*60+32);
            p[1]=(uint8_t)(y/32*100+80);
        }
        std::vector<uint8_t> jpeg;
        if (!wz::EncodeJpegMemory(original,100,jpeg) || jpeg.size()<2) return 4;
        // APP1, Exif identifier, big-endian TIFF, one SHORT orientation tag.
        std::vector<uint8_t> app1{0xff,0xe1,0,34,'E','x','i','f',0,0,'M','M',0,42,0,0,0,8,
                                  0,1,1,18,0,3,0,0,0,1,0,1,0,0,0,0,0,0};
        jpeg.insert(jpeg.begin()+2,app1.begin(),app1.end());
        for (int orientation=1;orientation<=8;++orientation) {
            jpeg[31]=(uint8_t)orientation;
            wz::RgbaImage result;
            if (!wz::DecodeImageMemory(jpeg.data(),jpeg.size(),result,false)) return 5;
            if (result.w!=(orientation<5 ? 96 : 64) || result.h!=(orientation<5 ? 64 : 96)) return 6;
            for (int y=16;y<64;y+=32) for (int x=16;x<96;x+=32) {
                int tx=orientation<5 ? x : y, ty=orientation<5 ? y : x;
                if (orientation==2 || orientation==3 || orientation==6 || orientation==7) tx=result.w-1-tx;
                if (orientation==3 || orientation==4 || orientation==7 || orientation==8) ty=result.h-1-ty;
                auto src=original.bgra.data()+4*(y*96+x);
                auto dst=result.bgra.data()+4*(ty*result.w+tx);
                for (int i=0;i<3;++i) if (std::abs(src[i]-dst[i])>3) {
                    fprintf(stderr,"Orientation %d at %d,%d differs\n",orientation,x,y);
                    return 7;
                }
            }
        }
        return 0;
    }
    if (argc!=3) return 1;
    wz::RgbaImage decoded;
    if (!wz::DecodeImageFile(argv[1],decoded,false)) return 2;
    if (!wz::WriteFileBytes(argv[2],decoded.bgra.data(),decoded.bgra.size())) return 3;
    printf("%d %d\n",decoded.w,decoded.h);
}
