# Family-6 CPU compatibility audit

The browser edition is blocked on one line: the kernel's `cpu_require_pentium4`
refuses every CPU below family 15. This records the exact evidence behind that
refusal so a maintainer can decide whether the floor should move from *family*
to *feature set*. It measures the facts; it does not change policy.

## What the kernel actually requires

`cpu_require_pentium4` (kernel/cpu.inc) checks four things:

| Check | Meaning | Source |
| --- | --- | --- |
| `cpu_has_fxsr` | `fxsave`/`fxrstor` for every task's 512-byte FPU/XMM image | CPUID.01H:EDX[24] |
| `cpu_has_sse`  | SSE; CR4.OSFXSR/OSXMMEXCPT need it | CPUID.01H:EDX[25] |
| `cpu_has_sse2` | SSE2; ring-3 programs and the scheduler's XMM image | CPUID.01H:EDX[26] |
| `cpu_family >= 15` | a *proxy* for "has the three features above" | CPUID.01H:EAX |

The first three are genuine instruction-set requirements. The fourth is a
heuristic: family 15 (Netburst) is simply the oldest part that has all three.

An instruction audit of the tree found no SSE3/SSSE3/SSE4/AVX instructions:
- `crc32c` is a software table routine, not the hardware CRC32 instruction
  (kernel/hbfs.inc).
- Kernel C is compiled `-march=pentium4 -mno-sse -mno-mmx -msoft-float`
  (Makefile): scalar only, so kernel C emits `cmov` and friends but no XMM.
  `cmov` exists on every P6 and later part.
- Paging is non-PAE (CR4.PAE stays off, kernel/paging.inc), so PAE is
  recorded but not required.

The floor is therefore *FXSR + SSE + SSE2*, which a modern family-6 part
(Pentium M, Core, Core 2, Xeon Core) also provides.

## Measured feature bits

The unsupported message now prints the bits it found (kernel/cpu.inc), so a
refusal names exactly what is missing.

### QEMU `qemu32` (family 6 model 6)

```
CPU_UNSUPPORTED: Mellivora needs a Pentium 4 or later (fxsr+sse+sse2); found family 6 model 6 fxsr=1 sse=1 sse2=1 - halting
```

### v86 0.5.494 (family 6 model 7)

```
CPU_UNSUPPORTED: Mellivora needs a Pentium 4 or later (fxsr+sse+sse2); found family 6 model 7 fxsr=1 sse=1 sse2=1 - halting
```

Both parts satisfy every real requirement and are refused **only** by the
`family >= 15` proxy.

## Reproduce

```sh
# QEMU (any family-6 CPU model; qemu32 is family 6)
qemu-system-x86_64 -m 512 -machine pc -cpu qemu32 \
  -drive file=mellivora.img,format=raw,if=ide -boot c \
  -display none -no-reboot -serial stdio

# v86
cd browser-lab && node smoke.mjs /path/to/a/kernel-current/bootable/image.img
```

## Conclusion and decision

Relaxing the check to features only (`fxsr && sse && sse2`, no family test)
would make the kernel boot on the tested family-6 parts **without spoofing
anything** — the features are genuinely present. Whether to do so is a
maintainer policy call, because it changes the supported-hardware floor from
"Pentium 4 or later" to "any part with FXSR/SSE/SSE2". This audit deliberately
does not make that change: the refusal is the safe default, and it is recorded
here so the decision can be made on evidence rather than a guess.
