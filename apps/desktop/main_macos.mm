#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include "osc/engine.hpp"
#include "osc/ipc_bridge.hpp"
#include "osc/version.hpp"

#include <filesystem>
#include <mach-o/dyld.h>
#include <string>

static std::filesystem::path macExeDir() {
    char buf[4096]{};
    uint32_t sz = sizeof(buf);
    if (_NSGetExecutablePath(buf, &sz) == 0) {
        return std::filesystem::path(buf).parent_path();
    }
    return std::filesystem::current_path();
}

@interface OscAppDelegate : NSObject <NSApplicationDelegate, WKScriptMessageHandler> {
    osc::OpenStreamEngine* _engine;
    osc::IpcBridge* _ipc;
    NSWindow* _window;
    WKWebView* _webView;
}
@end

@implementation OscAppDelegate

- (void)postJson:(const std::string&)jsonStr {
    if (!_webView) return;
    NSString* js = [NSString stringWithFormat:@"if(window.__oscOnHostMessage){window.__oscOnHostMessage(%s);}",
                                              jsonStr.c_str()];
    dispatch_async(dispatch_get_main_queue(), ^{
        [self->_webView evaluateJavaScript:js completionHandler:nil];
    });
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    _engine = new osc::OpenStreamEngine();
    _ipc = new osc::IpcBridge(*_engine);

    std::string err;
    _engine->start(&err);

    __weak OscAppDelegate* weakSelf = self;
    _ipc->setAsyncReplyCallback([weakSelf](std::string msg) {
        OscAppDelegate* strongSelf = weakSelf;
        if (strongSelf) [strongSelf postJson:msg];
    });

    NSRect frame = NSMakeRect(0, 0, 1240, 800);
    _window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    NSString* title = [NSString stringWithFormat:@"OpenStream Control v%s", std::string(osc::kAppVersionString).c_str()];
    [_window setTitle:title];
    [_window center];

    WKUserContentController* ucc = [[WKUserContentController alloc] init];
    [ucc addScriptMessageHandler:self name:@"osc"];
    WKWebViewConfiguration* cfg = [[WKWebViewConfiguration alloc] init];
    cfg.userContentController = ucc;

    _webView = [[WKWebView alloc] initWithFrame:frame configuration:cfg];
    [_window setContentView:_webView];

    _engine->setStateCallback([weakSelf](const osc::EngineLiveSnapshot& snap) {
        OscAppDelegate* strongSelf = weakSelf;
        if (!strongSelf || !strongSelf->_window.isVisible) return;
        [strongSelf postJson:strongSelf->_ipc->buildLiveMessage(snap)];
    });

    auto uiPath = macExeDir() / "ui" / "index.html";
    if (!std::filesystem::exists(uiPath)) {
        uiPath = macExeDir().parent_path() / "Resources" / "ui" / "index.html";
    }
    NSURL* fileUrl = [NSURL fileURLWithPath:[NSString stringWithUTF8String:uiPath.c_str()]];
    [_webView loadFileURL:fileUrl allowingReadAccessToURL:[fileUrl URLByDeletingLastPathComponent]];

    [_window makeKeyAndOrderFront:nil];
}

- (void)userContentController:(WKUserContentController*)userContentController
      didReceiveScriptMessage:(WKScriptMessage*)message {
    (void)userContentController;
    if (![message.body isKindOfClass:[NSString class]]) return;
    std::string raw([(NSString*)message.body UTF8String]);
    std::string reply = _ipc->handleUiMessage(raw);
    if (!reply.empty()) [self postJson:reply];
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    (void)notification;
    if (_engine) {
        _engine->stop();
        delete _ipc;
        delete _engine;
        _ipc = nullptr;
        _engine = nullptr;
    }
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    (void)sender;
    return YES;
}

@end

int main(int argc, const char* argv[]) {
    (void)argc; (void)argv;
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        OscAppDelegate* delegate = [[OscAppDelegate alloc] init];
        [app setDelegate:delegate];
        [app run];
    }
    return 0;
}
