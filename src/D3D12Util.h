// =============================================================================
// D3D12Util.h
//   Direct3D 12 を素の API で書くときの小さな補助関数群。
//   (d3dx12.h などの外部ヘッダーに依存しないよう、必要な分だけ用意している)
// =============================================================================
#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstdio>
#include <cwchar>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>

using Microsoft::WRL::ComPtr;

// HRESULT が失敗を示していたら、失敗した式・ファイル・行番号を含む例外を投げる
#define THROW_IF_FAILED(expr) ::d3dutil::ThrowIfFailed((expr), #expr, __FILE__, __LINE__)

namespace d3dutil
{
    inline void ThrowIfFailed(HRESULT hr, const char* expression, const char* file, int line)
    {
        if (FAILED(hr))
        {
            char message[1024];
            sprintf_s(message, "%s\n\nHRESULT = 0x%08X\n%s(%d)", expression, static_cast<unsigned>(hr), file, line);
            throw std::runtime_error(message);
        }
    }

    // Win32 のハンドルを自動で閉じる
    struct HandleCloser
    {
        void operator()(HANDLE handle) const noexcept
        {
            if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
            {
                CloseHandle(handle);
            }
        }
    };
    using UniqueHandle = std::unique_ptr<std::remove_pointer_t<HANDLE>, HandleCloser>;

    inline D3D12_HEAP_PROPERTIES HeapProperties(D3D12_HEAP_TYPE type)
    {
        D3D12_HEAP_PROPERTIES props = {};
        props.Type = type;
        props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        props.CreationNodeMask = 1;
        props.VisibleNodeMask = 1;
        return props;
    }

    inline D3D12_RESOURCE_DESC BufferDesc(UINT64 sizeInBytes)
    {
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = sizeInBytes;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        return desc;
    }

    inline D3D12_RESOURCE_DESC Texture2DDesc(DXGI_FORMAT format, UINT width, UINT height, D3D12_RESOURCE_FLAGS flags)
    {
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width;
        desc.Height = height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = flags;
        return desc;
    }

    inline D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource,
                                                    D3D12_RESOURCE_STATES before,
                                                    D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
        barrier.Transition.pResource = resource;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        return barrier;
    }

    inline D3D12_CPU_DESCRIPTOR_HANDLE Offset(D3D12_CPU_DESCRIPTOR_HANDLE handle, UINT index, UINT increment)
    {
        handle.ptr += static_cast<SIZE_T>(index) * increment;
        return handle;
    }

    inline D3D12_GPU_DESCRIPTOR_HANDLE Offset(D3D12_GPU_DESCRIPTOR_HANDLE handle, UINT index, UINT increment)
    {
        handle.ptr += static_cast<UINT64>(index) * increment;
        return handle;
    }

    inline D3D12_RASTERIZER_DESC RasterizerDesc(D3D12_CULL_MODE cullMode)
    {
        D3D12_RASTERIZER_DESC desc = {};
        desc.FillMode = D3D12_FILL_MODE_SOLID;
        desc.CullMode = cullMode;
        desc.FrontCounterClockwise = FALSE;   // 画面上で時計回りの三角形が表面
        desc.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
        desc.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
        desc.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
        desc.DepthClipEnable = TRUE;
        desc.MultisampleEnable = FALSE;
        desc.AntialiasedLineEnable = FALSE;
        desc.ForcedSampleCount = 0;
        desc.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
        return desc;
    }

    // ブレンドなし (上書き)
    inline D3D12_BLEND_DESC OpaqueBlendDesc()
    {
        D3D12_BLEND_DESC desc = {};
        desc.AlphaToCoverageEnable = FALSE;
        desc.IndependentBlendEnable = FALSE;
        for (D3D12_RENDER_TARGET_BLEND_DESC& rt : desc.RenderTarget)
        {
            rt.BlendEnable = FALSE;
            rt.LogicOpEnable = FALSE;
            rt.SrcBlend = D3D12_BLEND_ONE;
            rt.DestBlend = D3D12_BLEND_ZERO;
            rt.BlendOp = D3D12_BLEND_OP_ADD;
            rt.SrcBlendAlpha = D3D12_BLEND_ONE;
            rt.DestBlendAlpha = D3D12_BLEND_ZERO;
            rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            rt.LogicOp = D3D12_LOGIC_OP_NOOP;
            rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        }
        return desc;
    }

    // 加算合成: 出力 = シェーダーの色 + すでに書かれている色
    inline D3D12_BLEND_DESC AdditiveBlendDesc()
    {
        D3D12_BLEND_DESC desc = OpaqueBlendDesc();
        D3D12_RENDER_TARGET_BLEND_DESC& rt = desc.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D12_BLEND_ONE;
        rt.DestBlend = D3D12_BLEND_ONE;
        rt.BlendOp = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D12_BLEND_ZERO;   // アルファは使わないので元の値を残す
        rt.DestBlendAlpha = D3D12_BLEND_ONE;
        rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        return desc;
    }

    inline D3D12_DEPTH_STENCIL_DESC DepthStencilDesc(bool depthTest, bool depthWrite, D3D12_COMPARISON_FUNC func)
    {
        D3D12_DEPTH_STENCIL_DESC desc = {};
        desc.DepthEnable = depthTest ? TRUE : FALSE;
        desc.DepthWriteMask = depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        desc.DepthFunc = func;
        desc.StencilEnable = FALSE;
        desc.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
        desc.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
        const D3D12_DEPTH_STENCILOP_DESC op = {
            D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_ALWAYS };
        desc.FrontFace = op;
        desc.BackFace = op;
        return desc;
    }

    // PIX や RenderDoc でキャプチャしたときに、描画パスに名前を付けて表示させる
    // (Metadata = 0 は「ワイド文字列」を意味する PIX のイベント形式)
    class ScopedGpuEvent
    {
    public:
        ScopedGpuEvent(ID3D12GraphicsCommandList* commandList, const wchar_t* name)
            : m_commandList(commandList)
        {
            const UINT size = static_cast<UINT>((wcslen(name) + 1) * sizeof(wchar_t));
            m_commandList->BeginEvent(0, name, size);
        }
        ~ScopedGpuEvent() { m_commandList->EndEvent(); }

        ScopedGpuEvent(const ScopedGpuEvent&) = delete;
        ScopedGpuEvent& operator=(const ScopedGpuEvent&) = delete;

    private:
        ID3D12GraphicsCommandList* m_commandList;
    };
}
