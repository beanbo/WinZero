#include "winzero/net_lan.h"

#include "qrcodegen.hpp"

#include <sstream>

namespace wz {

QrMatrix GenerateQrMatrix(const std::string& text) {
    QrMatrix out;
    if (text.empty()) return out;
    try {
        auto qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        out.size = qr.getSize();
        out.modules.resize((size_t)out.size * out.size);
        for (int y = 0; y < out.size; y++) {
            for (int x = 0; x < out.size; x++) {
                out.modules[(size_t)y * out.size + x] = qr.getModule(x, y) ? 1 : 0;
            }
        }
    } catch (...) {}
    return out;
}

std::string GenerateQrSvg(const std::string& text) {
    auto qr = GenerateQrMatrix(text);
    if (qr.size <= 0) return "<svg xmlns=\"http://www.w3.org/2000/svg\"/>";
    const int border = 2;
    const int vb = qr.size + border * 2;
    std::ostringstream ss;
    ss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
       << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " << vb << " " << vb << "\" shape-rendering=\"crispEdges\">"
       << "<rect width=\"100%\" height=\"100%\" fill=\"#ffffff\"/>"
       << "<path d=\"";
    for (int y = 0; y < qr.size; y++) {
        for (int x = 0; x < qr.size; x++) {
            if (qr.At(x, y)) {
                ss << "M" << (x + border) << "," << (y + border) << "h1v1h-1z";
            }
        }
    }
    ss << "\" fill=\"#000000\"/></svg>";
    return ss.str();
}

}  // namespace wz
