# Experiment log and hardware boundary

[English results](README.md) · [中文实测](README.zh-CN.md) · [Source](r7-census/) · [Evidence](evidence/)

> [!CAUTION]
> The commands under **Live experiment** are for the exact, isolated lab setup below. A board ID is not a guarantee that masked CUs work. PCI unbind and MMIO writes can cause a hang, reset or data loss. Never change the mask on a bound GPU. Never use an untrusted checkout with `sudo`.
>
> 实机部分只适用于下述隔离环境。不能凭同型号判断隐藏 CU 健康。请勿在显示卡、生产机或驱动仍绑定时写寄存器；先保存工作并准备冷启动恢复。只复核日志不需要任何特权。

## Hardware and software

| Item | Observed configuration |
|---|---|
| Device | Radeon VII, Vega 20 / `gfx906`, 16 GB HBM2, 4 SE × 1 SH × 16 CU |
| PCI IDs | `1002:66af`, revision `c1`, subsystem `1002:081e` |
| Board / firmware | D36002 / `113-D3600200-106` |
| Experiment binding | `0000:2f:00.0`, `card0`, `renderD129`; another GPU drove the desktop |
| Driver | Ubuntu x86-64, `7.3.0-15-generic`, distribution `amdgpu` |
| Compute toolchain | Ubuntu Clang/LLD 22.1.8, HSA runtime 10.0+dfsg-0ubuntu2 |

`card0` is not necessarily the GPU driving the desktop. The PCI function, DRM node, HSA BDF, firmware string and kernel are pinned in the live tools. A mismatch is a stop condition, not a suggestion to remove the checks.

## Register trace

An earlier hot change with the driver already running timed out and was followed by a GPU reset. That observation motivated the unbound experiment; it is not one of the two rebind logs here. Stale software topology and missed register-file initialization are possible explanations, not isolated causes.

On this board the hardware inactive-CU field was zero, while the user field masked bit 15 in every SE. Prior analysis of this VBIOS indicated that its ATOM initialization path clipped the enabled count to 15 per SE. No ROM is distributed. The direct evidence here is the [mask readback](evidence/rebind-64cu.log#L1-L34) and subsequent execution. It does not establish a general fuse policy.

| Register | DWORD offset in BAR5 | Use |
|---|---:|---|
| `BIOS_SCRATCH_7` | `0x0053` | Firmware-specific base `0x4c` + 7; required `0x200` before and after unbind |
| `CC_GC_SHADER_ARRAY_CONFIG` | `0x226f` | Read only; required `0x00000001` |
| `GC_USER_SHADER_ARRAY_CONFIG` | `0x2270` | Only the two observed states `0x80000000` and `0x00000000` |
| `GRBM_GFX_INDEX` | `0xc200` | Select SE, SH0, broadcast instances; restore broadcast selection |

Offsets are DWORD indices, **not byte addresses**. The lab implementation uses 32-bit accesses at `4 × index`. See [cycle.py](r7-census/cycle.py).

1. The old KFD node disappeared on unbind. The card stayed in D0. Temporarily enabling PCI memory decoding left bus mastering off (`PCI command=0x0003`).
2. The [first rebind](evidence/control-60cu.log) aborted before writing `USER` because the selector read back zero. The driver still enumerated 60 CUs. This was a failed attempt, not a performance baseline.
3. In the [successful run](evidence/rebind-64cu.log), the selector could read as zero, but `USER` still had to read back exactly. After each write, all four banks were checked. Only the intended SE changed at each step. The software enable mask progressed `0 → 1 → 3 → 7 → 15`. These were intermediate readbacks, **not** separate 61-, 62- or 63-CU compute runs.
4. After rebind, `amdgpu` logged `active_cu_number 64`. The active bitmaps were `ffff` even though the always-on subsets were still `0fff`. The retained scratch bit and resulting topology are consistent with skipping a new firmware POST. Neither `ASIC_Init` nor the GPR clearing routines were instrumented.

## How to read a wave row

All three kernels use `s_getreg_b32 … hwreg(HW_REG_HW_ID, 4, 11)`. In the resulting 11-bit slice, SIMD is bits 1:0, pipe 3:2, CU 7:4, SH 8 and SE 10:9. Pipe is not another SIMD. SH must be zero here. The host checks the whole slice across each 64-item workgroup, then counts its first lane.

`simd trial=1 se=0 unit=2 waves:` is followed by 16 counts in CU0…CU15 order. The last count belongs to **SE0/CU15/SIMD2**. The four SIMD rows for each SE sum per column to the corresponding `SE0 items` row divided by 64. `witness=ffff,ffff,ffff,ffff` is a CU-level numerical check, distinct from the SIMD coverage check.

| File | What it tests |
|---|---|
| [simd_census.c](r7-census/simd_census.c) | Wave ID and a 24-step 32-bit integer recurrence |
| [fp_census.c](r7-census/fp_census.c) | FP32 and FP16 FMA, with inputs where separate multiply/add would round differently |
| [matrix_census.c](r7-census/matrix_census.c) | FP16 inputs, 256 terms per cell, separate FP16 and FP32 accumulators; not an MFMA throughput benchmark |
| [host.c](r7-census/host.c) | HSA identity, default queue, completions, item counts and bitwise reference checks |
| [topology_drm.c](r7-census/topology_drm.c) | Read-only DRM query and optional cached ATOM metadata |

## Build only (Linux, no GPU dispatch)

Use a regular account with GCC, `linux-libc-dev` providing `<drm/amdgpu_drm.h>`, Python 3.10+, Bash, `flock`, Clang/LLD 22 with AMDGPU support, HSA headers and `libhsa-runtime64` including the linker symlink. The expected Ubuntu prefix contains `lib/llvm-22/bin/{clang,ld.lld}`, `include/hsa/` and `lib/x86_64-linux-gnu/`. Set `PREFIX` to an absolute path if not `/usr`. No prebuilt runtime, firmware or kernel module is required from this repository.

```sh
PREFIX=/usr bash r7-census/r7.sh build
```

Compare the three `.hsaco` hashes with [opcodes.txt](evidence/opcodes.txt) when using the original compiler and linker. Other toolchains may produce different binaries. `bash r7-census/r7.sh status` queries DRM, KFD and GFX RAS without launching HSA work or modifying registers.

## Live experiment — not needed for offline replay

The public [wrapper](r7-census/r7.sh) differs from the lab launcher: it accepts an explicit prefix, requires `--confirm-mmio`, checks the initial topology and RAS, and does **not** stop or restart system services. The register routine and compute probes are the captured versions. Do not invoke the privileged helper directly.

- Require an idle secondary GPU, `boot_vga=0`, four disabled outputs, no display cable, no render/DRM clients or KFD jobs, and no service that could reopen the device. Monitoring tools count as clients. `/dev/kfd` is shared. The file locks coordinate these scripts only; they do not prevent other applications from opening a device.
- Review the source first. `fuser` (psmisc), debugfs and access to the relevant sysfs files are required. The wrapper uses non-interactive `sudo -n` for kernel logs and the PCI helper. Do not weaken the system's access controls to make a check pass.
- The decimal mask selects the SEs whose CU15 should be enabled. `0` is stock, `15` is all four. Individual SE masks `1`, `2`, `4`, `8` are untested diagnostic paths.

From a verified stock state **only**, the corresponding public-wrapper command is `bash r7-census/r7.sh cycle 0 15 --confirm-mmio`. This is the hardware-changing operation. It is not persistent.

Only if DRM, KFD, RAS and kernel logs remain consistent, run `bash r7-census/r7.sh verify 15` for one suite. The repeat count is optional. New live logs go to ignored `results/`, never to `evidence/`. Inspect kernel messages separately if the wrapper exits early.

**Rollback:** from a healthy, idle, matching 64-CU state, the reverse path is `bash r7-census/r7.sh cycle 15 0 --confirm-mmio`. This branch was not exercised after the recorded run. Recheck 60 CU / 240 SIMD. A failed bind or interrupted MMIO session is not guaranteed to roll back. On a hang, GPU reset, RAS error or inconsistent topology, stop dispatching. Do not retry on stale queues; recover with a cold boot and verify the stock state.

**实机边界：** `cycle` 会写硬件，`verify` 才会提交计算。公开版不自动停止监控服务。仅限完全空闲且环境匹配的副卡；任何检查失败都应暂停，不要强行重试。反向切换未在本次记录中实测。发生复位、错误或拓扑不一致时，停止计算，冷启动并重新确认原厂状态。

## Capture provenance

Captured 2026-12-31. The two computation logs retain all 32 suites, including timing, RAS samples and wave histograms. File names were normalized. Five lines containing address mappings were omitted from each of the two bind traces and the filtered kernel log. Monotonic times, PCI location, device identifiers common to the board model and firmware revision are retained for cross-checking. No host paths, user names, GPU UUIDs or VBIOS images are needed.

The [kernel log](evidence/kernel64.log) is a filtered window, not an entire boot log. Its `reset_or_fault_lines=0` means no pattern matched [the checker](r7-census/kernel_check.py); it does not mean every kernel message was clean. The I²C/EEPROM warnings remain visible. [SHA256SUMS](evidence/SHA256SUMS) describes the published files, not an independent attestation.
