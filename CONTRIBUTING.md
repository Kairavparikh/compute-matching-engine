# Contributing

## Local checks

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/cme_cli examples/workload.csv --quiet
./build/cme_benchmark 100 1000
```

For memory and undefined-behavior checks:

```bash
cmake -S . -B build-sanitize \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCME_ENABLE_SANITIZERS=ON \
  -DCME_BUILD_BENCHMARKS=OFF
cmake --build build-sanitize -j
ctest --test-dir build-sanitize --output-on-failure
```

Changes to matching behavior should include a deterministic test and document
their tie-breaking semantics. Performance changes should include before/after
results produced by the same compiler, build type, machine, and workload seed.
