# Radeon VII · 60 → 64 compute units

[简体中文](README.zh-CN.md) · [Lab notes](LAB.md) · [Register trace](evidence/rebind-64cu.log) · [Wave counts](evidence/audit64.txt) · [MITNC-1.0 (MIT + No Claude)](LICENSE)

On one retail **Radeon VII (Vega 20, gfx906)**, all four previously masked CUs ran compute work under the stock Linux `amdgpu` driver. Each of **288 dispatches** reached **all 256 SIMDs**. The four added CUs executed **73,636 wave64s** in total.

The change was temporary. No VBIOS flash, replacement kernel module or reported-count override was used. This repository contains the board-specific experiment, the probe sources and the captures needed to check the result offline.

> [!WARNING]
> **Start with the offline replay below.** The live experiment unbinds a PCI device and writes MMIO. It can hang the host, interrupt other GPU users or corrupt results. The live code is intentionally pinned to the tested board and host layout. Do not use it on a display GPU or production system.

## Verify the capture without a GPU

From the repository root, using Python 3.10+ and its standard library, run the command below and compare the last line:

```sh
python3 verify_evidence.py
```

```text
PASS: 240 -> 256 SIMD, 288 dispatches, 73,636 waves on the four added CUs
```

The verifier checks [file hashes](evidence/SHA256SUMS), the register sequence, the captured reset window and the original [offline audit](r7-census/audit.py). It also checks that each CU's recorded item count equals 64 times the sum of its four SIMD wave counts. It needs no root privileges, drivers or network. It checks log consistency, not the origin of the files or the unrecorded per-lane outputs.

## What changed

| Observation | Stock | Experiment |
|---|---:|---:|
| `CC_GC_SHADER_ARRAY_CONFIG` per SE | `0x00000001` | `0x00000001` (unchanged before bind) |
| `GC_USER_SHADER_ARRAY_CONFIG` per SE | `0x80000000` | `0x00000000` (read back before bind) |
| Active CU bitmap on each of four SEs | `0x7fff` | `0xffff` |
| Active CUs / stream processors | 60 / 3,840 | 64 / 4,096 |
| KFD SIMDs | 240 | 256 |

The key was **when** the mask changed. With the secondary GPU unbound, its KFD node gone and `BIOS_SCRATCH_7` still `0x200`, the experiment cleared only the soft CU15 mask, one shader engine (SE) at a time. The driver then rebuilt its topology on bind. Fresh HSA processes reported 64 CUs and a full default queue mask.

Every GPU kernel read `HW_ID[14:4]` using `s_getreg_b32`. The host checked all 64 lanes in each wave, counted the wave only once and required coverage of every `(SE, CU, SIMD)` tuple on **each** dispatch. See the [host checks](r7-census/host.c), [instruction excerpts](evidence/opcodes.txt) and [first suite](evidence/first-suite.log).

### Waves on the four newly active CUs

| CU | SIMD0 | SIMD1 | SIMD2 | SIMD3 | Total |
|---|---:|---:|---:|---:|---:|
| SE0 / CU15 | 4,614 | 4,603 | 4,590 | 4,605 | 18,412 |
| SE1 / CU15 | 4,602 | 4,586 | 4,574 | 4,601 | 18,363 |
| SE2 / CU15 | 4,606 | 4,598 | 4,591 | 4,626 | 18,421 |
| SE3 / CU15 | 4,605 | 4,608 | 4,611 | 4,616 | 18,440 |

### Numerical checks

One [initial suite](evidence/first-suite.log) plus [31 repeats](evidence/repeat-31.log). Each suite ran three programs, each with three dispatches of 4,096 waves. Total: **1,179,648 waves**.

| Check | Comparisons | Mismatches |
|---|---:|---:|
| Integer recurrence in all three probes | 75,497,472 | 0 |
| FP32 and FP16 fused multiply-add | 25,165,824 per precision | 0 |
| FP16-input matrix multiply, FP16 and FP32 accumulation | 25,165,824 outputs per accumulator type | 0 |

Inputs were deterministic and repeated. The [FMA reference](r7-census/fp_reference.h) distinguishes fused from split rounding. The [matrix reference](r7-census/matrix_host.h) compares all four replicas of a 256×256 product with CPU results and with each other.

## Scope and caveats

- One board, one successful rebind, 32 test suites — **not** 32 independent unlocks. No long-duration stability, speedup or compatibility claim. A cold boot or GPU reset can restore the stock mask.
- GFX RAS samples: CE=0, UE=0. The [kernel window](evidence/kernel64.log) showed no detected GPU reset, queue preemption failure or ring timeout. Both the [60-CU control](evidence/control-60cu.log) and the [64-CU rebind](evidence/rebind-64cu.log) logged an I²C NAK and EEPROM header read failure. These remain unexplained.
- [Lab notes](LAB.md) cover the failed approach, register addressing, dependencies, live guardrails and rollback limits. Run the offline negative controls with `python3 -m unittest discover -s tests -v`.
