#include "osc/app_paths.hpp"
#include "osc/engine.hpp"
#include "osc/ipc_bridge.hpp"
#include "osc/system_monitor.hpp"
#include "osc/version.hpp"

#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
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
constexpr UINT WM_APP_TRAY         = WM_APP + 2;
constexpr UINT WM_APP_SHOW_WINDOW  = WM_APP + 3;
constexpr WORD kAppIconId          = 101;
constexpr UINT kTrayIconId         = 1;
constexpr UINT kCmdTrayOpen        = 2001;
constexpr UINT kCmdTrayNextPage    = 2002;
constexpr UINT kCmdTrayPrevPage    = 2003;
constexpr UINT kCmdTrayQuit        = 2004;
constexpr wchar_t kWindowClassName[] = L"OpenStreamControlMainWindow";

UINT g_wmTaskbarCreated = 0;

bool hasMinimizedFlag(PWSTR cmdLine) {
    if (!cmdLine || !*cmdLine) return false;
    std::wstring s(cmdLine);
    for (auto& ch : s) ch = static_cast<wchar_t>(towlower(ch));
    return (s.find(L"--minimized") != std::wstring::npos) ||
           (s.find(L"-minimized")  != std::wstring::npos);
}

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
    HINSTANCE hInstance = nullptr;
    HICON trayIcon = nullptr;
    bool trayAdded = false;
    bool reallyQuit = false;
    ICoreWebView2Controller* webviewController = nullptr;
    ICoreWebView2* webview = nullptr;

    osc::OpenStreamEngine engine;
    osc::IpcBridge ipc{engine};

    std::mutex queueMtx;
    std::queue<std::string> pendingReplies;
    std::optional<std::string> pendingLive;
    std::atomic<bool> flushPosted{false};

    void addTrayIcon() {
        if (!hwnd) return;
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = WM_APP_TRAY;
        nid.hIcon = trayIcon;
        const std::wstring tip = L"OpenStreamControl v" + utf8ToWide(std::string(osc::kAppVersionString)) + L" — Stream 200 XLR";
        wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
        trayAdded = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    }

    void removeTrayIcon() {
        if (!trayAdded || !hwnd) return;
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        trayAdded = false;
    }

    void showAndFocusWindow() {
        if (!hwnd) return;
        ShowWindow(hwnd, SW_SHOW);
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        if (webviewController) {
            webviewController->put_IsVisible(TRUE);
            resizeWebView();
            webviewController->NotifyParentWindowPositionChanged();
        }
        // Push fresh snapshot immediately when waking up from Tray
        enqueueLiveToUi(ipc.buildLiveMessage(engine.snapshot()));
    }

    void hideToTray() {
        if (!hwnd) return;
        if (webviewController) {
            webviewController->put_IsVisible(FALSE);
        }
        ShowWindow(hwnd, SW_HIDE);
    }

    void showTrayMenu() {
        if (!hwnd) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;

        const bool visible = (IsWindowVisible(hwnd) != FALSE);
        const std::wstring verLabel = L"OpenStreamControl v" + utf8ToWide(std::string(osc::kAppVersionString));
        AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0, verLabel.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdTrayOpen, visible ? L"Masquer la fenêtre" : L"Ouvrir OpenStreamControl");
        SetMenuDefaultItem(menu, kCmdTrayOpen, FALSE);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdTrayPrevPage, L"Page précédente");
        AppendMenuW(menu, MF_STRING, kCmdTrayNextPage, L"Page suivante");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdTrayQuit, L"Quitter");

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd);
        const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(menu);

        if (cmd == kCmdTrayOpen) {
            if (visible) hideToTray(); else showAndFocusWindow();
        } else if (cmd == kCmdTrayNextPage) {
            engine.nextPage();
        } else if (cmd == kCmdTrayPrevPage) {
            engine.prevPage();
        } else if (cmd == kCmdTrayQuit) {
            reallyQuit = true;
            removeTrayIcon();
            DestroyWindow(hwnd);
        }
    }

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
        if (!hwnd || !IsWindowVisible(hwnd)) return; // Zero UI CPU while minimized in System Tray!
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
        removeTrayIcon();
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
        app_->webviewController->put_IsVisible(IsWindowVisible(app_->hwnd) ? TRUE : FALSE);
        app_->webviewController->NotifyParentWindowPositionChanged();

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
    if (g_wmTaskbarCreated != 0 && msg == g_wmTaskbarCreated) {
        if (g_app) g_app->addTrayIcon();
        return 0;
    }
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
        case WM_APP_SHOW_WINDOW:
            if (g_app) g_app->showAndFocusWindow();
            return 0;
        case WM_APP_TRAY:
            if (g_app) {
                if (lParam == WM_LBUTTONUP || lParam == WM_LBUTTONDBLCLK) {
                    if (IsWindowVisible(hwnd) && !IsIconic(hwnd)) {
                        g_app->hideToTray();
                    } else {
                        g_app->showAndFocusWindow();
                    }
                } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                    g_app->showTrayMenu();
                }
            }
            return 0;
        case WM_CLOSE:
            if (g_app && !g_app->reallyQuit && g_app->trayAdded) {
                g_app->hideToTray();
                return 0; // Keep Stream 200 XLR running in System Tray!
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wParam && g_app) {
                g_app->reallyQuit = true;
                g_app->removeTrayIcon();
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_DESTROY:
            if (g_app) g_app->removeTrayIcon();
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR lpCmdLine, int nCmdShow) {
    // Single-instance guard: wakes up existing window even if hidden in System Tray!
    HANDLE singleMutex = CreateMutexW(nullptr, TRUE, L"Local\\OpenStreamControl_SingleInstance");
    if (singleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kWindowClassName, nullptr)) {
            PostMessageW(existing, WM_APP_SHOW_WINDOW, 0, 0);
        }
        CloseHandle(singleMutex);
        return 0;
    }

    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    const bool cliMinimized = hasMinimizedFlag(lpCmdLine);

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
    app.hInstance = hInstance;
    app.trayIcon = wc.hIconSm ? wc.hIconSm : wc.hIcon;
    g_app = &app;

    // Register System Tray icon immediately
    app.addTrayIcon();

    // Wire asynchronous IPC replies (e.g. GitHub Releases updater)
    app.ipc.setAsyncReplyCallback([&app](std::string jsonReply) {
        app.enqueueToUi(std::move(jsonReply));
    });

    // Start real-time Stream 200 XLR + WASAPI + Blend2D engine
    std::string engErr;
    app.engine.setStateCallback([&app](const osc::EngineLiveSnapshot& snap) {
        if (!app.hwnd || !IsWindowVisible(app.hwnd)) return; // Skip JSON serialization completely when minimized in Tray!
        app.enqueueLiveToUi(app.ipc.buildLiveMessage(snap));
    });
    (void)app.engine.start(&engErr);

    // Keep Windows Registry autostart path in sync if enabled
    const auto loadedCfg = app.engine.configCopy();
    if (loadedCfg.general.startWithOs) {
        (void)osc::SystemMonitor::setWindowsAutostart(true, loadedCfg.general.startMinimized);
    }
    if (loadedCfg.general.checkUpdatesOnStartup) {
        app.ipc.startAsyncUpdateCheck(true);
    }

    // Store WebView2 user data under %LOCALAPPDATA%\OpenStreamControl\webview2 (writable without admin!)
    const auto wvDataDir = app.engine.paths().localDataDir / L"webview2";
    std::error_code ec;
    std::filesystem::create_directories(wvDataDir, ec);

    auto* envHandler = new EnvironmentCompletedHandler(&app);
    CreateCoreWebView2EnvironmentWithOptions(nullptr, wvDataDir.c_str(), nullptr, envHandler);
    envHandler->Release();

    // Start hidden in System Tray when launched with --minimized
    if (!cliMinimized) {
        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    }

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
