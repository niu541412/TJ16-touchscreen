#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hidsystem/IOHIDLib.h>
#include <stdbool.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DEFAULT_VID 0x04f3
#define DEFAULT_PID 0x2f05
#define AUTO_DISPLAY_INDEX -1
#define MAX_ELEMENTS 4096
#define REPORT_BUFFER_SIZE 4096
#define RAW_TOUCH_X_MAX 3168
#define RAW_TOUCH_Y_MAX 1968
#define MAX_TOUCH_POINTS 10
#define TOUCH_REPORT_HEADER_SIZE 2
#define TOUCH_REPORT_SLOT_SIZE 10
#define TWO_FINGER_TAP_MOVE_LIMIT 45.0
#define TWO_FINGER_SCROLL_STEP 8.0
#define POST_RIGHT_CLICK_SUPPRESS_SECONDS 0.25
#define SYSTEM_GESTURE_TRIGGER_DISTANCE 220.0
#define SYSTEM_GESTURE_AXIS_RATIO 1.35
#define SYSTEM_PINCH_TRIGGER_DISTANCE 120.0
#define SYSTEM_PINCH_AXIS_RATIO 1.10

typedef struct {
    uint16_t x;
    uint16_t y;
} TouchPoint;

typedef struct {
    IOHIDElementCookie cookie;
    int page;
    int usage;
    int min;
    int max;
} ElementInfo;

typedef struct {
    const char *command;
    int vid;
    int pid;
    int display_index;
    bool invert_x;
    bool invert_y;
    bool verbose;
    bool two_finger;
    bool system_gestures;
    bool emit_actions;
} Options;

typedef struct {
    Options options;
    IOHIDManagerRef manager;
    ElementInfo elements[MAX_ELEMENTS];
    size_t element_count;
    double x;
    double y;
    bool have_x;
    bool have_y;
    ElementInfo x_info;
    ElementInfo y_info;
    bool touching;
    bool last_button_down;
    CGRect display_bounds;
    uint8_t report_buffer[REPORT_BUFFER_SIZE];
    bool using_raw_reports;
    bool two_finger_active;
    bool two_finger_moved;
    double two_start_x;
    double two_start_y;
    double two_last_x;
    double two_last_y;
    CFAbsoluteTime suppress_single_until;
    bool system_gesture_active;
    bool system_gesture_triggered;
    double system_start_x;
    double system_start_y;
    double system_start_radius;
} App;

static void open_mission_control(void);
static void open_launchpad(void);
static void send_control_arrow_with_osascript(const char *direction);
static void send_key_with_osascript(const char *key_code);
static void perform_system_action(App *app, const char *action);

static void handle_signal(int signal_number) {
    (void)signal_number;
    CFRunLoopStop(CFRunLoopGetMain());
}

static int parse_int(const char *text) {
    if (strcmp(text, "auto") == 0) {
        return AUTO_DISPLAY_INDEX;
    }
    if (strncmp(text, "0x", 2) == 0 || strncmp(text, "0X", 2) == 0) {
        return (int)strtol(text + 2, NULL, 16);
    }
    return (int)strtol(text, NULL, 10);
}

static const char *usage_label(int page, int usage) {
    if (page == 0x01 && usage == 0x30) return "GenericDesktop/X";
    if (page == 0x01 && usage == 0x31) return "GenericDesktop/Y";
    if (page == 0x09 && usage == 0x01) return "Button/Primary";
    if (page == 0x0d && usage == 0x04) return "Digitizer/TouchScreen";
    if (page == 0x0d && usage == 0x22) return "Digitizer/Finger";
    if (page == 0x0d && usage == 0x30) return "Digitizer/TipPressure-or-X";
    if (page == 0x0d && usage == 0x31) return "Digitizer/BarrelPressure-or-Y";
    if (page == 0x0d && usage == 0x32) return "Digitizer/InRange";
    if (page == 0x0d && usage == 0x42) return "Digitizer/TipSwitch";
    if (page == 0x0d && usage == 0x47) return "Digitizer/Confidence";
    if (page == 0x0d && usage == 0x51) return "Digitizer/ContactIdentifier";
    if (page == 0x0d && usage == 0x54) return "Digitizer/ContactCount";
    return "";
}

static void print_cfstring(CFTypeRef value) {
    if (!value || CFGetTypeID(value) != CFStringGetTypeID()) {
        printf("Unknown");
        return;
    }
    char buffer[256];
    if (CFStringGetCString((CFStringRef)value, buffer, sizeof(buffer), kCFStringEncodingUTF8)) {
        printf("%s", buffer);
    } else {
        printf("Unprintable");
    }
}

static int int_property(IOHIDDeviceRef device, CFStringRef key) {
    CFTypeRef value = IOHIDDeviceGetProperty(device, key);
    if (value && CFGetTypeID(value) == CFNumberGetTypeID()) {
        int result = 0;
        CFNumberGetValue((CFNumberRef)value, kCFNumberIntType, &result);
        return result;
    }
    return 0;
}

static void configure_matching(App *app) {
    CFNumberRef vid = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &app->options.vid);
    CFNumberRef pid = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &app->options.pid);
    const void *keys[] = { CFSTR(kIOHIDVendorIDKey), CFSTR(kIOHIDProductIDKey) };
    const void *values[] = { vid, pid };
    CFDictionaryRef matching = CFDictionaryCreate(
        kCFAllocatorDefault,
        keys,
        values,
        2,
        &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks
    );
    IOHIDManagerSetDeviceMatching(app->manager, matching);
    CFRelease(matching);
    CFRelease(vid);
    CFRelease(pid);
}

static ElementInfo *find_element(App *app, IOHIDElementCookie cookie) {
    for (size_t i = 0; i < app->element_count; i++) {
        if (app->elements[i].cookie == cookie) return &app->elements[i];
    }
    return NULL;
}

static void index_device(App *app, IOHIDDeviceRef device) {
    CFArrayRef elements = IOHIDDeviceCopyMatchingElements(device, NULL, kIOHIDOptionsTypeNone);
    if (!elements) return;

    CFIndex count = CFArrayGetCount(elements);
    for (CFIndex i = 0; i < count && app->element_count < MAX_ELEMENTS; i++) {
        IOHIDElementRef element = (IOHIDElementRef)CFArrayGetValueAtIndex(elements, i);
        ElementInfo info = {
            .cookie = IOHIDElementGetCookie(element),
            .page = (int)IOHIDElementGetUsagePage(element),
            .usage = (int)IOHIDElementGetUsage(element),
            .min = (int)IOHIDElementGetLogicalMin(element),
            .max = (int)IOHIDElementGetLogicalMax(element)
        };
        app->elements[app->element_count++] = info;
    }

    CFRelease(elements);
}

static void print_device(IOHIDDeviceRef device) {
    printf("Device: ");
    print_cfstring(IOHIDDeviceGetProperty(device, CFSTR(kIOHIDManufacturerKey)));
    printf(" ");
    print_cfstring(IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey)));
    printf("\n");
    printf("  transport=");
    print_cfstring(IOHIDDeviceGetProperty(device, CFSTR(kIOHIDTransportKey)));
    printf(" location=0x%08x\n", int_property(device, CFSTR(kIOHIDLocationIDKey)));
}

static void print_elements(IOHIDDeviceRef device) {
    CFArrayRef elements = IOHIDDeviceCopyMatchingElements(device, NULL, kIOHIDOptionsTypeNone);
    if (!elements) {
        printf("  no elements\n");
        return;
    }

    CFIndex count = CFArrayGetCount(elements);
    for (CFIndex i = 0; i < count; i++) {
        IOHIDElementRef element = (IOHIDElementRef)CFArrayGetValueAtIndex(elements, i);
        int page = (int)IOHIDElementGetUsagePage(element);
        int usage = (int)IOHIDElementGetUsage(element);
        printf(
            "  type=%u report=%u cookie=%ld page=0x%02x usage=0x%02x %s logical=%ld...%ld\n",
            (unsigned)IOHIDElementGetType(element),
            (unsigned)IOHIDElementGetReportID(element),
            (long)IOHIDElementGetCookie(element),
            page,
            usage,
            usage_label(page, usage),
            (long)IOHIDElementGetLogicalMin(element),
            (long)IOHIDElementGetLogicalMax(element)
        );
    }

    CFRelease(elements);
}

static void load_matched_devices(App *app, bool print) {
    CFSetRef devices = IOHIDManagerCopyDevices(app->manager);
    if (!devices) return;

    CFIndex count = CFSetGetCount(devices);
    IOHIDDeviceRef *values = calloc((size_t)count, sizeof(IOHIDDeviceRef));
    if (!values) {
        CFRelease(devices);
        return;
    }

    CFSetGetValues(devices, (const void **)values);
    for (CFIndex i = 0; i < count; i++) {
        if (print) {
            print_device(values[i]);
            print_elements(values[i]);
        }
        index_device(app, values[i]);
    }

    free(values);
    CFRelease(devices);
}

static double normalize_value(double value, int min, int max) {
    if (max <= min) return 0.0;
    double normalized = (value - min) / (double)(max - min);
    if (normalized < 0.0) return 0.0;
    if (normalized > 1.0) return 1.0;
    return normalized;
}

static CGPoint map_raw_point(App *app, double raw_x, double raw_y) {
    double x = normalize_value(raw_x, 0, RAW_TOUCH_X_MAX);
    double y = normalize_value(raw_y, 0, RAW_TOUCH_Y_MAX);
    if (app->options.invert_x) x = 1.0 - x;
    if (app->options.invert_y) y = 1.0 - y;

    return CGPointMake(
        app->display_bounds.origin.x + x * app->display_bounds.size.width,
        app->display_bounds.origin.y + y * app->display_bounds.size.height
    );
}

static double distance_between(double x1, double y1, double x2, double y2) {
    double dx = x1 - x2;
    double dy = y1 - y2;
    return sqrt(dx * dx + dy * dy);
}

static double average_radius(TouchPoint *points, int count, double center_x, double center_y) {
    if (count <= 0) return 0.0;

    double radius = 0.0;
    for (int i = 0; i < count; i++) {
        radius += distance_between(points[i].x, points[i].y, center_x, center_y);
    }
    return radius / count;
}

static int choose_auto_display(CGDirectDisplayID *displays, uint32_t count) {
    if (count == 0) return -1;
    if (count == 1) return 0;

    int non_main_count = 0;
    int only_non_main = -1;
    for (uint32_t i = 0; i < count; i++) {
        if (!CGDisplayIsMain(displays[i])) {
            non_main_count++;
            only_non_main = (int)i;
        }
    }
    if (non_main_count == 1) return only_non_main;

    const double touch_aspect = (double)RAW_TOUCH_X_MAX / (double)RAW_TOUCH_Y_MAX;
    double best_score = 1000000.0;
    int best_index = 0;
    for (uint32_t i = 0; i < count; i++) {
        CGRect bounds = CGDisplayBounds(displays[i]);
        if (bounds.size.height <= 0.0) continue;

        double display_aspect = bounds.size.width / bounds.size.height;
        double score = fabs(display_aspect - touch_aspect);
        if (CGDisplayIsMain(displays[i])) {
            score += 0.25;
        }
        if (score < best_score) {
            best_score = score;
            best_index = (int)i;
        }
    }
    return best_index;
}

static bool configure_display(App *app) {
    uint32_t count = 0;
    CGGetActiveDisplayList(0, NULL, &count);
    CGDirectDisplayID *displays = calloc(count, sizeof(CGDirectDisplayID));
    if (!displays) return false;

    CGGetActiveDisplayList(count, displays, &count);
    if (app->options.display_index == AUTO_DISPLAY_INDEX) {
        app->options.display_index = choose_auto_display(displays, count);
    }

    if (app->options.display_index < 0 || app->options.display_index >= (int)count) {
        fprintf(stderr, "Display index %d is out of range. Active displays: %u\n", app->options.display_index, count);
        for (uint32_t i = 0; i < count; i++) {
            CGRect b = CGDisplayBounds(displays[i]);
            printf("  %u: x=%d y=%d w=%d h=%d\n", i, (int)b.origin.x, (int)b.origin.y, (int)b.size.width, (int)b.size.height);
        }
        free(displays);
        return false;
    }

    app->display_bounds = CGDisplayBounds(displays[app->options.display_index]);
    free(displays);
    return true;
}

static int command_displays(void) {
    uint32_t count = 0;
    CGGetActiveDisplayList(0, NULL, &count);
    CGDirectDisplayID *displays = calloc(count, sizeof(CGDirectDisplayID));
    if (!displays) return 2;

    CGGetActiveDisplayList(count, displays, &count);
    for (uint32_t i = 0; i < count; i++) {
        CGRect b = CGDisplayBounds(displays[i]);
        printf(
            "%u: id=%u x=%d y=%d w=%d h=%d%s\n",
            i,
            displays[i],
            (int)b.origin.x,
            (int)b.origin.y,
            (int)b.size.width,
            (int)b.size.height,
            CGDisplayIsMain(displays[i]) ? " main" : ""
        );
    }

    free(displays);
    return 0;
}

static const char *access_label(IOHIDAccessType access) {
    switch (access) {
    case kIOHIDAccessTypeGranted:
        return "granted";
    case kIOHIDAccessTypeDenied:
        return "denied";
    case kIOHIDAccessTypeUnknown:
        return "unknown";
    default:
        return "unknown";
    }
}

static int command_access(void) {
    if (__builtin_available(macOS 10.15, *)) {
        IOHIDAccessType listen = IOHIDCheckAccess(kIOHIDRequestTypeListenEvent);
        IOHIDAccessType post = IOHIDCheckAccess(kIOHIDRequestTypePostEvent);

        printf("Listen HID events: %s\n", access_label(listen));
        printf("Post HID events:   %s\n", access_label(post));

        if (listen != kIOHIDAccessTypeGranted) {
            printf("Requesting Input Monitoring access...\n");
            bool requested = IOHIDRequestAccess(kIOHIDRequestTypeListenEvent);
            printf("Input Monitoring request returned: %s\n", requested ? "true" : "false");
        }

        if (post != kIOHIDAccessTypeGranted) {
            printf("Requesting event-posting access...\n");
            bool requested = IOHIDRequestAccess(kIOHIDRequestTypePostEvent);
            printf("Event-posting request returned: %s\n", requested ? "true" : "false");
        }

        printf("Restart this terminal app after changing permissions.\n");
        return 0;
    } else {
        printf("Automatic HID permission checks are available on macOS 10.15 or newer.\n");
        printf("On older macOS versions, grant Accessibility permission manually if prompted.\n");
        return 0;
    }
}

static int command_shortcut_test(void) {
    printf("Opening Mission Control, then sending Control-Down, Control-Left, Control-Right, Launchpad, and Show Desktop.\n");
    open_mission_control();
    usleep(500000);
    send_control_arrow_with_osascript("125");
    usleep(500000);
    send_control_arrow_with_osascript("123");
    usleep(500000);
    send_control_arrow_with_osascript("124");
    usleep(500000);
    open_launchpad();
    usleep(500000);
    send_key_with_osascript("103");
    return 0;
}

static int command_shortcut_one(const char *direction) {
    if (strcmp(direction, "up") == 0) {
        open_mission_control();
    } else if (strcmp(direction, "down") == 0) {
        send_control_arrow_with_osascript("125");
    } else if (strcmp(direction, "left") == 0) {
        send_control_arrow_with_osascript("123");
    } else if (strcmp(direction, "right") == 0) {
        send_control_arrow_with_osascript("124");
    } else if (strcmp(direction, "launchpad") == 0) {
        open_launchpad();
    } else if (strcmp(direction, "desktop") == 0) {
        send_key_with_osascript("103");
    } else {
        fprintf(stderr, "Unknown shortcut direction: %s\n", direction);
        fprintf(stderr, "Use one of: up, down, left, right, launchpad, desktop\n");
        return 2;
    }
    return 0;
}

static void post_mouse_event(CGEventType type, CGPoint point, CGMouseButton button) {
    CGEventRef event = CGEventCreateMouseEvent(NULL, type, point, button);
    if (!event) return;
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
}

static void post_right_click(CGPoint point) {
    post_mouse_event(kCGEventRightMouseDown, point, kCGMouseButtonRight);
    post_mouse_event(kCGEventRightMouseUp, point, kCGMouseButtonRight);
}

static void open_mission_control(void) {
    int result = system("/usr/bin/open -a 'Mission Control' >/dev/null 2>&1");
    if (result != 0) {
        fprintf(stderr, "Failed to open Mission Control: %d\n", result);
    }
}

static void open_launchpad(void) {
    int result = system("/usr/bin/open -a 'Launchpad' >/dev/null 2>&1");
    if (result != 0) {
        result = system("/usr/bin/open -a 'Apps' >/dev/null 2>&1");
    }
    if (result != 0) {
        fprintf(stderr, "Failed to open Launchpad/Apps: %d\n", result);
    }
}

static void send_key_with_osascript(const char *key_code) {
    char command[256];
    snprintf(
        command,
        sizeof(command),
        "/usr/bin/osascript -e 'tell application \"System Events\" to key code %s' >/dev/null 2>&1",
        key_code
    );
    int result = system(command);
    if (result != 0) {
        fprintf(stderr, "Failed to send key %s: %d\n", key_code, result);
    }
}

static void send_control_arrow_with_osascript(const char *direction) {
    char command[256];
    snprintf(
        command,
        sizeof(command),
        "/usr/bin/osascript -e 'tell application \"System Events\" to key code %s using control down' >/dev/null 2>&1",
        direction
    );
    int result = system(command);
    if (result != 0) {
        fprintf(stderr, "Failed to send Control-%s: %d\n", direction, result);
    }
}

static void emit_system_action(const char *action) {
    printf("TJTOUCH_ACTION %s\n", action);
    fflush(stdout);
}

static void perform_system_action(App *app, const char *action) {
    if (app->options.emit_actions) {
        emit_system_action(action);
        return;
    }

    if (strcmp(action, "mission-control") == 0) {
        open_mission_control();
    } else if (strcmp(action, "control-down") == 0) {
        send_control_arrow_with_osascript("125");
    } else if (strcmp(action, "control-left") == 0) {
        send_control_arrow_with_osascript("123");
    } else if (strcmp(action, "control-right") == 0) {
        send_control_arrow_with_osascript("124");
    } else if (strcmp(action, "launchpad") == 0) {
        open_launchpad();
    } else if (strcmp(action, "show-desktop") == 0) {
        send_key_with_osascript("103");
    }
}

static void post_scroll(double raw_dx, double raw_dy) {
    int32_t scroll_x = (int32_t)(raw_dx * 1.5);
    int32_t scroll_y = (int32_t)(raw_dy * 1.5);
    if (scroll_x == 0 && scroll_y == 0) return;

    CGEventRef event = CGEventCreateScrollWheelEvent(
        NULL,
        kCGScrollEventUnitPixel,
        2,
        scroll_y,
        scroll_x
    );
    if (!event) return;
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
}

static void post_pointer(App *app, bool force_button) {
    if (!app->have_x || !app->have_y) return;

    double x = normalize_value(app->x, app->x_info.min, app->x_info.max);
    double y = normalize_value(app->y, app->y_info.min, app->y_info.max);
    if (app->options.invert_x) x = 1.0 - x;
    if (app->options.invert_y) y = 1.0 - y;

    CGPoint point = CGPointMake(
        app->display_bounds.origin.x + x * app->display_bounds.size.width,
        app->display_bounds.origin.y + y * app->display_bounds.size.height
    );

    CGEventType type = kCGEventMouseMoved;
    if (app->touching) {
        type = app->last_button_down ? kCGEventLeftMouseDragged : kCGEventLeftMouseDown;
    } else if (app->last_button_down || force_button) {
        type = kCGEventLeftMouseUp;
    }

    post_mouse_event(type, point, kCGMouseButtonLeft);
    app->last_button_down = app->touching;
}

static int parse_touch_report(const uint8_t *report, CFIndex report_length, TouchPoint *points, int max_points) {
    if (report_length < TOUCH_REPORT_HEADER_SIZE + TOUCH_REPORT_SLOT_SIZE || report[0] != 0x01) {
        return 0;
    }

    int count = 0;
    int reported_count = report[report_length - 1];
    if (reported_count < 0) reported_count = 0;
    if (reported_count > MAX_TOUCH_POINTS) reported_count = MAX_TOUCH_POINTS;
    if (reported_count > max_points) reported_count = max_points;

    if (reported_count >= 1 && report_length >= 12) {
        uint16_t x = (uint16_t)report[4] | ((uint16_t)report[5] << 8);
        uint16_t y = (uint16_t)report[8] | ((uint16_t)report[9] << 8);
        if (x > 0 && y > 0 && x <= RAW_TOUCH_X_MAX && y <= RAW_TOUCH_Y_MAX) {
            points[count++] = (TouchPoint){ .x = x, .y = y };
        }
    }

    for (int slot = 1; slot < reported_count && count < max_points; slot++) {
        int offset = 12 + (slot - 1) * 11;
        if (offset + 9 >= report_length) break;

        uint16_t x = (uint16_t)report[offset + 3] | ((uint16_t)report[offset + 4] << 8);
        uint16_t y = (uint16_t)report[offset + 7] | ((uint16_t)report[offset + 8] << 8);
        if (x > 0 && y > 0 && x <= RAW_TOUCH_X_MAX && y <= RAW_TOUCH_Y_MAX) {
            points[count++] = (TouchPoint){ .x = x, .y = y };
        }
    }

    return count;
}

static void release_left_button_if_needed(App *app) {
    if (!app->last_button_down || !app->have_x || !app->have_y) return;
    CGPoint point = map_raw_point(app, app->x, app->y);
    post_mouse_event(kCGEventLeftMouseUp, point, kCGMouseButtonLeft);
    app->last_button_down = false;
    app->touching = false;
}

static void finish_two_finger_gesture(App *app) {
    if (!app->two_finger_active) return;

    if (!app->two_finger_moved) {
        CGPoint point = map_raw_point(app, app->two_start_x, app->two_start_y);
        post_right_click(point);
        app->suppress_single_until = CFAbsoluteTimeGetCurrent() + POST_RIGHT_CLICK_SUPPRESS_SECONDS;
    }

    app->two_finger_active = false;
    app->two_finger_moved = false;
}

static void reset_system_gesture(App *app) {
    app->system_gesture_active = false;
    app->system_gesture_triggered = false;
}

static void handle_system_gesture(App *app, TouchPoint *points, int count) {
    if (!app->options.system_gestures || count < 3) {
        reset_system_gesture(app);
        return;
    }

    release_left_button_if_needed(app);
    finish_two_finger_gesture(app);

    double center_x = 0.0;
    double center_y = 0.0;
    for (int i = 0; i < count; i++) {
        center_x += points[i].x;
        center_y += points[i].y;
    }
    center_x /= count;
    center_y /= count;

    if (!app->system_gesture_active) {
        app->system_gesture_active = true;
        app->system_gesture_triggered = false;
        app->system_start_x = center_x;
        app->system_start_y = center_y;
        app->system_start_radius = average_radius(points, count, center_x, center_y);
        if (app->options.verbose) {
            printf(
                "system gesture start: fingers=%d center=(%.1f,%.1f) radius=%.1f\n",
                count,
                center_x,
                center_y,
                app->system_start_radius
            );
        }
        return;
    }

    if (app->system_gesture_triggered) return;

    double dx = center_x - app->system_start_x;
    double dy = center_y - app->system_start_y;
    double abs_dx = fabs(dx);
    double abs_dy = fabs(dy);
    double center_move = sqrt(dx * dx + dy * dy);
    double radius = average_radius(points, count, center_x, center_y);
    double radius_delta = radius - app->system_start_radius;
    double abs_radius_delta = fabs(radius_delta);

    if (app->options.verbose) {
        printf(
            "system gesture move: fingers=%d dx=%.1f dy=%.1f radius=%.1f dr=%.1f\n",
            count,
            dx,
            dy,
            radius,
            radius_delta
        );
    }

    if (
        abs_radius_delta > SYSTEM_PINCH_TRIGGER_DISTANCE &&
        abs_radius_delta > center_move * SYSTEM_PINCH_AXIS_RATIO
    ) {
        const char *action = radius_delta < 0 ? "launchpad" : "show-desktop";
        if (app->options.verbose) {
            printf("system gesture trigger: %s\n", action);
        }
        perform_system_action(app, action);
        app->system_gesture_triggered = true;
    } else if (abs_dx > SYSTEM_GESTURE_TRIGGER_DISTANCE && abs_dx > abs_dy * SYSTEM_GESTURE_AXIS_RATIO) {
        const char *action = dx > 0 ? "control-left" : "control-right";
        if (app->options.verbose) {
            printf("system gesture trigger: %s\n", action);
        }
        perform_system_action(app, action);
        app->system_gesture_triggered = true;
    } else if (abs_dy > SYSTEM_GESTURE_TRIGGER_DISTANCE && abs_dy > abs_dx * SYSTEM_GESTURE_AXIS_RATIO) {
        const char *action = dy > 0 ? "control-down" : "mission-control";
        if (app->options.verbose) {
            printf("system gesture trigger: %s\n", action);
        }
        perform_system_action(app, action);
        app->system_gesture_triggered = true;
    }
}

static void handle_raw_touch_report(App *app, const uint8_t *report, CFIndex report_length) {
    TouchPoint points[MAX_TOUCH_POINTS];
    int count = parse_touch_report(report, report_length, points, MAX_TOUCH_POINTS);

    if (count < 2) {
        release_left_button_if_needed(app);
        finish_two_finger_gesture(app);
        reset_system_gesture(app);
        app->using_raw_reports = false;
        return;
    }

    if (count >= 3 && app->options.system_gestures) {
        handle_system_gesture(app, points, count);
        return;
    }

    reset_system_gesture(app);

    if (app->options.two_finger) {
        release_left_button_if_needed(app);

        double center_x = ((double)points[0].x + (double)points[1].x) / 2.0;
        double center_y = ((double)points[0].y + (double)points[1].y) / 2.0;

        if (!app->two_finger_active) {
            app->two_finger_active = true;
            app->two_finger_moved = false;
            app->two_start_x = center_x;
            app->two_start_y = center_y;
            app->two_last_x = center_x;
            app->two_last_y = center_y;
            return;
        }

        double total_move = distance_between(center_x, center_y, app->two_start_x, app->two_start_y);
        double dx = center_x - app->two_last_x;
        double dy = center_y - app->two_last_y;
        if (total_move > TWO_FINGER_TAP_MOVE_LIMIT) {
            app->two_finger_moved = true;
        }
        if (app->two_finger_moved && (fabs(dx) >= TWO_FINGER_SCROLL_STEP || fabs(dy) >= TWO_FINGER_SCROLL_STEP)) {
            post_scroll(dx, dy);
        }

        app->two_last_x = center_x;
        app->two_last_y = center_y;
        return;
    }
}

static void device_matched(void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)result;
    (void)sender;
    App *app = context;
    printf("Matched: ");
    print_cfstring(IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey)));
    printf("\n");
    index_device(app, device);
}

static void device_removed(void *context, IOReturn result, void *sender, IOHIDDeviceRef device) {
    (void)context;
    (void)result;
    (void)sender;
    printf("Removed: ");
    print_cfstring(IOHIDDeviceGetProperty(device, CFSTR(kIOHIDProductKey)));
    printf("\n");
}

static void print_value(App *app, IOHIDValueRef value) {
    IOHIDElementRef element = IOHIDValueGetElement(value);
    int page = (int)IOHIDElementGetUsagePage(element);
    int usage = (int)IOHIDElementGetUsage(element);
    IOHIDElementCookie cookie = IOHIDElementGetCookie(element);
    CFIndex integer = IOHIDValueGetIntegerValue(value);
    ElementInfo *info = find_element(app, cookie);

    printf(
        "value page=0x%02x usage=0x%02x %s cookie=%ld value=%ld",
        page,
        usage,
        usage_label(page, usage),
        (long)cookie,
        (long)integer
    );
    if (info) printf(" logical=%d...%d", info->min, info->max);
    if (info && ((page == 0x01 && (usage == 0x30 || usage == 0x31)) || (page == 0x0d && (usage == 0x30 || usage == 0x31)))) {
        long decoded = (long)integer;
        if (info->max > 0 && integer > info->max) {
            decoded = (long)((uint64_t)integer & 0xffff);
        }
        printf(" decoded=%ld", decoded);
    }
    printf("\n");
}

static double decoded_axis_value(CFIndex integer, ElementInfo *info) {
    if (info && info->max > 0 && integer > info->max) {
        return (double)((uint64_t)integer & 0xffff);
    }
    return (double)integer;
}

static void value_probe(void *context, IOReturn result, void *sender, IOHIDValueRef value) {
    (void)result;
    (void)sender;
    print_value((App *)context, value);
}

static void report_probe(
    void *context,
    IOReturn result,
    void *sender,
    IOHIDReportType type,
    uint32_t report_id,
    uint8_t *report,
    CFIndex report_length
) {
    (void)context;
    (void)sender;
    printf(
        "report result=0x%x type=%u id=%u len=%ld data=",
        result,
        (unsigned)type,
        report_id,
        (long)report_length
    );
    for (CFIndex i = 0; i < report_length; i++) {
        printf("%02x", report[i]);
        if (i + 1 < report_length) printf(" ");
    }
    printf("\n");
    if (report_length >= 12 && report[0] == 0x01) {
        TouchPoint points[MAX_TOUCH_POINTS];
        int count = parse_touch_report(report, report_length, points, MAX_TOUCH_POINTS);
        printf("decoded raw touch: flags=0x%02x count=%d", report[1], count);
        for (int i = 0; i < count; i++) {
            printf(" p%d=(%u,%u)", i, points[i].x, points[i].y);
        }
        printf("\n");
    }
}

static void value_run(void *context, IOReturn result, void *sender, IOHIDValueRef value) {
    (void)result;
    (void)sender;
    App *app = context;
    if (app->using_raw_reports) return;
    if (CFAbsoluteTimeGetCurrent() < app->suppress_single_until) return;

    IOHIDElementRef element = IOHIDValueGetElement(value);
    int page = (int)IOHIDElementGetUsagePage(element);
    int usage = (int)IOHIDElementGetUsage(element);
    IOHIDElementCookie cookie = IOHIDElementGetCookie(element);
    CFIndex integer = IOHIDValueGetIntegerValue(value);
    ElementInfo *info = find_element(app, cookie);

    if ((page == 0x0d && usage == 0x42) || (page == 0x09 && usage == 0x01)) {
        bool touching = integer != 0;
        if (app->touching != touching) {
            app->touching = touching;
            post_pointer(app, true);
        }
        return;
    }

    if ((page == 0x01 && usage == 0x30) || (page == 0x0d && usage == 0x30)) {
        if (info) app->x_info = *info;
        app->x = decoded_axis_value(integer, info);
        app->have_x = true;
        post_pointer(app, false);
        return;
    }

    if ((page == 0x01 && usage == 0x31) || (page == 0x0d && usage == 0x31)) {
        if (info) app->y_info = *info;
        app->y = decoded_axis_value(integer, info);
        app->have_y = true;
        post_pointer(app, false);
        return;
    }

    if (app->options.verbose) print_value(app, value);
}

static void report_run(
    void *context,
    IOReturn result,
    void *sender,
    IOHIDReportType type,
    uint32_t report_id,
    uint8_t *report,
    CFIndex report_length
) {
    (void)sender;
    (void)type;
    (void)report_id;
    if (result != kIOReturnSuccess) return;

    TouchPoint points[MAX_TOUCH_POINTS];
    int count = parse_touch_report(report, report_length, points, MAX_TOUCH_POINTS);
    App *app = (App *)context;
    if (!app->options.two_finger && !app->options.system_gestures) {
        return;
    }

    if (count < 2 && !app->two_finger_active && !app->system_gesture_active) {
        app->using_raw_reports = false;
        return;
    }

    app->using_raw_reports = true;
    handle_raw_touch_report(app, report, report_length);
}

static int open_manager(App *app) {
    IOReturn result = IOHIDManagerOpen(app->manager, kIOHIDOptionsTypeNone);
    if (result != kIOReturnSuccess) {
        fprintf(stderr, "IOHIDManagerOpen failed: 0x%x\n", result);
        if (result == (IOReturn)0xe00002e2) {
            fprintf(stderr, "macOS denied HID input access. Grant Input Monitoring permission to the terminal app and restart it.\n");
        }
        return 2;
    }
    return 0;
}

static int command_list(App *app) {
    configure_matching(app);

    CFSetRef devices = IOHIDManagerCopyDevices(app->manager);
    if (!devices || CFSetGetCount(devices) == 0) {
        printf("No matching IOHIDDevice found for VID 0x%04x PID 0x%04x.\n", app->options.vid, app->options.pid);
        printf("macOS sees the USB device, but not as a user-readable HID device.\n");
        if (devices) CFRelease(devices);
        return 1;
    }
    CFRelease(devices);

    load_matched_devices(app, true);
    return 0;
}

static int command_probe(App *app) {
    configure_matching(app);
    IOHIDManagerRegisterDeviceMatchingCallback(app->manager, device_matched, app);
    IOHIDManagerRegisterDeviceRemovalCallback(app->manager, device_removed, app);
    IOHIDManagerRegisterInputValueCallback(app->manager, value_probe, app);
    IOHIDManagerRegisterInputReportCallback(app->manager, report_probe, app);
    IOHIDManagerScheduleWithRunLoop(app->manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);

    int opened = open_manager(app);
    if (opened) return opened;
    load_matched_devices(app, false);
    printf("Probing touch reports. Touch the screen; press Ctrl-C to stop.\n");
    CFRunLoopRun();
    return 0;
}

static int command_run(App *app) {
    configure_matching(app);
    if (!configure_display(app)) return 2;

    if (!AXIsProcessTrusted()) {
        printf("Accessibility permission is not granted yet.\n");
        printf("Open System Settings > Privacy & Security > Accessibility, add this terminal app, then run again.\n");
    }

    IOHIDManagerRegisterDeviceMatchingCallback(app->manager, device_matched, app);
    IOHIDManagerRegisterDeviceRemovalCallback(app->manager, device_removed, app);
    IOHIDManagerRegisterInputValueCallback(app->manager, value_run, app);
    IOHIDManagerRegisterInputReportCallback(app->manager, report_run, app);
    IOHIDManagerScheduleWithRunLoop(app->manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);

    int opened = open_manager(app);
    if (opened) return opened;
    load_matched_devices(app, false);
    printf(
        "Running touch-to-mouse on display %d, bounds x=%d y=%d w=%d h=%d. Press Ctrl-C to stop.\n",
        app->options.display_index,
        (int)app->display_bounds.origin.x,
        (int)app->display_bounds.origin.y,
        (int)app->display_bounds.size.width,
        (int)app->display_bounds.size.height
    );
    CFRunLoopRun();
    return 0;
}

static Options parse_options(int argc, char **argv) {
    Options options = {
        .command = "help",
        .vid = DEFAULT_VID,
        .pid = DEFAULT_PID,
        .display_index = AUTO_DISPLAY_INDEX,
        .invert_x = false,
        .invert_y = false,
        .verbose = false,
        .two_finger = false,
        .system_gestures = false,
        .emit_actions = false
    };

    if (argc > 1) options.command = argv[1];
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--vid") == 0 && i + 1 < argc) {
            options.vid = parse_int(argv[++i]);
        } else if (strcmp(argv[i], "--pid") == 0 && i + 1 < argc) {
            options.pid = parse_int(argv[++i]);
        } else if (strcmp(argv[i], "--display") == 0 && i + 1 < argc) {
            options.display_index = parse_int(argv[++i]);
        } else if (strcmp(argv[i], "--invert-x") == 0) {
            options.invert_x = true;
        } else if (strcmp(argv[i], "--invert-y") == 0) {
            options.invert_y = true;
        } else if (strcmp(argv[i], "--verbose") == 0) {
            options.verbose = true;
        } else if (strcmp(argv[i], "--two-finger") == 0) {
            options.two_finger = true;
        } else if (strcmp(argv[i], "--system-gestures") == 0) {
            options.system_gestures = true;
        } else if (strcmp(argv[i], "--emit-actions") == 0) {
            options.emit_actions = true;
        }
    }

    return options;
}

static void help(void) {
    puts("tjtouch: ELAN USB touchscreen probe and touch-to-mouse bridge");
    puts("");
    puts("Usage:");
    puts("  .build/tjtouch access");
    puts("  .build/tjtouch displays");
    puts("  .build/tjtouch shortcut-test");
    puts("  .build/tjtouch shortcut-one up|down|left|right|launchpad|desktop");
    puts("  .build/tjtouch list [--vid 0x04f3 --pid 0x2f05]");
    puts("  .build/tjtouch probe [--vid 0x04f3 --pid 0x2f05]");
    puts("  .build/tjtouch run [--display auto|0] [--invert-x] [--invert-y] [--two-finger] [--system-gestures] [--emit-actions] [--verbose]");
    puts("");
    puts("Notes:");
    puts("  run posts mouse events and needs Accessibility permission for the Terminal app.");
    puts("  If list says no IOHIDDevice, this display needs a lower-level USB driver path.");
}

int main(int argc, char **argv) {
    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    App app;
    memset(&app, 0, sizeof(app));
    app.options = parse_options(argc, argv);
    app.manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);

    int code = 0;
    if (strcmp(app.options.command, "access") == 0) {
        code = command_access();
    } else if (strcmp(app.options.command, "displays") == 0) {
        code = command_displays();
    } else if (strcmp(app.options.command, "shortcut-test") == 0) {
        code = command_shortcut_test();
    } else if (strcmp(app.options.command, "shortcut-one") == 0) {
        if (argc < 3) {
            fprintf(stderr, "shortcut-one requires up, down, left, or right\n");
            code = 2;
        } else {
            code = command_shortcut_one(argv[2]);
        }
    } else if (strcmp(app.options.command, "list") == 0) {
        code = command_list(&app);
    } else if (strcmp(app.options.command, "probe") == 0) {
        code = command_probe(&app);
    } else if (strcmp(app.options.command, "run") == 0) {
        code = command_run(&app);
    } else {
        help();
    }

    if (app.manager) CFRelease(app.manager);
    return code;
}
