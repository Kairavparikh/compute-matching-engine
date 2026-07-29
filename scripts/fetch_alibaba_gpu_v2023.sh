#!/usr/bin/env bash
set -euo pipefail

destination="${1:-data/alibaba-gpu-v2023}"
mkdir -p "${destination}"
base="https://raw.githubusercontent.com/alibaba/clusterdata/master/cluster-trace-gpu-v2023/csv"

curl --fail --location --retry 3 \
  "${base}/openb_node_list_gpu_node.csv" \
  --output "${destination}/openb_node_list_gpu_node.csv"
curl --fail --location --retry 3 \
  "${base}/openb_pod_list_gpuspec33.csv" \
  --output "${destination}/openb_pod_list_gpuspec33.csv"

echo "Downloaded the official Alibaba v2023 production GPU trace subset to ${destination}"
echo "Source: https://github.com/alibaba/clusterdata/tree/master/cluster-trace-gpu-v2023"
