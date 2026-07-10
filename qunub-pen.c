// hiddriver.c — userspace pointer driver for the Qunub/ILITEK-2901 touch monitor.
//
// The panel exposes the pen as a fake Generic-Desktop Mouse (usagePage 1/usage 2)
// AND the digitizer as a Pen+Touch collection (usagePage 13/usage 4). macOS binds
// the Mouse and also treats the pen's "in range" as a press -> the cursor lands on
// the wrong display, and it draws while merely hovering.
//
// This tool SEIZES both ILITEK HID interfaces (real exclusive open, via direct
// IOKit — not through IOHIDManager) so macOS stops generating its own events, then
// re-emits clean mouse events:
//   * PEN (report 0x0d): move on hover, press only when the real tip switch is on,
//     mapped accurately to the chosen display. No pressure (macOS blocks synthetic
//     tablet pressure) — this is a pointer, not a drawing tablet.
//   * FINGER (report 0x04): single-contact -> move + click, so basic touch survives.
//
// Build: clang -o hiddriver hiddriver.c -framework IOKit -framework CoreFoundation -framework CoreGraphics
// Run:   sudo ./hiddriver         (needs Input Monitoring + Accessibility for the terminal)
//        PEN_DISPLAY=1 ./hiddriver    force a specific display index
//        ./hiddriver --debug          print parsed reports

#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>

#define VID_ILITEK 1386
#define PID_ILITEK 1
#define PEN_REPORT_ID    0x0d
#define FINGER_REPORT_ID 0x04
#define LOGICAL_MAX 16384.0     // 0x4000, per descriptor for X and Y (pen & finger)
#define PRESSURE_MAX 4095.0     // 0x0fff
#define CAP_MASK 0x05C6         // absX|absY|buttons|tiltX|tiltY|pressure
#define PTR_PEN 1
#define PTR_ERASER 3

static CGEventSourceRef gSource;
static CGRect gDisplay;
static bool gDebug = false;
static bool gTablet = false;    // --tablet: emit full tablet events (pressure + tilt)
static bool gInRange = false;
static bool gCalibrate = false; // --calibrate: capture raw pen range, save, exit

// contact requires inRange AND pressure over a floor (the device emits a stale
// high pressure on the out-of-range report, so inRange is what releases cleanly).
static int gContactThresh = 300;   // raw; hover=0, real contact jumps to ~3000

// calibration: raw pen extents that map to the display edges (loaded from file)
static double gCalMinX = 0, gCalMaxX = LOGICAL_MAX, gCalMinY = 0, gCalMaxY = LOGICAL_MAX;
// pressure calibration: raw pressure at lightest contact / hardest press.
// This pen's tip only activates ~2950 and saturates near 4095, so default to
// that usable band. gBaseline = pressure the instant contact registers, so a
// light touch draws a visible line instead of nothing (tune via PEN_BASELINE).
static double gPMin = 2950, gPMax = PRESSURE_MAX;
static double gBaseline = 0.30;
// accumulators used during --calibrate
static double gAccMinX = 1e9, gAccMaxX = -1e9, gAccMinY = 1e9, gAccMaxY = -1e9;
static double gAccPMin = 1e9, gAccPMax = -1e9;

static CFRunLoopRef gRunLoop;

// unified pointer state (pen and finger share the system cursor)
static bool gDown = false;
static CGPoint gLastPoint;

static long getLong(IOHIDDeviceRef d, CFStringRef key) {
    long v = -1; CFTypeRef r = IOHIDDeviceGetProperty(d, key);
    if (r && CFGetTypeID(r) == CFNumberGetTypeID())
        CFNumberGetValue((CFNumberRef)r, kCFNumberLongType, &v);
    return v;
}

static CGPoint mapPoint(int rawX, int rawY) {
    double fx = (rawX - gCalMinX) / (gCalMaxX - gCalMinX);
    double fy = (rawY - gCalMinY) / (gCalMaxY - gCalMinY);
    if (fx < 0) fx = 0; if (fx > 1) fx = 1;
    if (fy < 0) fy = 0; if (fy > 1) fy = 1;
    return CGPointMake(gDisplay.origin.x + fx * gDisplay.size.width,
                       gDisplay.origin.y + fy * gDisplay.size.height);
}

static double mapPressure(int rawP) {
    double t = (rawP - gPMin) / (gPMax - gPMin);   // 0 at lightest contact, 1 at hardest
    if (t < 0) t = 0; if (t > 1) t = 1;
    double p = gBaseline + (1.0 - gBaseline) * t;  // contact starts at gBaseline, not 0
    if (p > 1) p = 1;
    return p;
}

static void calPath(char *buf, size_t n) {
    const char *h = getenv("HOME");
    snprintf(buf, n, "%s/.pendriver.cal", h ? h : "/tmp");
}
static void loadCal(void) {
    char path[600]; calPath(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) { printf("no calibration file; using full range. run --calibrate.\n"); return; }
    double a, b, c, d, e = 0, g = 0;
    int n = fscanf(f, "%lf %lf %lf %lf %lf %lf", &a, &b, &c, &d, &e, &g);
    if (n >= 4 && b > a && d > c) {
        gCalMinX = a; gCalMaxX = b; gCalMinY = c; gCalMaxY = d;
        printf("loaded XY calibration X[%.0f..%.0f] Y[%.0f..%.0f]\n", a, b, c, d);
    }
    if (n == 6 && g > e) {
        gPMin = e; gPMax = g;
        printf("loaded pressure calibration [%.0f..%.0f] -> 0..100%%\n", e, g);
    }
    fclose(f);
}
static void saveCal(void) {
    if (gAccMaxX <= gAccMinX || gAccMaxY <= gAccMinY) {
        fprintf(stderr, "\nnot enough movement captured; calibration NOT saved.\n"); return;
    }
    // pressure extents are optional; fall back to full range if not captured
    double pmin = (gAccPMax > gAccPMin) ? gAccPMin : 0;
    double pmax = (gAccPMax > gAccPMin) ? gAccPMax : PRESSURE_MAX;
    char path[600]; calPath(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) { perror("save"); return; }
    fprintf(f, "%.0f %.0f %.0f %.0f %.0f %.0f\n",
            gAccMinX, gAccMaxX, gAccMinY, gAccMaxY, pmin, pmax);
    fclose(f);
    printf("\nsaved calibration to %s\n  X[%.0f..%.0f] Y[%.0f..%.0f]  pressure[%.0f..%.0f]\n",
           path, gAccMinX, gAccMaxX, gAccMinY, gAccMaxY, pmin, pmax);
}
static void onSig(int s) { (void)s; if (gRunLoop) CFRunLoopStop(gRunLoop); }

static void emit(CGEventType type, CGPoint p) {
    CGEventRef e = CGEventCreateMouseEvent(gSource, type, p, kCGMouseButtonLeft);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

// wantDown: should the left button be held at p. allowMove: emit a move when up.
static void drive(CGPoint p, bool wantDown, bool allowMove) {
    if (wantDown) {
        emit(gDown ? kCGEventLeftMouseDragged : kCGEventLeftMouseDown, p);
        gDown = true;
    } else if (gDown) {
        emit(kCGEventLeftMouseUp, p);
        gDown = false;
    } else if (allowMove) {
        emit(kCGEventMouseMoved, p);
    }
    gLastPoint = p;
}

// ---- full tablet-event emission (--tablet mode) ----
// Recipe proven by LukeLogix/android-display: a REAL kCGEventTabletProximity
// event (not a mouse subtype), and pressure as an INTEGER scaled to 65535.
static void postProx(bool entering, bool eraser) {
    CGEventRef e = CGEventCreate(NULL);
    CGEventSetType(e, kCGEventTabletProximity);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventVendorID, 0x056A);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventTabletID, 1);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventPointerID, 1);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventDeviceID, 1);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventSystemTabletID, 1);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventVendorPointerType, 1);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventVendorPointerSerialNumber, 1);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventVendorUniqueID, 1);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventCapabilityMask, 0x00FE);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventPointerType, eraser ? PTR_ERASER : PTR_PEN);
    CGEventSetIntegerValueField(e, kCGTabletProximityEventEnterProximity, entering ? 1 : 0);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

static void postTabletPoint(CGEventType type, CGPoint p,
                            double pressure, double tiltX, double tiltY) {
    CGWarpMouseCursorPosition(p);
    if (type == kCGEventLeftMouseDown || type == kCGEventLeftMouseUp)
        CGAssociateMouseAndMouseCursorPosition(true);
    CGEventRef e = CGEventCreateMouseEvent(NULL, type, p, kCGMouseButtonLeft);
    CGEventSetIntegerValueField(e, kCGMouseEventDeltaX, 0);
    CGEventSetIntegerValueField(e, kCGMouseEventDeltaY, 0);
    CGEventSetIntegerValueField(e, kCGMouseEventSubtype, kCGEventMouseSubtypeTabletPoint);
    // Qt routes a motion event to tablet ONLY if its deviceID matches a device
    // registered by a proximity event. Must match postProx's deviceID (1).
    CGEventSetIntegerValueField(e, kCGTabletEventDeviceID, 1);
    // Qt reads pressure via [NSEvent pressure] == kCGMouseEventPressure (double 0..1).
    CGEventSetDoubleValueField(e, kCGMouseEventPressure, pressure);
    CGEventSetIntegerValueField(e, kCGTabletEventPointPressure, (int64_t)(pressure * 65535.0));
    CGEventSetDoubleValueField(e, kCGTabletEventTiltX, tiltX);
    CGEventSetDoubleValueField(e, kCGTabletEventTiltY, tiltY);
    CGEventPost(kCGHIDEventTap, e);
    CFRelease(e);
}

static bool gBarrelDown = false;
static void penTablet(int x, int y, bool contact, bool inRange, double pressure,
                      double tiltX, double tiltY, bool eraser, bool barrel) {
    CGPoint p = mapPoint(x, y);
    gLastPoint = p;
    // Full tablet model: proximity spans the ENTIRE in-range period, so the app
    // tracks the pen while hovering (crosshair follows), then down/drag/up on
    // contact. Hover sends tablet moves at pressure 0.
    if (inRange && !gInRange) { postProx(true, eraser); gInRange = true; }
    if (inRange) {
        if (contact && !gDown) {
            postTabletPoint(kCGEventLeftMouseDown, p, pressure, tiltX, tiltY);
            gDown = true;
        } else if (contact) {
            postTabletPoint(kCGEventLeftMouseDragged, p, pressure, tiltX, tiltY);
        } else if (gDown) {
            postTabletPoint(kCGEventLeftMouseUp, p, pressure, tiltX, tiltY);
            gDown = false;
        } else {
            postTabletPoint(kCGEventMouseMoved, p, 0, tiltX, tiltY);   // hover
        }
    }
    if (!inRange && gInRange) {
        if (gDown) { postTabletPoint(kCGEventLeftMouseUp, p, 0, tiltX, tiltY); gDown = false; }
        postProx(false, eraser);
        gInRange = false;
    }

    // Side (barrel) button -> right click. Edge-triggered.
    if (inRange && barrel && !gBarrelDown) {
        CGEventRef e = CGEventCreateMouseEvent(NULL, kCGEventRightMouseDown, p, kCGMouseButtonRight);
        CGEventPost(kCGHIDEventTap, e); CFRelease(e); gBarrelDown = true;
    } else if ((!barrel || !inRange) && gBarrelDown) {
        CGEventRef e = CGEventCreateMouseEvent(NULL, kCGEventRightMouseUp, p, kCGMouseButtonRight);
        CGEventPost(kCGHIDEventTap, e); CFRelease(e); gBarrelDown = false;
    }
}

// ---- re-inject the firmware's finger gestures when the pen is away ----
// The panel turns finger touches into a mouse report (id=5: cursor + scroll) and
// multi-finger gestures into keyboard shortcuts (id=0x0b: Ctrl+arrows=Expose/
// desktops, Cmd+Alt+/- = zoom). We seize both interfaces, so we must forward
// these ourselves — but only while the pen is NOT in range, so drawing wins.
static bool gPenInRange = false;
static bool gFingerDown = false;
static uint8_t gPrevKey = 0;

static CGKeyCode hidToKeycode(uint8_t u) {
    static const short a_z[] = {0,11,8,2,14,3,5,4,34,38,40,37,46,45,31,35,12,15,1,17,32,9,13,7,16,6};
    static const short d1_0[] = {18,19,20,21,23,22,26,28,25,29};
    if (u >= 0x04 && u <= 0x1d) return a_z[u - 0x04];
    if (u >= 0x1e && u <= 0x27) return d1_0[u - 0x1e];
    switch (u) {
        case 0x28: return 36; case 0x29: return 53; case 0x2a: return 51; case 0x2b: return 48;
        case 0x2c: return 49; case 0x2d: return 27; case 0x2e: return 24;
        case 0x4f: return 124; case 0x50: return 123; case 0x51: return 125; case 0x52: return 126;
    }
    return -1;
}
static CGEventFlags hidMods(uint8_t m) {
    CGEventFlags f = 0;
    if (m & 0x11) f |= kCGEventFlagMaskControl;
    if (m & 0x22) f |= kCGEventFlagMaskShift;
    if (m & 0x44) f |= kCGEventFlagMaskAlternate;
    if (m & 0x88) f |= kCGEventFlagMaskCommand;
    return f;
}
static void forwardKeyboard(uint8_t *r, CFIndex len) {
    uint8_t mods = r[1];
    uint8_t key = len > 3 ? r[3] : 0;
    if (key && key != gPrevKey) {
        CGKeyCode kc = hidToKeycode(key);
        if (kc != (CGKeyCode)-1) {
            CGEventRef e = CGEventCreateKeyboardEvent(NULL, kc, true);
            CGEventSetFlags(e, hidMods(mods));
            CGEventPost(kCGHIDEventTap, e); CFRelease(e);
        }
        gPrevKey = key;
    } else if (!key && gPrevKey) {
        CGKeyCode kc = hidToKeycode(gPrevKey);
        if (kc != (CGKeyCode)-1) {
            CGEventRef e = CGEventCreateKeyboardEvent(NULL, kc, false);
            CGEventPost(kCGHIDEventTap, e); CFRelease(e);
        }
        gPrevKey = 0;
    }
}
static void forwardMouse(uint8_t *r, CFIndex len) {
    uint8_t mb = r[1];
    int mx = r[2] | (r[3] << 8), my = r[4] | (r[5] << 8);
    int wheel = len > 6 ? (int8_t)r[6] : 0;
    CGPoint mp = mapPoint(mx, my);
    if (wheel != 0) {
        CGEventRef s = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitLine, 1, wheel);
        CGEventPost(kCGHIDEventTap, s); CFRelease(s);
    }
    bool lb = mb & 0x01;
    CGEventType t;
    if (lb && !gFingerDown) { t = kCGEventLeftMouseDown; gFingerDown = true; }
    else if (lb) t = kCGEventLeftMouseDragged;
    else if (gFingerDown) { t = kCGEventLeftMouseUp; gFingerDown = false; }
    else t = kCGEventMouseMoved;
    CGEventRef e = CGEventCreateMouseEvent(NULL, t, mp, kCGMouseButtonLeft);
    CGEventPost(kCGHIDEventTap, e); CFRelease(e);
}

static void onReport(void *ctx, IOReturn res, void *sender,
                     IOHIDReportType type, uint32_t reportID,
                     uint8_t *r, CFIndex len) {
    // finger gestures: forward to the system only while the pen is away
    if (gTablet && reportID == 5 && len >= 7) {
        if (!gPenInRange) forwardMouse(r, len);
        return;
    }
    if (gTablet && reportID == 0x0b && len >= 4) {
        if (!gPenInRange) forwardKeyboard(r, len);
        return;
    }
    if (gDebug) {   // RAW dump of every report, before any decoding; skip exact repeats
        static uint8_t prev[64]; static CFIndex prevLen = 0; static bool have = false;
        CFIndex cmp = len < 64 ? len : 64;
        if (!(have && prevLen == len && memcmp(prev, r, cmp) == 0)) {
            printf("id=%u len=%2ld:", reportID, (long)len);
            for (CFIndex i = 0; i < len && i < 24; i++) printf(" %02x", r[i]);
            printf("\n"); fflush(stdout);
            memcpy(prev, r, cmp); prevLen = len; have = true;
        }
    }

    if (reportID == PEN_REPORT_ID && len >= 6) {
        uint8_t btn = r[1];
        bool inRange = btn & 0x10;
        gPenInRange = inRange;   // gate finger-gesture forwarding
        int x = r[2] | (r[3] << 8);
        int y = r[4] | (r[5] << 8);
        int rawP = (len >= 8 ? (r[6] | (r[7] << 8)) : 0);
        double tiltX = 0, tiltY = 0;
        if (len >= 12) { tiltX = (int16_t)(r[8]|(r[9]<<8))/900.0; tiltY = (int16_t)(r[10]|(r[11]<<8))/900.0; }

        // contact = the pen's own TipSwitch bit (or a pressure spike), gated by
        // inRange so the stale-pressure out-of-range report can't stick it down.
        bool tip = btn & 0x01;
        bool contact = inRange && (tip || rawP > gContactThresh);
        bool eraser = (btn & 0x04) || (btn & 0x08);   // Eraser or Invert bit
        bool barrel = btn & 0x02;                     // side button
        double pressure = mapPressure(rawP);

        if (gCalibrate) {                     // record raw XY extents + pressure range
            if (inRange) {
                if (x < gAccMinX) gAccMinX = x;  if (x > gAccMaxX) gAccMaxX = x;
                if (y < gAccMinY) gAccMinY = y;  if (y > gAccMaxY) gAccMaxY = y;
                if (contact) {
                    if (rawP < gAccPMin) gAccPMin = rawP;  if (rawP > gAccPMax) gAccPMax = rawP;
                }
                printf("\rXY X[%.0f..%.0f] Y[%.0f..%.0f]  P[%.0f..%.0f]   (Ctrl-C when done)",
                       gAccMinX, gAccMaxX, gAccMinY, gAccMaxY,
                       gAccPMin > 1e8 ? 0 : gAccPMin, gAccPMax < 0 ? 0 : gAccPMax), fflush(stdout);
            }
            return;
        }

        if (gTablet) { penTablet(x, y, contact, inRange, pressure, tiltX, tiltY, eraser, barrel); return; }
        if (inRange) drive(mapPoint(x, y), contact, true);
        else if (gDown) drive(gLastPoint, false, false);   // lifted out of range -> release
        return;
    }
    if (reportID == FINGER_REPORT_ID && len >= 6) {
        if (gTablet) return;   // palm rejection: in tablet mode the pen is the only input
        // contact 0: byte1 = [contactId:6][tip:bit6][confidence:bit7]
        bool tip = r[1] & 0x40;
        int x = r[2] | (r[3] << 8);
        int y = r[4] | (r[5] << 8);
        if (gDebug)
            printf("FING tip=%d x=%d y=%d\n", tip, x, y), fflush(stdout);
        if (tip) drive(mapPoint(x, y), true, false);
        else if (gDown) drive(gLastPoint, false, false);
        return;
    }
}

static CGRect pickDisplay(void) {
    CGDirectDisplayID ids[8]; uint32_t count = 0;
    CGGetActiveDisplayList(8, ids, &count);
    const char *env = getenv("PEN_DISPLAY");
    if (env) { int i = atoi(env); if (i >= 0 && (uint32_t)i < count) return CGDisplayBounds(ids[i]); }
    for (uint32_t i = 0; i < count; i++)
        if (!CGDisplayIsMain(ids[i])) return CGDisplayBounds(ids[i]);
    return CGDisplayBounds(count ? ids[0] : CGMainDisplayID());
}

// Called when the device (or an interface of it) is unplugged.
static void onRemoval(void *ctx, IOReturn res, void *sender) {
    printf("device interface removed.\n"); fflush(stdout);
    gInRange = gDown = gPenInRange = gBarrelDown = gFingerDown = false;
}

// Seize + listen every matching ILITEK interface in the iterator. Called both
// at startup (for already-plugged devices) and whenever one is plugged in.
static void attachDevices(void *ctx, io_iterator_t it) {
    io_service_t svc; int any = 0;
    while ((svc = IOIteratorNext(it))) {
        IOHIDDeviceRef d = IOHIDDeviceCreate(kCFAllocatorDefault, svc);
        IOObjectRelease(svc);
        if (!d) continue;
        long up = getLong(d, CFSTR(kIOHIDPrimaryUsagePageKey));
        long u  = getLong(d, CFSTR(kIOHIDPrimaryUsageKey));
        if ((up == 13 && u == 4) || (up == 1 && u == 2)) {
            IOReturn s = IOHIDDeviceOpen(d, kIOHIDOptionsTypeSeizeDevice);
            long max = getLong(d, CFSTR(kIOHIDMaxInputReportSizeKey));
            long blen = max > 0 ? max : 64;
            uint8_t *buf = malloc(blen);
            IOHIDDeviceRegisterInputReportCallback(d, buf, blen, onReport, NULL);
            IOHIDDeviceRegisterRemovalCallback(d, onRemoval, d);
            IOHIDDeviceScheduleWithRunLoop(d, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
            printf("%s (seize+listen): %s (0x%x)\n",
                   up == 13 ? "digitizer" : "mouse",
                   s == kIOReturnSuccess ? "OK" : "FAILED", s);
            any = 1;
        } else {
            IOHIDDeviceClose(d, kIOHIDOptionsTypeNone);
            CFRelease(d);
        }
    }
    if (any) {   // (re)pick the target display now that the monitor is present
        gDisplay = pickDisplay();
        printf("attached. target display: origin(%.0f,%.0f) size %.0fx%.0f\n",
               gDisplay.origin.x, gDisplay.origin.y, gDisplay.size.width, gDisplay.size.height);
        fflush(stdout);
    }
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--debug"))     gDebug = true;
        if (!strcmp(argv[i], "--tablet"))    gTablet = true;
        if (!strcmp(argv[i], "--calibrate")) gCalibrate = true;
    }
    if (!gCalibrate) loadCal();
    const char *bl = getenv("PEN_BASELINE");
    if (bl) { double v = atof(bl); if (v >= 0 && v < 1) gBaseline = v; }
    printf("pressure baseline %.0f%%, band raw[%.0f..%.0f]\n", gBaseline * 100, gPMin, gPMax);

    gSource = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    gDisplay = pickDisplay();

    // Watch for the ILITEK device via IOKit matching notifications, so we seize
    // it whenever it's plugged in (and keep running while it's unplugged).
    int vid = VID_ILITEK, pid = PID_ILITEK;
    CFNumberRef vidN = CFNumberCreate(0, kCFNumberIntType, &vid);
    CFNumberRef pidN = CFNumberCreate(0, kCFNumberIntType, &pid);
    CFMutableDictionaryRef match = IOServiceMatching("IOHIDDevice");
    CFDictionarySetValue(match, CFSTR(kIOHIDVendorIDKey), vidN);
    CFDictionarySetValue(match, CFSTR(kIOHIDProductIDKey), pidN);

    IONotificationPortRef notify = IONotificationPortCreate(kIOMainPortDefault);
    CFRunLoopAddSource(CFRunLoopGetCurrent(),
                       IONotificationPortGetRunLoopSource(notify), kCFRunLoopDefaultMode);
    io_iterator_t addedIter;
    if (IOServiceAddMatchingNotification(notify, kIOFirstMatchNotification, match,
                                         attachDevices, NULL, &addedIter) != KERN_SUCCESS) {
        fprintf(stderr, "IOServiceAddMatchingNotification failed.\n"); return 1;
    }
    attachDevices(NULL, addedIter);   // seize anything already plugged in + arm the notification

    gRunLoop = CFRunLoopGetCurrent();
    signal(SIGINT, onSig);

    if (gCalibrate) {
        printf("\nCALIBRATION: touch the pen to the screen and drag it into ALL FOUR\n");
        printf("corners and along every edge, covering the whole panel. Then press Ctrl-C.\n\n");
        fflush(stdout);
        CFRunLoopRun();          // stopped by Ctrl-C
        saveCal();
        return 0;
    }

    printf("running. pen = %s. auto-attaches when the monitor is plugged in.\n",
           gTablet ? "pressure tablet" : "pointer");
    printf("Ctrl-C to quit and restore normal behavior.\n");
    fflush(stdout);
    CFRunLoopRun();
    return 0;
}
