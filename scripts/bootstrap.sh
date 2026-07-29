#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "${script_dir}/.." && pwd)"
runtime_tag="$(tr -d '[:space:]' < "${repo_dir}/.runtime-version")"
runtime_dir="${1:-$(cd -- "${repo_dir}/.." && pwd)/runtime}"

for tool in cmake git c++; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "Missing required tool: ${tool}" >&2
        echo "On Debian/Ubuntu: sudo apt install build-essential cmake git" >&2
        exit 1
    fi
done

if [[ ! -d "${runtime_dir}/.git" ]]; then
    git clone --depth 1 --branch "${runtime_tag}" \
        https://github.com/dotnet/runtime.git "${runtime_dir}"
else
    actual_tag="$(git -C "${runtime_dir}" describe --tags --exact-match 2>/dev/null || true)"
    if [[ "${actual_tag}" != "${runtime_tag}" ]]; then
        echo "Runtime checkout ${runtime_dir} is '${actual_tag:-untagged}', expected '${runtime_tag}'." >&2
        echo "Use a matching checkout or pass another runtime directory as argument 1." >&2
        exit 1
    fi
fi

cmake -S "${repo_dir}" -B "${repo_dir}/build" \
    -DCMAKE_BUILD_TYPE=Debug \
    -DDOTNET_RUNTIME_REPO="${runtime_dir}"
cmake --build "${repo_dir}/build" --parallel
ctest --test-dir "${repo_dir}/build" --output-on-failure
