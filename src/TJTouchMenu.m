#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <ApplicationServices/ApplicationServices.h>
#include <signal.h>
#include <unistd.h>

#define AUTO_DISPLAY_INDEX -1

@interface TJTouchAppDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSStatusItem *statusItem;
@property(nonatomic, strong) NSMenu *menu;
@property(nonatomic, strong) NSMenu *displayMenu;
@property(nonatomic, strong) NSTask *task;
@property(nonatomic, assign) NSInteger displayIndex;
@property(nonatomic, assign) BOOL twoFingerEnabled;
@property(nonatomic, assign) BOOL systemGesturesEnabled;
@property(nonatomic, assign) BOOL startOnLaunch;
@property(nonatomic, assign) pid_t helperPID;
@property(nonatomic, strong) NSMutableString *helperOutputBuffer;
@end

@implementation TJTouchAppDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    id savedDisplayIndex = [[NSUserDefaults standardUserDefaults] objectForKey:@"displayIndex"];
    self.displayIndex = savedDisplayIndex == nil ? AUTO_DISPLAY_INDEX : [savedDisplayIndex integerValue];
    self.twoFingerEnabled = [[[NSUserDefaults standardUserDefaults] objectForKey:@"twoFingerEnabled"] boolValue];
    self.systemGesturesEnabled = [[[NSUserDefaults standardUserDefaults] objectForKey:@"systemGesturesEnabled"] boolValue];
    self.startOnLaunch = [[NSUserDefaults standardUserDefaults] objectForKey:@"startOnLaunch"] == nil ? YES : [[[NSUserDefaults standardUserDefaults] objectForKey:@"startOnLaunch"] boolValue];

    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    NSImage *statusImage = [NSImage imageNamed:@"StatusIconTemplate"];
    if (statusImage != nil) {
        statusImage.template = YES;
        statusImage.size = NSMakeSize(28.0, 28.0);
        self.statusItem.button.image = statusImage;
    } else {
        self.statusItem.button.title = @"TJ";
    }
    self.statusItem.button.toolTip = @"TJ Touchscreen";

    [self rebuildMenu];

    if (self.startOnLaunch) {
        [self startBridge:nil];
    }
}

- (void)applicationWillTerminate:(NSNotification *)notification {
    (void)notification;
    [self stopBridge:nil];
}

- (NSString *)helperPath {
    NSString *path = [[NSBundle mainBundle] pathForResource:@"tjtouch-helper" ofType:nil];
    if (path != nil) return path;
    return [[[NSBundle mainBundle] bundlePath] stringByAppendingPathComponent:@"Contents/Resources/tjtouch-helper"];
}

- (void)saveDefaults {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    [defaults setInteger:self.displayIndex forKey:@"displayIndex"];
    [defaults setBool:self.twoFingerEnabled forKey:@"twoFingerEnabled"];
    [defaults setBool:self.systemGesturesEnabled forKey:@"systemGesturesEnabled"];
    [defaults setBool:self.startOnLaunch forKey:@"startOnLaunch"];
    [defaults synchronize];
}

- (BOOL)isRunning {
    return self.task != nil && self.task.isRunning;
}

- (void)waitForHelperExitWithPID:(pid_t)pid {
    if (pid <= 0) return;

    for (int i = 0; i < 20; i++) {
        if (kill(pid, 0) != 0) return;
        usleep(50000);
    }

    kill(pid, SIGKILL);
}

- (void)rebuildMenu {
    self.menu = [[NSMenu alloc] initWithTitle:@"TJ Touchscreen"];

    NSMenuItem *state = [[NSMenuItem alloc] initWithTitle:[self isRunning] ? @"Running" : @"Stopped" action:nil keyEquivalent:@""];
    [self.menu addItem:state];
    [self.menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *startStop = [[NSMenuItem alloc] initWithTitle:[self isRunning] ? @"Stop" : @"Start" action:[self isRunning] ? @selector(stopBridge:) : @selector(startBridge:) keyEquivalent:@""];
    startStop.target = self;
    [self.menu addItem:startStop];

    NSMenuItem *requestPermissions = [[NSMenuItem alloc] initWithTitle:@"Request Permissions" action:@selector(requestPermissions:) keyEquivalent:@""];
    requestPermissions.target = self;
    [self.menu addItem:requestPermissions];

    [self.menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *displayRoot = [[NSMenuItem alloc] initWithTitle:@"Display" action:nil keyEquivalent:@""];
    self.displayMenu = [[NSMenu alloc] initWithTitle:@"Display"];
    [self populateDisplayMenu];
    displayRoot.submenu = self.displayMenu;
    [self.menu addItem:displayRoot];

    NSMenuItem *twoFinger = [[NSMenuItem alloc] initWithTitle:@"Two-Finger Right Click / Scroll" action:@selector(toggleTwoFinger:) keyEquivalent:@""];
    twoFinger.target = self;
    twoFinger.state = self.twoFingerEnabled ? NSControlStateValueOn : NSControlStateValueOff;
    [self.menu addItem:twoFinger];

    NSMenuItem *systemGestures = [[NSMenuItem alloc] initWithTitle:@"System Gestures" action:@selector(toggleSystemGestures:) keyEquivalent:@""];
    systemGestures.target = self;
    systemGestures.state = self.systemGesturesEnabled ? NSControlStateValueOn : NSControlStateValueOff;
    [self.menu addItem:systemGestures];

    NSMenuItem *startOnLaunch = [[NSMenuItem alloc] initWithTitle:@"Start When App Opens" action:@selector(toggleStartOnLaunch:) keyEquivalent:@""];
    startOnLaunch.target = self;
    startOnLaunch.state = self.startOnLaunch ? NSControlStateValueOn : NSControlStateValueOff;
    [self.menu addItem:startOnLaunch];

    [self.menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *quit = [[NSMenuItem alloc] initWithTitle:@"Quit" action:@selector(quit:) keyEquivalent:@""];
    quit.target = self;
    [self.menu addItem:quit];

    self.statusItem.menu = self.menu;
    if (self.statusItem.button.image == nil) {
        self.statusItem.button.title = [self isRunning] ? @"TJ●" : @"TJ";
    }
}

- (void)populateDisplayMenu {
    uint32_t count = 0;
    CGGetActiveDisplayList(0, NULL, &count);
    CGDirectDisplayID *displays = calloc(count, sizeof(CGDirectDisplayID));
    if (displays == NULL) return;

    CGGetActiveDisplayList(count, displays, &count);
    if (self.displayIndex >= (NSInteger)count) {
        self.displayIndex = AUTO_DISPLAY_INDEX;
    }

    NSMenuItem *autoItem = [[NSMenuItem alloc] initWithTitle:@"Auto" action:@selector(selectDisplay:) keyEquivalent:@""];
    autoItem.target = self;
    autoItem.tag = AUTO_DISPLAY_INDEX;
    autoItem.state = self.displayIndex == AUTO_DISPLAY_INDEX ? NSControlStateValueOn : NSControlStateValueOff;
    [self.displayMenu addItem:autoItem];
    [self.displayMenu addItem:[NSMenuItem separatorItem]];

    for (uint32_t i = 0; i < count; i++) {
        CGRect bounds = CGDisplayBounds(displays[i]);
        NSString *title = [NSString stringWithFormat:@"%u: %.0fx%.0f at %.0f,%.0f%@", i, bounds.size.width, bounds.size.height, bounds.origin.x, bounds.origin.y, CGDisplayIsMain(displays[i]) ? @" (Main)" : @""];
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:@selector(selectDisplay:) keyEquivalent:@""];
        item.target = self;
        item.tag = (NSInteger)i;
        item.state = self.displayIndex == (NSInteger)i ? NSControlStateValueOn : NSControlStateValueOff;
        [self.displayMenu addItem:item];
    }

    free(displays);
}

- (NSArray<NSString *> *)runArguments {
    NSString *display = self.displayIndex == AUTO_DISPLAY_INDEX ? @"auto" : [NSString stringWithFormat:@"%ld", (long)self.displayIndex];
    NSMutableArray<NSString *> *args = [NSMutableArray arrayWithObjects:@"run", @"--display", display, nil];
    if (self.twoFingerEnabled) {
        [args addObject:@"--two-finger"];
    }
    if (self.systemGesturesEnabled) {
        [args addObject:@"--system-gestures"];
        [args addObject:@"--emit-actions"];
    }
    return args;
}

- (void)openMissionControl {
    [[NSWorkspace sharedWorkspace] launchApplication:@"Mission Control"];
}

- (void)openLaunchpad {
    if (![[NSWorkspace sharedWorkspace] launchApplication:@"Launchpad"]) {
        [[NSWorkspace sharedWorkspace] launchApplication:@"Apps"];
    }
}

- (BOOL)runSystemEventsScript:(NSString *)source {
    NSAppleScript *script = [[NSAppleScript alloc] initWithSource:source];
    NSDictionary *errorInfo = nil;
    NSAppleEventDescriptor *result = [script executeAndReturnError:&errorInfo];
    if (result == nil && errorInfo != nil) {
        NSLog(@"System Events script failed: %@", errorInfo);
        return NO;
    }
    return YES;
}

- (BOOL)requestAutomationPermission {
    return [self runSystemEventsScript:@"tell application \"System Events\" to count processes"];
}

- (void)sendControlArrowWithKeyCode:(NSString *)keyCode {
    NSString *source = [NSString stringWithFormat:@"tell application \"System Events\" to key code %@ using control down", keyCode];
    [self runSystemEventsScript:source];
}

- (void)performHelperAction:(NSString *)action {
    if ([action isEqualToString:@"mission-control"]) {
        [self openMissionControl];
    } else if ([action isEqualToString:@"control-down"]) {
        [self sendControlArrowWithKeyCode:@"125"];
    } else if ([action isEqualToString:@"control-left"]) {
        [self sendControlArrowWithKeyCode:@"123"];
    } else if ([action isEqualToString:@"control-right"]) {
        [self sendControlArrowWithKeyCode:@"124"];
    } else if ([action isEqualToString:@"launchpad"]) {
        [self openLaunchpad];
    } else if ([action isEqualToString:@"show-desktop"]) {
        [self runSystemEventsScript:@"tell application \"System Events\" to key code 103"];
    }
}

- (void)consumeHelperOutputData:(NSData *)data {
    if (data.length == 0) return;

    NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (text.length == 0) return;

    if (self.helperOutputBuffer == nil) {
        self.helperOutputBuffer = [NSMutableString string];
    }
    [self.helperOutputBuffer appendString:text];

    while (YES) {
        NSRange newline = [self.helperOutputBuffer rangeOfCharacterFromSet:[NSCharacterSet newlineCharacterSet]];
        if (newline.location == NSNotFound) break;

        NSString *line = [self.helperOutputBuffer substringToIndex:newline.location];
        [self.helperOutputBuffer deleteCharactersInRange:NSMakeRange(0, newline.location + newline.length)];

        NSString *prefix = @"TJTOUCH_ACTION ";
        if ([line hasPrefix:prefix]) {
            NSString *action = [line substringFromIndex:prefix.length];
            dispatch_async(dispatch_get_main_queue(), ^{
                [self performHelperAction:action];
            });
        }
    }
}

- (void)startBridge:(id)sender {
    (void)sender;
    if ([self isRunning]) return;

    NSTask *task = [[NSTask alloc] init];
    task.launchPath = [self helperPath];
    task.arguments = [self runArguments];
    NSPipe *stdoutPipe = [NSPipe pipe];
    NSPipe *stderrPipe = [NSPipe pipe];
    task.standardOutput = stdoutPipe;
    task.standardError = stderrPipe;
    self.helperOutputBuffer = [NSMutableString string];

    __weak TJTouchAppDelegate *weakSelf = self;
    stdoutPipe.fileHandleForReading.readabilityHandler = ^(NSFileHandle *handle) {
        NSData *data = handle.availableData;
        TJTouchAppDelegate *strongSelf = weakSelf;
        if (strongSelf != nil) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [strongSelf consumeHelperOutputData:data];
            });
        }
    };
    stderrPipe.fileHandleForReading.readabilityHandler = ^(NSFileHandle *handle) {
        (void)handle.availableData;
    };
    task.terminationHandler = ^(NSTask *finishedTask) {
        (void)finishedTask;
        dispatch_async(dispatch_get_main_queue(), ^{
            TJTouchAppDelegate *strongSelf = weakSelf;
            if (strongSelf == nil) return;
            if ([finishedTask.standardOutput isKindOfClass:[NSPipe class]]) {
                ((NSPipe *)finishedTask.standardOutput).fileHandleForReading.readabilityHandler = nil;
            }
            if ([finishedTask.standardError isKindOfClass:[NSPipe class]]) {
                ((NSPipe *)finishedTask.standardError).fileHandleForReading.readabilityHandler = nil;
            }
            strongSelf.task = nil;
            strongSelf.helperPID = 0;
            strongSelf.helperOutputBuffer = nil;
            [strongSelf rebuildMenu];
        });
    };

    @try {
        [task launch];
        self.task = task;
        self.helperPID = task.processIdentifier;
    } @catch (NSException *exception) {
        NSAlert *alert = [[NSAlert alloc] init];
        alert.messageText = @"Could not start TJ Touchscreen";
        alert.informativeText = exception.reason ?: @"Unknown error";
        [alert runModal];
    }

    [self rebuildMenu];
}

- (void)stopBridge:(id)sender {
    (void)sender;
    NSTask *task = self.task;
    pid_t pid = self.helperPID;

    if ([self isRunning]) {
        [task terminate];
        [self waitForHelperExitWithPID:pid];
    }

    self.task = nil;
    self.helperPID = 0;
    self.helperOutputBuffer = nil;
    [self rebuildMenu];
}

- (void)restartIfRunning {
    if (![self isRunning]) return;
    [self stopBridge:nil];
    [self startBridge:nil];
}

- (void)requestPermissions:(id)sender {
    (void)sender;
    NSDictionary *options = @{ (__bridge NSString *)kAXTrustedCheckOptionPrompt: @YES };
    BOOL trusted = AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
    BOOL automation = [self requestAutomationPermission];

    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = trusted && automation ? @"Permissions are ready" : @"Permission request sent";
    alert.informativeText = trusted && automation
        ? @"TJTouch can post mouse and keyboard events and trigger System Events shortcuts."
        : @"Grant TJTouch in System Settings > Privacy & Security > Accessibility and Automation. Input Monitoring may still be required for the bundled helper.";
    [alert runModal];
}

- (void)selectDisplay:(NSMenuItem *)sender {
    self.displayIndex = sender.tag;
    [self saveDefaults];
    [self restartIfRunning];
    [self rebuildMenu];
}

- (void)toggleTwoFinger:(id)sender {
    (void)sender;
    self.twoFingerEnabled = !self.twoFingerEnabled;
    [self saveDefaults];
    [self restartIfRunning];
    [self rebuildMenu];
}

- (void)toggleSystemGestures:(id)sender {
    (void)sender;
    self.systemGesturesEnabled = !self.systemGesturesEnabled;
    [self saveDefaults];
    [self restartIfRunning];
    [self rebuildMenu];
}

- (void)toggleStartOnLaunch:(id)sender {
    (void)sender;
    self.startOnLaunch = !self.startOnLaunch;
    [self saveDefaults];
    [self rebuildMenu];
}

- (void)quit:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

@end

int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;

    @autoreleasepool {
        NSApplication *application = [NSApplication sharedApplication];
        TJTouchAppDelegate *delegate = [[TJTouchAppDelegate alloc] init];
        application.delegate = delegate;
        [application setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [application run];
    }

    return 0;
}
