#!/usr/bin/env bash
set -euo pipefail

oracle_build_dir="${1:-build-release}"
oracle_allocations="${2:-1000000}"
oracle_anchors="${3:-4096}"
oracle_repetitions="${4:-5}"
oracle_memory_limit="${5:-0}"
oracle_scenario="${6:-replace}"

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "${script_dir}/.." && pwd)"
port_benchmark="${repo_dir}/${oracle_build_dir}/go_port/go_gc_conformance"
if [[ ! -x "${port_benchmark}" ]]; then
    echo "Build the Go C++ port first; expected ${port_benchmark}." >&2
    exit 1
fi
if ! command -v go >/dev/null 2>&1; then
    echo "The optional native-Go fidelity oracle requires the go command." >&2
    exit 1
fi

oracle_temp_dir="$(mktemp -d)"
trap 'rm -rf -- "${oracle_temp_dir}"' EXIT
(
    cd -- "${repo_dir}/comparison/go_oracle"
    go build -o "${oracle_temp_dir}/go-gc-oracle" .
)

for ((oracle_run = 1; oracle_run <= oracle_repetitions; oracle_run++)); do
    echo "Go fidelity run ${oracle_run}/${oracle_repetitions}" >&2
    if ((oracle_run % 2 == 1)); then
        GCSAMPLE_MEMORY_LIMIT="${oracle_memory_limit}" \
            "${port_benchmark}" --benchmark \
            --scenario "${oracle_scenario}" \
            --operations "${oracle_allocations}" --anchors "${oracle_anchors}"
        GCSAMPLE_MEMORY_LIMIT="${oracle_memory_limit}" \
            "${oracle_temp_dir}/go-gc-oracle" \
            -scenario "${oracle_scenario}" \
            -operations "${oracle_allocations}" -anchors "${oracle_anchors}"
    else
        GCSAMPLE_MEMORY_LIMIT="${oracle_memory_limit}" \
            "${oracle_temp_dir}/go-gc-oracle" \
            -scenario "${oracle_scenario}" \
            -operations "${oracle_allocations}" -anchors "${oracle_anchors}"
        GCSAMPLE_MEMORY_LIMIT="${oracle_memory_limit}" \
            "${port_benchmark}" --benchmark \
            --scenario "${oracle_scenario}" \
            --operations "${oracle_allocations}" --anchors "${oracle_anchors}"
    fi
done
