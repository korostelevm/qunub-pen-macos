// hidcapture.c — passive full-device capture for reverse-engineering the
// ILITEK-2901 pen monitor. Listens (does NOT seize) to EVERY HID interface of
// the device at once and logs every input report, deduped per (interface,id),
// with a global sequence counter so we can correlate physical actions to bytes.
//
// Build: clang -o hidcapture hidcapture.c -framework IOKit -framework CoreFoundation
// Run:   ./hidcapture    (grant Input Monitoring; run WITHOUT the driver so the
//                         device behaves normally and we see raw hardware output)

#include <IOKit/hid/IOHIDManager.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VID_ILITEK 1386
#define PID_ILITEK 1

static long seq = 0;

typedef struct {
    long up, u;            // primary usage page / usage of this interface
    int idx;               // interface index
    uint8_t last[64];      // last report bytes (for dedup)
    CFIndex lastLen;
    int haveLast;
} Iface;

static long getLong(IOHIDDeviceRef d, CFStringRef key) {
    long v = -1; CFTypeRef r = IOHIDDeviceGetProperty(d, key);
    if (r && CFGetTypeID(r) == CFNumberGetTypeID())
        CFNumberGetValue((CFNumberRef)r, kCFNumberLongType, &v);
    return v;
}

static void onReport(void *ctx, IOReturn res, void *sender,
                     IOHIDReportType type, uint32_t reportID,
                     uint8_t *r, CFIndex len) {
    Iface *f = (Iface *)ctx;
    CFIndex cmp = len < 64 ? len : 64;
    if (f->haveLast && f->lastLen == len && memcmp(f->last, r, cmp) == 0) return; // dedup
    memcpy(f->last, r, cmp); f->lastLen = len; f->haveLast = 1;

    printf("#%-5ld iface%d(up=%ld,u=%ld) id=%-3u len=%2ld:",
           seq++, f->idx, f->up, f->u, reportID, (long)len);
    for (CFIndex i = 0; i < len && i < 24; i++) printf(" %02x", r[i]);
    printf("\n");
    fflush(stdout);
}

int main(void) {
    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    CFMutableDictionaryRef m = CFDictionaryCreateMutable(kCFAllocatorDefault, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    int vid = VID_ILITEK, pid = PID_ILITEK;
    CFNumberRef vidN = CFNumberCreate(0, kCFNumberIntType, &vid);
    CFNumberRef pidN = CFNumberCreate(0, kCFNumberIntType, &pid);
    CFDictionarySetValue(m, CFSTR(kIOHIDVendorIDKey), vidN);
    CFDictionarySetValue(m, CFSTR(kIOHIDProductIDKey), pidN);
    IOHIDManagerSetDeviceMatching(mgr, m);
    IOHIDManagerScheduleWithRunLoop(mgr, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    if (IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone) != kIOReturnSuccess) {
        fprintf(stderr, "open failed — grant Input Monitoring to your terminal.\n"); return 1;
    }
    CFSetRef set = IOHIDManagerCopyDevices(mgr);
    if (!set || CFSetGetCount(set) == 0) { fprintf(stderr, "no device.\n"); return 1; }
    CFIndex n = CFSetGetCount(set);
    const void **devs = calloc(n, sizeof(void *));
    CFSetGetValues(set, devs);

    printf("listening to %ld interface(s):\n", (long)n);
    for (CFIndex i = 0; i < n; i++) {
        IOHIDDeviceRef d = (IOHIDDeviceRef)devs[i];
        Iface *f = calloc(1, sizeof(Iface));
        f->idx = (int)i;
        f->up = getLong(d, CFSTR(kIOHIDPrimaryUsagePageKey));
        f->u  = getLong(d, CFSTR(kIOHIDPrimaryUsageKey));
        long max = getLong(d, CFSTR(kIOHIDMaxInputReportSizeKey));
        printf("  iface%ld: usagePage=%ld usage=%ld maxIn=%ld\n", (long)i, f->up, f->u, max);
        uint8_t *buf = malloc(max > 0 ? max : 64);
        IOHIDDeviceRegisterInputReportCallback(d, buf, max > 0 ? max : 64, onReport, f);
        IOHIDDeviceScheduleWithRunLoop(d, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    }
    printf("\ncapturing. perform one action, pause, then the next. Ctrl-C to stop.\n\n");
    fflush(stdout);
    CFRunLoopRun();
    return 0;
}
