// vhidtest.c — probe: can we create a virtual HID device from userspace on this Mac?
// If this succeeds and the device shows up in ioreg, the virtual-tablet approach
// is viable (macOS will generate real tablet/pressure events from fed reports).
//
// Build: clang -o vhidtest vhidtest.c -framework IOKit -framework CoreFoundation
// Run:   ./vhidtest         (try plain first; if it fails, sudo ./vhidtest)

#include <IOKit/hid/IOHIDManager.h>   // for report/vendor keys + IOReturn
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <unistd.h>

// IOHIDUserDevice is a private (non-SDK) API but its symbols are exported from
// IOKit.framework. Forward-declare what we need.
typedef struct __IOHIDUserDevice *IOHIDUserDeviceRef;
extern IOHIDUserDeviceRef IOHIDUserDeviceCreate(CFAllocatorRef allocator, CFDictionaryRef properties);
extern IOReturn IOHIDUserDeviceHandleReport(IOHIDUserDeviceRef device, const uint8_t *report, CFIndex reportLength);

// Minimal clean Digitizer/Pen descriptor: report id 1, tip/inrange bits,
// X, Y (16-bit), tip pressure (16-bit, 0..4095).
static const uint8_t kDesc[] = {
    0x05, 0x0d,             // Usage Page (Digitizer)
    0x09, 0x02,             // Usage (Pen)
    0xa1, 0x01,             //   Collection (Application)
    0x85, 0x01,             //     Report ID (1)
    0x09, 0x20,             //     Usage (Stylus)
    0xa1, 0x00,             //     Collection (Physical)
    0x09, 0x42,             //       Usage (Tip Switch)
    0x09, 0x44,             //       Usage (Barrel Switch)
    0x09, 0x3c,             //       Usage (Invert)
    0x09, 0x45,             //       Usage (Eraser)
    0x09, 0x32,             //       Usage (In Range)
    0x15, 0x00, 0x25, 0x01, //       Logical Min 0, Max 1
    0x75, 0x01, 0x95, 0x05, //       report size 1, count 5
    0x81, 0x02,             //       Input (Data,Var,Abs)
    0x95, 0x03, 0x81, 0x03, //       3 pad bits
    0x05, 0x01,             //       Usage Page (Generic Desktop)
    0x09, 0x30,             //       Usage (X)
    0x09, 0x31,             //       Usage (Y)
    0x16, 0x00, 0x00,       //       Logical Min 0
    0x26, 0xff, 0x7f,       //       Logical Max 32767
    0x75, 0x10, 0x95, 0x02, //       size 16, count 2
    0x81, 0x02,             //       Input (Data,Var,Abs)
    0x05, 0x0d,             //       Usage Page (Digitizer)
    0x09, 0x30,             //       Usage (Tip Pressure)
    0x15, 0x00,             //       Logical Min 0
    0x26, 0xff, 0x0f,       //       Logical Max 4095
    0x75, 0x10, 0x95, 0x01, //       size 16, count 1
    0x81, 0x02,             //       Input (Data,Var,Abs)
    0xc0,                   //     End Collection
    0xc0                    //   End Collection
};

int main(void) {
    CFMutableDictionaryRef props = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDataRef desc = CFDataCreate(kCFAllocatorDefault, kDesc, sizeof(kDesc));
    CFDictionarySetValue(props, CFSTR(kIOHIDReportDescriptorKey), desc);
    CFStringRef name = CFSTR("Virtual Pen (test)");
    CFDictionarySetValue(props, CFSTR(kIOHIDProductKey), name);
    int vid = 0x1234, pid = 0x0001;
    CFNumberRef vidN = CFNumberCreate(0, kCFNumberIntType, &vid);
    CFNumberRef pidN = CFNumberCreate(0, kCFNumberIntType, &pid);
    CFDictionarySetValue(props, CFSTR(kIOHIDVendorIDKey), vidN);
    CFDictionarySetValue(props, CFSTR(kIOHIDProductIDKey), pidN);

    IOHIDUserDeviceRef dev = IOHIDUserDeviceCreate(kCFAllocatorDefault, props);
    if (!dev) {
        fprintf(stderr, "IOHIDUserDeviceCreate FAILED (returned NULL).\n"
                        "Likely needs root or is entitlement-gated. Try: sudo ./vhidtest\n");
        return 1;
    }
    printf("IOHIDUserDeviceCreate OK — virtual HID device created.\n");
    printf("Check another terminal:  ioreg -c IOHIDDevice | grep -i 'Virtual Pen'\n");
    printf("Feeding a few pressure reports, then staying alive 15s...\n");

    // feed a couple of reports (tip down, rising pressure) to prove HandleReport works
    for (int i = 0; i < 5; i++) {
        uint16_t x = 16000, y = 16000, p = (uint16_t)(800 * (i + 1));
        uint8_t r[8] = { 0x01, 0x11 /*tip+inrange*/,
                         x & 0xff, x >> 8, y & 0xff, y >> 8, p & 0xff, p >> 8 };
        IOReturn rr = IOHIDUserDeviceHandleReport(dev, r, sizeof(r));
        printf("  handleReport p=%u -> 0x%x\n", p, rr);
        usleep(100000);
    }
    sleep(15);
    return 0;
}
