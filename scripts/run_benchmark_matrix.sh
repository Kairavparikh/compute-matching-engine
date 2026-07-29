#!/usr/bin/env bash
set -euo pipefail

build_dir="${1:-build}"
output_file="${2:-benchmark-results.csv}"
benchmark="${build_dir}/cme_benchmark"

if [[ ! -x "${benchmark}" ]]; then
  echo "Missing ${benchmark}; build the Release target first." >&2
  exit 2
fi

echo "providers,jobs,threads,accepted,throughput_jobs_sec,p50_us,p95_us,p99_us,seed" > "${output_file}"

for providers in 10 100 1000 10000; do
  for jobs in 1000 10000 100000 1000000; do
    "${benchmark}" --providers "${providers}" --jobs "${jobs}" --threads 1 --csv >> "${output_file}"
  done
done

for threads in 1 2 4 8; do
  "${benchmark}" --providers 1000 --jobs 100000 --threads "${threads}" --csv >> "${output_file}"
done

echo "Wrote ${output_file}"
