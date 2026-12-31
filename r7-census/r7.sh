#!/usr/bin/env bash
# Live lab tools for a single board. For offline replay, use ../verify_evidence.py.
set -Eeuo pipefail
cd -- "$(dirname -- "$0")"
(( EUID != 0 )) || { echo "Run as a regular user"; exit 2; }
umask 077
export PREFIX="${PREFIX:-/usr}"
[[ $PREFIX == /* ]] || { echo "PREFIX must be absolute" >&2; exit 2; }
export LD_LIBRARY_PATH="$PREFIX/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mkdir -p ../results
exec 9>../results/.session.lock
flock -n 9 || { echo "Another trial is running"; exit 1; }
case "${1:-}" in
    status) ./drm; python3 -c "from cycle import nodes, read; print(list(nodes()),read('ras/gfx_err_count'))"; exit ;;
    build) exec sh build.sh ;;
    verify) [[ $# == 2 || $# == 3 ]] && [[ $2 =~ ^([1-9]|1[0-5])$ && ${3:-1} =~ ^([1-9]|[1-9][0-9])$ ]] || exit 2 ;;
    cycle)
        if [[ $# != 4 || ${4:-} != --confirm-mmio ]]; then
            echo "Refusing PCI unbind and MMIO writes. Review LAB.md first." >&2
            exit 2
        fi
        [[ $2 =~ ^([0-9]|1[0-5])$ && $3 =~ ^([0-9]|1[0-5])$ && $2 != "$3" ]] || exit 2 ;;
    *) echo "Use status | build | verify MASK [REPEATS] | see LAB.md for cycle"; exit 2 ;;
esac
log=../results/$(date +%Y%m%d-%H%M%S)-$1-$2-${3:-1}-$$.log
echo "log=$log"
sudo -n dmesg --time-format raw --color=never >/dev/null
start=$(python3 -c "import time;print(time.monotonic())")
if [[ $1 == cycle ]]; then
    # Do not change service state. All clients, including monitoring tools, must be gone.
    for node in /dev/dri/renderD129 /dev/dri/card0 /dev/kfd; do
        [[ -c $node ]] || { echo "Missing character device: $node" >&2; exit 1; }
    done
    python3 -c "from verify import check; check($2)" | tee "$log"
    sudo -n python3 -I -u cycle.py "$2" "$3" 2>&1 | tee -a "$log"
    ./drm | tee -a "$log"
    python3 -c "from verify import check;check($3)" | tee -a "$log"
else
    for ((i=1;i<=${3:-1};i++)); do
        echo "suite=$i" | tee -a "$log"
        python3 -u verify.py "$2" 2>&1 | tee -a "$log"
    done
fi
sudo -n dmesg --time-format raw --color=never | python3 -I kernel_check.py "$start" | tee -a "$log"
