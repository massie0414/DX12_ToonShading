// ---------------------------------------------------------------------------
// main.cpp - DirectX 12 トゥーンシェーディング サンプル
//
//   ・セルシェーディング (陰影の段階化 + 二値ハイライト + リムライト)
//   ・背面法 (Inverted Hull) による輪郭線
//
// 操作:
//   左ドラッグ      カメラ回転
//   ホイール        ズーム
//   ↑ / ↓          陰影の段階数を増減 (2〜8)
//   ← / →          輪郭線の太さを増減
//   O              輪郭線の ON / OFF
//   Space          アニメーションの一時停止 / 再開
//   Esc            終了
// ---------------------------------------------------------------------------
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>

#include <d3d12.h>
#include <dxgi1_6.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "Mesh.h"

// ビルド時に FXC でコンパイルされたシェーダーバイトコード ($(IntDir) に生成)
#include "ToonVS.h"
#include "ToonPS.h"
#include "OutlineVS.h"
#include "OutlinePS.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
// ===========================================================================
// 定数
// ===========================================================================
constexpr UINT        kFrameCount        = 2;      // ダブルバッファリング
constexpr UINT        kMaxDrawsPerFrame  = 16;     // 1 フレームで使う定数バッファのスロット数
constexpr UINT        kConstantStride    = 256;    // CBV は 256 バイト境界に配置する必要がある
constexpr DXGI_FORMAT kBackBufferFormat  = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kDepthFormat       = DXGI_FORMAT_D32_FLOAT;
constexpr wchar_t     kWindowClassName[] = L"DX12ToonShadingWindow";

// ===========================================================================
// エラー処理
// ===========================================================================
void ThrowIfFailed(HRESULT hr, const char* what)
{
    if (FAILED(hr))
    {
        char buffer[256];
        std::snprintf(buffer, sizeof(buffer), "%s failed (HRESULT = 0x%08X)", what, static_cast<unsigned>(hr));
        throw std::runtime_error(buffer);
    }
}
#define CHECK(expr) ThrowIfFailed((expr), #expr)

// ===========================================================================
// 定数バッファ (Common.hlsli とレイアウトを一致させる)
// ===========================================================================
struct SceneConstants
{
    XMFLOAT4X4 viewProj;
    XMFLOAT3   lightDir;      float time;
    XMFLOAT3   cameraPos;     float bands;
    XMFLOAT4   lightColor;
    XMFLOAT4   ambientColor;
    XMFLOAT4   outlineColor;
    XMFLOAT2   screenSize;    float outlineWidth;  float specularSize;
    float      rimThreshold;  float rimStrength;   float pad[2];
};
static_assert(sizeof(SceneConstants) <= kConstantStride, "SceneConstants is too large");

struct ObjectConstants
{
    XMFLOAT4X4 world;
    XMFLOAT4X4 worldInvTranspose;
    XMFLOAT4   baseColor;
    XMFLOAT4   shadeColor;
    float      outlineScale;  float specularScale;  float rimScale;  float pad;
};
static_assert(sizeof(ObjectConstants) <= kConstantStride, "ObjectConstants is too large");

// ===========================================================================
// GPU 上のメッシュ
// ===========================================================================
struct GpuMesh
{
    ComPtr<ID3D12Resource>   vertexBuffer;
    ComPtr<ID3D12Resource>   indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    D3D12_INDEX_BUFFER_VIEW  ibv{};
    UINT                     indexCount = 0;
};

// シーン内のオブジェクト
struct SceneObject
{
    const GpuMesh* mesh = nullptr;
    XMFLOAT3       position{};
    float          scale        = 1.0f;
    XMFLOAT3       spinAxis{ 0.0f, 1.0f, 0.0f };
    float          spinSpeed    = 0.0f;   // [rad/s]
    XMFLOAT4       baseColor{};
    XMFLOAT4       shadeColor{};
    float          outlineScale  = 1.0f;  // 0 なら輪郭線を描かない
    float          specularScale = 1.0f;
    float          rimScale      = 1.0f;
};

// ===========================================================================
// D3D12 ヘルパー (d3dx12.h を使わずに最小限を自前で用意)
// ===========================================================================
D3D12_HEAP_PROPERTIES HeapProps(D3D12_HEAP_TYPE type)
{
    D3D12_HEAP_PROPERTIES props{};
    props.Type             = type;
    props.CreationNodeMask = 1;
    props.VisibleNodeMask  = 1;
    return props;
}

D3D12_RESOURCE_DESC BufferDesc(UINT64 size)
{
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension        = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width            = size;
    desc.Height           = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels        = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout           = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type                   = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource   = resource;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter  = after;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    return barrier;
}

// ===========================================================================
// アプリケーション本体
// ===========================================================================
class ToonApp
{
public:
    ToonApp(HINSTANCE instance, UINT width, UINT height)
        : m_instance(instance), m_width(width), m_height(height) {}

    ~ToonApp()
    {
        try { if (m_device && m_fence) { WaitForGpu(); } } catch (...) {}
        if (m_fenceEvent) { CloseHandle(m_fenceEvent); }
    }

    int Run(int showCommand)
    {
        CreateAppWindow(showCommand);
        InitD3D();
        CreatePipeline();
        CreateScene();
        UpdateTitle();

        LARGE_INTEGER freq, prev;
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&prev);

        MSG msg{};
        while (msg.message != WM_QUIT)
        {
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }

            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            const float dt = static_cast<float>(now.QuadPart - prev.QuadPart) / static_cast<float>(freq.QuadPart);
            prev = now;

            if (!m_paused) { m_time += dt; }
            if (!m_minimized) { Render(); }
            else { Sleep(16); }
        }
        return static_cast<int>(msg.wParam);
    }

private:
    // -----------------------------------------------------------------------
    // ウィンドウ
    // -----------------------------------------------------------------------
    void CreateAppWindow(int showCommand)
    {
        WNDCLASSEXW wc{};
        wc.cbSize        = sizeof(wc);
        wc.style         = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc   = &ToonApp::WndProcThunk;
        wc.hInstance     = m_instance;
        wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon         = LoadIconW(nullptr, IDI_APPLICATION);
        wc.lpszClassName = kWindowClassName;
        RegisterClassExW(&wc);

        RECT rect{ 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
        AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);

        m_hwnd = CreateWindowExW(0, kWindowClassName, L"DX12 Toon Shading", WS_OVERLAPPEDWINDOW,
                                 CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
                                 nullptr, nullptr, m_instance, this);
        if (!m_hwnd) { throw std::runtime_error("CreateWindowEx failed"); }

        ShowWindow(m_hwnd, showCommand);
    }

    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        auto* app = reinterpret_cast<ToonApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        return app ? app->WndProc(hwnd, msg, wParam, lParam) : DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_SIZE:
            m_minimized = (wParam == SIZE_MINIMIZED);
            if (!m_minimized && m_swapChain)
            {
                OnResize(LOWORD(lParam), HIWORD(lParam));
            }
            return 0;

        case WM_LBUTTONDOWN:
            m_dragging  = true;
            m_lastMouse = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            SetCapture(hwnd);
            return 0;

        case WM_LBUTTONUP:
            m_dragging = false;
            ReleaseCapture();
            return 0;

        case WM_MOUSEMOVE:
            if (m_dragging)
            {
                const POINT p{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                m_cameraYaw   -= static_cast<float>(p.x - m_lastMouse.x) * 0.01f;
                m_cameraPitch += static_cast<float>(p.y - m_lastMouse.y) * 0.01f;
                m_cameraPitch  = std::clamp(m_cameraPitch, -0.15f, 1.45f);
                m_lastMouse    = p;
            }
            return 0;

        case WM_MOUSEWHEEL:
            m_cameraDistance -= static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA * 0.5f;
            m_cameraDistance  = std::clamp(m_cameraDistance, 3.0f, 20.0f);
            return 0;

        case WM_KEYDOWN:
            OnKeyDown(wParam);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void OnKeyDown(WPARAM key)
    {
        switch (key)
        {
        case VK_UP:     m_bands = std::min(m_bands + 1, 8); break;
        case VK_DOWN:   m_bands = std::max(m_bands - 1, 2); break;
        case VK_RIGHT:  m_outlineWidth = std::min(m_outlineWidth + 0.5f, 10.0f); break;
        case VK_LEFT:   m_outlineWidth = std::max(m_outlineWidth - 0.5f, 0.5f); break;
        case 'O':       m_outlineEnabled = !m_outlineEnabled; break;
        case VK_SPACE:  m_paused = !m_paused; break;
        case VK_ESCAPE: DestroyWindow(m_hwnd); return;
        default:        return;
        }
        UpdateTitle();
    }

    void UpdateTitle()
    {
        wchar_t title[256];
        swprintf_s(title, L"DX12 Toon Shading  |  Bands: %d (Up/Down)  |  Outline: %s %.1fpx (O, Left/Right)  |  %s (Space)",
                   m_bands, m_outlineEnabled ? L"ON" : L"OFF", m_outlineWidth, m_paused ? L"Paused" : L"Running");
        SetWindowTextW(m_hwnd, title);
    }

    // -----------------------------------------------------------------------
    // D3D12 初期化
    // -----------------------------------------------------------------------
    void InitD3D()
    {
        UINT factoryFlags = 0;
#if defined(_DEBUG)
        // デバッグビルドではデバッグレイヤーを有効化 (Graphics Tools が無い環境では無視)
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
            debug->EnableDebugLayer();
            factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
        }
#endif
        CHECK(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory)));

        // 高性能なハードウェアアダプターを優先して選択
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0;
             m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND;
             ++i)
        {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { continue; }
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)))) { break; }
        }
        if (!m_device)
        {
            // ハードウェアが無ければ WARP (ソフトウェアラスタライザ) にフォールバック
            ComPtr<IDXGIAdapter> warp;
            CHECK(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
            CHECK(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
        }

        // コマンドキュー
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        CHECK(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_queue)));

        // スワップチェーン
        DXGI_SWAP_CHAIN_DESC1 scDesc{};
        scDesc.Width            = m_width;
        scDesc.Height           = m_height;
        scDesc.Format           = kBackBufferFormat;
        scDesc.SampleDesc.Count = 1;
        scDesc.BufferUsage      = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.BufferCount      = kFrameCount;
        scDesc.SwapEffect       = DXGI_SWAP_EFFECT_FLIP_DISCARD;

        ComPtr<IDXGISwapChain1> swapChain1;
        CHECK(m_factory->CreateSwapChainForHwnd(m_queue.Get(), m_hwnd, &scDesc, nullptr, nullptr, &swapChain1));
        CHECK(m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER));
        CHECK(swapChain1.As(&m_swapChain));
        m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

        // ディスクリプタヒープ (RTV × フレーム数, DSV × 1)
        D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
        rtvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtvHeapDesc.NumDescriptors = kFrameCount;
        CHECK(m_device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&m_rtvHeap)));
        m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

        D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
        dsvHeapDesc.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        dsvHeapDesc.NumDescriptors = 1;
        CHECK(m_device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_dsvHeap)));

        CreateSizeDependentResources();

        // コマンドアロケーター (フレームごと) とコマンドリスト
        for (UINT i = 0; i < kFrameCount; ++i)
        {
            CHECK(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_allocators[i])));
        }
        CHECK(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_allocators[0].Get(), nullptr,
                                          IID_PPV_ARGS(&m_commandList)));
        CHECK(m_commandList->Close());

        // フェンス
        CHECK(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
        m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!m_fenceEvent) { throw std::runtime_error("CreateEvent failed"); }

        // 定数バッファ (アップロードヒープに常駐マップ)
        const UINT64 cbSize = static_cast<UINT64>(kConstantStride) * kMaxDrawsPerFrame * kFrameCount;
        const auto uploadHeap = HeapProps(D3D12_HEAP_TYPE_UPLOAD);
        const auto cbDesc     = BufferDesc(cbSize);
        CHECK(m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &cbDesc,
                                                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                IID_PPV_ARGS(&m_constantBuffer)));
        const D3D12_RANGE noRead{ 0, 0 };
        CHECK(m_constantBuffer->Map(0, &noRead, reinterpret_cast<void**>(&m_constantData)));
    }

    // バックバッファの RTV と深度バッファ (画面サイズに依存するリソース)
    void CreateSizeDependentResources()
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
        for (UINT i = 0; i < kFrameCount; ++i)
        {
            CHECK(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_renderTargets[i])));
            m_device->CreateRenderTargetView(m_renderTargets[i].Get(), nullptr, rtv);
            rtv.ptr += m_rtvDescriptorSize;
        }

        D3D12_RESOURCE_DESC depthDesc{};
        depthDesc.Dimension        = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        depthDesc.Width            = m_width;
        depthDesc.Height           = m_height;
        depthDesc.DepthOrArraySize = 1;
        depthDesc.MipLevels        = 1;
        depthDesc.Format           = kDepthFormat;
        depthDesc.SampleDesc.Count = 1;
        depthDesc.Flags            = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_CLEAR_VALUE clear{};
        clear.Format             = kDepthFormat;
        clear.DepthStencil.Depth = 1.0f;

        const auto defaultHeap = HeapProps(D3D12_HEAP_TYPE_DEFAULT);
        CHECK(m_device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &depthDesc,
                                                D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                                IID_PPV_ARGS(&m_depthBuffer)));
        m_device->CreateDepthStencilView(m_depthBuffer.Get(), nullptr, m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
    }

    void OnResize(UINT width, UINT height)
    {
        if (width == 0 || height == 0 || (width == m_width && height == m_height)) { return; }

        WaitForGpu();
        for (auto& rt : m_renderTargets) { rt.Reset(); }
        m_depthBuffer.Reset();

        m_width  = width;
        m_height = height;
        CHECK(m_swapChain->ResizeBuffers(kFrameCount, m_width, m_height, kBackBufferFormat, 0));
        m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
        CreateSizeDependentResources();
    }

    // -----------------------------------------------------------------------
    // ルートシグネチャとパイプラインステート
    // -----------------------------------------------------------------------
    void CreatePipeline()
    {
        // ルートパラメーター: b0 = シーン定数, b1 = オブジェクト定数 (どちらもルート CBV)
        D3D12_ROOT_PARAMETER params[2]{};
        for (UINT i = 0; i < 2; ++i)
        {
            params[i].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
            params[i].Descriptor.ShaderRegister = i;
            params[i].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
        }

        D3D12_ROOT_SIGNATURE_DESC rsDesc{};
        rsDesc.NumParameters = _countof(params);
        rsDesc.pParameters   = params;
        rsDesc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> signature, error;
        const HRESULT hr = D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &error);
        if (FAILED(hr))
        {
            if (error) { OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer())); }
            ThrowIfFailed(hr, "D3D12SerializeRootSignature");
        }
        CHECK(m_device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                            IID_PPV_ARGS(&m_rootSignature)));

        const D3D12_INPUT_ELEMENT_DESC inputLayout[] =
        {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, position),     D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal),       D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, smoothNormal), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        // 共通設定
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature        = m_rootSignature.Get();
        pso.InputLayout           = { inputLayout, _countof(inputLayout) };
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets      = 1;
        pso.RTVFormats[0]         = kBackBufferFormat;
        pso.DSVFormat             = kDepthFormat;
        pso.SampleDesc.Count      = 1;
        pso.SampleMask            = UINT_MAX;

        pso.RasterizerState.FillMode        = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode        = D3D12_CULL_MODE_BACK;
        pso.RasterizerState.DepthClipEnable = TRUE;

        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

        pso.DepthStencilState.DepthEnable    = TRUE;
        pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pso.DepthStencilState.DepthFunc      = D3D12_COMPARISON_FUNC_LESS_EQUAL;

        // (1) トゥーン本体: 裏面カリング
        pso.VS = { g_ToonVS, sizeof(g_ToonVS) };
        pso.PS = { g_ToonPS, sizeof(g_ToonPS) };
        CHECK(m_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_toonPso)));

        // (2) 輪郭線: 押し出したメッシュの「表面」をカリングして裏面だけ描く
        pso.VS = { g_OutlineVS, sizeof(g_OutlineVS) };
        pso.PS = { g_OutlinePS, sizeof(g_OutlinePS) };
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT;
        CHECK(m_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_outlinePso)));
    }

    // -----------------------------------------------------------------------
    // シーン (メッシュの作成と GPU へのアップロード)
    // -----------------------------------------------------------------------
    void CreateScene()
    {
        // アップロード用のコマンドを記録
        CHECK(m_allocators[m_frameIndex]->Reset());
        CHECK(m_commandList->Reset(m_allocators[m_frameIndex].Get(), nullptr));

        std::vector<ComPtr<ID3D12Resource>> staging;   // コピー完了まで保持
        m_meshes[0] = UploadMesh(CreateTorus(0.75f, 0.32f, 64, 32), staging);
        m_meshes[1] = UploadMesh(CreateSphere(1.0f, 64, 32), staging);
        m_meshes[2] = UploadMesh(CreateCube(1.3f), staging);
        m_meshes[3] = UploadMesh(CreatePlane(40.0f), staging);

        CHECK(m_commandList->Close());
        ID3D12CommandList* lists[] = { m_commandList.Get() };
        m_queue->ExecuteCommandLists(1, lists);
        WaitForGpu();   // staging はここで解放してよい

        auto color = [](float r, float g, float b) { return XMFLOAT4(r, g, b, 1.0f); };

        SceneObject torus;
        torus.mesh       = &m_meshes[0];
        torus.position   = { -2.6f, 1.15f, 0.0f };
        torus.spinAxis   = { 1.0f, 0.3f, 0.0f };
        torus.spinSpeed  = 0.9f;
        torus.baseColor  = color(1.00f, 0.62f, 0.25f);
        torus.shadeColor = color(0.62f, 0.25f, 0.20f);

        SceneObject sphere;
        sphere.mesh       = &m_meshes[1];
        sphere.position   = { 0.0f, 1.0f, 0.0f };
        sphere.baseColor  = color(0.45f, 0.80f, 1.00f);
        sphere.shadeColor = color(0.22f, 0.35f, 0.65f);

        SceneObject cube;
        cube.mesh       = &m_meshes[2];
        cube.position   = { 2.6f, 1.25f, 0.0f };
        cube.spinAxis   = { 0.3f, 1.0f, 0.2f };
        cube.spinSpeed  = 0.6f;
        cube.baseColor  = color(1.00f, 0.55f, 0.75f);
        cube.shadeColor = color(0.58f, 0.27f, 0.50f);

        SceneObject ground;
        ground.mesh         = &m_meshes[3];
        ground.baseColor    = color(0.78f, 0.90f, 0.66f);
        ground.shadeColor   = color(0.45f, 0.60f, 0.45f);
        ground.outlineScale  = 0.0f;   // 地面には輪郭線・ハイライト・リムを付けない
        ground.specularScale = 0.0f;
        ground.rimScale      = 0.0f;

        m_objects = { torus, sphere, cube, ground };
    }

    // 頂点・インデックスをデフォルトヒープへコピーする
    GpuMesh UploadMesh(const MeshData& data, std::vector<ComPtr<ID3D12Resource>>& staging)
    {
        GpuMesh mesh;
        const UINT vbSize = static_cast<UINT>(data.vertices.size() * sizeof(Vertex));
        const UINT ibSize = static_cast<UINT>(data.indices.size() * sizeof(uint32_t));

        mesh.vertexBuffer = CreateDefaultBuffer(data.vertices.data(), vbSize, staging);
        mesh.indexBuffer  = CreateDefaultBuffer(data.indices.data(), ibSize, staging);

        D3D12_RESOURCE_BARRIER barriers[] =
        {
            Transition(mesh.vertexBuffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER),
            Transition(mesh.indexBuffer.Get(),  D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_INDEX_BUFFER),
        };
        m_commandList->ResourceBarrier(_countof(barriers), barriers);

        mesh.vbv = { mesh.vertexBuffer->GetGPUVirtualAddress(), vbSize, sizeof(Vertex) };
        mesh.ibv = { mesh.indexBuffer->GetGPUVirtualAddress(), ibSize, DXGI_FORMAT_R32_UINT };
        mesh.indexCount = static_cast<UINT>(data.indices.size());
        return mesh;
    }

    ComPtr<ID3D12Resource> CreateDefaultBuffer(const void* src, UINT size, std::vector<ComPtr<ID3D12Resource>>& staging)
    {
        const auto desc        = BufferDesc(size);
        const auto defaultHeap = HeapProps(D3D12_HEAP_TYPE_DEFAULT);
        const auto uploadHeap  = HeapProps(D3D12_HEAP_TYPE_UPLOAD);

        ComPtr<ID3D12Resource> buffer, upload;
        CHECK(m_device->CreateCommittedResource(&defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer)));
        CHECK(m_device->CreateCommittedResource(&uploadHeap, D3D12_HEAP_FLAG_NONE, &desc,
                                                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)));

        void* mapped = nullptr;
        const D3D12_RANGE noRead{ 0, 0 };
        CHECK(upload->Map(0, &noRead, &mapped));
        std::memcpy(mapped, src, size);
        upload->Unmap(0, nullptr);

        m_commandList->CopyBufferRegion(buffer.Get(), 0, upload.Get(), 0, size);
        staging.push_back(upload);
        return buffer;
    }

    // -----------------------------------------------------------------------
    // 描画
    // -----------------------------------------------------------------------
    void UpdateConstants()
    {
        const float aspect = static_cast<float>(m_width) / static_cast<float>(m_height);

        // 注視点の周りを回るオービットカメラ
        const XMVECTOR target = XMVectorSet(0.0f, 0.8f, 0.0f, 1.0f);
        const XMVECTOR eye    = XMVectorAdd(target, XMVectorSet(
            m_cameraDistance * std::cos(m_cameraPitch) * std::sin(m_cameraYaw),
            m_cameraDistance * std::sin(m_cameraPitch),
            -m_cameraDistance * std::cos(m_cameraPitch) * std::cos(m_cameraYaw), 0.0f));
        const XMMATRIX view = XMMatrixLookAtLH(eye, target, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
        const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f), aspect, 0.1f, 100.0f);

        // ライトはゆっくり回転させる
        const float lightAngle = m_time * 0.35f;
        const XMVECTOR lightDir = XMVector3Normalize(XMVectorSet(std::cos(lightAngle), 1.3f, std::sin(lightAngle) - 0.6f, 0.0f));

        SceneConstants scene{};
        XMStoreFloat4x4(&scene.viewProj, XMMatrixTranspose(view * proj));
        XMStoreFloat3(&scene.lightDir, lightDir);
        XMStoreFloat3(&scene.cameraPos, eye);
        scene.time         = m_time;
        scene.bands        = static_cast<float>(m_bands);
        scene.lightColor   = { 1.0f, 0.98f, 0.94f, 1.0f };
        scene.ambientColor = { 0.10f, 0.10f, 0.14f, 1.0f };
        scene.outlineColor = { 0.10f, 0.07f, 0.12f, 1.0f };
        scene.screenSize   = { static_cast<float>(m_width), static_cast<float>(m_height) };
        scene.outlineWidth = m_outlineWidth;
        scene.specularSize = 0.55f;
        scene.rimThreshold = 0.72f;
        scene.rimStrength  = 0.35f;
        std::memcpy(ConstantSlot(0), &scene, sizeof(scene));

        for (size_t i = 0; i < m_objects.size(); ++i)
        {
            const SceneObject& obj = m_objects[i];

            XMMATRIX world = XMMatrixScaling(obj.scale, obj.scale, obj.scale);
            if (obj.spinSpeed != 0.0f)
            {
                world *= XMMatrixRotationAxis(XMLoadFloat3(&obj.spinAxis), m_time * obj.spinSpeed);
            }
            // 球は上下に弾ませる
            const float bob = (obj.mesh == &m_meshes[1]) ? std::abs(std::sin(m_time * 2.0f)) * 0.35f : 0.0f;
            world *= XMMatrixTranslation(obj.position.x, obj.position.y + bob, obj.position.z);

            ObjectConstants c{};
            XMStoreFloat4x4(&c.world, XMMatrixTranspose(world));
            // HLSL 側で転置されるため、逆行列をそのまま渡すと「逆転置」になる
            XMStoreFloat4x4(&c.worldInvTranspose, XMMatrixInverse(nullptr, world));
            c.baseColor    = obj.baseColor;
            c.shadeColor   = obj.shadeColor;
            c.outlineScale  = obj.outlineScale;
            c.specularScale = obj.specularScale;
            c.rimScale      = obj.rimScale;
            std::memcpy(ConstantSlot(static_cast<UINT>(i) + 1), &c, sizeof(c));
        }
    }

    uint8_t* ConstantSlot(UINT slot)
    {
        return m_constantData + (static_cast<size_t>(m_frameIndex) * kMaxDrawsPerFrame + slot) * kConstantStride;
    }

    D3D12_GPU_VIRTUAL_ADDRESS ConstantAddress(UINT slot) const
    {
        return m_constantBuffer->GetGPUVirtualAddress() +
               (static_cast<UINT64>(m_frameIndex) * kMaxDrawsPerFrame + slot) * kConstantStride;
    }

    void Render()
    {
        UpdateConstants();

        ID3D12CommandAllocator* allocator = m_allocators[m_frameIndex].Get();
        CHECK(allocator->Reset());
        CHECK(m_commandList->Reset(allocator, m_toonPso.Get()));

        ID3D12Resource* backBuffer = m_renderTargets[m_frameIndex].Get();
        const auto toRT = Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        m_commandList->ResourceBarrier(1, &toRT);

        D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(m_frameIndex) * m_rtvDescriptorSize;
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();

        const float clearColor[] = { 0.98f, 0.94f, 0.86f, 1.0f };
        m_commandList->ClearRenderTargetView(rtv, clearColor, 0, nullptr);
        m_commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        m_commandList->OMSetRenderTargets(1, &rtv, FALSE, &dsv);

        const D3D12_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f };
        const D3D12_RECT     scissor{ 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
        m_commandList->RSSetViewports(1, &viewport);
        m_commandList->RSSetScissorRects(1, &scissor);

        m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
        m_commandList->SetGraphicsRootConstantBufferView(0, ConstantAddress(0));
        m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        // パス 1: トゥーンシェーディング本体
        for (size_t i = 0; i < m_objects.size(); ++i)
        {
            DrawObject(m_objects[i], static_cast<UINT>(i) + 1);
        }

        // パス 2: 輪郭線 (背面法)
        if (m_outlineEnabled)
        {
            m_commandList->SetPipelineState(m_outlinePso.Get());
            for (size_t i = 0; i < m_objects.size(); ++i)
            {
                if (m_objects[i].outlineScale > 0.0f) { DrawObject(m_objects[i], static_cast<UINT>(i) + 1); }
            }
        }

        const auto toPresent = Transition(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        m_commandList->ResourceBarrier(1, &toPresent);
        CHECK(m_commandList->Close());

        ID3D12CommandList* lists[] = { m_commandList.Get() };
        m_queue->ExecuteCommandLists(1, lists);
        CHECK(m_swapChain->Present(1, 0));

        MoveToNextFrame();
    }

    void DrawObject(const SceneObject& obj, UINT slot)
    {
        m_commandList->SetGraphicsRootConstantBufferView(1, ConstantAddress(slot));
        m_commandList->IASetVertexBuffers(0, 1, &obj.mesh->vbv);
        m_commandList->IASetIndexBuffer(&obj.mesh->ibv);
        m_commandList->DrawIndexedInstanced(obj.mesh->indexCount, 1, 0, 0, 0);
    }

    // -----------------------------------------------------------------------
    // GPU 同期
    // -----------------------------------------------------------------------
    void MoveToNextFrame()
    {
        const UINT64 signalValue = ++m_fenceCounter;
        CHECK(m_queue->Signal(m_fence.Get(), signalValue));
        m_fenceValues[m_frameIndex] = signalValue;

        // 次に使うバックバッファの前回分のコマンドが終わるまで待つ
        m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
        WaitForFence(m_fenceValues[m_frameIndex]);
    }

    void WaitForGpu()
    {
        const UINT64 signalValue = ++m_fenceCounter;
        CHECK(m_queue->Signal(m_fence.Get(), signalValue));
        WaitForFence(signalValue);
    }

    void WaitForFence(UINT64 value)
    {
        if (m_fence->GetCompletedValue() < value)
        {
            CHECK(m_fence->SetEventOnCompletion(value, m_fenceEvent));
            WaitForSingleObject(m_fenceEvent, INFINITE);
        }
    }

    // -----------------------------------------------------------------------
    // メンバー
    // -----------------------------------------------------------------------
    HINSTANCE m_instance = nullptr;
    HWND      m_hwnd     = nullptr;
    UINT      m_width;
    UINT      m_height;
    bool      m_minimized = false;

    ComPtr<IDXGIFactory6>             m_factory;
    ComPtr<ID3D12Device>              m_device;
    ComPtr<ID3D12CommandQueue>        m_queue;
    ComPtr<IDXGISwapChain3>           m_swapChain;
    ComPtr<ID3D12DescriptorHeap>      m_rtvHeap;
    ComPtr<ID3D12DescriptorHeap>      m_dsvHeap;
    UINT                              m_rtvDescriptorSize = 0;
    ComPtr<ID3D12Resource>            m_renderTargets[kFrameCount];
    ComPtr<ID3D12Resource>            m_depthBuffer;
    ComPtr<ID3D12CommandAllocator>    m_allocators[kFrameCount];
    ComPtr<ID3D12GraphicsCommandList> m_commandList;
    ComPtr<ID3D12RootSignature>       m_rootSignature;
    ComPtr<ID3D12PipelineState>       m_toonPso;
    ComPtr<ID3D12PipelineState>       m_outlinePso;
    ComPtr<ID3D12Resource>            m_constantBuffer;
    uint8_t*                          m_constantData = nullptr;

    ComPtr<ID3D12Fence> m_fence;
    HANDLE              m_fenceEvent = nullptr;
    UINT64              m_fenceCounter = 0;
    UINT64              m_fenceValues[kFrameCount]{};
    UINT                m_frameIndex = 0;

    std::array<GpuMesh, 4>   m_meshes;
    std::vector<SceneObject> m_objects;

    // 状態
    float m_time           = 0.0f;
    bool  m_paused         = false;
    int   m_bands          = 3;
    bool  m_outlineEnabled = true;
    float m_outlineWidth   = 3.0f;

    // カメラ
    float m_cameraYaw      = 0.35f;
    float m_cameraPitch    = 0.35f;
    float m_cameraDistance = 9.0f;
    bool  m_dragging       = false;
    POINT m_lastMouse{};
};
} // namespace

// ===========================================================================
// エントリーポイント
// ===========================================================================
int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int showCommand)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    try
    {
        ToonApp app(instance, 1280, 720);
        return app.Run(showCommand);
    }
    catch (const std::exception& e)
    {
        MessageBoxA(nullptr, e.what(), "DX12 Toon Shading - Error", MB_OK | MB_ICONERROR);
        return -1;
    }
}
