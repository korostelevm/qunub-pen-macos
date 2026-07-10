// eventmon.m — observe mouse/tablet events flowing through the window server and
// print their subtype + pressure. Used to check whether the tablet pressure our
// driver injects via CGEventPost actually survives into the NSEvent stream.
//
// Build: clang -o eventmon eventmon.m -framework Cocoa
// Run:   ./eventmon      (needs Accessibility permission for the terminal)

#import <Cocoa/Cocoa.h>

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSEventMask mask =
            NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp |
            NSEventMaskLeftMouseDragged | NSEventMaskMouseMoved |
            NSEventMaskTabletPoint | NSEventMaskTabletProximity;

        [NSEvent addGlobalMonitorForEventsMatchingMask:mask handler:^(NSEvent *e) {
            const char *name = "?";
            long subtype = -1;
            double pressure = -1;
            switch (e.type) {
                case NSEventTypeLeftMouseDown:    name = "LMouseDown"; break;
                case NSEventTypeLeftMouseUp:      name = "LMouseUp"; break;
                case NSEventTypeLeftMouseDragged: name = "LMouseDrag"; break;
                case NSEventTypeMouseMoved:       name = "MouseMoved"; break;
                case NSEventTypeTabletPoint:      name = "TabletPoint"; break;
                case NSEventTypeTabletProximity:  name = "TabletProx"; break;
                default: break;
            }
            // subtype is only valid on mouse events
            if (e.type == NSEventTypeLeftMouseDown || e.type == NSEventTypeLeftMouseUp ||
                e.type == NSEventTypeLeftMouseDragged || e.type == NSEventTypeMouseMoved) {
                @try { subtype = e.subtype; } @catch (__unused NSException *x) {}
                // subtype 1 = tablet point, 2 = tablet proximity, 0 = plain mouse
                @try { pressure = e.pressure; } @catch (__unused NSException *x) {}
            } else if (e.type == NSEventTypeTabletPoint) {
                @try { pressure = e.pressure; } @catch (__unused NSException *x) {}
            }
            printf("%-11s subtype=%ld pressure=%.3f\n", name, subtype, pressure);
            fflush(stdout);
        }];

        printf("event monitor running. move/press the pen. Ctrl-C to quit.\n");
        fflush(stdout);
        [NSApp run];
    }
    return 0;
}
