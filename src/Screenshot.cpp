// =============================================================================
// Screenshot.cpp
// =============================================================================
#include "Screenshot.h"
#include "D3D12Util.h"

#include <wincodec.h>

#include <vector>

void SavePngRgba8(const std::wstring& path, uint32_t width, uint32_t height, uint32_t rowPitch, const uint8_t* pixels)
{
    // PNG エンコーダーがそのまま受け付ける 24bit BGR に並べ替える (アルファは捨てる)
    const uint32_t stride = width * 3;
    std::vector<uint8_t> bgr(static_cast<size_t>(stride) * height);
    for (uint32_t y = 0; y < height; ++y)
    {
        const uint8_t* src = pixels + static_cast<size_t>(y) * rowPitch;
        uint8_t* dst = bgr.data() + static_cast<size_t>(y) * stride;
        for (uint32_t x = 0; x < width; ++x)
        {
            dst[x * 3 + 0] = src[x * 4 + 2];
            dst[x * 3 + 1] = src[x * 4 + 1];
            dst[x * 3 + 2] = src[x * 4 + 0];
        }
    }

    ComPtr<IWICImagingFactory> factory;
    THROW_IF_FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));

    ComPtr<IWICStream> stream;
    THROW_IF_FAILED(factory->CreateStream(&stream));
    THROW_IF_FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));

    ComPtr<IWICBitmapEncoder> encoder;
    THROW_IF_FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder));
    THROW_IF_FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache));

    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    THROW_IF_FAILED(encoder->CreateNewFrame(&frame, &properties));
    THROW_IF_FAILED(frame->Initialize(properties.Get()));
    THROW_IF_FAILED(frame->SetSize(width, height));

    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    THROW_IF_FAILED(frame->SetPixelFormat(&format));
    if (!IsEqualGUID(format, GUID_WICPixelFormat24bppBGR))
    {
        throw std::runtime_error("The PNG encoder does not accept 24bpp BGR pixels.");
    }

    THROW_IF_FAILED(frame->WritePixels(height, stride, static_cast<UINT>(bgr.size()), bgr.data()));
    THROW_IF_FAILED(frame->Commit());
    THROW_IF_FAILED(encoder->Commit());
}
