#!/usr/bin/env python3
"""history.py FILE [passes N] [pass ID] [target ADDR] [image ADDR]: read what SWEET_HISTORY=1 wrote (sweet-history.bin).
passes N: the last N passes, one line each; pass ID: every draw of one; target ADDR: who wrote there; image ADDR: made, gone, used;
near ADDR: draws whose commands lie there (IB2 of a hang report); programs DIR: with SWEET_HISTORY=2, the shader programs."""
import os,struct,sys,re,pathlib
F=struct.Struct('<QII10H4I4x2Q8Q2H8H8H8H4f4f4x2Q')
def formats():
    # names of the formats: MESA = an unpacked Mesa source tree
    for p in pathlib.Path(os.environ.get('MESA','.')).glob('src/util/format/u_formats.h'):
        n=0;out={}
        body=p.read_text();body=body[body.index('enum pipe_format'):]
        for m in re.finditer(r'^\s*PIPE_FORMAT_(\w+)\s*(?:=\s*(\d+))?\s*,',body,re.M):
            if m[2]:n=int(m[2])
            out.setdefault(n,m[1]);n+=1
        return out
    return {}
NAMES=formats();PROGRAMS={}
def fmt(n):return NAMES.get(n,str(n)).replace('_UNORM','').replace('_FLOAT','F')
class Event:
    def __init__(s,n,raw):
        v=F.unpack(raw);s.n=n;s.time,s.kind,s.batch=v[0]/1e6,chr(v[1]&127),v[2]
        s.w,s.h=v[3:5];s.box=v[5:9];s.box2=v[9:13];s.count,s.flags,s.shader,s.textures=v[13:17]
        s.target=v[17:19];s.tex=v[19:27];s.format=v[27:29];s.tf=v[29:37];s.tw=v[37:45];s.th=v[45:53];s.view=v[53:57];s.color=v[57:61];s.where,s.program=v[61:63]
    def __str__(s):
        a=f'{s.n:8d} {s.time:12.2f} {s.kind} '
        if s.kind=='D':
            tex=' '.join(f'{s.tex[i]:x}:{s.tw[i]}x{s.th[i]}:{fmt(s.tf[i])}' for i in range(min(8,s.textures)) if s.tex[i])
            blend=f'blend {s.flags>>8&31:x}/{s.flags>>16&31:x}' if s.flags&2 else 'opaque'
            return a+f'[{s.batch}] @{s.where:x} {s.count} v, sc {s.box[0]},{s.box[1]}-{s.box[2]},{s.box[3]}, view {s.view[2]-abs(s.view[0]):.0f},{s.view[3]-abs(s.view[1]):.0f} {2*abs(s.view[0]):.0f}x{2*abs(s.view[1]):.0f}, {blend} mask {s.flags>>4&15:x}{" READS CANVAS" if s.flags&1 else ""}, prog {s.shader>>4:x}.{s.shader&15} -> {s.target[0]:x} {s.target[1]:x} | {tex}'
        if s.kind=='F':
            d=[x for t in s.tex for x in(t&0xffffffff,t>>32)]
            return a+f'[{s.batch}] canvas descriptor {s.count+1}/{s.flags} of target {s.shader}: {s.w}x{s.h} {fmt(s.format[0])} at {s.target[0]:x}: size {d[1]&0x7fff}x{d[1]>>15&0x7fff} base {d[4]|(d[5]&0x1ffff)<<32:x} flags {d[7]|(d[8]&0x1ffff)<<32:x} | '+' '.join('%x'%x for x in d)
        if s.kind=='C':return a+f'[{s.batch}] clear {s.flags:x} to {" ".join("%.3g"%c for c in s.color)} after {s.count} draws -> {s.target[0]:x}'
        if s.kind=='B':return a+f'[{s.batch}] copy {s.tex[0]:x} {s.tw[0]}x{s.th[0]} {fmt(s.tf[0])} {s.box} level {s.flags&255} -> {s.target[0]:x} {s.w}x{s.h} {fmt(s.format[0])} {s.box2} level {s.flags>>8&255}'
        if s.kind=='P':return a+f'[{s.batch}] PASS {s.w}x{s.h} {"direct" if s.flags&1 else "copy" if s.flags&2 else "tiles"}, {s.count} draws, cleared {s.shader:x} restore {s.textures:x} resolve {s.tex[0]:x} written {s.flags>>8&255:x} -> {s.target[0]:x} {fmt(s.format[0])} {s.target[1]:x}'
        return a+f'{dict(N="made",X="gone",I="taken over").get(s.kind,s.kind)} {s.w}x{s.h} {fmt(s.format[0])} at {s.target[0]:x}+{s.count:x} {"compressed " if s.flags&1 else ""}tiles {s.flags>>4&15} (object {s.tex[0]:x})'
def load(p):
    b=pathlib.Path(p).read_bytes();magic,size,n,seen=struct.unpack_from('<4I',b)
    assert magic==0x54534948 and size==F.size,(hex(magic),size,F.size)
    first=max(0,seen-n);ev=[]
    for k in range(first,seen):ev.append(Event(k,b[16+(k%n)*size:16+(k%n+1)*size]))
    at=16+n*size
    while at+24<=len(b):       # SWEET_HISTORY=2: the programs
        m,shader,variant,words,const,regs=struct.unpack_from('<6I',b,at)
        if m!=0x474f5250:break
        PROGRAMS[shader,variant]=(b[at+24:at+24+4*words],const,regs);at+=24+4*words
    return ev
if __name__=='__main__':
    ev=load(sys.argv[1]);cmd=sys.argv[2] if len(sys.argv)>2 else 'passes';arg=sys.argv[3] if len(sys.argv)>3 else '60'
    if cmd=='passes':
        for e in [e for e in ev if e.kind in 'P'][-int(arg):]:print(e)
    elif cmd=='pass':
        for e in ev:
            if e.kind in 'DCBP' and e.batch==int(arg):print(e)
    elif cmd=='near':          # near ADDR: the draws whose commands lie around that place, e.g. IB2 of the kernel's report
        a=int(arg,16)
        for e in ev:
            if e.kind in 'DP' and a<=e.where<a+0x8000:print(e)
    elif cmd=='programs':      # programs DIR: one file each
        for(x,y),(code,const,regs)in PROGRAMS.items():
            (pathlib.Path(arg)/f'{x:x}.{y&15}.bin').write_bytes(code)
        print(len(PROGRAMS),'programs')
    elif cmd in('target','image'):
        a=int(arg,16)
        for e in ev:
            if (e.target[0]&~0xfff)==a or (cmd=='image' and e.kind in 'DB' and a in e.tex):print(e)
