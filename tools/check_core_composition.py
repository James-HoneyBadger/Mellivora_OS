#!/usr/bin/env python3
"""Phase-one byte-equivalence guard for the mechanical core extracts."""
import argparse
from pathlib import Path
import re
import subprocess

UTIL_HEADER=b"; Mellivora 17 utility subsystem composition; preserve historical assembly order.\n"
GROUPS={
 "kernel/util.inc":("util_text","util_serial","util_rtc","util_hardware","util_elf_loader","util_fd","util_environment","util_cwd","util_syscalls","util_file_commands","util_batch","util_paths","util_completion"),
 "kernel/syscall.inc":("syscall_services_signals","syscall_posix","syscall_network","syscall_terminal_fd","syscall_clock_identity","syscall_process_console","syscall_memory_disk","syscall_admin"),
 "kernel/data.inc":("data_vga_state","data_rtc_state","data_fd_state"),
}
INCLUDE=re.compile(rb'^%include "([A-Za-z0-9_/.-]+)"\n$')

def expand(root,relative,names):
    root=Path(root).resolve()
    expected=["kernel/"+name+".inc" for name in names]
    source=(root/relative).read_bytes()
    if relative=="kernel/util.inc":
        if not source.startswith(UTIL_HEADER): raise ValueError("utility composition header missing")
        source=source[len(UTIL_HEADER):]
    output=[]; seen=[]
    for line in source.splitlines(keepends=True):
        if line.lstrip().startswith(b"%include"):
            m=INCLUDE.fullmatch(line)
            if not m: raise ValueError("malformed include")
            name=m[1].decode("ascii")
            if name not in expected or name in seen: raise ValueError(f"unexpected/duplicate include: {name}")
            p=(root/name).resolve()
            if not p.is_relative_to(root/"kernel"): raise ValueError(f"unsafe include: {name}")
            output.append(p.read_bytes()); seen.append(name)
        else:
            output.append(line)
    if seen!=expected: raise ValueError(f"missing or reordered includes: {relative}")
    return b"".join(output)

def verify(root,ref):
    root=Path(root).resolve()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_./-]*",ref):
        raise ValueError("invalid baseline ref")
    sha=subprocess.check_output(["git","-C",str(root),"rev-parse","--verify","--end-of-options",ref+"^{commit}"],text=True).strip()
    for name,modules in GROUPS.items():
        baseline=subprocess.check_output(["git","-C",str(root),"show",sha+":"+name])
        if expand(root,name,modules)!=baseline: raise ValueError(f"source bytes differ: {name}")
        print("PASS",name)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root",type=Path,default=Path(__file__).resolve().parents[1])
    parser.add_argument("--baseline-ref",default="HEAD")
    a=parser.parse_args()
    try: verify(a.root,a.baseline_ref)
    except (ValueError,OSError,subprocess.CalledProcessError) as exc:
        parser.exit(1,f"FAIL: {exc}\n")
if __name__=="__main__": main()
