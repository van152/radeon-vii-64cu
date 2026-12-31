"""One transient PCI re-probe of the specific D36002 board. mask bit i enables CU15 of SEi."""
import ctypes, fcntl, mmap, os, re, subprocess as sp, sys, time
from pathlib import Path as P
BDF = "0000:2f:00.0"
p = P("/sys/bus/pci/devices") / BDF
drv = P("/sys/bus/pci/drivers/amdgpu")
S7, INDEX, CC, USER = 0x53, 0xc200, 0x226f, 0x2270  # DWORD addresses
def guard(test, reason):
    if not test: raise RuntimeError(reason)
def read(name): return (p/name).read_text().strip()
def bound(): return (p/"driver").is_symlink()
def nodes():
    for n in P("/sys/class/kfd/kfd/topology/nodes").glob("*/properties"):
        props=dict(t.split(maxsplit=1) for t in n.read_text().splitlines() if " " in t)
        if props.get("domain")=="0" and props.get("location_id")==str(0x2f00):
            yield int(props["simd_count"])
def events(since):
    data=sp.check_output(["dmesg","--time-format","raw","--color=never"],text=True,errors="replace")
    return [line for line in data.splitlines() if (m:=re.match(r"^\[ *([0-9.]+)\]",line)) and float(m[1])>=since]
def bank_change(old, new):
    guard(not bound() and not list(nodes()),"device still owned or stale KFD node")
    guard(read("power_state")=="D0" and read("enable")=="0","unexpected PCI state")
    guard((p/"resource5").stat().st_size==524288,"wrong BAR size")
    (p/"enable").write_text("1")
    try:
        cmd=int.from_bytes((p/"config").read_bytes()[4:6],"little")
        print(f"PCI command={cmd:#06x}, D-state={read('power_state')}, KFD removed")
        guard((cmd & 6)==2 and not bound() and read("power_state")=="D0","memory not enabled or DMA still on")
        with (p/"resource5").open("r+b",buffering=0) as bar, mmap.mmap(bar.fileno(),524288,flags=mmap.MAP_SHARED,prot=mmap.PROT_READ|mmap.PROT_WRITE) as area:
            def get(off): return ctypes.c_uint32.from_buffer(area,4*off).value
            def set32(off,val):
                guard(not bound() and off in (INDEX,USER),"write guard")
                ctypes.c_uint32.from_buffer(area,4*off).value=val
                got=get(off)
                # GFX_INDEX can read as zero; verify bank isolation via USER readback.
                guard(got==val or (off==INDEX and got==0),f'bad readback {off:x}={got:08x}')
            def select(se): set32(INDEX,0x40000000 | (se<<16))
            def snapshot(tag):
                observed=0
                for se in range(4):
                    select(se)
                    cc,user=get(CC),get(USER)
                    print(f"{tag} SE{se} CC={cc:08x} USER={user:08x}")
                    guard(cc==1 and user in (0,1<<31),"unknown array registers")
                    if not user: observed |= 1<<se
                return observed
            saved=get(INDEX)
            print(f"unbound BIOS_SCRATCH_7={get(S7):08x}, GRBM_GFX_INDEX={saved:08x}")
            guard(get(S7)==0x200 and saved in (0,0xe0000000),"no retained POST or unexpected selector")
            dirty=False
            try:
                print(f'GRBM_STATUS={get(0x2004):08x} GB_ADDR_CONFIG={get(0x263e):08x}')
                initial=snapshot('before')
                guard(initial==old or initial==0 and new==0,"unexpected input mask")
                guard(get(S7)==0x200,"POST lost")
                for se in range(4):
                    if (initial^new)&(1<<se):
                        select(se)
                        dirty=True
                        set32(USER,0 if new&(1<<se) else 1<<31)
                        intermediate=(initial & ~((2<<se)-1)) | (new & ((2<<se)-1))
                        guard(snapshot('step')==intermediate,'GRBM bank isolation failed')
                guard(snapshot("after")==new and get(S7)==0x200,"mask or POST changed")
            except BaseException:
                if dirty and not bound() and get(S7)==0x200:
                    for se in range(4):
                        select(se)
                        if get(CC)==1: set32(USER,1<<31)
                    guard(snapshot("rollback")==0,"rollback failed")
                raise
            finally: set32(INDEX,0xe0000000)  # match driver's broadcast restoration
    finally: (p/"enable").write_text("0")
def preflight(old):
    guard(os.geteuid()==0 and os.uname().release=="7.3.0-15-generic","needs root on tested kernel")
    guard((p/"driver").resolve()==drv and (P("/sys/class/drm/renderD129/device").resolve()==p.resolve()),"wrong driver or render node")
    for k,v in {"vendor":"0x1002","device":"0x66af","subsystem_vendor":"0x1002","subsystem_device":"0x081e","revision":"0xc1","boot_vga":"0","vbios_version":"113-D3600200-106","power_state":"D0","enable":"1","power/control":"on","gpu_busy_percent":"0"}.items():
        guard(read(k)==v,"identity/idle check: "+k+"="+read(k))
    guard(read("/sys/module/amdgpu/parameters/disable_cu") in ("","(null)"),"driver CU override")
    guard(list(nodes())==[240+old.bit_count()*4],"old KFD count mismatch")
    screens=list(p.glob("drm/card0/*/enabled"))
    guard(len(screens)==4 and all(read(f)=="disabled" for f in screens),"outputs in use")
    temps=[int(read(f)) for f in p.glob("hwmon/*/temp*_input")]
    guard(temps and 10000<min(temps) and max(temps)<70000,"temperature guard")
    print("old KFD:",list(nodes()),"temps:",temps,"GFX:",read("ras/gfx_err_count"))
    with (P("/sys/kernel/debug/dri")/BDF/"amdgpu_regs").open("rb",buffering=0) as regs:
        s7=int.from_bytes(os.pread(regs.fileno(),4,4*S7),"little")
    print(f"bound BIOS_SCRATCH_7={s7:08x}")
    guard(s7==0x200,"unexpected POST")
    guard(sp.run(["fuser","-v","/dev/dri/renderD129","/dev/dri/card0","/dev/kfd"]).returncode==1,"client still present")
def cycle(old,new):
    guard(0<=old<=15 and 0<=new<=15 and old!=new,"use current and requested SE bitsets")
    preflight(old)
    start=time.monotonic()
    print(f"start={start:.6f}, mask={old:#x}->{new:#x}")
    try:
        (drv/"unbind").write_text(BDF)
        print("unbound:",not bound(),"enable:",read("enable"),"D-state:",read("power_state"),"KFD:",list(nodes()))
        msgs=events(start)
        guard(not any(re.search(r"BACO|GPU reset|timeout|BUG:|Oops:|Call Trace:",s,re.I) for s in msgs),"reset/fault during unbind")
        bank_change(old,new)
    finally:
        try:
            if not bound():
                print("binding",BDF)
                (drv/"bind").write_text(BDF)
        finally:
            print("bound:",bound(),"KFD:",list(nodes()))
            for line in events(start): print(line)
    guard(bound() and list(nodes())==[240+new.bit_count()*4],"reprobe did not produce requested KFD")
if __name__=="__main__":
    with open("/run/lock/r7-2f00.lock","a") as lock:
        fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
        cycle(*(int(n,0) for n in sys.argv[1:]))
