// =============================================================================
// Main.cpp
//   ウィンドウの作成、メッセージループ、コマンドライン引数の解析。
// =============================================================================
#include "BloomApp.h"

#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdlib>
#include <string>

namespace
{
    BloomApp* g_app = nullptr;
    std::string g_pendingError;   // ウィンドウプロシージャ内で発生した例外のメッセージ
    bool g_dragging = false;
    POINT g_lastMouse = {};

    std::wstring Utf8ToWide(const std::string& text)
    {
        if (text.empty())
        {
            return {};
        }
        const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
        return result;
    }

    // 例: DX12_Bloom.exe --capture out.png --mode 5 --time 4.0
    AppOptions ParseCommandLine()
    {
        AppOptions options;
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv == nullptr)
        {
            return options;
        }

        for (int i = 1; i < argc; ++i)
        {
            const std::wstring arg = argv[i];
            const bool hasValue = (i + 1 < argc);
            if (arg == L"--capture" && hasValue)
            {
                options.capturePath = argv[++i];
            }
            else if (arg == L"--time" && hasValue)
            {
                options.captureTime = static_cast<float>(_wtof(argv[++i]));
            }
            else if (arg == L"--mode" && hasValue)
            {
                options.initialMode = _wtoi(argv[++i]) - 1;
            }
            else if (arg == L"--intensity" && hasValue)
            {
                options.intensity = static_cast<float>(_wtof(argv[++i]));
            }
            else if (arg == L"--threshold" && hasValue)
            {
                options.threshold = static_cast<float>(_wtof(argv[++i]));
            }
            else if (arg == L"--levels" && hasValue)
            {
                options.levels = _wtoi(argv[++i]);
            }
            else if (arg == L"--width" && hasValue)
            {
                options.width = static_cast<UINT>(std::clamp(_wtoi(argv[++i]), 64, 7680));
            }
            else if (arg == L"--height" && hasValue)
            {
                options.height = static_cast<UINT>(std::clamp(_wtoi(argv[++i]), 64, 4320));
            }
            else if (arg == L"--warp")
            {
                options.useWarp = true;
            }
        }
        LocalFree(argv);
        return options;
    }

    // ウィンドウプロシージャの外へ例外を飛ばさないための包み
    template <typename Function>
    void RunGuarded(HWND hwnd, Function&& function)
    {
        try
        {
            function();
        }
        catch (const std::exception& e)
        {
            g_pendingError = e.what();
            DestroyWindow(hwnd);
        }
    }

    LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        switch (message)
        {
        case WM_SIZE:
            if (g_app != nullptr)
            {
                RunGuarded(hwnd, [&] { g_app->OnResize(LOWORD(lParam), HIWORD(lParam)); });
            }
            return 0;

        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
            {
                DestroyWindow(hwnd);
            }
            else if (g_app != nullptr)
            {
                g_app->OnKeyDown(wParam);
            }
            return 0;

        case WM_LBUTTONDOWN:
            g_dragging = true;
            g_lastMouse = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            SetCapture(hwnd);
            return 0;

        case WM_LBUTTONUP:
            g_dragging = false;
            ReleaseCapture();
            return 0;

        case WM_CAPTURECHANGED:
            g_dragging = false;
            return 0;

        case WM_MOUSEMOVE:
            if (g_dragging && g_app != nullptr)
            {
                const POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                g_app->OnMouseDrag(p.x - g_lastMouse.x, p.y - g_lastMouse.y);
                g_lastMouse = p;
            }
            return 0;

        case WM_MOUSEWHEEL:
            if (g_app != nullptr)
            {
                g_app->OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            }
            return 0;

        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO*>(lParam)->ptMinTrackSize = { 320, 240 };
            return 0;

        case WM_DPICHANGED:
        {
            // 別の DPI のモニターへ移動したら、推奨されたサイズに合わせる
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    HWND CreateMainWindow(HINSTANCE instance, const AppOptions& options)
    {
        WNDCLASSEXW windowClass = {};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = instance;
        windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = L"DX12BloomWindow";
        if (RegisterClassExW(&windowClass) == 0)
        {
            THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
        }

        // クライアント領域が指定サイズになるようにウィンドウの大きさを決める
        const DWORD style = WS_OVERLAPPEDWINDOW;
        RECT rect = { 0, 0, static_cast<LONG>(options.width), static_cast<LONG>(options.height) };
        AdjustWindowRectExForDpi(&rect, style, FALSE, 0, GetDpiForSystem());

        HWND hwnd = CreateWindowExW(0, windowClass.lpszClassName, L"DX12 Bloom", style, CW_USEDEFAULT, CW_USEDEFAULT,
                                    rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
        if (hwnd == nullptr)
        {
            THROW_IF_FAILED(HRESULT_FROM_WIN32(GetLastError()));
        }
        return hwnd;
    }

    int RunMessageLoop(BloomApp& app, HWND hwnd)
    {
        for (;;)
        {
            MSG msg = {};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                if (msg.message == WM_QUIT)
                {
                    return static_cast<int>(msg.wParam);
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }

            if (!g_pendingError.empty())
            {
                return 1;   // WM_DESTROY → WM_QUIT を待たずに抜ける
            }

            // メッセージが無いあいだは描画を続ける
            app.Tick();
            if (app.IsQuitRequested())
            {
                DestroyWindow(hwnd);
            }
        }
    }
}

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int showCommand)
{
    // 高 DPI 環境でも拡大でぼやけず、ピクセル等倍で描画する
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // スクリーンショットの PNG 保存 (WIC) に COM を使う
    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    const AppOptions options = ParseCommandLine();
    int exitCode = 0;
    std::string error;

    try
    {
        HWND hwnd = CreateMainWindow(instance, options);
        RECT client = {};
        GetClientRect(hwnd, &client);

        BloomApp app(hwnd, static_cast<UINT>(client.right - client.left), static_cast<UINT>(client.bottom - client.top),
                     options);
        g_app = &app;
        struct ClearAppPointer
        {
            ~ClearAppPointer() { g_app = nullptr; }
        } clearAppPointer;   // app より先に破棄され、g_app を無効化する

        ShowWindow(hwnd, showCommand);
        exitCode = RunMessageLoop(app, hwnd);
    }
    catch (const std::exception& e)
    {
        error = e.what();
    }

    if (error.empty())
    {
        error = g_pendingError;
    }
    if (!error.empty())
    {
        const std::wstring message = Utf8ToWide(error);
        OutputDebugStringW((L"[DX12 Bloom] " + message + L"\n").c_str());
        if (options.capturePath.empty())
        {
            MessageBoxW(nullptr, message.c_str(), L"DX12 Bloom - エラー", MB_OK | MB_ICONERROR);
        }
        exitCode = 1;
    }

    if (SUCCEEDED(comResult))
    {
        CoUninitialize();
    }
    return exitCode;
}
