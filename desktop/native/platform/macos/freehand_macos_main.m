/**
 * @file desktop/native/platform/macos/freehand_macos_main.m
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Minimal macOS Cocoa + WKWebView native backend implementing FreeHand's Platform Abstraction
 *   Layer (freehand_platform.h), reusing the OS-independent C99 core protocol and origin guard.
 *
 * @role        macos-pal-webview
 * @invariants  OS-native WKWebView (zero bundled Chromium) | loopback origin confinement | volatile wipe
 * @connects    core/freehand_safe_memory.h, core/freehand_bridge_protocol.h, core/freehand_platform.h -> this
 * @depends
 *   - <Cocoa/Cocoa.h>, <WebKit/WebKit.h>: native macOS window, menus, NSOpenPanel, and WKWebView.
 * @verified_by desktop/native/CMakeLists.txt (macOS build target)
 * @abi         Objective-C / ISO C99 bridge (macOS arm64 & x86_64)
 */

#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>

#include "freehand_bridge_protocol.h"
#include "freehand_platform.h"
#include "freehand_safe_memory.h"

const char *freehand_platform_identifier(void)
{
    return "darwin";
}

freehand_platform_kind_t freehand_platform_kind(void)
{
    return FREEHAND_PLATFORM_MACOS_WKWEBVIEW;
}

freehand_status_t freehand_platform_open_external_url(const char *external_url_utf8)
{
    if (external_url_utf8 == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_has_text_prefix(external_url_utf8, "http://", (size_t)FREEHAND_URL_CAPACITY)
            && !freehand_has_text_prefix(external_url_utf8, "https://", (size_t)FREEHAND_URL_CAPACITY)) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    NSString *urlText = [NSString stringWithUTF8String:external_url_utf8];
    NSURL *targetUrl = (urlText != nil) ? [NSURL URLWithString:urlText] : nil;
    if (targetUrl != nil) {
        [[NSWorkspace sharedWorkspace] openURL:targetUrl];
        return FREEHAND_STATUS_OK;
    }
    return FREEHAND_STATUS_INVALID_ARGUMENT;
}

@interface FreehandMacAppDelegate : NSObject <NSApplicationDelegate, WKNavigationDelegate>
@property (strong) NSWindow *mainWindow;
@property (strong) WKWebView *webView;
@property (strong) NSTask *serverTask;
@end

static char global_macos_origin_utf8[FREEHAND_URL_CAPACITY];

@implementation FreehandMacAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    char script_utf8[FREEHAND_MESSAGE_CAPACITY];
    WKWebViewConfiguration *config = [[WKWebViewConfiguration alloc] init];
    if (freehand_build_bridge_bootstrap_script(
            freehand_platform_identifier(),
            "window.webkit.messageHandlers.freehand.postMessage(JSON.stringify(obj))",
            "",
            script_utf8,
            sizeof(script_utf8)) == FREEHAND_STATUS_OK) {
        NSString *js = [NSString stringWithUTF8String:script_utf8];
        WKUserScript *userScript = [[WKUserScript alloc] initWithSource:js
                                                          injectionTime:WKUserScriptInjectionTimeAtDocumentStart
                                                       forMainFrameOnly:YES];
        [config.userContentController addUserScript:userScript];
    }

    NSRect frame = NSMakeRect(0, 0, 1280, 860);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                              | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    self.mainWindow = [[NSWindow alloc] initWithContentRect:frame
                                                  styleMask:style
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    [self.mainWindow setTitle:@"Freehand"];
    [self.mainWindow center];
    self.webView = [[WKWebView alloc] initWithFrame:frame configuration:config];
    self.webView.navigationDelegate = self;
    [self.mainWindow setContentView:self.webView];
    [self.mainWindow makeKeyAndOrderFront:nil];
    [self startLocalServer];
}

- (void)startLocalServer {
    NSPipe *stdoutPipe = [NSPipe pipe];
    self.serverTask = [[NSTask alloc] init];
    self.serverTask.executableURL = [NSURL fileURLWithPath:@"/usr/bin/env"];
    self.serverTask.arguments = @[ @"freehand", @"web", @"--json" ];
    self.serverTask.standardOutput = stdoutPipe;
    NSError *launchError = nil;
    if (![self.serverTask launchAndReturnError:&launchError]) {
        return;
    }
    NSData *lineData = [[stdoutPipe fileHandleForReading] availableData];
    NSString *lineText = [[NSString alloc] initWithData:lineData encoding:NSUTF8StringEncoding];
    const char *rawUtf8 = [lineText UTF8String];
    char url_utf8[FREEHAND_URL_CAPACITY];
    if ((rawUtf8 != NULL)
            && (freehand_extract_json_string_field(rawUtf8, "url", url_utf8, sizeof(url_utf8)) == FREEHAND_STATUS_OK)
            && (freehand_extract_loopback_origin_utf8(
                    url_utf8,
                    global_macos_origin_utf8,
                    sizeof(global_macos_origin_utf8)) == FREEHAND_STATUS_OK)) {
        NSURL *target = [NSURL URLWithString:[NSString stringWithUTF8String:url_utf8]];
        if (target != nil) {
            [self.webView loadRequest:[NSURLRequest requestWithURL:target]];
        }
        (void)freehand_zero_memory(url_utf8, sizeof(url_utf8), sizeof(url_utf8));
    }
}

- (void)webView:(WKWebView *)webView
    decidePolicyForNavigationAction:(WKNavigationAction *)navigationAction
                    decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler {
    (void)webView;
    const char *uriUtf8 = [[navigationAction.request.URL absoluteString] UTF8String];
    if ((uriUtf8 != NULL) && !freehand_is_allowed_loopback_url_utf8(uriUtf8, global_macos_origin_utf8)) {
        (void)freehand_platform_open_external_url(uriUtf8);
        decisionHandler(WKNavigationActionPolicyCancel);
        return;
    }
    decisionHandler(WKNavigationActionPolicyAllow);
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    if (self.serverTask != nil && self.serverTask.isRunning) {
        [self.serverTask terminate];
    }
    (void)freehand_zero_memory(global_macos_origin_utf8, sizeof(global_macos_origin_utf8), sizeof(global_macos_origin_utf8));
}

@end

int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        NSApplication *app = [NSApplication sharedApplication];
        FreehandMacAppDelegate *delegate = [[FreehandMacAppDelegate alloc] init];
        [app setDelegate:delegate];
        [app run];
    }
    return 0;
}
