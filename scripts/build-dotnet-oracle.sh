#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
repo_dir="$(cd -- "${script_dir}/.." && pwd)"
dotnet11_sdk_dir="${1:-${repo_dir}/build-dotnet11/sdk}"
dotnet11_output_dir="${2:-${repo_dir}/build-dotnet11/oracle}"
dotnet11_binary="${dotnet11_sdk_dir}/dotnet"
project="${repo_dir}/comparison/dotnet_oracle/dotnet-oracle.csproj"

if [[ ! -x "${dotnet11_binary}" ]]; then
    echo "Missing .NET 11 SDK: ${dotnet11_binary}" >&2
    echo "Run ./scripts/bootstrap-dotnet11.sh first." >&2
    exit 1
fi

DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 \
DOTNET_ROOT="${dotnet11_sdk_dir}" "${dotnet11_binary}" publish "${project}" \
    --configuration Release \
    --framework net11.0 \
    --output "${dotnet11_output_dir}/jit" \
    -p:PublishReadyToRun=false \
    --nologo

DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 \
DOTNET_ROOT="${dotnet11_sdk_dir}" "${dotnet11_binary}" publish "${project}" \
    --configuration Release \
    --framework net11.0 \
    --runtime linux-x64 \
    --self-contained true \
    --output "${dotnet11_output_dir}/aot" \
    -p:PublishAot=true \
    -p:OptimizationPreference=Speed \
    --nologo
