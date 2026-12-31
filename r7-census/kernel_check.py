import re,sys,time
start=float(sys.argv[1])
first=None
bad=0
for line in sys.stdin:
    m=re.match(r"^\[ *([0-9.]+)\]",line)
    if not m: continue
    stamp=float(m[1])
    if first is None: first=stamp
    if stamp<start: continue
    fault=re.search(r"BACO|GPU reset|preemption failed|ring .*timeout|watchdog: BUG|Call Trace:|GPU fault|page fault|amdgpu.*(?:hang|timeout|VM fault)|RAS.*(?:uncorrectable|correctable error)",line,re.I)
    if fault or re.search(r"amdgpu|kfd |2f:00\.",line,re.I): print(line.rstrip())
    if fault: bad+=1
if first is None or first>start: sys.exit("incomplete kernel log window")
print(f"kernel_check since={start:.6f} end={time.monotonic():.6f} reset_or_fault_lines={bad}")
if bad: sys.exit(1)
