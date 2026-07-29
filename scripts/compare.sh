#!/usr/bin/env bash
set -euo pipefail

comparison_build_dir="${1:-build-release}"
comparison_allocations="${2:-1000000}"
comparison_anchors="${3:-4096}"
comparison_repetitions="${4:-5}"
comparison_memory_limit="${5:-0}"
comparison_scenario="${6:-replace}"

go_benchmark="${comparison_build_dir}/go_port/go_gc_conformance"
dotnet_benchmark="${comparison_build_dir}/dotnet_adapter/dotnet_gc_conformance"
if [[ ! -x "${go_benchmark}" || ! -x "${dotnet_benchmark}" ]]; then
    echo "Build both adapters first; expected executables under ${comparison_build_dir}." >&2
    exit 1
fi

for ((comparison_run = 1; comparison_run <= comparison_repetitions; comparison_run++)); do
    echo "comparison run ${comparison_run}/${comparison_repetitions}" >&2
    if ((comparison_run % 2 == 1)); then
        GCSAMPLE_MEMORY_LIMIT="${comparison_memory_limit}" "${go_benchmark}" --benchmark \
            --scenario "${comparison_scenario}" \
            --operations "${comparison_allocations}" --anchors "${comparison_anchors}"
        GCSAMPLE_MEMORY_LIMIT="${comparison_memory_limit}" "${dotnet_benchmark}" --benchmark \
            --scenario "${comparison_scenario}" \
            --operations "${comparison_allocations}" --anchors "${comparison_anchors}"
    else
        GCSAMPLE_MEMORY_LIMIT="${comparison_memory_limit}" "${dotnet_benchmark}" --benchmark \
            --scenario "${comparison_scenario}" \
            --operations "${comparison_allocations}" --anchors "${comparison_anchors}"
        GCSAMPLE_MEMORY_LIMIT="${comparison_memory_limit}" "${go_benchmark}" --benchmark \
            --scenario "${comparison_scenario}" \
            --operations "${comparison_allocations}" --anchors "${comparison_anchors}"
    fi
done
