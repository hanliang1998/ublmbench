#!/usr/bin/env bash
# Check whether this host can build and/or run ublmbench UB tests.
# Does not allocate shared or leased memory.

set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MODE="all"
DO_TOPO=0
PASS=0
FAIL=0
WARN=0

if [ -t 1 ]; then
    C_OK='\033[32m'
    C_FAIL='\033[31m'
    C_WARN='\033[33m'
    C_INFO='\033[36m'
    C_RST='\033[0m'
else
    C_OK=''
    C_FAIL=''
    C_WARN=''
    C_INFO=''
    C_RST=''
fi

usage() {
    cat <<'EOF'
Usage: scripts/envcheck.sh [--build-only] [--topo] [--help]

Check whether this machine can compile ublmbench and run the UB shared/lease
memory benchmarks. The script only inspects the environment; it does not
allocate memory or start services.

  --build-only   Only check compile-time tools and the ubs-mem SDK headers/libs.
                 Skip UB hardware, ubse/ubsmd, and device nodes.
  --topo         After the checks, try `ubsectl display topo -t cpu` (needed for
                 -T/-H/-k/-u/-p). Uses the current user, then `sudo -n -u ubse`
                 if that fails.
  --help         Show this help.

Exit status: 0 if there were no FAIL items, 1 otherwise.
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --build-only) MODE="build" ;;
        --topo) DO_TOPO=1 ;;
        -h|--help) usage; exit 0 ;;
        *)
            echo "unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
    shift
done

pass() {
    printf '%b[PASS]%b %s\n' "$C_OK" "$C_RST" "$1"
    PASS=$((PASS + 1))
}

fail() {
    printf '%b[FAIL]%b %s\n' "$C_FAIL" "$C_RST" "$1"
    FAIL=$((FAIL + 1))
}

warn() {
    printf '%b[WARN]%b %s\n' "$C_WARN" "$C_RST" "$1"
    WARN=$((WARN + 1))
}

info() {
    printf '%b[INFO]%b %s\n' "$C_INFO" "$C_RST" "$1"
}

have_cmd() {
    command -v "$1" >/dev/null 2>&1
}

section() {
    printf '\n== %s ==\n' "$1"
}

rpm_query() {
    if have_cmd rpm; then
        rpm -q "$1" 2>/dev/null || true
    else
        echo ""
    fi
}

# Locale-independent: rpm -q exits 1 when the package is missing
# (openEuler prints "未安装软件包 ...", English prints "package ... is not installed").
rpm_installed() {
    have_cmd rpm && rpm -q "$1" >/dev/null 2>&1
}

detect_sdk_header_dir() {
    local sdk_hdr="" d
    if have_cmd rpm; then
        sdk_hdr="$(rpm -ql ubs-mem-shmem 2>/dev/null | grep '/ubs_mem_def\.h$' | head -n 1 | sed 's|/[^/]*$||' || true)"
    fi
    if [ -z "${sdk_hdr}" ]; then
        for d in /usr/include/ubs_mem /usr/include /usr/local/ubs_mem/include; do
            if [ -f "${d}/ubs_mem_def.h" ]; then
                sdk_hdr="${d}"
                break
            fi
        done
    fi
    printf '%s' "${sdk_hdr}"
}

find_lib() {
    local name="$1" path=""
    if have_cmd ldconfig; then
        path="$(ldconfig -p 2>/dev/null | awk -v n="$name" '$1 == n { print $NF; exit }')"
        if [ -n "$path" ]; then
            printf '%s\n' "$path"
            return
        fi
    fi
    for path in "/usr/lib64/${name}" "/usr/lib/${name}" "/usr/local/ubs_mem/lib/${name}"; do
        if [ -f "$path" ]; then
            printf '%s\n' "$path"
            return
        fi
    done
}

in_group() {
    local g="$1"
    id -nG 2>/dev/null | tr ' ' '\n' | grep -qx "$g"
}

service_active() {
    systemctl is-active --quiet "$1" 2>/dev/null
}

# ---------------------------------------------------------------------------
section "Host"

HOST="$(hostname 2>/dev/null || echo unknown)"
ARCH="$(uname -m 2>/dev/null || echo unknown)"
KERNEL="$(uname -r 2>/dev/null || echo unknown)"
OS_NAME="unknown"
if [ -r /etc/os-release ]; then
    # shellcheck disable=SC1091
    . /etc/os-release
    OS_NAME="${PRETTY_NAME:-${NAME:-unknown}}"
fi
info "hostname=${HOST}  arch=${ARCH}  kernel=${KERNEL}"
info "os=${OS_NAME}"
info "user=$(id -un 2>/dev/null || echo unknown)  uid=$(id -u)  groups=$(id -nG 2>/dev/null || echo unknown)"

case "$OS_NAME" in
    *openEuler*) pass "OS looks like openEuler (24.03 LTS SP3 or later recommended)" ;;
    *) warn "OS is ${OS_NAME}; ublmbench is documented for openEuler 24.03 LTS SP3+" ;;
esac

if [ "$ARCH" = "aarch64" ]; then
    pass "CPU architecture is aarch64 (required for LD64B/ST64B 64B tests)"
else
    warn "CPU is ${ARCH}; bw_mem_ub_64B / traverse_lat_rd_ub_64B / lat_mem_wr_ub_shm_64B use aarch64 LD64B/ST64B"
fi

# ---------------------------------------------------------------------------
section "Build tools"

if have_cmd gcc; then
    pass "gcc: $(gcc --version 2>/dev/null | head -n 1)"
else
    fail "gcc not found (yum/dnf install gcc)"
fi
if have_cmd make; then
    pass "make: $(make --version 2>/dev/null | head -n 1)"
else
    fail "make not found (yum/dnf install make)"
fi

TIRPC_HDR=""
for d in /usr/include/tirpc /usr/include; do
    if [ -f "${d}/rpc/rpc.h" ] || [ -f "${d}/tirpc/rpc/rpc.h" ]; then
        TIRPC_HDR="$d"
        break
    fi
done
if [ -n "$TIRPC_HDR" ]; then
    pass "libtirpc headers at ${TIRPC_HDR}"
elif rpm_installed libtirpc-devel; then
    pass "libtirpc-devel: $(rpm_query libtirpc-devel)"
else
    fail "libtirpc-devel not found (dnf install -y libtirpc-devel); needed for rpc/rpc.h when compiling lmbench"
fi

if [ "$ARCH" = "aarch64" ] && have_cmd gcc; then
    if echo 'int main(void){return 0;}' | gcc -march=armv8.7-a -x c - -o /tmp/ublmbench-march-$$ 2>/dev/null; then
        pass "gcc accepts -march=armv8.7-a (used by scripts/build on aarch64)"
        rm -f /tmp/ublmbench-march-$$
    else
        warn "gcc does not accept -march=armv8.7-a; 64B tests may fail to compile"
        rm -f /tmp/ublmbench-march-$$
    fi
fi

# ---------------------------------------------------------------------------
section "ubs-mem SDK (compile + link)"

SDK_HDR="$(detect_sdk_header_dir)"
if [ -n "$SDK_HDR" ] && [ -f "${SDK_HDR}/ubs_mem_def.h" ]; then
    pass "ubs-mem headers in ${SDK_HDR} (ubs_mem_def.h)"
else
    fail "ubs-mem SDK headers not found; install ubs-mem-shmem (looked in rpm, /usr/include/ubs_mem, /usr/include, /usr/local/ubs_mem/include)"
fi
if [ -n "$SDK_HDR" ] && [ -f "${SDK_HDR}/ubs_mem.h" ]; then
    pass "ubs_mem.h present"
elif [ -n "$SDK_HDR" ]; then
    fail "ubs_mem.h missing next to ubs_mem_def.h in ${SDK_HDR}"
fi
if rpm_installed ubs-mem-shmem; then
    pass "package $(rpm_query ubs-mem-shmem)"
elif [ -n "$SDK_HDR" ]; then
    warn "ubs-mem-shmem RPM not queried/installed; headers found outside the package"
fi

LIB_SDK="$(find_lib libubsm_sdk.so | head -n 1)"
if [ -n "$LIB_SDK" ]; then
    pass "libubsm_sdk.so -> ${LIB_SDK}"
else
    fail "libubsm_sdk.so not found in ldconfig /usr/lib64 /usr/local/ubs_mem/lib"
fi

LIB_UBSE="$(find_lib libubse-client.so.1 | head -n 1)"
if [ -n "$LIB_UBSE" ]; then
    pass "libubse-client.so.1 -> ${LIB_UBSE}"
else
    warn "libubse-client.so.1 not found (package ubs-engine-client-libs); ubs-mem SDK talks to UBS Engine through it"
fi

if have_cmd gcc && [ -n "$SDK_HDR" ] && [ -n "$LIB_SDK" ]; then
    TMP_C="/tmp/ublmbench-sdk-$$.c"
    TMP_O="/tmp/ublmbench-sdk-$$"
    TMP_ERR="/tmp/ublmbench-sdk-$$.err"
    cat >"$TMP_C" <<'EOF'
#include <stdbool.h>
#include <ubs_mem_def.h>
#include <ubs_mem.h>
int main(void) { return 0; }
EOF
    LINK_DIR="$(dirname "$LIB_SDK")"
    # Match src/Makefile ubs target, then retry with SDK transitive libs if needed.
    SDK_CC=(gcc -std=gnu11 -I"$SDK_HDR" -I/usr/include/tirpc -L"$LINK_DIR" "$TMP_C" -o "$TMP_O")
    if "${SDK_CC[@]}" -lm -ltirpc -lubsm_sdk 2>"$TMP_ERR" ||
        "${SDK_CC[@]}" -lm -ltirpc -lubsm_sdk -lubse-client -lstdc++ -ldl -lpthread 2>"$TMP_ERR"; then
        pass "sample program linked against libubsm_sdk"
    else
        fail "could not link a sample program against libubsm_sdk"
        info "linker stderr (${TMP_ERR}):"
        sed -n '1,12p' "$TMP_ERR" | while IFS= read -r line; do info "  ${line}"; done
        info "typical fix: dnf install -y libtirpc-devel gcc-c++; C files must include <stdbool.h> before ubs_mem_def.h"
    fi
    rm -f "$TMP_C" "$TMP_O"
fi

# ---------------------------------------------------------------------------
section "Built ublmbench binaries"

UB_BINS="bw_mem_ub bw_mem_ub_64B lat_mem_rd_ub lat_mem_wr_ub lat_mem_wr_ub_shm lat_mem_wr_ub_shm_64B traverse_lat_rd_ub_64B ub_mem_demo ub_shm_region_ctl"
FOUND_BINDIR=""
if [ -x "${ROOT}/bin/bw_mem_ub" ]; then
    FOUND_BINDIR="${ROOT}/bin"
else
    for d in "${ROOT}/bin/"*; do
        [ -d "$d" ] || continue
        if [ -x "${d}/bw_mem_ub" ]; then
            FOUND_BINDIR="$d"
            break
        fi
    done
fi
if [ -n "$FOUND_BINDIR" ]; then
    pass "UB binaries in ${FOUND_BINDIR#"$ROOT"/}"
    missing=""
    for b in $UB_BINS; do
        if [ ! -x "${FOUND_BINDIR}/${b}" ]; then
            missing="${missing} ${b}"
        fi
    done
    if [ -z "$missing" ]; then
        pass "all UB test binaries present"
    else
        warn "missing binaries:${missing} (run: make / make ubs)"
    fi
else
    info "no compiled UB binaries yet under bin/ or bin/*/ ; run 'make' after the build checks pass"
    info "on aarch64, gnu-os often leaves OS empty so binaries land in bin/ (paths like bin//foo.o)"
fi

if [ "$MODE" = "build" ]; then
    section "Summary (build-only)"
    printf "PASS=%s  WARN=%s  FAIL=%s\n" "$PASS" "$WARN" "$FAIL"
    if [ "$FAIL" -eq 0 ]; then
        echo "This host can compile ublmbench. Runtime UB hardware was not checked."
        exit 0
    fi
    echo "Fix FAIL items before 'make' / 'make ubs'."
    exit 1
fi

# ---------------------------------------------------------------------------
section "Runtime packages and services"

for pkg in ubs-engine ubs-engine-client-libs; do
    if rpm_installed "$pkg"; then
        pass "package $(rpm_query "$pkg")"
    elif [ "$pkg" = "ubs-engine" ]; then
        fail "package ${pkg} not installed (provides ubse.service / ubsectl)"
    else
        warn "package ${pkg} not installed"
    fi
done

OBMM_RPM=""
for pkg in obmm kmod-obmm libobmm; do
    if rpm_installed "$pkg"; then
        OBMM_RPM="$(rpm_query "$pkg")"
        break
    fi
done
if [ -n "$OBMM_RPM" ]; then
    pass "OBMM package ${OBMM_RPM}"
else
    info "no obmm RPM name matched (tried obmm, kmod-obmm, libobmm); will still check /dev/obmm and lsmod"
fi

if have_cmd systemctl; then
    if service_active ubse.service || service_active ubse; then
        pass "ubse.service is active"
    else
        fail "ubse.service is not active (systemctl start ubse.service). ubsmd and ublmbench need UBS Engine"
    fi
    if service_active ubsmd.service || service_active ubsmd; then
        pass "ubsmd.service is active"
        ST="$(systemctl show -p StatusText --value ubsmd.service 2>/dev/null || systemctl show -p StatusText --value ubsmd 2>/dev/null || true)"
        if [ "$ST" = "available" ]; then
            pass "ubsmd StatusText=available"
        elif [ -n "$ST" ]; then
            fail "ubsmd StatusText='${ST}' (want 'available'). If it stays 'unavailable', ubsmd cannot talk to UBS Engine UDS"
        else
            warn "could not read ubsmd StatusText"
        fi
    else
        fail "ubsmd.service is not active (systemctl start ubsmd). Start ubse first"
    fi
else
    warn "systemctl not found; skipped ubse/ubsmd service checks"
fi

SOCK_UBSE="/var/run/ubse/ubse.sock"
SOCK_UBSM="/run/matrix/memory/MxmAgentIpcServer"
if [ -S "$SOCK_UBSE" ]; then
    pass "UBS Engine UDS ${SOCK_UBSE} exists"
else
    fail "missing ${SOCK_UBSE} (ubse is not serving; ublmbench SDK calls will fail)"
fi
if [ -S "$SOCK_UBSM" ]; then
    pass "ubsmd IPC ${SOCK_UBSM} exists"
    MODE_IPC="$(stat -c '%a' "$SOCK_UBSM" 2>/dev/null || echo '?')"
    info "${SOCK_UBSM} mode=${MODE_IPC} owner=$(stat -c '%U:%G' "$SOCK_UBSM" 2>/dev/null || echo '?')"
else
    fail "missing ${SOCK_UBSM} (ubsmd IPC; SDK cannot reach the daemon)"
fi

if [ -r /etc/ubs_mem/ubsmd.conf ]; then
    pass "ubsmd.conf present at /etc/ubs_mem/ubsmd.conf"
else
    warn "/etc/ubs_mem/ubsmd.conf not readable"
fi

if have_cmd ubsectl; then
    pass "ubsectl on PATH: $(command -v ubsectl)"
else
    warn "ubsectl not on PATH (install ubs-engine; needed to read topology for -T/-H/-k/-u/-p)"
fi

LIB_AUDIT="$(find_lib libaudit.so.1 | head -n 1)"
if [ -n "$LIB_AUDIT" ]; then
    pass "libaudit.so.1 -> ${LIB_AUDIT}"
else
    fail "libaudit.so.1 not found (dnf install audit-libs). ubse may fail to start with dlopen unable to load libaudit"
fi

# ---------------------------------------------------------------------------
section "User groups (SDK / UBSE)"

if [ "$(id -u)" -eq 0 ]; then
    pass "running as root; ubsmd/ubse group membership is not required"
elif getent group ubsmd >/dev/null 2>&1; then
    if in_group ubsmd; then
        pass "current user is in group ubsmd (required to talk to ubsmd IPC)"
    else
        fail "current user is not in group ubsmd (usermod -aG ubsmd $(id -un); then re-login)"
    fi
else
    warn "group ubsmd does not exist (ubs-mem-shmem not fully installed?)"
fi
if [ "$(id -u)" -ne 0 ]; then
    if getent group ubse >/dev/null 2>&1; then
        if in_group ubse; then
            pass "current user is in group ubse (needed for some UBSE topo/shm APIs)"
        else
            warn "current user is not in group ubse (usermod -aG ubse $(id -un); then re-login)"
        fi
    else
        info "group ubse does not exist on this host"
    fi
fi

# ---------------------------------------------------------------------------
section "UB hardware / kernel"

if [ -e /dev/obmm ]; then
    pass "/dev/obmm exists"
    info "/dev/obmm mode=$(stat -c '%a' /dev/obmm 2>/dev/null) owner=$(stat -c '%U:%G' /dev/obmm 2>/dev/null)"
else
    fail "/dev/obmm missing (load OBMM: modprobe obmm). Shared/lease export needs it"
fi

SHMDEV_N="$(find /dev -maxdepth 1 -name 'obmm_shmdev*' 2>/dev/null | wc -l | tr -d ' ')"
if [ "${SHMDEV_N:-0}" -gt 0 ]; then
    pass "/dev/obmm_shmdev* present (${SHMDEV_N})"
else
    info "no /dev/obmm_shmdev* yet (they appear after OBMM exports a region)"
fi

UBURMA_N="$(find /dev -maxdepth 1 -name 'uburma*' 2>/dev/null | wc -l | tr -d ' ')"
if [ "${UBURMA_N:-0}" -gt 0 ]; then
    pass "/dev/uburma* present (${UBURMA_N})"
else
    fail "/dev/uburma* missing (UB RDMA device; this is not a UB supernode or the driver is not loaded)"
fi

if [ -r /proc/modules ]; then
    for m in obmm uburma ubcore; do
        if awk '{print $1}' /proc/modules | grep -qx "$m"; then
            pass "kernel module ${m} is loaded"
        else
            warn "kernel module ${m} not listed in /proc/modules"
        fi
    done
fi

UB_NICS=""
if have_cmd ip; then
    UB_NICS="$(ip -o link show 2>/dev/null | awk -F': ' '{print $2}' | grep -iE 'bonding_dev|^ub|400GUB|urma' || true)"
fi
if [ -n "$UB_NICS" ]; then
    pass "UB-looking netdevs: $(echo "$UB_NICS" | tr '\n' ' ')"
else
    warn "no bonding_dev_* / ub* / 400GUB netdev in ip-link (ubsectl topo may still show UB ports)"
fi

# ---------------------------------------------------------------------------
section "How to run (after PASS)"

info "Compile:  cd ${ROOT} && make          # or: make ubs"
info "Origin only (no SDK):  make origin"
info "Binaries: ./bin/bw_mem_ub  (or bin/<os>/ if OS was detected)"
if [ -n "$FOUND_BINDIR" ]; then
    info "This tree: PATH=\"${FOUND_BINDIR}:\$PATH\""
    info "or: ${FOUND_BINDIR}/bw_mem_ub ..."
fi
info "Shared-memory bandwidth (recommended -H, no shared-domain setup):"
info "  ./bin/bw_mem_ub -P 2 -N 5 -W 3 -s -m 8 -H <provider-hostname> 128M rd"
info "Lease bandwidth (UBSE picks the lender if -T/-k/-u/-p are omitted):"
info "  ./bin/bw_mem_ub -P 2 -N 5 -W 3 -m 0 128M rd"
info "Pingpong write latency needs two nodes (start server, then client -c)."
info "See README.md section 四 for flags, -T affinity_{x} regions, and topology."

if [ "$DO_TOPO" -eq 1 ]; then
    section "Topology (ubsectl)"
    TOPO_OUT=""
    if have_cmd ubsectl; then
        if TOPO_OUT="$(ubsectl display topo -t cpu 2>/tmp/ublmbench-topo.err)"; then
            printf '%s\n' "$TOPO_OUT"
            pass "ubsectl display topo -t cpu (as $(id -un))"
        elif have_cmd sudo && TOPO_OUT="$(sudo -n -u ubse ubsectl display topo -t cpu 2>/tmp/ublmbench-topo.err)"; then
            printf '%s\n' "$TOPO_OUT"
            pass "ubsectl display topo -t cpu (sudo -n -u ubse)"
        else
            fail "could not run ubsectl display topo -t cpu (join group ubse, or: sudo -u ubse ubsectl display topo -t cpu)"
            if [ -s /tmp/ublmbench-topo.err ]; then
                info "ubsectl stderr: $(tr '\n' ' ' </tmp/ublmbench-topo.err)"
            fi
        fi
    else
        fail "ubsectl not installed; cannot dump topology"
    fi
    info "Use hostname after the node id as bw_mem_ub -H; the number is -T."
fi

section "Summary"
printf "PASS=%s  WARN=%s  FAIL=%s\n" "$PASS" "$WARN" "$FAIL"
if [ "$FAIL" -eq 0 ]; then
    echo "This host looks ready to run ublmbench UB tests."
    echo "WARN items are gaps (groups, optional packages, 64B ISA) — read them before a full suite."
    exit 0
fi
echo "This host is not ready. Fix FAIL items; typical blockers:"
echo "  - install gcc make libtirpc-devel ubs-mem-shmem (and ubs-engine)"
echo "  - start ubse.service then ubsmd.service until StatusText=available"
echo "  - usermod -aG ubsmd,ubse \$(id -un) and re-login"
echo "  - load OBMM / UB RDMA so /dev/obmm and /dev/uburma* exist"
echo "  - run on a UB supernode, not a generic VM"
exit 1
