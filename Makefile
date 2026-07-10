CFLAGS  = -O2 -Wall
HIDFW   = -framework IOKit -framework CoreFoundation
CGFW    = $(HIDFW) -framework CoreGraphics

all: qunub-pen

qunub-pen: qunub-pen.c
	clang $(CFLAGS) -o $@ $< $(CGFW)

# reverse-engineering / debugging tools
tools: hiddump hidcapture eventmon

hiddump: hiddump.c
	clang $(CFLAGS) -o $@ $< $(HIDFW)

hidcapture: hidcapture.c
	clang $(CFLAGS) -o $@ $< $(HIDFW)

eventmon: eventmon.m
	clang $(CFLAGS) -o $@ $< -framework Cocoa

clean:
	rm -f qunub-pen hiddump hidcapture eventmon vhidtest

.PHONY: all tools clean
