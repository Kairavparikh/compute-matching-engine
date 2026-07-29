# Contributing

## Local checks

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/cme_cli examples/workload.csv --quiet
./build/cme_sim
./build/cme_benchmark 100 1000
./build/cme_sharded_benchmark 1000 4 8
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

For concurrency race detection:

```bash
cmake -S . -B build-tsan \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCME_ENABLE_THREAD_SANITIZER=ON \
  -DCME_BUILD_BENCHMARKS=OFF
cmake --build build-tsan -j
ctest --test-dir build-tsan --output-on-failure
```

Changes to matching behavior should include a deterministic test and document
their tie-breaking semantics. Performance changes should include before/after
results produced by the same compiler, build type, machine, and workload seed.
