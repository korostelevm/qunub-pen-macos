#!/usr/bin/env python3
# Full HID report-descriptor parser for the ILITEK digitizer (interface 0).
import re

DESC = """
05 0d 09 04 a1 01 85 04 05 0d 09 22 a1 02 05 0d 95 01 75 06 09 51 15 00 25 3f 81 02 09 42 25 01 75 01 95 01 81 02 09 47 75 01 81 02 05 01 75 10 55 0e 65 11 09 30 26 00 40 35 00 46 75 08 81 42 09 31 26 00 40 46 4b 05 81 42 95 01 75 08 81 03 05 0d 26 ff 7f 09 48 75 10 95 01 81 02 09 49 81 02 c0 05 0d 09 22 a1 02 05 0d 95 01 75 06 09 51 15 00 25 3f 81 02 09 42 25 01 75 01 95 01 81 02 09 47 75 01 81 02 05 01 75 10 55 0e 65 11 09 30 26 00 40 35 00 46 75 08 81 42 09 31 26 00 40 46 4b 05 81 42 95 01 75 08 81 03 05 0d 26 ff 7f 09 48 75 10 95 01 81 02 09 49 81 02 c0 95 0a 75 08 81 03 05 0d 09 54 25 7f 95 01 75 08 81 02 95 02 75 08 81 03 85 02 09 55 25 0a 75 08 95 01 b1 02 06 00 ff 09 c5 85 06 15 00 26 ff 00 75 08 96 00 01 b1 02 c0 05 01 09 06 a1 01 85 0b 05 07 19 e0 29 e7 15 00 25 01 75 01 95 08 81 02 95 01 75 08 81 01 95 05 75 01 05 08 19 01 29 05 91 02 95 01 75 03 91 01 95 06 75 08 15 00 25 65 05 07 19 00 29 65 81 00 c0 05 0d 09 02 a1 01 85 0d 09 20 a1 00 09 42 09 44 09 45 09 3c 09 32 09 5a 15 00 25 01 75 01 95 06 81 02 95 02 81 03 05 01 09 30 75 10 95 01 a4 55 0e 65 11 35 00 46 75 08 26 00 40 81 02 09 31 35 00 46 4b 05 26 00 40 81 02 b4 05 0d 09 30 26 ff 0f 75 10 95 01 81 02 09 3d 55 0f 65 14 36 7c fc 46 84 03 16 7c fc 26 84 03 81 02 09 3e 81 02 c0 c0 06 00 ff 09 01 a1 01 09 01 85 03 15 00 26 ff 00 75 08 95 3f 81 02 06 00 ff 09 01 15 00 26 ff 00 75 08 95 3f 91 02 85 0c 09 01 81 02 85 07 96 06 01 09 01 b1 02 85 08 96 06 04 09 01 b1 02 85 09 96 06 08 09 01 b1 02 c0
"""
PG={0x01:"GenDesktop",0x07:"Keyboard",0x08:"LED",0x0d:"Digitizer",0xff00:"Vendor"}
DU={0x02:"Pen",0x04:"TouchScreen",0x20:"Stylus",0x22:"Finger",0x30:"TipPressure",0x32:"InRange",
0x3c:"Invert",0x3d:"XTilt",0x3e:"YTilt",0x42:"TipSwitch",0x44:"Barrel",0x45:"Eraser",0x47:"Confidence",
0x48:"Width",0x49:"Height",0x51:"ContactID",0x54:"ContactCount",0x55:"ContactCountMax",0x5a:"2ndBarrel"}
GU={0x01:"Pointer",0x02:"Mouse",0x06:"Keyboard",0x30:"X",0x31:"Y",0x38:"Wheel"}
def sgn(v,bits):
    return v-(1<<bits) if v>=(1<<(bits-1)) else v
b=[int(x,16) for x in DESC.split()]
i=0; page=0; usages=[]; lmin=0; lmax=0; size=0; count=0; rid=0
MAIN={0x80:"INPUT",0x90:"OUTPUT",0xb0:"FEATURE"}
def flags(v): # for input/output/feature
    return ("Const" if v&1 else "Data")+("/Var" if v&2 else "/Arr")+("/Rel" if v&4 else "/Abs")+("/Null" if v&64 else "")
while i<len(b):
    p=b[i]; szc=p&3; n=4 if szc==3 else szc
    d=b[i+1:i+1+n]; v=0
    for k,by in enumerate(d): v|=by<<(8*k)
    i+=1+n
    tag=p&0xfc
    if p in (0x05,0x06): page=v
    elif p in (0x09,): usages.append(v)
    elif tag==0x14: lmin=v
    elif tag==0x24: lmax=v
    elif tag==0x74: size=v
    elif tag==0x94: count=v
    elif tag==0x84: rid=v
    elif tag==0xa0: pass
    elif p==0xc0: pass
    elif tag in MAIN:
        pg=PG.get(page,hex(page)); um=DU if page==0x0d else GU if page==0x01 else {}
        names=[um.get(u,hex(u)) for u in usages] or ["pad/const"]
        smin,smax=sgn(lmin,size),sgn(lmax,size)
        print(f"RID {rid:#04x} {MAIN[tag]:7} {pg:10} sz={size:<2} cnt={count:<2} "
              f"log[{smin}..{smax}] {flags(v):16} {names}")
        usages=[]
