// hiddump.c — enumerate the ILITEK digitizer HID interfaces and dump their
// report descriptors + live input reports so we can reverse the pen byte layout.
//
// Build:  clang -o hiddump hiddump.c -framework IOKit -framework CoreFoundation
// Run:    ./hiddump          (grant Input Monitoring if macOS prompts, then re-run)
//
// While it runs: HOVER the pen, PRESS lightly, PRESS hard, lift off, and press
// the barrel/side button + flip to the eraser end if it has one. Then Ctrl-C.

#include <IOKit/hid/IOHIDManager.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VID_ILITEK 1386   // 0x056A as reported by macOS for this panel
#define PID_ILITEK 1

static long getLong(IOHIDDeviceRef d, CFStringRef key) {
    long v = -1;
    CFTypeRef r = IOHIDDeviceGetProperty(d, key);
    if (r && CFGetTypeID(r) == CFNumberGetTypeID())
        CFNumberGetValue((CFNumberRef)r, kCFNumberLongType, &v);
    return v;
}

static void printHex(const uint8_t *b, CFIndex n) {
    for (CFIndex i = 0; i < n; i++) printf("%02x ", b[i]);
}

// One capture buffer per device.
typedef struct { IOHIDDeviceRef dev; long usagePage, usage; } DevTag;

static void onReport(void *ctx, IOReturn res, void *sender,
                     IOHIDReportType type, uint32_t reportID,
                     uint8_t *report, CFIndex len) {
    DevTag *t = (DevTag *)ctx;
    printf("[up=%ld u=%ld] id=%u len=%ld : ", t->usagePage, t->usage, reportID, (long)len);
    printHex(report, len);
    printf("\n");
    fflush(stdout);
}

int main(void) {
    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);

    // Match only the ILITEK panel.
    CFMutableDictionaryRef m = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    int vid = VID_ILITEK, pid = PID_ILITEK;
    CFNumberRef vidN = CFNumberCreate(0, kCFNumberIntType, &vid);
    CFNumberRef pidN = CFNumberCreate(0, kCFNumberIntType, &pid);
    CFDictionarySetValue(m, CFSTR(kIOHIDVendorIDKey), vidN);
    CFDictionarySetValue(m, CFSTR(kIOHIDProductIDKey), pidN);
    IOHIDManagerSetDeviceMatching(mgr, m);

    IOReturn ok = IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone);
    if (ok != kIOReturnSuccess) {
        fprintf(stderr, "IOHIDManagerOpen failed (0x%x).\n"
            "If this is a permissions error: System Settings > Privacy & Security >\n"
            "Input Monitoring > enable your terminal app, then re-run.\n", ok);
        return 1;
    }

    CFSetRef set = IOHIDManagerCopyDevices(mgr);
    if (!set || CFSetGetCount(set) == 0) {
        fprintf(stderr, "No ILITEK device matched. Is the monitor plugged in?\n");
        return 1;
    }

    CFIndex n = CFSetGetCount(set);
    const void **devs = calloc(n, sizeof(void *));
    CFSetGetValues(set, devs);

    printf("=== matched %ld ILITEK HID interfaces ===\n\n", (long)n);
    for (CFIndex i = 0; i < n; i++) {
        IOHIDDeviceRef d = (IOHIDDeviceRef)devs[i];
        long up  = getLong(d, CFSTR(kIOHIDPrimaryUsagePageKey));
        long u   = getLong(d, CFSTR(kIOHIDPrimaryUsageKey));
        long max = getLong(d, CFSTR(kIOHIDMaxInputReportSizeKey));
        printf("interface %ld: usagePage=%ld usage=%ld maxInputReport=%ld\n", i, up, u, max);

        CFDataRef desc = (CFDataRef)IOHIDDeviceGetProperty(d, CFSTR(kIOHIDReportDescriptorKey));
        if (desc) {
            printf("  report descriptor (%ld bytes): ", (long)CFDataGetLength(desc));
            printHex(CFDataGetBytePtr(desc), CFDataGetLength(desc));
            printf("\n");
        }

        // Register a live input-report callback.
        DevTag *tag = malloc(sizeof(DevTag));
        tag->dev = d; tag->usagePage = up; tag->usage = u;
        long bufLen = max > 0 ? max : 64;
        uint8_t *buf = malloc(bufLen);
        IOHIDDeviceRegisterInputReportCallback(d, buf, bufLen, onReport, tag);
        IOHIDDeviceScheduleWithRunLoop(d, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
        printf("\n");
    }

    printf("=== now move/press the PEN. hover, light press, hard press, lift,\n");
    printf("    side-button, eraser end. Ctrl-C when done. ===\n\n");
    fflush(stdout);
    CFRunLoopRun();
    return 0;
}
