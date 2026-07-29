#!/usr/bin/env bash
set -euo pipefail

build_dir="${1:-build}"
output_file="${2:-cme-profile.trace}"
benchmark="${build_dir}/cme_benchmark"

if ! command -v xcrun >/dev/null 2>&1; then
  echo "xcrun is required for macOS profiling." >&2
  exit 2
fi

if [[ ! -x "${benchmark}" ]]; then
  echo "Missing ${benchmark}; build the Release target first." >&2
  exit 2
fi

xcrun xctrace record \
  --template "Time Profiler" \
  --output "${output_file}" \
  --launch -- "${benchmark}" --providers 1000 --jobs 1000000 --threads 1

echo "Wrote ${output_file}"
