# CME Compute Market Terminal

The visualization layer for the Compute Matching Engine. It presents a
professional GPU market terminal while keeping the provenance of every data
mode explicit.

## Requirements

- Node.js 22.13 or newer
- npm

## Run locally

```bash
npm ci
npm run dev
```

Open `http://localhost:3000`.

## Data modes

- **Simulation** continuously generates deterministic providers, jobs,
  cancellations, reservations, expirations, and market-maker activity.
- **Replay** runs the same seeded workload for repeatable scheduler comparisons.
- **Live data** begins with zero external capacity. Upload the normalized CSV
  emitted by `cme_live_data verify`; optionally add timestamped AWS or Google
  public price-catalog output. Catalog prices augment matching inventory but do
  not prove that capacity is currently available.

The browser simulation is CME-compatible, but it is not presented as measured
native C++ throughput. Engine benchmarks remain in the repository's C++ tools.

## Quality gates

```bash
npm run lint
npm test
npx playwright install chromium
npm run test:e2e
npm audit --omit=dev
```

Playwright covers desktop and mobile layouts, streaming controls, market-maker
strategies, deterministic replay, verified-data imports, malformed input,
console errors, and serious/critical accessibility violations.
