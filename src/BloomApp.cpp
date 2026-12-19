// =============================================================================
// BloomApp.cpp
//   ブルームの処理の流れは RenderBloom() と RenderComposite() を見るとわかりやすい。
// =============================================================================
#include "BloomApp.h"
#include "Screenshot.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

// ビルド時に FxCompile (fxc.exe) が shaders\*.hlsl をコンパイルし、バイトコードを
// g_<ファイル名> という配列にしたヘッダーを $(IntDir)CompiledShaders\ に出力する。
#include "FullscreenVS.h"
#include "SkyPS.h"
#include "MeshVS.h"
#include "MeshPS.h"
#include "ParticleVS.h"
#include "ParticlePS.h"
#include "BrightPassPS.h"
#include "DownsamplePS.h"
#include "BlurPS.h"
#include "UpsamplePS.h"
#include "CompositePS.h"

using namespace DirectX;
using namespace d3dutil;

#define SHADER_BYTECODE(name) D3D12_SHADER_BYTECODE{ g_##name, sizeof(g_##name) }

namespace
{
    constexpr DXGI_FORMAT kBackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    // バックバッファへは sRGB のビューで書き込み、リニア → sRGB (ガンマ) 変換をハードウェアに任せる
    constexpr DXGI_FORMAT kBackBufferRtvFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    // シーンは 16bit 浮動小数点で描く。8bit (0～1) と違って 1.0 を超える「まぶしい」明るさを保持できる。
    // ブルームはこの 1.0 を超えた部分を、光のにじみとして表現する。
    constexpr DXGI_FORMAT kHdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;

    constexpr float kSceneClearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    constexpr float kBladeLength = 2.4f;
    constexpr float kCameraTargetY = 1.55f;   // カメラの注視点の高さ (剣と足元の魔法陣が両方収まる高さ)
    constexpr UINT kParticleCount = 360;
    constexpr UINT64 kCaptureFrame = 8;   // --capture のとき、何フレーム目を保存するか

    // ブルームのパラメータの既定値と範囲
    constexpr float kDefaultIntensity = 1.5f;
    constexpr float kDefaultThreshold = 1.0f;
    constexpr float kSoftKneeRatio = 0.5f;   // knee = threshold * kSoftKneeRatio
    constexpr float kMaxIntensity = 5.0f;
    constexpr float kMaxThreshold = 8.0f;

    // ルートシグネチャのパラメータ番号
    enum RootParameter : UINT
    {
        RootParam_Constants = 0,   // b0 : ルート定数 (ObjectConstants または PostConstants)
        RootParam_FrameCB,         // b1 : フレーム定数バッファ
        RootParam_Texture0,        // t0 : 入力テクスチャ
        RootParam_Texture1,        // t1 : 2 枚目の入力テクスチャ (合成パスで使うブルーム画像)
        RootParam_Count
    };
    constexpr UINT kRootConstantCount = sizeof(ObjectConstants) / 4;   // 28 個 (PostConstants もここに収まる)
    static_assert(sizeof(PostConstants) <= sizeof(ObjectConstants), "PostConstants must fit in the root constants");

    constexpr UINT AlignUp(UINT value, UINT alignment) { return (value + alignment - 1) & ~(alignment - 1); }
    constexpr UINT kFrameConstantStride =
        AlignUp(static_cast<UINT>(sizeof(FrameConstants)), D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);

    const wchar_t* const kDisplayModeNames[DisplayMode_Count] = {
        L"最終結果 (元の画像 + ぼかした光)",
        L"ブルームなし (元の画像)",
        L"輝度抽出 (しきい値を超えた部分)",
        L"ぼかした光 (加算される成分)",
        L"左右比較 (左: なし / 右: あり)",
    };

    XMFLOAT2 TexelSize(UINT width, UINT height)
    {
        return { 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height) };
    }

    float RoundToTenth(float value)
    {
        return std::round(value * 10.0f) / 10.0f;
    }

    ObjectConstants MakeObjectConstants(FXMMATRIX world, const XMFLOAT3& baseColor, const XMFLOAT3& emissive,
                                        float specularPower, float specularIntensity, SurfacePattern pattern)
    {
        ObjectConstants c = {};
        XMStoreFloat4x4(&c.world, XMMatrixTranspose(world));
        c.baseColor = { baseColor.x, baseColor.y, baseColor.z, 1.0f };
        c.emissive = { emissive.x, emissive.y, emissive.z, 0.0f };
        c.material = { specularPower, specularIntensity, static_cast<float>(pattern), 0.0f };
        return c;
    }

    std::wstring MakeScreenshotPath()
    {
        CreateDirectoryW(L"screenshots", nullptr);   // 既にあれば失敗するが問題ない
        SYSTEMTIME t = {};
        GetLocalTime(&t);
        wchar_t path[MAX_PATH];
        swprintf_s(path, L"screenshots\\bloom_%04u%02u%02u_%02u%02u%02u_%03u.png",
                   t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        return path;
    }
}

// =============================================================================
// 初期化
// =============================================================================
BloomApp::BloomApp(HWND hwnd, UINT width, UINT height, const AppOptions& options)
    : m_hwnd(hwnd)
    , m_width(std::max(width, 1u))
    , m_height(std::max(height, 1u))
    , m_options(options)
{
    ResetParameters();
    m_displayMode = std::clamp(options.initialMode, 0, DisplayMode_Count - 1);
    if (options.intensity >= 0.0f)
    {
        m_bloomIntensity = std::min(options.intensity, kMaxIntensity);
    }
    if (options.threshold >= 0.0f)
    {
        m_threshold = std::min(options.threshold, kMaxThreshold);
    }
    if (options.levels > 0)
    {
        m_bloomLevels = std::min(static_cast<UINT>(options.levels), kMaxBloomLevels);
    }

    QueryPerformanceFrequency(&m_qpcFrequency);
    QueryPerformanceCounter(&m_qpcLast);

    CreateDevice();
    CreateCommandObjects();
    CreateSwapChain();
    CreateDescriptorHeaps();
    CreateRootSignature();
    CreatePipelineStates();
    CreateFrameConstantBuffer();
    CreateSceneGeometry();
    CreateSizeDependentResources();
    UpdateWindowTitle();
}

BloomApp::~BloomApp()
{
    // GPU がまだ使っているリソースを解放しないよう、すべての処理の完了を待つ
    WaitForGpuNoThrow();
}

void BloomApp::CreateDevice()
{
    UINT factoryFlags = 0;

#if defined(_DEBUG)
    // デバッグレイヤー: API の誤った使い方を Visual Studio の出力ウィンドウに報告してくれる。
    // Windows の「グラフィックス ツール」が入っていない環境では使えないので、失敗しても続行する。
    {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
    }
#endif

    if (FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory))))
    {
        THROW_IF_FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&m_factory)));
    }

    auto tryCreateDevice = [this](IDXGIAdapter1* adapter) {
        DXGI_ADAPTER_DESC1 desc = {};
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
        {
            return false;
        }
        if (FAILED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
        {
            return false;
        }
        m_adapterName = desc.Description;
        return true;
    };

    if (!m_options.useWarp)
    {
        // 高性能な GPU から順に試す
        ComPtr<IDXGIAdapter1> adapter;
        ComPtr<IDXGIFactory6> factory6;
        if (SUCCEEDED(m_factory.As(&factory6)))
        {
            for (UINT i = 0;
                 factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                      IID_PPV_ARGS(adapter.ReleaseAndGetAddressOf())) != DXGI_ERROR_NOT_FOUND;
                 ++i)
            {
                if (tryCreateDevice(adapter.Get()))
                {
                    break;
                }
            }
        }
        else
        {
            for (UINT i = 0; m_factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND; ++i)
            {
                if (tryCreateDevice(adapter.Get()))
                {
                    break;
                }
            }
        }
    }

    if (!m_device)
    {
        // DirectX 12 対応の GPU が見つからなければ、ソフトウェア実装 (WARP) で動かす
        ComPtr<IDXGIAdapter> warp;
        THROW_IF_FAILED(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
        THROW_IF_FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
        m_adapterName = L"WARP (ソフトウェア)";
    }

#if defined(_DEBUG)
    // デバッガー接続時は、エラーが起きた場所で止める
    ComPtr<ID3D12InfoQueue> infoQueue;
    if (IsDebuggerPresent() && SUCCEEDED(m_device.As(&infoQueue)))
    {
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
        infoQueue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
    }
#endif
}

void BloomApp::CreateCommandObjects()
{
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    THROW_IF_FAILED(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)));

    // コマンドアロケーターはフレームごとに用意し、GPU が使い終わってから再利用する
    for (UINT i = 0; i < kFrameCount; ++i)
    {
        THROW_IF_FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                         IID_PPV_ARGS(&m_commandAllocators[i])));
    }
    THROW_IF_FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_commandAllocators[0].Get(),
                                                nullptr, IID_PPV_ARGS(&m_commandList)));
    THROW_IF_FAILED(m_commandList->Close());

    THROW_IF_FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
    m_fenceEvent.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!m_fenceEvent)
    {
        THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
    }
}

void BloomApp::CreateSwapChain()
{
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = m_width;
    desc.Height = m_height;
    desc.Format = kBackBufferFormat;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kFrameCount;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> swapChain;
    THROW_IF_FAILED(m_factory->CreateSwapChainForHwnd(m_commandQueue.Get(), m_hwnd, &desc, nullptr, nullptr, &swapChain));
    THROW_IF_FAILED(m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER));
    THROW_IF_FAILED(swapChain.As(&m_swapChain));
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
}

void BloomApp::CreateDescriptorHeaps()
{
    // RTV: [0, kFrameCount) バックバッファ / [kFrameCount] HDR シーン / 続いてブルーム A, B を段ごとに交互に
    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors = kFrameCount + 1 + kMaxBloomLevels * 2;
    THROW_IF_FAILED(m_device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&m_rtvHeap)));

    D3D12_DESCRIPTOR_HEAP_DESC dsvDesc = {};
    dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvDesc.NumDescriptors = 1;
    THROW_IF_FAILED(m_device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&m_dsvHeap)));

    // SRV (シェーダーから見えるヒープ): [0] HDR シーン / 続いてブルーム A, B を段ごとに交互に
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc = {};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = 1 + kMaxBloomLevels * 2;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    THROW_IF_FAILED(m_device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&m_srvHeap)));

    m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    m_srvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
}

void BloomApp::CreateRootSignature()
{
    // すべてのパスで 1 つのルートシグネチャを共有する
    //   [0] b0  ルート定数 (28 個)  : メッシュ = ObjectConstants / ポストエフェクト = PostConstants
    //   [1] b1  ルート CBV          : FrameConstants
    //   [2] t0  ディスクリプタテーブル
    //   [3] t1  ディスクリプタテーブル
    //   s0      静的サンプラー (バイリニア + クランプ)
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    for (UINT i = 0; i < 2; ++i)
    {
        ranges[i].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[i].NumDescriptors = 1;
        ranges[i].BaseShaderRegister = i;   // t0, t1
        ranges[i].RegisterSpace = 0;
        ranges[i].OffsetInDescriptorsFromTableStart = 0;
    }

    D3D12_ROOT_PARAMETER params[RootParam_Count] = {};
    params[RootParam_Constants].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[RootParam_Constants].Constants.ShaderRegister = 0;
    params[RootParam_Constants].Constants.RegisterSpace = 0;
    params[RootParam_Constants].Constants.Num32BitValues = kRootConstantCount;
    params[RootParam_Constants].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[RootParam_FrameCB].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[RootParam_FrameCB].Descriptor.ShaderRegister = 1;
    params[RootParam_FrameCB].Descriptor.RegisterSpace = 0;
    params[RootParam_FrameCB].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    for (UINT i = 0; i < 2; ++i)
    {
        D3D12_ROOT_PARAMETER& param = params[RootParam_Texture0 + i];
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &ranges[i];
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }

    D3D12_STATIC_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MipLODBias = 0.0f;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    sampler.MinLOD = 0.0f;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister = 0;
    sampler.RegisterSpace = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = RootParam_Count;
    desc.pParameters = params;
    desc.NumStaticSamplers = 1;
    desc.pStaticSamplers = &sampler;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> error;
    const HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
    if (FAILED(hr))
    {
        std::string message = "D3D12SerializeRootSignature failed";
        if (error)
        {
            message += ": ";
            message.append(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize());
        }
        throw std::runtime_error(message);
    }
    THROW_IF_FAILED(m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                                  IID_PPV_ARGS(&m_rootSignature)));
}

void BloomApp::CreatePipelineStates()
{
    struct PsoSetup
    {
        D3D12_SHADER_BYTECODE vs;
        D3D12_SHADER_BYTECODE ps;
        DXGI_FORMAT rtvFormat;
        DXGI_FORMAT dsvFormat;
        D3D12_BLEND_DESC blend;
        D3D12_DEPTH_STENCIL_DESC depth;
        D3D12_CULL_MODE cullMode;
        D3D12_INPUT_LAYOUT_DESC inputLayout;
    };

    auto createPso = [this](const PsoSetup& setup, const wchar_t* name) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = m_rootSignature.Get();
        desc.VS = setup.vs;
        desc.PS = setup.ps;
        desc.BlendState = setup.blend;
        desc.SampleMask = UINT_MAX;
        desc.RasterizerState = RasterizerDesc(setup.cullMode);
        desc.DepthStencilState = setup.depth;
        desc.InputLayout = setup.inputLayout;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = setup.rtvFormat;
        desc.DSVFormat = setup.dsvFormat;
        desc.SampleDesc.Count = 1;

        ComPtr<ID3D12PipelineState> pso;
        THROW_IF_FAILED(m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pso)));
        pso->SetName(name);
        return pso;
    };

    const D3D12_INPUT_ELEMENT_DESC meshInputElements[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    const D3D12_INPUT_LAYOUT_DESC meshLayout = { meshInputElements, _countof(meshInputElements) };
    const D3D12_INPUT_LAYOUT_DESC noLayout = { nullptr, 0 };   // 頂点バッファなし (SV_VertexID から頂点を作る)
    const D3D12_DEPTH_STENCIL_DESC noDepth = DepthStencilDesc(false, false, D3D12_COMPARISON_FUNC_ALWAYS);
    const D3D12_BLEND_DESC opaque = OpaqueBlendDesc();
    const D3D12_BLEND_DESC additive = AdditiveBlendDesc();

    // ---- シーン描画 (HDR テクスチャへ) ----
    m_psoSky = createPso({ SHADER_BYTECODE(FullscreenVS), SHADER_BYTECODE(SkyPS), kHdrFormat, kDepthFormat,
                           opaque, noDepth, D3D12_CULL_MODE_NONE, noLayout },
                         L"PSO Sky");
    m_psoMesh = createPso({ SHADER_BYTECODE(MeshVS), SHADER_BYTECODE(MeshPS), kHdrFormat, kDepthFormat,
                            opaque, DepthStencilDesc(true, true, D3D12_COMPARISON_FUNC_LESS),
                            D3D12_CULL_MODE_BACK, meshLayout },
                          L"PSO Mesh");
    // 光の粒: 加算合成。深度テストはするが、深度は書き込まない
    m_psoParticles = createPso({ SHADER_BYTECODE(ParticleVS), SHADER_BYTECODE(ParticlePS), kHdrFormat, kDepthFormat,
                                 additive, DepthStencilDesc(true, false, D3D12_COMPARISON_FUNC_LESS_EQUAL),
                                 D3D12_CULL_MODE_NONE, noLayout },
                               L"PSO Particles");

    // ---- ブルーム (全画面三角形で縮小バッファへ描く) ----
    m_psoBrightPass = createPso({ SHADER_BYTECODE(FullscreenVS), SHADER_BYTECODE(BrightPassPS), kHdrFormat,
                                  DXGI_FORMAT_UNKNOWN, opaque, noDepth, D3D12_CULL_MODE_NONE, noLayout },
                                L"PSO BrightPass");
    m_psoDownsample = createPso({ SHADER_BYTECODE(FullscreenVS), SHADER_BYTECODE(DownsamplePS), kHdrFormat,
                                  DXGI_FORMAT_UNKNOWN, opaque, noDepth, D3D12_CULL_MODE_NONE, noLayout },
                                L"PSO Downsample");
    m_psoBlur = createPso({ SHADER_BYTECODE(FullscreenVS), SHADER_BYTECODE(BlurPS), kHdrFormat,
                            DXGI_FORMAT_UNKNOWN, opaque, noDepth, D3D12_CULL_MODE_NONE, noLayout },
                          L"PSO Blur");
    // 拡大した光を 1 段大きいバッファへ「加算」で書き込む
    m_psoUpsample = createPso({ SHADER_BYTECODE(FullscreenVS), SHADER_BYTECODE(UpsamplePS), kHdrFormat,
                                DXGI_FORMAT_UNKNOWN, additive, noDepth, D3D12_CULL_MODE_NONE, noLayout },
                              L"PSO Upsample");

    // ---- 最終合成 (バックバッファへ) ----
    m_psoComposite = createPso({ SHADER_BYTECODE(FullscreenVS), SHADER_BYTECODE(CompositePS), kBackBufferRtvFormat,
                                 DXGI_FORMAT_UNKNOWN, opaque, noDepth, D3D12_CULL_MODE_NONE, noLayout },
                               L"PSO Composite");
}

void BloomApp::CreateFrameConstantBuffer()
{
    // フレームごとに別の領域を使う (GPU が読んでいる最中の領域を CPU が書き換えないように)
    const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    const D3D12_RESOURCE_DESC desc = BufferDesc(static_cast<UINT64>(kFrameConstantStride) * kFrameCount);
    THROW_IF_FAILED(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                      D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                      IID_PPV_ARGS(&m_frameConstantBuffer)));
    m_frameConstantBuffer->SetName(L"Frame Constants");

    const D3D12_RANGE noRead = { 0, 0 };
    THROW_IF_FAILED(m_frameConstantBuffer->Map(0, &noRead, reinterpret_cast<void**>(&m_frameConstantData)));
}

void BloomApp::CreateSceneGeometry()
{
    const SceneMeshData mesh = BuildSceneMesh(kBladeLength);
    m_parts = mesh.parts;
    const UINT64 size = static_cast<UINT64>(mesh.vertices.size()) * sizeof(MeshVertex);

    // GPU 専用メモリ (デフォルトヒープ) に頂点バッファを作る
    const D3D12_HEAP_PROPERTIES defaultHeap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_RESOURCE_DESC desc = BufferDesc(size);
    THROW_IF_FAILED(m_device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                      D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                      IID_PPV_ARGS(&m_vertexBuffer)));
    m_vertexBuffer->SetName(L"Scene Vertex Buffer");

    // CPU から書けるアップロードヒープに一度コピーし、そこから GPU でコピーする
    ComPtr<ID3D12Resource> upload;
    const D3D12_HEAP_PROPERTIES uploadHeap = HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
    THROW_IF_FAILED(m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                      D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                      IID_PPV_ARGS(&upload)));
    void* mapped = nullptr;
    const D3D12_RANGE noRead = { 0, 0 };
    THROW_IF_FAILED(upload->Map(0, &noRead, &mapped));
    std::memcpy(mapped, mesh.vertices.data(), static_cast<size_t>(size));
    upload->Unmap(0, nullptr);

    THROW_IF_FAILED(m_commandAllocators[m_frameIndex]->Reset());
    THROW_IF_FAILED(m_commandList->Reset(m_commandAllocators[m_frameIndex].Get(), nullptr));
    const D3D12_RESOURCE_BARRIER toCopyDest =
        TransitionBarrier(m_vertexBuffer.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    m_commandList->ResourceBarrier(1, &toCopyDest);
    m_commandList->CopyBufferRegion(m_vertexBuffer.Get(), 0, upload.Get(), 0, size);
    const D3D12_RESOURCE_BARRIER toVertexBuffer = TransitionBarrier(
        m_vertexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
    m_commandList->ResourceBarrier(1, &toVertexBuffer);
    THROW_IF_FAILED(m_commandList->Close());

    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(1, lists);
    WaitForGpu();   // コピーが終わるまで upload を解放しない

    m_vertexBufferView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
    m_vertexBufferView.SizeInBytes = static_cast<UINT>(size);
    m_vertexBufferView.StrideInBytes = sizeof(MeshVertex);
}

void BloomApp::CreateSizeDependentResources()
{
    // バックバッファ (sRGB のビューで書き込む)
    for (UINT i = 0; i < kFrameCount; ++i)
    {
        THROW_IF_FAILED(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_backBuffers[i])));
        D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
        rtvDesc.Format = kBackBufferRtvFormat;
        rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        m_device->CreateRenderTargetView(m_backBuffers[i].Get(), &rtvDesc, RtvHandle(i));

        wchar_t name[32];
        swprintf_s(name, L"Back Buffer %u", i);
        m_backBuffers[i]->SetName(name);
    }

    // 深度バッファ
    {
        const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
        const D3D12_RESOURCE_DESC desc = Texture2DDesc(
            kDepthFormat, m_width, m_height,
            D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL | D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE);
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = kDepthFormat;
        clear.DepthStencil.Depth = 1.0f;
        THROW_IF_FAILED(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                          D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                                          IID_PPV_ARGS(&m_depthBuffer)));
        m_depthBuffer->SetName(L"Depth Buffer");

        D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
        dsvDesc.Format = kDepthFormat;
        dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        m_device->CreateDepthStencilView(m_depthBuffer.Get(), &dsvDesc, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
    }

    // シーンの描画先 (HDR)
    CreateRenderTexture(m_hdrScene, L"HDR Scene", m_width, m_height, kFrameCount, 0, kSceneClearColor);

    // ブルーム用の縮小バッファ: 1/2, 1/4, 1/8, ... と半分ずつ小さくしていく
    UINT width = m_width;
    UINT height = m_height;
    for (UINT i = 0; i < kMaxBloomLevels; ++i)
    {
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);

        wchar_t nameA[64];
        wchar_t nameB[64];
        swprintf_s(nameA, L"Bloom A[%u] %ux%u", i, width, height);
        swprintf_s(nameB, L"Bloom B[%u] %ux%u", i, width, height);
        CreateRenderTexture(m_bloomA[i], nameA, width, height, kFrameCount + 1 + i * 2, 1 + i * 2, nullptr);
        CreateRenderTexture(m_bloomB[i], nameB, width, height, kFrameCount + 2 + i * 2, 2 + i * 2, nullptr);
    }
}

void BloomApp::ReleaseSizeDependentResources()
{
    for (ComPtr<ID3D12Resource>& backBuffer : m_backBuffers)
    {
        backBuffer.Reset();
    }
    m_depthBuffer.Reset();
    m_hdrScene = RenderTexture{};
    for (UINT i = 0; i < kMaxBloomLevels; ++i)
    {
        m_bloomA[i] = RenderTexture{};
        m_bloomB[i] = RenderTexture{};
    }
}

void BloomApp::CreateRenderTexture(RenderTexture& texture, const wchar_t* name, UINT width, UINT height,
                                   UINT rtvIndex, UINT srvIndex, const float* clearColor)
{
    texture = RenderTexture{};
    texture.width = width;
    texture.height = height;
    texture.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    const D3D12_RESOURCE_DESC desc = Texture2DDesc(kHdrFormat, width, height, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    D3D12_CLEAR_VALUE clear = {};
    if (clearColor != nullptr)
    {
        clear.Format = kHdrFormat;
        std::memcpy(clear.Color, clearColor, sizeof(clear.Color));
    }
    THROW_IF_FAILED(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, texture.state,
                                                      clearColor != nullptr ? &clear : nullptr,
                                                      IID_PPV_ARGS(&texture.resource)));
    texture.resource->SetName(name);

    texture.rtv = RtvHandle(rtvIndex);
    m_device->CreateRenderTargetView(texture.resource.Get(), nullptr, texture.rtv);

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = kHdrFormat;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = 1;
    m_device->CreateShaderResourceView(
        texture.resource.Get(), &srvDesc,
        Offset(m_srvHeap->GetCPUDescriptorHandleForHeapStart(), srvIndex, m_srvDescriptorSize));
    texture.srv = Offset(m_srvHeap->GetGPUDescriptorHandleForHeapStart(), srvIndex, m_srvDescriptorSize);
}

D3D12_CPU_DESCRIPTOR_HANDLE BloomApp::RtvHandle(UINT index) const
{
    return Offset(m_rtvHeap->GetCPUDescriptorHandleForHeapStart(), index, m_rtvDescriptorSize);
}

// =============================================================================
// 毎フレームの処理
// =============================================================================
void BloomApp::Tick()
{
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    const double delta = std::min(
        static_cast<double>(now.QuadPart - m_qpcLast.QuadPart) / static_cast<double>(m_qpcFrequency.QuadPart), 0.1);
    m_qpcLast = now;

    if (!m_options.capturePath.empty())
    {
        m_animationTime = m_options.captureTime;   // キャプチャ時は時刻を固定し、毎回同じ絵にする
    }
    else if (!m_paused)
    {
        m_animationTime += delta;
    }

    // FPS をタイトルバーに表示する
    m_fpsTimer += delta;
    ++m_fpsFrames;
    if (m_fpsTimer >= 0.5)
    {
        m_fps = static_cast<float>(m_fpsFrames / m_fpsTimer);
        m_fpsTimer = 0.0;
        m_fpsFrames = 0;
        UpdateWindowTitle();
    }
    if (m_statusTimer > 0.0)
    {
        m_statusTimer -= delta;
        if (m_statusTimer <= 0.0)
        {
            m_statusMessage.clear();
            UpdateWindowTitle();
        }
    }

    if (m_minimized)
    {
        Sleep(16);   // 最小化中は描画しない
        return;
    }
    Render();
}

void BloomApp::UpdateFrameConstants()
{
    const float t = static_cast<float>(m_animationTime);

    // 剣: ゆっくり回転しながら上下にふわふわ浮かぶ
    const float bob = 0.06f * std::sin(t * 1.3f);
    const XMMATRIX sword = XMMatrixRotationY(t * 0.35f) * XMMatrixTranslation(0.0f, 0.95f + bob, 0.0f);
    XMStoreFloat4x4(&m_swordWorld, sword);

    // カメラ: 注視点のまわりを回る
    const XMVECTOR target = XMVectorSet(0.0f, kCameraTargetY, 0.0f, 1.0f);
    const float cosPitch = std::cos(m_cameraPitch);
    const XMVECTOR offset = XMVectorSet(std::sin(m_cameraYaw) * cosPitch, std::sin(m_cameraPitch),
                                        std::cos(m_cameraYaw) * cosPitch, 0.0f);
    const XMVECTOR eye = XMVectorAdd(target, XMVectorScale(offset, m_cameraDistance));
    const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
    const XMMATRIX view = XMMatrixLookAtLH(eye, target, up);
    const float aspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f), aspect, 0.1f, 500.0f);
    const XMMATRIX viewProj = XMMatrixMultiply(view, proj);

    const XMVECTOR forward = XMVector3Normalize(XMVectorSubtract(target, eye));
    const XMVECTOR right = XMVector3Normalize(XMVector3Cross(up, forward));
    const XMVECTOR cameraUp = XMVector3Cross(forward, right);

    FrameConstants frame = {};
    XMStoreFloat4x4(&frame.viewProj, XMMatrixTranspose(viewProj));
    XMStoreFloat4x4(&frame.invViewProj, XMMatrixTranspose(XMMatrixInverse(nullptr, viewProj)));
    XMStoreFloat4x4(&frame.swordWorld, XMMatrixTranspose(sword));
    XMStoreFloat3(&frame.cameraPos, eye);
    frame.time = t;
    XMStoreFloat3(&frame.cameraRight, right);
    frame.glowPulse = 1.0f + 0.12f * std::sin(t * 2.3f);
    XMStoreFloat3(&frame.cameraUp, cameraUp);
    frame.bladeLength = kBladeLength;
    XMStoreFloat3(&frame.bladeBase, XMVector3TransformCoord(XMVectorZero(), sword));
    XMStoreFloat3(&frame.bladeTip, XMVector3TransformCoord(XMVectorSet(0.0f, kBladeLength, 0.0f, 1.0f), sword));
    frame.bladeLightColor = XMFLOAT3(0.8f, 2.6f, 6.5f);

    std::memcpy(m_frameConstantData + static_cast<size_t>(m_frameIndex) * kFrameConstantStride, &frame, sizeof(frame));
}

void BloomApp::Render()
{
    const bool autoCapture = !m_options.capturePath.empty() && m_frameCounter == kCaptureFrame;
    const bool captureThisFrame = autoCapture || m_screenshotRequested;

    UpdateFrameConstants();

    // このフレームのコマンドアロケーターは MoveToNextFrame() で GPU の完了を確認済み
    ID3D12CommandAllocator* allocator = m_commandAllocators[m_frameIndex].Get();
    THROW_IF_FAILED(allocator->Reset());
    THROW_IF_FAILED(m_commandList->Reset(allocator, nullptr));

    ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
    m_commandList->SetDescriptorHeaps(1, heaps);
    m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    m_commandList->SetGraphicsRootConstantBufferView(
        RootParam_FrameCB,
        m_frameConstantBuffer->GetGPUVirtualAddress() + static_cast<UINT64>(m_frameIndex) * kFrameConstantStride);
    m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    RenderScene();                       // (1) シーンを HDR で描く
    RenderBloom();                       // (2)～(4) 明るい部分を取り出してぼかす
    RenderComposite(captureThisFrame);   // (5) 元の画像に加算して画面へ

    THROW_IF_FAILED(m_commandList->Close());
    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(1, lists);

    const HRESULT presentResult = m_swapChain->Present(1, 0);
    if (presentResult == DXGI_ERROR_DEVICE_REMOVED || presentResult == DXGI_ERROR_DEVICE_RESET)
    {
        char message[128];
        sprintf_s(message, "GPU デバイスが失われました (reason = 0x%08X)",
                  static_cast<unsigned>(m_device->GetDeviceRemovedReason()));
        throw std::runtime_error(message);
    }
    THROW_IF_FAILED(presentResult);

    if (captureThisFrame)
    {
        WaitForGpu();   // 読み戻しバッファへのコピー完了を待つ
        m_screenshotRequested = false;
        if (autoCapture)
        {
            SaveReadbackAsPng(m_options.capturePath);
            m_quitRequested = true;
        }
        else
        {
            const std::wstring path = MakeScreenshotPath();
            try
            {
                SaveReadbackAsPng(path);
                ShowStatus(L"保存しました: " + path);
            }
            catch (const std::exception&)
            {
                ShowStatus(L"スクリーンショットの保存に失敗しました");
            }
        }
    }

    MoveToNextFrame();
    ++m_frameCounter;
}

// (1) シーン描画: 空 → 地面と剣 → 光の粒 の順に HDR テクスチャへ描く
void BloomApp::RenderScene()
{
    ScopedGpuEvent event(m_commandList.Get(), L"Scene (HDR)");

    Transition(m_hdrScene, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
    m_commandList->OMSetRenderTargets(1, &m_hdrScene.rtv, FALSE, &dsv);
    m_commandList->ClearRenderTargetView(m_hdrScene.rtv, kSceneClearColor, 0, nullptr);
    m_commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    SetViewportAndScissor(m_width, m_height);

    // 夜空 (全画面三角形)
    m_commandList->SetPipelineState(m_psoSky.Get());
    m_commandList->DrawInstanced(3, 1, 0, 0);

    // 地面と剣
    m_commandList->SetPipelineState(m_psoMesh.Get());
    m_commandList->IASetVertexBuffers(0, 1, &m_vertexBufferView);

    const XMMATRIX sword = XMLoadFloat4x4(&m_swordWorld);
    const XMFLOAT3 noEmission = { 0.0f, 0.0f, 0.0f };
    const XMFLOAT3 gold = { 0.85f, 0.62f, 0.25f };

    // 地面: 暗い石畳 + 魔法陣 (発光色)
    DrawMesh(m_parts.ground, MakeObjectConstants(XMMatrixIdentity(), { 0.07f, 0.07f, 0.075f }, { 0.18f, 0.65f, 1.7f },
                                                 16.0f, 0.04f, SurfacePattern_Ground));
    // 刃: 青白く発光する。値が 1.0 を大きく超えるので、ブルームで刃の輪郭の外まで光がにじむ
    DrawMesh(m_parts.blade, MakeObjectConstants(sword, { 0.55f, 0.62f, 0.70f }, { 0.25f, 1.05f, 3.0f },
                                                64.0f, 0.6f, SurfacePattern_Blade));
    // つば・柄頭: 金の金属
    DrawMesh(m_parts.guard, MakeObjectConstants(sword, gold, noEmission, 48.0f, 0.9f, SurfacePattern_None));
    DrawMesh(m_parts.pommel, MakeObjectConstants(sword, gold, noEmission, 48.0f, 0.9f, SurfacePattern_None));
    // 柄: 革
    DrawMesh(m_parts.grip, MakeObjectConstants(sword, { 0.12f, 0.06f, 0.04f }, noEmission, 8.0f, 0.05f,
                                               SurfacePattern_None));
    // 宝石: マゼンタに発光
    DrawMesh(m_parts.gem, MakeObjectConstants(sword, { 0.5f, 0.1f, 0.3f }, { 2.6f, 0.25f, 1.4f }, 96.0f, 1.0f,
                                              SurfacePattern_Gem));

    // 刃のまわりを舞う光の粒 (頂点シェーダーだけで位置を計算する)
    m_commandList->SetPipelineState(m_psoParticles.Get());
    m_commandList->DrawInstanced(6, kParticleCount, 0, 0);
}

// (2)～(4) ブルーム本体
void BloomApp::RenderBloom()
{
    ScopedGpuEvent event(m_commandList.Get(), L"Bloom");

    Transition(m_hdrScene, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    PostConstants constants = MakePostConstants();

    // (2) 輝度抽出: HDR シーンから、しきい値を超える明るい部分だけを 1/2 解像度で取り出す
    {
        ScopedGpuEvent pass(m_commandList.Get(), L"Bright Pass");
        constants.srcTexelSize = TexelSize(m_width, m_height);
        Transition(m_bloomA[0], D3D12_RESOURCE_STATE_RENDER_TARGET);
        DrawFullscreen(m_psoBrightPass.Get(), m_bloomA[0], constants, m_hdrScene.srv);
        Transition(m_bloomA[0], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    // (3) 縮小 + ぼかし: 段ごとに半分の大きさへ縮小し、横 → 縦の 2 回に分けてガウスぼかしをかける。
    //     小さい段ほど 1 テクセルが画面上で大きいので、同じぼかしでも広い範囲に光が広がる。
    for (UINT i = 0; i < m_bloomLevels; ++i)
    {
        ScopedGpuEvent pass(m_commandList.Get(), L"Downsample + Blur");
        if (i > 0)
        {
            constants.srcTexelSize = TexelSize(m_bloomA[i - 1].width, m_bloomA[i - 1].height);
            Transition(m_bloomA[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
            DrawFullscreen(m_psoDownsample.Get(), m_bloomA[i], constants, m_bloomA[i - 1].srv);
            Transition(m_bloomA[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }

        constants.srcTexelSize = TexelSize(m_bloomA[i].width, m_bloomA[i].height);

        // 横方向: A → B
        constants.blurDirection = { 1.0f, 0.0f };
        Transition(m_bloomB[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
        DrawFullscreen(m_psoBlur.Get(), m_bloomB[i], constants, m_bloomA[i].srv);
        Transition(m_bloomB[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

        // 縦方向: B → A
        constants.blurDirection = { 0.0f, 1.0f };
        Transition(m_bloomA[i], D3D12_RESOURCE_STATE_RENDER_TARGET);
        DrawFullscreen(m_psoBlur.Get(), m_bloomA[i], constants, m_bloomB[i].srv);
        Transition(m_bloomA[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    // (4) 拡大 + 加算: いちばん小さい段から順に拡大し、1 段大きい段へ足し込んでいく。
    //     最後に m_bloomA[0] に「狭いにじみ ＋ 広いにじみ」がすべて重なった光の画像ができる。
    for (UINT i = m_bloomLevels - 1; i > 0; --i)
    {
        ScopedGpuEvent pass(m_commandList.Get(), L"Upsample + Accumulate");
        constants.srcTexelSize = TexelSize(m_bloomA[i].width, m_bloomA[i].height);
        Transition(m_bloomA[i - 1], D3D12_RESOURCE_STATE_RENDER_TARGET);
        DrawFullscreen(m_psoUpsample.Get(), m_bloomA[i - 1], constants, m_bloomA[i].srv);
        Transition(m_bloomA[i - 1], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
}

// (5) 合成: 元の HDR 画像 + ぼかした光 → トーンマッピング → バックバッファ
void BloomApp::RenderComposite(bool captureThisFrame)
{
    ScopedGpuEvent event(m_commandList.Get(), L"Composite + Tonemap");

    ID3D12Resource* backBuffer = m_backBuffers[m_frameIndex].Get();
    const D3D12_RESOURCE_BARRIER toRenderTarget =
        TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    m_commandList->ResourceBarrier(1, &toRenderTarget);

    PostConstants constants = MakePostConstants();
    constants.srcTexelSize = TexelSize(m_width, m_height);
    constants.bloomTexelSize = TexelSize(m_bloomA[0].width, m_bloomA[0].height);
    DrawFullscreen(m_psoComposite.Get(), RtvHandle(m_frameIndex), m_width, m_height, constants, m_hdrScene.srv,
                   m_bloomA[0].srv);

    if (captureThisFrame)
    {
        const D3D12_RESOURCE_BARRIER toCopySource =
            TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        m_commandList->ResourceBarrier(1, &toCopySource);
        CopyBackBufferToReadback(backBuffer);
        const D3D12_RESOURCE_BARRIER toPresent =
            TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
        m_commandList->ResourceBarrier(1, &toPresent);
    }
    else
    {
        const D3D12_RESOURCE_BARRIER toPresent =
            TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        m_commandList->ResourceBarrier(1, &toPresent);
    }
}

void BloomApp::DrawMesh(const MeshPart& part, const ObjectConstants& constants)
{
    m_commandList->SetGraphicsRoot32BitConstants(RootParam_Constants, sizeof(ObjectConstants) / 4, &constants, 0);
    m_commandList->DrawInstanced(part.vertexCount, 1, part.vertexStart, 0);
}

void BloomApp::DrawFullscreen(ID3D12PipelineState* pso, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT width, UINT height,
                              const PostConstants& constants,
                              D3D12_GPU_DESCRIPTOR_HANDLE input0, D3D12_GPU_DESCRIPTOR_HANDLE input1)
{
    m_commandList->SetPipelineState(pso);
    m_commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    SetViewportAndScissor(width, height);
    m_commandList->SetGraphicsRoot32BitConstants(RootParam_Constants, sizeof(PostConstants) / 4, &constants, 0);
    m_commandList->SetGraphicsRootDescriptorTable(RootParam_Texture0, input0);
    m_commandList->SetGraphicsRootDescriptorTable(RootParam_Texture1, input1);
    m_commandList->DrawInstanced(3, 1, 0, 0);   // 画面全体を覆う三角形 1 枚
}

void BloomApp::DrawFullscreen(ID3D12PipelineState* pso, const RenderTexture& target, const PostConstants& constants,
                              D3D12_GPU_DESCRIPTOR_HANDLE input0)
{
    DrawFullscreen(pso, target.rtv, target.width, target.height, constants, input0, input0);
}

void BloomApp::SetViewportAndScissor(UINT width, UINT height)
{
    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f };
    const D3D12_RECT scissor = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
    m_commandList->RSSetViewports(1, &viewport);
    m_commandList->RSSetScissorRects(1, &scissor);
}

void BloomApp::Transition(RenderTexture& texture, D3D12_RESOURCE_STATES newState)
{
    if (texture.state == newState)
    {
        return;
    }
    const D3D12_RESOURCE_BARRIER barrier = TransitionBarrier(texture.resource.Get(), texture.state, newState);
    m_commandList->ResourceBarrier(1, &barrier);
    texture.state = newState;
}

PostConstants BloomApp::MakePostConstants() const
{
    PostConstants constants = {};
    constants.threshold = m_threshold;
    constants.knee = m_threshold * kSoftKneeRatio;
    // 段数ぶん足し合わせているので、段数で割って明るさをそろえてから強度を掛ける
    constants.bloomScale = m_bloomIntensity / static_cast<float>(m_bloomLevels);
    constants.exposure = 1.0f;
    constants.displayMode = static_cast<uint32_t>(m_displayMode);
    constants.splitPosition = 0.5f;
    return constants;
}

// =============================================================================
// CPU と GPU の同期
// =============================================================================
void BloomApp::WaitForGpu()
{
    const UINT64 value = m_nextFenceValue++;
    THROW_IF_FAILED(m_commandQueue->Signal(m_fence.Get(), value));
    THROW_IF_FAILED(m_fence->SetEventOnCompletion(value, m_fenceEvent.get()));
    WaitForSingleObject(m_fenceEvent.get(), INFINITE);
}

void BloomApp::WaitForGpuNoThrow() noexcept
{
    if (!m_commandQueue || !m_fence || !m_fenceEvent)
    {
        return;
    }
    const UINT64 value = m_nextFenceValue++;
    if (SUCCEEDED(m_commandQueue->Signal(m_fence.Get(), value)) &&
        SUCCEEDED(m_fence->SetEventOnCompletion(value, m_fenceEvent.get())))
    {
        WaitForSingleObject(m_fenceEvent.get(), 5000);
    }
}

void BloomApp::MoveToNextFrame()
{
    // 今のフレームのコマンドが終わったら fence が value になるよう予約する
    const UINT64 value = m_nextFenceValue++;
    THROW_IF_FAILED(m_commandQueue->Signal(m_fence.Get(), value));
    m_fenceValues[m_frameIndex] = value;

    // 次に使うバックバッファ (とコマンドアロケーター・定数バッファ領域) を GPU が使い終わるまで待つ
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
    if (m_fence->GetCompletedValue() < m_fenceValues[m_frameIndex])
    {
        THROW_IF_FAILED(m_fence->SetEventOnCompletion(m_fenceValues[m_frameIndex], m_fenceEvent.get()));
        WaitForSingleObject(m_fenceEvent.get(), INFINITE);
    }
}

// =============================================================================
// スクリーンショット
// =============================================================================
void BloomApp::CopyBackBufferToReadback(ID3D12Resource* backBuffer)
{
    const D3D12_RESOURCE_DESC desc = backBuffer->GetDesc();
    UINT64 totalBytes = 0;
    m_device->GetCopyableFootprints(&desc, 0, 1, 0, &m_readbackFootprint, nullptr, nullptr, &totalBytes);

    if (!m_readbackBuffer || m_readbackBuffer->GetDesc().Width < totalBytes)
    {
        m_readbackBuffer.Reset();
        const D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_READBACK);
        const D3D12_RESOURCE_DESC bufferDesc = BufferDesc(totalBytes);
        THROW_IF_FAILED(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                                                          D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                          IID_PPV_ARGS(&m_readbackBuffer)));
        m_readbackBuffer->SetName(L"Screenshot Readback");
    }

    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = m_readbackBuffer.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = m_readbackFootprint;

    D3D12_TEXTURE_COPY_LOCATION src = {};
    src.pResource = backBuffer;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;

    m_commandList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
}

void BloomApp::SaveReadbackAsPng(const std::wstring& path)
{
    const D3D12_SUBRESOURCE_FOOTPRINT& footprint = m_readbackFootprint.Footprint;
    const D3D12_RANGE readRange = { 0, static_cast<SIZE_T>(footprint.RowPitch) * footprint.Height };
    void* data = nullptr;
    THROW_IF_FAILED(m_readbackBuffer->Map(0, &readRange, &data));

    const D3D12_RANGE noWrite = { 0, 0 };
    try
    {
        // バックバッファは sRGB で書き込まれているので、そのまま PNG にすれば見たままの色になる
        SavePngRgba8(path, footprint.Width, footprint.Height, footprint.RowPitch, static_cast<const uint8_t*>(data));
    }
    catch (...)
    {
        m_readbackBuffer->Unmap(0, &noWrite);
        throw;
    }
    m_readbackBuffer->Unmap(0, &noWrite);
}

// =============================================================================
// 入力・ウィンドウ
// =============================================================================
void BloomApp::OnResize(UINT width, UINT height)
{
    if (width == 0 || height == 0)
    {
        m_minimized = true;
        return;
    }
    m_minimized = false;
    if (width == m_width && height == m_height)
    {
        return;
    }

    // スワップチェーンのバッファを作り直す前に、GPU の処理完了を待って参照をすべて手放す
    WaitForGpu();
    ReleaseSizeDependentResources();

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    THROW_IF_FAILED(m_swapChain->GetDesc1(&desc));
    THROW_IF_FAILED(m_swapChain->ResizeBuffers(kFrameCount, width, height, desc.Format, desc.Flags));
    m_width = width;
    m_height = height;
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

    CreateSizeDependentResources();
}

void BloomApp::OnKeyDown(WPARAM key)
{
    switch (key)
    {
    case '1': case '2': case '3': case '4': case '5':
        m_displayMode = static_cast<int>(key - '1');
        break;
    case VK_NUMPAD1: case VK_NUMPAD2: case VK_NUMPAD3: case VK_NUMPAD4: case VK_NUMPAD5:
        m_displayMode = static_cast<int>(key - VK_NUMPAD1);
        break;
    case VK_UP:
        m_bloomIntensity = std::min(RoundToTenth(m_bloomIntensity + 0.1f), kMaxIntensity);
        break;
    case VK_DOWN:
        m_bloomIntensity = std::max(RoundToTenth(m_bloomIntensity - 0.1f), 0.0f);
        break;
    case VK_RIGHT:
        m_threshold = std::min(RoundToTenth(m_threshold + 0.1f), kMaxThreshold);
        break;
    case VK_LEFT:
        m_threshold = std::max(RoundToTenth(m_threshold - 0.1f), 0.0f);
        break;
    case VK_PRIOR:   // Page Up
        m_bloomLevels = std::min(m_bloomLevels + 1, kMaxBloomLevels);
        break;
    case VK_NEXT:    // Page Down
        m_bloomLevels = std::max(m_bloomLevels - 1, 1u);
        break;
    case VK_SPACE:
        m_paused = !m_paused;
        break;
    case 'R':
        ResetParameters();
        break;
    case 'P':
        m_screenshotRequested = true;
        break;
    default:
        return;
    }
    UpdateWindowTitle();
}

void BloomApp::OnMouseDrag(int dx, int dy)
{
    m_cameraYaw += static_cast<float>(dx) * 0.008f;
    m_cameraPitch = std::clamp(m_cameraPitch + static_cast<float>(dy) * 0.006f, -0.10f, 1.2f);
}

void BloomApp::OnMouseWheel(int wheelDelta)
{
    const float steps = static_cast<float>(wheelDelta) / static_cast<float>(WHEEL_DELTA);
    m_cameraDistance = std::clamp(m_cameraDistance * std::pow(0.9f, steps), 3.0f, 15.0f);
}

void BloomApp::ResetParameters()
{
    m_bloomIntensity = kDefaultIntensity;
    m_threshold = kDefaultThreshold;
    m_bloomLevels = kMaxBloomLevels;
    m_cameraYaw = 0.6f;
    m_cameraPitch = 0.15f;
    m_cameraDistance = 6.0f;
}

void BloomApp::ShowStatus(const std::wstring& message)
{
    m_statusMessage = message;
    m_statusTimer = 3.0;
    UpdateWindowTitle();
}

void BloomApp::UpdateWindowTitle()
{
    wchar_t text[512];
    swprintf_s(text, L"DX12 Bloom  |  [%d] %s  |  強度 %.1f  しきい値 %.1f  段数 %u  |  %.0f FPS  |  %s",
               m_displayMode + 1, kDisplayModeNames[m_displayMode], m_bloomIntensity, m_threshold, m_bloomLevels,
               m_fps, m_adapterName.c_str());

    std::wstring title = text;
    if (m_paused)
    {
        title += L"  |  一時停止中";
    }
    if (!m_statusMessage.empty())
    {
        title += L"  |  " + m_statusMessage;
    }
    SetWindowTextW(m_hwnd, title.c_str());
}
