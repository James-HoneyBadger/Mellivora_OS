#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Diskless HB_Boot -> actual native interactive Apple TV targets.
Only synthetic, read-only regular-file catalog media; no NIC or disk passthrough.
"""
import argparse,json,os,re,socket,struct,subprocess,sys,tempfile,time
from pathlib import Path

def symbols(path):
    entries={}
    for line in subprocess.check_output(["nm",str(path)],text=True).splitlines():
        parts=line.split()
        if len(parts)==3:entries[parts[2]]=int(parts[0],16)
    return entries

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("hbboot",type=Path);p.add_argument("target",choices=["basic","mellivora"])
    p.add_argument("payload",type=Path);p.add_argument("aux",type=Path)
    a=p.parse_args();root=a.hbboot.resolve()
    sys.path.insert(0,str(root/"test"))
    from qemu_support import firmware,command,FB
    from payload_fixture import image
    target=3 if a.target=="basic" else 1
    data=a.payload.read_bytes()
    archive=None if target==3 else a.aux.read_bytes()
    manager=(root/"build/mach_kernel.handoff-qemu").read_bytes()
    if target==3:
        sym=symbols(a.aux)
        stateaddr=sym["basic_state"]
        def location():return sym["basic_log"],sym["basic_log_len"]
    with tempfile.TemporaryDirectory(prefix="hb-interactive-") as d:
        w=Path(d);firmware(w,manager,640,480)
        media=w/"fixture.img";expected=image([(target,data,archive)]);media.write_bytes(expected)
        cmd=["qemu-system-i386","-machine","pc,accel=tcg","-cpu","qemu32","-m","320",
             "-kernel",str(w/"smoke.elf"),"-display","none","-serial","none","-monitor","none",
             "-nic","none","-no-reboot","-no-shutdown","-usb","-device","usb-kbd,id=kbd,port=1",
             "-drive",f"if=none,id=probe,file={media},format=raw,readonly=on",
             "-device","usb-storage,id=storage,drive=probe,port=2",
             "-qmp",f"unix:{w/'qmp.sock'},server=on,wait=off"]
        log=(w/"qemu.log").open("wb");proc=subprocess.Popen(cmd,stdout=log,stderr=log)
        try:
            s=socket.socket(socket.AF_UNIX);s.settimeout(5)
            end=time.monotonic()+15
            while True:
                try:s.connect(str(w/"qmp.sock"));break
                except (FileNotFoundError,ConnectionRefusedError):
                    if time.monotonic()>end:raise
                    time.sleep(.1)
            with s,s.makefile("rwb",buffering=0) as q:
                assert "QMP" in json.loads(q.readline())
                command(q,"qmp_capabilities")
                def mem(addr,size):
                    path=w/"readback.raw";command(q,"pmemsave",{"val":addr,"size":size,"filename":str(path)})
                    return path.read_bytes()
                def u32(addr):return struct.unpack("<I",mem(addr,4))[0]
                def wait(check,label,timeout=90):
                    end=time.monotonic()+timeout
                    while time.monotonic()<end:
                        if check():print("PASS:",label,flush=True);return
                        if target==1 and label.startswith("real Mellivora") and u32(0x7f0050)&0x80000000:break
                        time.sleep(.15)
                    regs=command(q,"human-monitor-command",{"command-line":"info registers"})
                    if target==1:print("PHASE:",hex(u32(0x7f0050)),"ROOT:",hex(u32(0x7f0068)),"INPUT:",u32(0x7f0058),"FAULT_STACK:",[hex(u32(0x7f0078+4*i)) for i in range(5)])
                    print(regs)
                    try:print("TRANSCRIPT:",transcript())
                    except Exception:pass
                    raise RuntimeError(label)
                def key(*keys):
                    command(q,"send-key",{"keys":[{"type":"qcode","data":k} for k in keys],"hold-time":70})
                    time.sleep(.17)
                def frame(page):
                    f=w/"expected.raw"
                    subprocess.run([str(root/"build/test_menu"),"480","handoff-available",page,str(f)],check=True)
                    goal=f.read_bytes();wait(lambda:mem(FB,len(goal))==goal,"HB_Boot "+page,20)
                def transcript():
                    if target==3:addr,la=location()
                    else:addr,la=u32(0x7f006c),0x7f0070
                    if not 0x100000<=addr<0x500000:return b""
                    n=u32(la)
                    if not 0<=n<=8192:return b""
                    return mem(addr,n) if n else b""
                frame("menu")
                for _ in range(target-1):key("down")
                key("ret");frame("basic-details" if target==3 else "mellivora-details")
                key("ret")
                if target==3:
                    wait(lambda:u32(stateaddr)==2 and b"14047 BYTES FREE" in transcript() and b"OK\r\n" in transcript(),"actual 6502 interpreter OK")
                else:
                    wait(lambda:u32(0x7f0050)==5 and b"Lair:/" in transcript(),"real Mellivora RAM/HBFS runtime prompt",150)
                    assert u32(0x7f0044)==0x4B4F3156 and u32(0x7f0068)!=0
                    assert u32(0x7f0058)&1,"USB keyboard not enumerated"
                    if os.environ.get("HBBOOT_EFI_HOLE")=="1":
                        assert u32(0x7f0018)==0x02601000,"root was not relocated past the hardware-map hole"
                        assert u32(0x7f0048)>=0x04601000,"scratch overlaps relocated root"
                        print("PASS: relocated 32 MiB RAM root at 0x02601000; disjoint scratch",flush=True)
                def type_line(line):
                    special={" ":"spc","/":"slash",".":"dot","-":"minus","=":"equal",",":"comma",
                             "+":("shift","equal"),"*":("shift","8"),'"':("shift","apostrophe"),
                             "?":("shift","slash"),"(":("shift","9"),")":("shift","0")}
                    for c in line:
                        k=special.get(c,c.lower());key(*(k if isinstance(k,tuple) else (k,)))
                    key("ret")
                def run(line,needle):
                    start=len(transcript());type_line(line)
                    wait(lambda:needle in transcript()[start:] and (target!=3 or u32(stateaddr)==2),"command "+repr(line),20)
                if target==3:
                    run("PRINT 2+3*4",b" 14 ")
                    run("PRINT 1.5*2",b" 3 ")
                    run("10 PRINT 7",b"10 PRINT 7\r\n")
                    wait(lambda:u32(stateaddr)==2,"numbered line accepted")
                    run("RUN",b" 7 ")
                    run("SAVE",b"SAVED TO RAM")
                    run("NEW",b"OK")
                    run("LOAD",b"LOADED FROM RAM")
                    run("RUN",b" 7 ")
                else:
                    run("help",b"HELP MEM LS PWD")
                    run("mem",b"FREE PAGES")
                    run("ls",b"boot")
                    run("cd /boot",b"Lair:/boot")
                    run("pwd",b"\n/boot\n")
                    run("echo honey badger",b"\nhoney badger\n")
                    run("install",b"COMMAND NOT AVAILABLE")
                    assert u32(0x7f0074)>=6
                print(transcript().decode("ascii",errors="replace"),flush=True)
                # Verify the guest has a drawn console, not only transcript bytes.
                fb=mem(FB,672*4*480); assert b"\xf1\xf4\xe7\x00" in fb
                print("PASS: actual guest HDMI pixels and interactive USB input",flush=True)
        finally:
            proc.terminate()
            try:proc.wait(timeout=3)
            except subprocess.TimeoutExpired:proc.kill();proc.wait()
            log.close()
        assert media.read_bytes()==expected
        print("PASS: read-only fixture unchanged",flush=True)

if __name__=="__main__":main()
