// Texturas: PNG/JPG/BMP/TIFF/... mediante WIC, y TGA (que WIC no conoce).
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <thread>

#include "model.h"

namespace vz {
using Microsoft::WRL::ComPtr;

static bool decodeTga(const Bytes& b, Image& im) {
    if (b.size() < 18) return false;
    int type = b[2], w = b[12] | b[13] << 8, h = b[14] | b[15] << 8, bpp = b[16] / 8;
    bool rle = type >= 9, gray = (type & 7) == 3;
    if ((type != 2 && type != 3 && type != 10 && type != 11) || !w || !h || w > 16384 || h > 16384) return false;
    if (gray ? bpp != 1 : bpp != 3 && bpp != 4) return false;
    size_t at = 18 + size_t(b[0]) + (b[1] ? size_t(b[5] | b[6] << 8) * ((b[7] + 7) / 8) : 0);
    size_t n = size_t(w) * h;
    if (!rle && at + n * bpp > b.size()) return false;
    im.rgba.resize(n * 4);
    uint8_t px[4] = {0, 0, 0, 255};
    auto fetch = [&] {
        if (at + bpp > b.size()) return false;
        if (gray) px[0] = px[1] = px[2] = b[at];
        else px[0] = b[at + 2], px[1] = b[at + 1], px[2] = b[at], px[3] = bpp == 4 ? b[at + 3] : 255;
        at += bpp;
        return true;
    };
    bool top = b[17] & 0x20;
    int run = 0;
    bool repeat = false;
    for (size_t i = 0; i < n; i++) {
        if (rle && !run) {
            if (at >= b.size()) return false;
            repeat = b[at] & 128;
            run = (b[at++] & 127) + 1;
            if (repeat && !fetch()) return false;
        }
        if (!(rle && repeat) && !fetch()) return false;
        run--;
        size_t y = i / w, d = ((top ? y : h - 1 - y) * w + i % w) * 4;
        std::copy(px, px + 4, &im.rgba[d]);
    }
    im.w = w, im.h = h;
    return true;
}

static bool decodeWic(IWICImagingFactory* f, const Bytes& b, Image& im, int maxSize) {
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> fr;
    if (FAILED(f->CreateStream(&st)) || FAILED(st->InitializeFromMemory(const_cast<BYTE*>(b.data()), DWORD(b.size()))) ||
        FAILED(f->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) || FAILED(dec->GetFrame(0, &fr)))
        return false;
    UINT w, h;
    if (FAILED(fr->GetSize(&w, &h)) || !w || !h || uint64_t(w) * h > 400000000) return false;
    ComPtr<IWICBitmapSource> src = fr;
    if (int(std::max(w, h)) > maxSize) {
        double k = double(maxSize) / std::max(w, h);
        w = std::max(1u, UINT(w * k)), h = std::max(1u, UINT(h * k));
        ComPtr<IWICBitmapScaler> sc;
        if (FAILED(f->CreateBitmapScaler(&sc)) || FAILED(sc->Initialize(src.Get(), w, h, WICBitmapInterpolationModeFant))) return false;
        src = sc;
    }
    ComPtr<IWICFormatConverter> cv;
    if (FAILED(f->CreateFormatConverter(&cv)) ||
        FAILED(cv->Initialize(src.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
        return false;
    im.rgba.resize(size_t(w) * h * 4);
    if (FAILED(cv->CopyPixels(nullptr, w * 4, UINT(im.rgba.size()), im.rgba.data()))) return false;
    im.w = int(w), im.h = int(h);
    return true;
}

void decodeImages(Model& m, int maxSize) {
    if (m.images.empty()) return;
    std::atomic<size_t> next{0};
    auto work = [&] {
        HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            ComPtr<IWICImagingFactory> f;
            CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
            for (size_t i; (i = next++) < m.images.size();) {
                Image& im = m.images[i];
                try {
                    if (im.bytes.empty() && !im.path.empty()) im.bytes = readFile(im.path);
                    bool ok = (f && decodeWic(f.Get(), im.bytes, im, maxSize)) || decodeTga(im.bytes, im);
                    if (!ok) im.rgba.clear(), im.w = im.h = 0;
                } catch (const std::exception&) {
                    im.rgba.clear(), im.w = im.h = 0;
                }
                Bytes().swap(im.bytes);
            }
        }
        if (SUCCEEDED(co)) CoUninitialize();
    };
    std::vector<std::thread> pool;
    size_t n = std::min<size_t>({m.images.size(), std::max(1u, std::thread::hardware_concurrency()), 8});
    for (size_t i = 0; i < n; i++) pool.emplace_back(work);
    for (auto& t : pool) t.join();
}

}  // namespace vz
