#!/usr/bin/env bash
set -euo pipefail

dotnet11_version="11.0.100-preview.6.26359.118"
script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "${script_dir}/.." && pwd)"
dotnet11_install_dir="${1:-${repo_dir}/build-dotnet11/sdk}"
dotnet11_binary="${dotnet11_install_dir}/dotnet"

if [[ -x "${dotnet11_binary}" ]] &&
    [[ "$("${dotnet11_binary}" --version)" == "${dotnet11_version}" ]]; then
    echo ".NET SDK ${dotnet11_version} is already installed." >&2
    exit 0
fi

dotnet11_temp_dir="$(mktemp -d)"
trap 'rm -rf -- "${dotnet11_temp_dir}"' EXIT
curl -L --fail --silent --show-error \
    "https://dot.net/v1/dotnet-install.sh" \
    -o "${dotnet11_temp_dir}/dotnet-install.sh"
bash "${dotnet11_temp_dir}/dotnet-install.sh" \
    --version "${dotnet11_version}" \
    --install-dir "${dotnet11_install_dir}" \
    --no-path
