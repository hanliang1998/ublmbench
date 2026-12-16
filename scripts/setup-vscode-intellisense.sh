#!/usr/bin/env bash
# Generate compile_commands.json so VS Code Ctrl+click can follow ublmbench includes.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${ROOT}/compile_commands.json"

detect_sdk_header_dir() {
    local sdk_hdr=""
    if command -v rpm >/dev/null 2>&1; then
        sdk_hdr="$(rpm -ql ubs-mem-shmem 2>/dev/null | grep '/ubs_mem_def\.h$' | head -n 1 | sed 's|/[^/]*$||' || true)"
    fi
    if [ -z "${sdk_hdr}" ]; then
        local d
        for d in /usr/include/ubs_mem /usr/include /usr/local/ubs_mem/include; do
            if [ -f "${d}/ubs_mem_def.h" ]; then
                sdk_hdr="${d}"
                break
            fi
        done
    fi
    printf '%s' "${sdk_hdr}"
}

write_compile_commands() {
    local sdk_hdr="$1"
    python3 - "${ROOT}" "${OUT}" "${sdk_hdr}" <<'PY'
import json
import os
import sys

root, out, sdk_hdr = sys.argv[1], sys.argv[2], sys.argv[3]
src_dir = os.path.join(root, "src")
include_flags = [
    "-I.",
    "-I/usr/include/tirpc",
    "-I/usr/include/ubs_mem",
    "-I/usr/local/ubs_mem/include",
]
if sdk_hdr:
    flag = "-I" + sdk_hdr
    if flag not in include_flags:
        include_flags.insert(1, flag)

cmds = []
for name in sorted(os.listdir(src_dir)):
    if not name.endswith(".c"):
        continue
    command = " ".join(
        ["/usr/bin/gcc", "-std=gnu11", "-D_GNU_SOURCE", *include_flags, "-c", name]
    )
    cmds.append({"directory": "src", "command": command, "file": name})

if not cmds:
    sys.exit(2)
with open(out, "w", encoding="utf-8") as f:
    json.dump(cmds, f, indent=2)
    f.write("\n")
print("Wrote {} with {} translation units".format(out, len(cmds)))
if sdk_hdr:
    print("ubs-mem SDK headers: {}".format(sdk_hdr))
else:
    print("ubs-mem SDK headers not found; jumps to ubs_mem.h need the ubs-mem-shmem package.")
PY
}

SDK_HDR="$(detect_sdk_header_dir)"
write_compile_commands "${SDK_HDR}"
echo "In VS Code: Ctrl+Shift+P -> Developer: Reload Window"
echo "then Ctrl+Shift+P -> C/C++: Reset IntelliSense Database"
