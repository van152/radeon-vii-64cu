import os, re, subprocess as sp, sys, time
from pathlib import Path as P
from cycle import p, nodes, read, guard
def check(mask):
    n=60+mask.bit_count()
    bitmap=','.join('ffff' if mask&(1<<se) else '7fff' for se in range(4))
    drm=sp.check_output(['./drm'],text=True).strip()
    print(drm,'KFD',list(nodes()),flush=True)
    guard(f'active={n} bitmap={bitmap} ' in drm and list(nodes())==[n*4], 'topology mismatch')
    guard(read('vbios_version')=='113-D3600200-106' and read('boot_vga')=='0', 'wrong board')
    displays=list(p.glob('drm/card0/*/enabled'))
    guard(len(displays)==4 and all(read(f)=='disabled' for f in displays),'display active')
    temps=[int(read(f)) for f in p.glob('hwmon/*/temp*_input')]
    ras=read('ras/gfx_err_count').splitlines()
    print('temps',temps,'GFX RAS',ras,'mono',time.monotonic(),flush=True)
    guard(set(ras)=={'ue: 0','ce: 0'} and read('ras/features').endswith('0x4'),'GFX RAS')
    guard(temps and min(temps)>10000 and max(temps)<80000, 'temperature')
def suite(mask):
    guard(0<mask<16 and os.geteuid()!=0 and not any(k.startswith(('HSA_','ROCR_')) for k in os.environ),'environment')
    check(mask)
    for name in ('simd_census','fp_census','matrix_census'):
        print('BEGIN',name,flush=True)
        sp.run(['./'+name,str(mask)],check=True,timeout=15,stdin=sp.DEVNULL)
        check(mask)
        print('PASS',name,flush=True)
if __name__=='__main__':
    suite(int(sys.argv[1],0))
