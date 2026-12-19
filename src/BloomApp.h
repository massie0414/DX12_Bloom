// =============================================================================
// BloomApp.h
//   DirectX 12 でブルームを行うレンダラー本体。
//
//   1 フレームの流れ:
//     (1) シーン描画      : 空・地面・魔法の剣・光の粒を HDR (16bit 浮動小数点) テクスチャに描く
//     (2) 輝度抽出        : しきい値を超える明るい部分だけを取り出す (1/2 解像度)
//     (3) 縮小 + ぼかし   : 1/2 → 1/4 → … → 1/64 と縮小しながら各段をガウスぼかし
//     (4) 拡大 + 加算     : 小さい段から順に拡大して 1 段大きい段へ足し込む
//     (5) 合成            : 元の画像 + ぼかした光 → トーンマッピング → 画面へ
// =============================================================================
#pragma once

#include "D3D12Util.h"
#include "SceneMesh.h"
#include "ShaderConstants.h"

#include <DirectXMath.h>

#include <string>

// コマンドライン引数で変更できる起動オプション (Main.cpp で解析)
struct AppOptions
{
    UINT width = 1280;            // クライアント領域の幅
    UINT height = 720;            // クライアント領域の高さ
    int initialMode = 0;          // 表示モード (0～4)
    float intensity = -1.0f;      // ブルームの強度 (負なら既定値)
    float threshold = -1.0f;      // 抽出しきい値 (負なら既定値)
    int levels = -1;              // 縮小の段数 (負なら既定値)
    bool useWarp = false;         // GPU の代わりにソフトウェアラスタライザー (WARP) を使う
    std::wstring capturePath;     // 指定時: アニメーション時刻を固定して描画し、PNG に保存して終了
    float captureTime = 4.0f;     // キャプチャするときのアニメーション時刻 [秒]
};

// ブルームの各段階を確認するための表示モード (数字キー 1～5)
enum DisplayMode : int
{
    DisplayMode_Final = 0,    // [1] 最終結果: 元の画像 + ぼかした光
    DisplayMode_SceneOnly,    // [2] ブルームなし: 元の画像のみ
    DisplayMode_BrightPass,   // [3] 輝度抽出: しきい値を超えた明るい部分
    DisplayMode_BloomOnly,    // [4] ぼかした光: 元の画像に加算される成分
    DisplayMode_Split,        // [5] 左右比較: 左 = ブルームなし / 右 = あり
    DisplayMode_Count
};

class BloomApp
{
public:
    BloomApp(HWND hwnd, UINT width, UINT height, const AppOptions& options);
    ~BloomApp();

    BloomApp(const BloomApp&) = delete;
    BloomApp& operator=(const BloomApp&) = delete;

    void Tick();   // 時間を進めて 1 フレーム描画する
    void OnResize(UINT width, UINT height);
    void OnKeyDown(WPARAM key);
    void OnMouseDrag(int dx, int dy);
    void OnMouseWheel(int wheelDelta);
    bool IsQuitRequested() const { return m_quitRequested; }

private:
    static constexpr UINT kFrameCount = 2;       // CPU と GPU が同時に扱うフレーム数 (ダブルバッファ)
    static constexpr UINT kMaxBloomLevels = 6;   // 縮小バッファの段数 (1/2, 1/4, ... 1/64)

    // レンダーターゲットとしてもシェーダーリソースとしても使うテクスチャ
    struct RenderTexture
    {
        ComPtr<ID3D12Resource> resource;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = {};
        D3D12_GPU_DESCRIPTOR_HANDLE srv = {};
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;   // 現在のリソースステート
        UINT width = 0;
        UINT height = 0;
    };

    // --- 初期化 ---
    void CreateDevice();
    void CreateCommandObjects();
    void CreateSwapChain();
    void CreateDescriptorHeaps();
    void CreateRootSignature();
    void CreatePipelineStates();
    void CreateFrameConstantBuffer();
    void CreateSceneGeometry();
    void CreateSizeDependentResources();
    void ReleaseSizeDependentResources();
    void CreateRenderTexture(RenderTexture& texture, const wchar_t* name, UINT width, UINT height,
                             UINT rtvIndex, UINT srvIndex, const float* clearColor);

    // --- 描画 ---
    void UpdateFrameConstants();
    void Render();
    void RenderScene();
    void RenderBloom();
    void RenderComposite(bool captureThisFrame);
    void DrawMesh(const MeshPart& part, const ObjectConstants& constants);
    void DrawFullscreen(ID3D12PipelineState* pso, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT width, UINT height,
                        const PostConstants& constants,
                        D3D12_GPU_DESCRIPTOR_HANDLE input0, D3D12_GPU_DESCRIPTOR_HANDLE input1);
    void DrawFullscreen(ID3D12PipelineState* pso, const RenderTexture& target, const PostConstants& constants,
                        D3D12_GPU_DESCRIPTOR_HANDLE input0);
    void SetViewportAndScissor(UINT width, UINT height);
    void Transition(RenderTexture& texture, D3D12_RESOURCE_STATES newState);
    PostConstants MakePostConstants() const;

    // --- CPU と GPU の同期 ---
    void WaitForGpu();
    void WaitForGpuNoThrow() noexcept;
    void MoveToNextFrame();

    // --- スクリーンショット ---
    void CopyBackBufferToReadback(ID3D12Resource* backBuffer);
    void SaveReadbackAsPng(const std::wstring& path);

    // --- その他 ---
    void ResetParameters();
    void UpdateWindowTitle();
    void ShowStatus(const std::wstring& message);
    D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle(UINT index) const;

    HWND m_hwnd = nullptr;
    UINT m_width = 0;
    UINT m_height = 0;
    bool m_minimized = false;
    AppOptions m_options;
    std::wstring m_adapterName;

    // デバイス・コマンド関連
    ComPtr<IDXGIFactory4> m_factory;
    ComPtr<ID3D12Device> m_device;
    ComPtr<ID3D12CommandQueue> m_commandQueue;
    ComPtr<ID3D12CommandAllocator> m_commandAllocators[kFrameCount];
    ComPtr<ID3D12GraphicsCommandList> m_commandList;
    ComPtr<IDXGISwapChain3> m_swapChain;
    ComPtr<ID3D12Resource> m_backBuffers[kFrameCount];
    UINT m_frameIndex = 0;

    // 同期
    ComPtr<ID3D12Fence> m_fence;
    d3dutil::UniqueHandle m_fenceEvent;
    UINT64 m_fenceValues[kFrameCount] = {};
    UINT64 m_nextFenceValue = 1;

    // ディスクリプタヒープ
    ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
    ComPtr<ID3D12DescriptorHeap> m_srvHeap;   // シェーダーから見えるヒープ (SRV)
    UINT m_rtvDescriptorSize = 0;
    UINT m_srvDescriptorSize = 0;

    // パイプライン
    ComPtr<ID3D12RootSignature> m_rootSignature;
    ComPtr<ID3D12PipelineState> m_psoSky;
    ComPtr<ID3D12PipelineState> m_psoMesh;
    ComPtr<ID3D12PipelineState> m_psoParticles;
    ComPtr<ID3D12PipelineState> m_psoBrightPass;
    ComPtr<ID3D12PipelineState> m_psoDownsample;
    ComPtr<ID3D12PipelineState> m_psoBlur;
    ComPtr<ID3D12PipelineState> m_psoUpsample;
    ComPtr<ID3D12PipelineState> m_psoComposite;

    // 定数バッファ (アップロードヒープに置き、Map したままにする)
    ComPtr<ID3D12Resource> m_frameConstantBuffer;
    uint8_t* m_frameConstantData = nullptr;

    // メッシュ
    ComPtr<ID3D12Resource> m_vertexBuffer;
    D3D12_VERTEX_BUFFER_VIEW m_vertexBufferView = {};
    SceneParts m_parts;

    // ウィンドウサイズに依存するリソース
    ComPtr<ID3D12Resource> m_depthBuffer;
    RenderTexture m_hdrScene;                    // シーンの描画先 (HDR)
    RenderTexture m_bloomA[kMaxBloomLevels];     // 各段の結果 (最終的に [0] がブルーム画像になる)
    RenderTexture m_bloomB[kMaxBloomLevels];     // 横方向ぼかしの一時バッファ

    // スクリーンショット用の読み戻しバッファ
    ComPtr<ID3D12Resource> m_readbackBuffer;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_readbackFootprint = {};

    // ブルームのパラメータ
    int m_displayMode = DisplayMode_Final;
    float m_bloomIntensity = 1.5f;
    float m_threshold = 1.0f;
    UINT m_bloomLevels = kMaxBloomLevels;

    // カメラ (注視点のまわりを回る)
    float m_cameraYaw = 0.0f;
    float m_cameraPitch = 0.0f;
    float m_cameraDistance = 0.0f;

    // 時間
    LARGE_INTEGER m_qpcFrequency = {};
    LARGE_INTEGER m_qpcLast = {};
    double m_animationTime = 0.0;
    bool m_paused = false;
    double m_fpsTimer = 0.0;
    UINT m_fpsFrames = 0;
    float m_fps = 0.0f;
    UINT64 m_frameCounter = 0;
    DirectX::XMFLOAT4X4 m_swordWorld = {};

    // 状態
    bool m_screenshotRequested = false;
    bool m_quitRequested = false;
    std::wstring m_statusMessage;
    double m_statusTimer = 0.0;
};
