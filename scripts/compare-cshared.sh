#!/usr/bin/env bash
set -euo pipefail

comparison_build_dir="${1:-build-go-cshared}"
comparison_allocations="${2:-1000000}"
comparison_anchors="${3:-4096}"
comparison_repetitions="${4:-5}"
comparison_memory_limit="${5:-0}"
comparison_scenario="${6:-replace}"

go_port_benchmark="${comparison_build_dir}/go_port/go_gc_conformance"
dotnet_benchmark="${comparison_build_dir}/dotnet_adapter/dotnet_gc_conformance"
go_cshared_benchmark="${comparison_build_dir}/go_cshared_adapter/go_cshared_conformance"

for benchmark in \
    "${go_port_benchmark}" \
    "${dotnet_benchmark}" \
    "${go_cshared_benchmark}"; do
    if [[ ! -x "${benchmark}" ]]; then
        echo "Missing benchmark executable: ${benchmark}" >&2
        echo "Configure with -DGCSAMPLE_BUILD_GO_CSHARED=ON and build first." >&2
        exit 1
    fi
done

run_benchmark()
{
    GCSAMPLE_MEMORY_LIMIT="${comparison_memory_limit}" "$1" --benchmark \
        --scenario "${comparison_scenario}" \
        --operations "${comparison_allocations}" \
        --anchors "${comparison_anchors}"
}

for ((comparison_run = 1; comparison_run <= comparison_repetitions; comparison_run++)); do
    echo "c-shared comparison run ${comparison_run}/${comparison_repetitions}" >&2
    case $((comparison_run % 3)) in
        1)
            run_benchmark "${go_port_benchmark}"
            run_benchmark "${dotnet_benchmark}"
            run_benchmark "${go_cshared_benchmark}"
            ;;
        2)
            run_benchmark "${dotnet_benchmark}"
            run_benchmark "${go_cshared_benchmark}"
            run_benchmark "${go_port_benchmark}"
            ;;
        0)
            run_benchmark "${go_cshared_benchmark}"
            run_benchmark "${go_port_benchmark}"
            run_benchmark "${dotnet_benchmark}"
            ;;
    esac
done
