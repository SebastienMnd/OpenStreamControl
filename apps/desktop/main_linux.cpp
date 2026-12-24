#include "osc/engine.hpp"
#include "osc/ipc_bridge.hpp"
#include "osc/version.hpp"

#include <gtk/gtk.h>
#include <webkit2/webkit2.h>

#include <filesystem>
#include <iostream>
#include <limits.h>
#include <memory>
#include <string>
#include <unistd.h>

namespace {

struct LinuxAppState {
    osc::OpenStreamEngine engine;
    osc::IpcBridge ipc{engine};
    GtkWidget* window = nullptr;
    WebKitWebView* webView = nullptr;
};

std::filesystem::path exeDir() {
    char buf[PATH_MAX]{};
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) return std::filesystem::path(std::string(buf, static_cast<size_t>(n))).parent_path();
    return std::filesystem::current_path();
}

void postJsonToWebView(LinuxAppState* app, std::string jsonStr) {
    if (!app || !app->webView) return;
    auto* payload = new std::pair<LinuxAppState*, std::string>(app, std::move(jsonStr));
    g_idle_add([](gpointer data) -> gboolean {
        std::unique_ptr<std::pair<LinuxAppState*, std::string>> p(
            static_cast<std::pair<LinuxAppState*, std::string>*>(data));
        if (p->first && p->first->webView) {
            std::string js = "if(window.__oscOnHostMessage){window.__oscOnHostMessage(" + p->second + ");}";
            webkit_web_view_evaluate_javascript(p->first->webView, js.c_str(), static_cast<gssize>(js.size()),
                                                nullptr, nullptr, nullptr, nullptr, nullptr);
        }
        return G_SOURCE_REMOVE;
    }, payload);
}

void onScriptMessage(WebKitUserContentManager*, WebKitJavascriptResult* res, gpointer userData) {
    auto* app = static_cast<LinuxAppState*>(userData);
    if (!app || !res) return;
    JSCValue* val = webkit_javascript_result_get_js_value(res);
    if (!val || !jsc_value_is_string(val)) return;
    gchar* raw = jsc_value_to_string(val);
    if (!raw) return;
    std::string reply = app->ipc.handleUiMessage(raw);
    g_free(raw);
    if (!reply.empty()) {
        postJsonToWebView(app, std::move(reply));
    }
}

} // namespace

int main(int argc, char* argv[]) {
    gtk_init(&argc, &argv);

    LinuxAppState app;
    std::string err;
    if (!app.engine.start(&err)) {
        std::cerr << "[OpenStreamControl] Erreur demarrage moteur: " << err << "\n";
    }

    app.ipc.setAsyncReplyCallback([&app](std::string msg) {
        postJsonToWebView(&app, std::move(msg));
    });

    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    std::string title = std::string("OpenStream Control v") + std::string(osc::kAppVersionString);
    gtk_window_set_title(GTK_WINDOW(app.window), title.c_str());
    gtk_window_set_default_size(GTK_WINDOW(app.window), 1240, 800);
    g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), nullptr);

    WebKitUserContentManager* ucm = webkit_user_content_manager_new();
    g_signal_connect(ucm, "script-message-received::osc", G_CALLBACK(onScriptMessage), &app);
    webkit_user_content_manager_register_script_message_handler(ucm, "osc");

    app.webView = WEBKIT_WEB_VIEW(webkit_web_view_new_with_user_content_manager(ucm));
    gtk_container_add(GTK_CONTAINER(app.window), GTK_WIDGET(app.webView));

    app.engine.setStateCallback([&app](const osc::EngineLiveSnapshot& snap) {
        if (!app.window || !gtk_widget_get_visible(app.window)) return;
        postJsonToWebView(&app, app.ipc.buildLiveMessage(snap));
    });

    const auto uiFile = exeDir() / "ui" / "index.html";
    const std::string uri = "file://" + uiFile.string();
    webkit_web_view_load_uri(app.webView, uri.c_str());

    gtk_widget_show_all(app.window);
    gtk_main();

    app.engine.stop();
    return 0;
}
