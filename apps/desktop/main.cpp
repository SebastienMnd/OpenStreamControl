#include "osc/app_paths.hpp"
#include "osc/engine.hpp"
#include "osc/ipc_bridge.hpp"
#include "osc/version.hpp"

#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <WebView2.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>

namespace {

constexpr UINT WM_APP_PUSH_WEBVIEW = WM_APP + 1;
constexpr WORD kAppIconId = 101;
constexpr wchar_t kWindowClassName[] = L"OpenStreamControlMainWindow";

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wideToUtf8(const wchar_t* w) {
    if (!w || !*w) return {};
    const int len = static_cast<int>(wcslen(w));
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, len, s.data(), n, nullptr, nullptr);
    return s;
}

std::filesystem::path executableDir() {
    wchar_t buf[MAX_PATH]{};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path();
}

struct DesktopApp {
    HWND hwnd = nullptr;
    ICoreWebView2Controller* webviewController = nullptr;
    ICoreWebView2* webview = nullptr;

    osc::OpenStreamEngine engine;
    osc::IpcBridge ipc{engine};

    std::mutex queueMtx;
    std::queue<std::string> pendingReplies;
    std::optional<std::string> pendingLive;
    std::atomic<bool> flushPosted{false};

    void scheduleFlush() {
        if (!hwnd) return;
        bool expected = false;
        if (flushPosted.compare_exchange_strong(expected, true)) {
            PostMessageW(hwnd, WM_APP_PUSH_WEBVIEW, 0, 0);
        }
    }

    void enqueueToUi(std::string jsonStr) {
        {
            std::lock_guard lk(queueMtx);
            pendingReplies.push(std::move(jsonStr));
        }
        scheduleFlush();
    }

    void enqueueLiveToUi(std::string jsonStr) {
        {
            std::lock_guard lk(queueMtx);
            pendingLive = std::move(jsonStr); // always keep latest snapshot only (zero backlog!)
        }
        scheduleFlush();
    }

    void flushToUi() {
        flushPosted.store(false);
        if (!webview) return;
        std::queue<std::string> replies;
        std::optional<std::string> liveMsg;
        {
            std::lock_guard lk(queueMtx);
            replies.swap(pendingReplies);
            liveMsg.swap(pendingLive);
        }
        while (!replies.empty()) {
            const std::wstring w = utf8ToWide(replies.front());
            replies.pop();
            webview->PostWebMessageAsJson(w.c_str());
        }
        if (liveMsg) {
            const std::wstring w = utf8ToWide(*liveMsg);
            webview->PostWebMessageAsJson(w.c_str());
        }
    }

    void resizeWebView() {
        if (!webviewController || !hwnd) return;
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        webviewController->put_Bounds(bounds);
    }

    ~DesktopApp() {
        engine.stop();
        if (webview) { webview->Release(); webview = nullptr; }
        if (webviewController) {
            webviewController->Close();
            webviewController->Release();
            webviewController = nullptr;
        }
    }
};

DesktopApp* g_app = nullptr;

// Minimal ref-counted COM handlers for WebView2 (zero WRL/WIL dependency)
class WebMessageHandler final : public ICoreWebView2WebMessageReceivedEventHandler {
public:
    explicit WebMessageHandler(DesktopApp* app) : app_(app) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG c = --ref_;
        if (c == 0) delete this;
        return c;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebMessageReceivedEventHandler) {
            *ppv = static_cast<ICoreWebView2WebMessageReceivedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        LPWSTR rawJson = nullptr;
        if (SUCCEEDED(args->get_WebMessageAsJson(&rawJson)) && rawJson) {
            const std::string msg = wideToUtf8(rawJson);
            CoTaskMemFree(rawJson);
            const std::string reply = app_->ipc.handleUiMessage(msg);
            if (!reply.empty()) {
                app_->enqueueToUi(reply);
            }
        }
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    DesktopApp* app_;
};

class ControllerCompletedHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    explicit ControllerCompletedHandler(DesktopApp* app) : app_(app) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG c = --ref_;
        if (c == 0) delete this;
        return c;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Controller* controller) override {
        if (FAILED(result) || !controller) {
            MessageBoxW(app_->hwnd, L"Impossible d'initialiser Edge WebView2.", L"OpenStreamControl", MB_ICONERROR);
            return result;
        }
        app_->webviewController = controller;
        app_->webviewController->AddRef();
        app_->webviewController->get_CoreWebView2(&app_->webview);

        ICoreWebView2Settings* settings = nullptr;
        if (app_->webview && SUCCEEDED(app_->webview->get_Settings(&settings)) && settings) {
            settings->put_IsStatusBarEnabled(FALSE);
            settings->put_AreDefaultContextMenusEnabled(FALSE);
            settings->put_IsZoomControlEnabled(FALSE);
            settings->Release();
        }

        app_->resizeWebView();

        EventRegistrationToken token{};
        auto* msgHandler = new WebMessageHandler(app_);
        app_->webview->add_WebMessageReceived(msgHandler, &token);
        msgHandler->Release();

        const auto uiFile = executableDir() / L"ui" / L"index.html";
        std::wstring url = L"file:///" + uiFile.wstring();
        for (auto& ch : url) {
            if (ch == L'\\') ch = L'/';
        }
        app_->webview->Navigate(url.c_str());
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    DesktopApp* app_;
};

class EnvironmentCompletedHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    explicit EnvironmentCompletedHandler(DesktopApp* app) : app_(app) {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG c = --ref_;
        if (c == 0) delete this;
        return c;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler) {
            *ppv = static_cast<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT result, ICoreWebView2Environment* env) override {
        if (FAILED(result) || !env) {
            MessageBoxW(app_->hwnd,
                        L"Microsoft Edge WebView2 Runtime est requis pour afficher l'interface.",
                        L"OpenStreamControl",
                        MB_ICONERROR);
            return result;
        }
        auto* ctrlHandler = new ControllerCompletedHandler(app_);
        env->CreateCoreWebView2Controller(app_->hwnd, ctrlHandler);
        ctrlHandler->Release();
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    DesktopApp* app_;
};

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_SIZE:
            if (g_app) g_app->resizeWebView();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = 1040;
            mmi->ptMinTrackSize.y = 680;
            return 0;
        }
        case WM_APP_PUSH_WEBVIEW:
            if (g_app) g_app->flushToUi();
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    // Single-instance guard
    HANDLE singleMutex = CreateMutexW(nullptr, TRUE, L"Local\\OpenStreamControl_SingleInstance");
    if (singleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kWindowClassName, nullptr)) {
            ShowWindow(existing, SW_RESTORE);
            SetForegroundWindow(existing);
        }
        CloseHandle(singleMutex);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(kAppIconId), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(kAppIconId), IMAGE_ICON, 16, 16, 0));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(11, 13, 18));
    wc.lpszClassName = kWindowClassName;
    RegisterClassExW(&wc);

    const int winW = 1360;
    const int winH = 840;
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);

    HWND hwnd = CreateWindowExW(
        0, kWindowClassName, L"OpenStreamControl",
        WS_OVERLAPPEDWINDOW,
        (screenW - winW) / 2, (screenH - winH) / 2,
        winW, winH,
        nullptr, nullptr, hInstance, nullptr);

    if (!hwnd) {
        CoUninitialize();
        if (singleMutex) CloseHandle(singleMutex);
        return 1;
    }

    // Enable dark immersive titlebar on Windows 10/11
    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));

    DesktopApp app;
    app.hwnd = hwnd;
    g_app = &app;

    // Start real-time Stream 200 XLR + WASAPI + Blend2D engine
    std::string engErr;
    app.engine.setStateCallback([&app](const osc::EngineLiveSnapshot& snap) {
        app.enqueueLiveToUi(app.ipc.buildLiveMessage(snap));
    });
    (void)app.engine.start(&engErr);

    // Store WebView2 user data under %LOCALAPPDATA%\OpenStreamControl\webview2 (writable without admin!)
    const auto wvDataDir = app.engine.paths().localDataDir / L"webview2";
    std::error_code ec;
    std::filesystem::create_directories(wvDataDir, ec);

    auto* envHandler = new EnvironmentCompletedHandler(&app);
    CreateCoreWebView2EnvironmentWithOptions(nullptr, wvDataDir.c_str(), nullptr, envHandler);
    envHandler->Release();

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_app = nullptr;
    app.engine.stop();
    CoUninitialize();
    if (singleMutex) CloseHandle(singleMutex);
    return 0;
}
