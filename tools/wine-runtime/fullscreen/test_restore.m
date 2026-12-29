/* Exercise the driver's actual switch logic without instantiating AppKit. */
#import <Foundation/Foundation.h>
#import <AppKit/NSWindow.h>
#include <assert.h>

/* The win32u preflight uses these Win32 constants. */
#define WS_POPUP 0x80000000u
#define WS_CHILD 0x40000000u
#define WS_MINIMIZE 0x20000000u
#define WS_VISIBLE 0x10000000u
#define WS_CAPTION 0x00c00000u
enum { SW_HIDE = 0, SW_SHOWMINIMIZED = 2, SW_MINIMIZE = 6, SW_SHOWMINNOACTIVE = 7,
       SW_RESTORE = 9, SW_FORCEMINIMIZE = 11 };
#include "wine/rosilicon_fullscreen.h"

@interface TestScreen : NSObject
@property NSRect visibleFrame;
@end
@implementation TestScreen
@end

@interface TestWindow : NSObject
@end
@implementation TestWindow
@end

@interface WineWindow : TestWindow
@property (copy) NSString *title;
@property BOOL fixedFullscreen, disabled, noForeground, preventsAppActivation;
@property BOOL isExcludedFromWindowsMenu, presentsVisibleContent, wouldBeVisible;
@property BOOL isMiniaturized, fullscreen, isKeyWindow, isVisible;
@property NSWindowStyleMask styleMask;
@property NSRect frame;
@property TestWindow *parentWindow;
@property TestScreen *screen;
@property BOOL isWin32Minimized;
@property int deminiaturized, restores, ordered, focusRequests;
@end
@implementation WineWindow
- (void) deminiaturize:(id)sender { self.deminiaturized++; }
- (void) postDidUnminimizeEvent { self.restores++; }
- (void) resumeFullscreenFocus { self.focusRequests++; }
- (void) makeKeyAndOrderFront:(id)sender { self.ordered++; }
@end

@interface TestApplication : NSObject
@property BOOL isActive, isHidden;
@property TestWindow *modalWindow;
@end
@implementation TestApplication
@end

#define NSWindow TestWindow
#define NSApplication TestApplication
#include "cocoa_restore.h"

static NSString *const game = @"com.rosilicon.wine.game";

static void check_patch_client(void)
{
    NSString *updater = @"com.rosilicon.wine.updater";
    WineWindow *window = [WineWindow new];
    window.isVisible = window.wouldBeVisible = window.presentsVisibleContent = YES;
    window.title = @"Patch Client";
    assert(patch_client_window(updater, window));
    assert(!fullscreen_switch_target(updater, window, YES));
    for (NSString *other in @[game, @"com.rosilicon.wine.setup", @"com.rosilicon.wine"])
        assert(!patch_client_window(other, window));

    window.disabled = YES; /* A modal dialog can temporarily disable the patcher. */
    assert(patch_client_window(updater, window));
    window.disabled = NO;
    window.parentWindow = [TestWindow new];
    assert(!patch_client_window(updater, window));
    window.parentWindow = nil;
    window.preventsAppActivation = YES;
    assert(!patch_client_window(updater, window));
    window.preventsAppActivation = NO;
    window.title = @"Patch Client Error";
    assert(!patch_client_window(updater, window));
    window.title = @"";
    assert(!patch_client_window(updater, window));
}

static void check_minimize_requests(void)
{
    unsigned int gameStyle = WS_VISIBLE | WS_POPUP;
    assert(rosilicon_minimize_candidate(gameStyle, SW_MINIMIZE));
    assert(rosilicon_minimize_candidate(gameStyle, SW_SHOWMINIMIZED));
    assert(rosilicon_minimize_candidate(gameStyle, SW_SHOWMINNOACTIVE));
    assert(!rosilicon_minimize_candidate(gameStyle, SW_FORCEMINIMIZE));
    assert(!rosilicon_minimize_candidate(gameStyle, SW_HIDE));
    assert(!rosilicon_minimize_candidate(gameStyle, SW_RESTORE));
    assert(!rosilicon_minimize_candidate(WS_POPUP, SW_MINIMIZE));
    assert(!rosilicon_minimize_candidate(WS_VISIBLE, SW_MINIMIZE));
    assert(!rosilicon_minimize_candidate(gameStyle | WS_CAPTION, SW_MINIMIZE));
    assert(!rosilicon_minimize_candidate(gameStyle | WS_CHILD, SW_MINIMIZE));
    assert(!rosilicon_minimize_candidate(gameStyle | WS_MINIMIZE, SW_MINIMIZE));
}

int main(void)
{
    @autoreleasepool
    {
        check_minimize_requests();
        check_patch_client();
        TestApplication *app = [TestApplication new];
        WineWindow *window = [WineWindow new];
        window.isVisible = window.wouldBeVisible = window.presentsVisibleContent = YES;
        window.fullscreen = YES;

        assert(!fullscreen_switch_target(game, nil, YES));
        assert(!fullscreen_switch_target(game, [TestWindow new], YES));
        for (NSString *other in @[@"com.rosilicon.wine", @"com.rosilicon.wine.setup", @"com.rosilicon.wine.updater"])
            assert(!fullscreen_switch_target(other, window, YES));
        for (NSString *flag in @[@"fixedFullscreen", @"disabled", @"noForeground", @"preventsAppActivation",
                                  @"isMiniaturized", @"isExcludedFromWindowsMenu"])
        {
            [window setValue:@YES forKey:flag];
            assert(!fullscreen_switch_target(game, window, YES));
            [window setValue:@NO forKey:flag];
        }
        window.parentWindow = [TestWindow new];
        assert(!fullscreen_switch_target(game, window, YES));
        window.parentWindow = nil;
        window.styleMask = NSWindowStyleMaskFullScreen;
        assert(!fullscreen_switch_target(game, window, YES));
        window.styleMask = NSWindowStyleMaskTitled;
        assert(!fullscreen_switch_target(game, window, YES));
        window.styleMask = NSWindowStyleMaskBorderless;

        WineWindow *target = fullscreen_switch_target(game, window, NO);
        assert(target == window);
        /* Either side can signal focus loss first. A normal foreground
         * minimize, even while a different game is switching, still works. */
        app.isActive = window.isKeyWindow = YES;
        assert(!fullscreen_switch_in_progress(window, nil, app, YES));
        assert(!fullscreen_switch_in_progress(window, [WineWindow new], app, YES));
        assert(fullscreen_switch_in_progress(window, target, app, YES));
        assert(fullscreen_switch_in_progress(window, nil, app, NO));
        window.isKeyWindow = NO;
        assert(fullscreen_switch_in_progress(window, nil, app, YES));
        window.isKeyWindow = YES;
        app.isActive = NO;
        assert(fullscreen_switch_in_progress(window, nil, app, YES));
        window.isKeyWindow = NO;

        /* The game releases its display. Unhide arrives before activation. */
        window.fullscreen = NO;
        assert(!fullscreen_switch_target(game, window, NO));
        assert(fullscreen_switch_target(game, window, YES) == window);
        assert(restore_fullscreen_game(&target, app) && target == window);
        assert(!window.restores && !window.ordered);
        app.isActive = YES;
        assert(restore_fullscreen_game(&target, app) && !target);
        assert(!window.restores && window.ordered == 1 && !window.deminiaturized);
        assert(!restore_fullscreen_game(&target, app) && !window.restores);

        /* Activation before unhide. A switcher already made the window key. */
        window.screen = [TestScreen new];
        window.screen.visibleFrame = NSMakeRect(-1728, 0, 1728, 1080);
        window.frame = window.screen.visibleFrame;
        target = fullscreen_switch_target(game, window, NO);
        assert(target == window);
        app.isHidden = YES;
        assert(restore_fullscreen_game(&target, app) && target == window);
        assert(!window.restores && window.ordered == 1 && !window.focusRequests);
        app.isHidden = NO;
        window.isKeyWindow = YES;
        assert(restore_fullscreen_game(&target, app) && !target);
        assert(!window.restores && window.ordered == 1 && window.focusRequests == 1);
        assert(!fullscreen_switch_in_progress(window, target, app, YES));

        /* A previously iconic HWND still needs one restore from its owner. */
        target = window;
        window.isWin32Minimized = YES;
        assert(restore_fullscreen_game(&target, app) && !target);
        assert(!restore_fullscreen_game(&target, app));
        assert(window.restores == 1 && window.focusRequests == 1);
        window.isWin32Minimized = NO;

        /* Don't issue two Win32 restores if AppKit already minimized it. */
        target = window;
        window.isMiniaturized = YES;
        assert(restore_fullscreen_game(&target, app) && !target);
        assert(window.deminiaturized == 1 && window.restores == 1);
        window.isMiniaturized = NO;

        /* Never override a dialog or a return to windowed mode. */
        target = window;
        app.modalWindow = [TestWindow new];
        assert(restore_fullscreen_game(&target, app) && !target);
        app.modalWindow = nil;
        target = window;
        window.styleMask = NSWindowStyleMaskTitled;
        assert(restore_fullscreen_game(&target, app) && !target);
        assert(window.restores == 1 && window.ordered == 1 && window.deminiaturized == 1);
        assert(window.focusRequests == 1);
        puts("Patch Client identification and dedicated fullscreen switching passed.");
    }
    return 0;
}
