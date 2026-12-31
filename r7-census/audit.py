"""Replay the recorded 64-CU logs offline. Each row holds wave counts, not lane counts."""
import re, sys
from pathlib import Path
def require(test, msg):
    if not test: raise ValueError(msg)
names=["simd_census","fp_census","matrix_census"]
bitmap="ffff,ffff,ffff,ffff"
counts={k:[0]*256 for k in names}
mins={k:4096 for k in names}
maxs={k:0 for k in names}
suites=0
for arg in sys.argv[1:]:
    data=Path(arg).read_text()
    sections=re.split("^BEGIN ",data,flags=re.M)[1:]
    require(sections and len(sections)%3==0,"incomplete suite")
    ns=len(sections)//3
    require(data.count("active=64 bitmap="+bitmap)==ns*4 and data.count("KFD [256]")==ns*4, "DRM/KFD")
    require(data.count("GFX RAS ['ue: 0', 'ce: 0']")==ns*4,"RAS")
    for i,section in enumerate(sections):
        name=names[i%3]
        require(section.startswith(name+"\n") and "PASS "+name in section,"program status")
        require("gfx906 domain=0 bdf=2f00 HSA_CUs=64" in section and "default_mask=ffffffffffffffff" in section,"HSA")
        rows=re.findall(r"^simd trial=(\d+) se=(\d+) unit=(\d+) waves: ([0-9 ]+)$",section,re.M)
        require(len(rows)==48,"missing rows")
        for trial in (1,2,3):
            require(f"trial={trial} completion=0" in section and f"round={trial} se_masks={bitmap} unique=64 invalid_ids=0 integer_errors=0/262144" in section,"INT")
            waves=[0]*256
            for t,s,u,w in rows:
                if int(t)!=trial: continue
                se,simd=int(s),int(u)
                values=list(map(int,w.split()))
                require(0<=se<4 and 0<=simd<4 and len(values)==16,"layout")
                for cu,v in enumerate(values): waves[64*se+4*cu+simd]=v
            require(min(waves)>0 and sum(waves)==4096,"SIMD or wave count")
            mins[name]=min(mins[name],min(waves))
            maxs[name]=max(maxs[name],max(waves))
            counts[name]=[a+b for a,b in zip(counts[name],waves)]
            if name=="fp_census":
                for bits in (16,32):
                    require(re.search(rf"fp trial={trial} bits={bits} errors=0/262144 fused_distinct=[1-9][0-9]* witness={bitmap}",section),"FMA")
            if name=="matrix_census":
                require(f"gemm trial={trial} cells=262144 errors16=0 errors32=0 replica_errors=0 witness={bitmap}" in section,"GEMM")
    suites+=ns
require(suites>0,"no logs")
print("suites",suites,"dispatches",suites*9,"waves",suites*9*4096,"integer checks",suites*9*262144)
print("per FMA precision and per GEMM accumulation type:",suites*3*262144)
for name,values in counts.items():
    print(name,"waves per SIMD per dispatch range",mins[name],maxs[name])
    for se in range(4): print("SE",se,"CU15 SIMD0-3",values[64*se+60:64*se+64])
print("all checks passed")
