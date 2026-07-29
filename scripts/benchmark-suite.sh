#!/usr/bin/env bash
set -euo pipefail

suite_build_dir="${1:-build-go-cshared}"
suite_repetitions="${2:-5}"
suite_memory_limit="${3:-0}"

suite_script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
suite_repo_dir="$(cd -- "${suite_script_dir}/.." && pwd)"
suite_dotnet_sdk_dir="${4:-${suite_repo_dir}/build-dotnet11/sdk}"
suite_dotnet_oracle_dir="${5:-${suite_repo_dir}/build-dotnet11/oracle}"
suite_dotnet_binary="${suite_dotnet_sdk_dir}/dotnet"
suite_dotnet_jit="${suite_dotnet_oracle_dir}/jit/dotnet-oracle.dll"
suite_dotnet_aot="${suite_dotnet_oracle_dir}/aot/dotnet-oracle"

if ! command -v go >/dev/null 2>&1; then
    echo "The complete benchmark suite requires the go command." >&2
    exit 1
fi
for required in \
    "${suite_dotnet_binary}" \
    "${suite_dotnet_jit}" \
    "${suite_dotnet_aot}"; do
    if [[ ! -x "${required}" && ! -f "${required}" ]]; then
        echo "Missing native .NET 11 benchmark artifact: ${required}" >&2
        echo "Run bootstrap-dotnet11.sh and build-dotnet-oracle.sh first." >&2
        exit 1
    fi
done

suite_dotnet_environment=(
    "DOTNET_ROOT=${suite_dotnet_sdk_dir}"
    "DOTNET_ReadyToRun=0"
    "DOTNET_TieredPGO=1"
    "DOTNET_TC_QuickJitForLoops=1"
)
if [[ "${suite_memory_limit}" != "0" ]]; then
    printf -v suite_memory_limit_hex '%x' "${suite_memory_limit}"
    suite_dotnet_environment+=("DOTNET_GCHeapHardLimit=${suite_memory_limit_hex}")
fi

suite_temp_dir="$(mktemp -d)"
trap 'rm -rf -- "${suite_temp_dir}"' EXIT
(
    cd -- "${suite_repo_dir}/comparison/go_oracle"
    go build -o "${suite_temp_dir}/go-gc-oracle" .
)

run_profile()
{
    local scenario="$1"
    local operations="$2"
    local anchors="$3"

    echo \
        "benchmark profile scenario=${scenario} operations=${operations} anchors=${anchors}" \
        >&2
    "${suite_script_dir}/compare-cshared.sh" \
        "${suite_build_dir}" \
        "${operations}" \
        "${anchors}" \
        "${suite_repetitions}" \
        "${suite_memory_limit}" \
        "${scenario}"

    for ((suite_run = 1; suite_run <= suite_repetitions; suite_run++)); do
        GCSAMPLE_MEMORY_LIMIT="${suite_memory_limit}" \
            "${suite_temp_dir}/go-gc-oracle" \
            -scenario "${scenario}" \
            -operations "${operations}" \
            -anchors "${anchors}"

        if ((suite_run % 2 == 1)); then
            env "${suite_dotnet_environment[@]}" \
                "${suite_dotnet_binary}" "${suite_dotnet_jit}" \
                --scenario "${scenario}" \
                --operations "${operations}" \
                --anchors "${anchors}"
            env "${suite_dotnet_environment[@]}" \
                "${suite_dotnet_aot}" \
                --scenario "${scenario}" \
                --operations "${operations}" \
                --anchors "${anchors}"
        else
            env "${suite_dotnet_environment[@]}" \
                "${suite_dotnet_aot}" \
                --scenario "${scenario}" \
                --operations "${operations}" \
                --anchors "${anchors}"
            env "${suite_dotnet_environment[@]}" \
                "${suite_dotnet_binary}" "${suite_dotnet_jit}" \
                --scenario "${scenario}" \
                --operations "${operations}" \
                --anchors "${anchors}"
        fi
    done
}

# The two replace profiles expose the crossover between cheap small-heap
# tracing and generational collection around an established old live set.
run_profile replace 1000000 4096
run_profile replace 1000000 65536
run_profile old-chain-churn 1000000 250000

# Distinct liveness and barrier profiles, all using the exact same 24-byte
# two-pointer node supported by every adapter.
run_profile dead-bursts 1000000 4096
run_profile dead-bursts 1000000 1
run_profile pointer-free-bursts 1000000 4096
run_profile growing-chain 250000 1
run_profile write-churn 5000000 65536
