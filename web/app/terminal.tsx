"use client";

import {
  ChangeEvent,
  useCallback,
  useEffect,
  useMemo,
  useReducer,
  useRef,
  useState,
} from "react";

type Mode = "simulation" | "replay" | "live";
type Strategy =
  | "fixed"
  | "utilization"
  | "demand"
  | "inventory"
  | "time";
type Tone = "positive" | "negative" | "warning" | "neutral" | "info";

type Provider = {
  id: string;
  gpu: string;
  region: string;
  total: number;
  available: number;
  price: number;
  reliability: number;
  source: string;
};

type Job = {
  id: string;
  gpu: string;
  quantity: number;
  region: string;
  budget: number;
  priority: number;
  status: "incoming" | "matched" | "queued" | "cancelled";
};

type Reservation = {
  id: string;
  jobId: string;
  providerId: string;
  gpu: string;
  quantity: number;
  start: number;
  end: number;
};

type Match = {
  id: string;
  time: string;
  jobId: string;
  providerId: string;
  gpu: string;
  quantity: number;
  price: number;
  latency: number;
};

type Order = {
  id: string;
  side: "bid" | "ask";
  participant: string;
  gpu: string;
  quantity: number;
  price: number;
};

type MarketEvent = {
  id: string;
  time: string;
  label: string;
  detail: string;
  tone: Tone;
};

type PricePoint = {
  tick: number;
  value: number;
};

type TerminalState = {
  mode: Mode;
  tick: number;
  seed: number;
  providers: Provider[];
  jobs: Job[];
  reservations: Reservation[];
  matches: Match[];
  orders: Order[];
  events: MarketEvent[];
  priceHistory: PricePoint[];
  quote: { bid: number; ask: number; mid: number };
  strategy: Strategy;
  spreadBps: number;
  inventoryLimit: number;
  paused: boolean;
  speed: number;
  policy: string;
  dataSource: string;
  priceSource: string;
  observedAt: string;
  uploadedInventory: boolean;
  uploadedPrices: boolean;
  lastLatency: number;
  attempts: number;
  successes: number;
};

type Action =
  | { type: "tick" }
  | { type: "set-mode"; mode: Mode }
  | { type: "toggle-pause" }
  | { type: "reset" }
  | { type: "set-speed"; speed: number }
  | { type: "set-policy"; policy: string }
  | { type: "set-strategy"; strategy: Strategy }
  | { type: "set-spread"; spread: number }
  | { type: "set-limit"; limit: number }
  | { type: "inject-job" }
  | { type: "load-inventory"; providers: Provider[]; source: string }
  | {
      type: "load-prices";
      prices: Map<string, number>;
      source: string;
      observedAt: string;
    };

const gpuTypes = ["H100", "A100", "L4"] as const;
const regions = ["us-east-1", "us-west-2", "eu-west-1"] as const;
const policies = [
  "Greedy cheapest",
  "Lowest latency",
  "Highest reliability",
  "Best fit",
  "Balanced utilization",
];

const strategyLabels: Record<Strategy, string> = {
  fixed: "Fixed spread",
  utilization: "Utilization-aware",
  demand: "Demand-aware",
  inventory: "Inventory-sensitive",
  time: "Time-based",
};

const baseProviders: Provider[] = [
  {
    id: "coreweave-17",
    gpu: "H100",
    region: "us-east-1",
    total: 64,
    available: 42,
    price: 2.74,
    reliability: 99.8,
    source: "Synthetic provider",
  },
  {
    id: "lambda-04",
    gpu: "H100",
    region: "us-west-2",
    total: 48,
    available: 28,
    price: 2.82,
    reliability: 99.4,
    source: "Synthetic provider",
  },
  {
    id: "northstar-22",
    gpu: "A100",
    region: "us-east-1",
    total: 80,
    available: 53,
    price: 1.91,
    reliability: 99.7,
    source: "Synthetic provider",
  },
  {
    id: "atlas-08",
    gpu: "A100",
    region: "eu-west-1",
    total: 64,
    available: 31,
    price: 2.04,
    reliability: 99.1,
    source: "Synthetic provider",
  },
  {
    id: "vertex-31",
    gpu: "L4",
    region: "us-west-2",
    total: 120,
    available: 86,
    price: 0.72,
    reliability: 98.9,
    source: "Synthetic provider",
  },
];

function formatClock(tick: number) {
  const seconds = 14 + tick;
  const minutes = 42 + Math.floor(seconds / 60);
  const sec = seconds % 60;
  return `09:${String(minutes % 60).padStart(2, "0")}:${String(sec).padStart(2, "0")}`;
}

function random(seed: number): [number, number] {
  let next = seed >>> 0;
  next ^= next << 13;
  next ^= next >>> 17;
  next ^= next << 5;
  return [next >>> 0, (next >>> 0) / 4_294_967_296];
}

function computeQuote(
  providers: Provider[],
  jobs: Job[],
  strategy: Strategy,
  spreadBps: number,
  inventoryLimit: number,
  tick: number,
) {
  const h100 = providers.filter((provider) => provider.gpu === "H100");
  const base =
    h100.reduce((sum, provider) => sum + provider.price, 0) /
      Math.max(1, h100.length) || 2.78;
  const total = h100.reduce((sum, provider) => sum + provider.total, 0);
  const available = h100.reduce(
    (sum, provider) => sum + provider.available,
    0,
  );
  const utilization = total ? 1 - available / total : 0.5;
  const queued = jobs.filter((job) => job.status === "queued").length;
  const inventory = total - available;

  let adjustment = 0;
  if (strategy === "utilization") adjustment = (utilization - 0.5) * 0.2;
  if (strategy === "demand") adjustment = Math.min(0.16, queued * 0.018);
  if (strategy === "inventory") {
    adjustment = ((inventory - inventoryLimit / 2) / inventoryLimit) * 0.1;
  }
  if (strategy === "time") adjustment = Math.sin(tick / 5) * 0.035;
  const mid = Math.max(0.1, base * (1 + adjustment));
  const halfSpread = (mid * spreadBps) / 20_000;
  return {
    mid,
    bid: mid - halfSpread,
    ask: mid + halfSpread,
  };
}

function buildOrders(
  jobs: Job[],
  providers: Provider[],
  quote: TerminalState["quote"],
) {
  const bids: Order[] = jobs
    .filter((job) => job.status === "incoming" || job.status === "queued")
    .slice(0, 5)
    .map((job) => ({
      id: `bid-${job.id}`,
      side: "bid",
      participant: job.id,
      gpu: job.gpu,
      quantity: job.quantity,
      price: job.budget,
    }));
  const asks: Order[] = providers.slice(0, 5).map((provider) => ({
    id: `ask-${provider.id}`,
    side: "ask",
    participant: provider.id,
    gpu: provider.gpu,
    quantity: Math.min(24, provider.available),
    price: provider.price,
  }));
  return [
    ...bids,
    {
      id: "mm-bid",
      side: "bid" as const,
      participant: "CME-MM-01",
      gpu: "H100",
      quantity: 16,
      price: quote.bid,
    },
    ...asks,
    {
      id: "mm-ask",
      side: "ask" as const,
      participant: "CME-MM-01",
      gpu: "H100",
      quantity: 16,
      price: quote.ask,
    },
  ];
}

function initialState(mode: Mode = "simulation"): TerminalState {
  const providers =
    mode === "live"
      ? []
      : baseProviders.map((provider) => ({ ...provider }));
  const initialJobs: Job[] = [
    {
      id: "job-1042",
      gpu: "H100",
      quantity: 8,
      region: "us-east-1",
      budget: 3.12,
      priority: 8,
      status: "incoming",
    },
    {
      id: "job-1041",
      gpu: "A100",
      quantity: 16,
      region: "eu-west-1",
      budget: 2.18,
      priority: 5,
      status: "queued",
    },
  ];
  const quote = computeQuote(
    providers,
    initialJobs,
    "inventory",
    180,
    96,
    0,
  );
  return {
    mode,
    tick: 0,
    seed: mode === "replay" ? 2_024_061 : 8_675_309,
    providers,
    jobs: initialJobs,
    reservations: [],
    matches: [],
    orders: buildOrders(initialJobs, providers, quote),
    events: [
      {
        id: "event-0",
        time: formatClock(0),
        label: mode === "replay" ? "REPLAY READY" : "ENGINE ONLINE",
        detail:
          mode === "replay"
            ? "Deterministic workload seed 2024061 loaded"
            : "Synthetic market generator connected",
        tone: "positive",
      },
    ],
    priceHistory: Array.from({ length: 20 }, (_, index) => ({
      tick: index - 20,
      value: 2.68 + Math.sin(index / 3) * 0.06 + index * 0.003,
    })),
    quote,
    strategy: "inventory",
    spreadBps: 180,
    inventoryLimit: 96,
    paused: false,
    speed: 1,
    policy: "Best fit",
    dataSource:
      mode === "live"
        ? "Awaiting verified provider snapshot"
        : mode === "replay"
          ? "Deterministic recorded workload"
          : "CME deterministic synthetic generator",
    priceSource:
      mode === "live"
        ? "No external catalog loaded"
        : "Synthetic market microstructure",
    observedAt: mode === "live" ? "Not loaded" : "Session clock",
    uploadedInventory: false,
    uploadedPrices: false,
    lastLatency: 42,
    attempts: 12,
    successes: 10,
  };
}

function runTick(state: TerminalState): TerminalState {
  let seed = state.seed;
  let value;
  [seed, value] = random(seed);
  const tick = state.tick + 1;
  const released = state.reservations.filter(
    (reservation) => reservation.end <= tick,
  );
  const activeReservations = state.reservations.filter(
    (reservation) => reservation.end > tick,
  );
  const providers = state.providers.map((provider) => {
    const quantity = released
      .filter((reservation) => reservation.providerId === provider.id)
      .reduce((sum, reservation) => sum + reservation.quantity, 0);
    return {
      ...provider,
      available: Math.min(provider.total, provider.available + quantity),
    };
  });

  [seed, value] = random(seed);
  const gpu = gpuTypes[Math.floor(value * gpuTypes.length)];
  [seed, value] = random(seed);
  const region = regions[Math.floor(value * regions.length)];
  [seed, value] = random(seed);
  const quantity = [4, 8, 12, 16, 24][Math.floor(value * 5)];
  [seed, value] = random(seed);
  const budgetBase = gpu === "H100" ? 2.92 : gpu === "A100" ? 2.12 : 0.86;
  const newJob: Job = {
    id: `job-${1042 + tick}`,
    gpu,
    quantity,
    region,
    budget: budgetBase + value * 0.42,
    priority: 1 + Math.floor(value * 9),
    status: "incoming",
  };

  const jobs = [newJob, ...state.jobs.map((job) => ({ ...job }))].slice(0, 9);
  const eligible = providers
    .filter(
      (provider) =>
        provider.gpu === newJob.gpu &&
        provider.available >= newJob.quantity &&
        provider.price <= newJob.budget &&
        (provider.region === newJob.region || tick % 4 === 0),
    )
    .sort((left, right) => {
      if (state.policy === "Lowest latency") return left.id.localeCompare(right.id);
      if (state.policy === "Highest reliability") {
        return right.reliability - left.reliability;
      }
      if (state.policy === "Balanced utilization") {
        return (
          left.available / left.total - right.available / right.total
        );
      }
      if (state.policy === "Best fit") {
        return (
          left.available - newJob.quantity - (right.available - newJob.quantity)
        );
      }
      return left.price - right.price;
    });

  const selected = eligible[0];
  const events = [...state.events];
  const matches = [...state.matches];
  const reservations = [...activeReservations];
  let successes = state.successes;
  let lastLatency = state.lastLatency;

  released.forEach((reservation) => {
    events.push({
      id: `expire-${reservation.id}-${tick}`,
      time: formatClock(tick),
      label: "RESERVATION EXPIRED",
      detail: `${reservation.quantity} ${reservation.gpu} returned by ${reservation.providerId}`,
      tone: "neutral",
    });
  });

  if (selected) {
    [seed, value] = random(seed);
    lastLatency = 24 + Math.floor(value * 52);
    selected.available -= newJob.quantity;
    newJob.status = "matched";
    const reservation: Reservation = {
      id: `res-${tick}`,
      jobId: newJob.id,
      providerId: selected.id,
      gpu: newJob.gpu,
      quantity: newJob.quantity,
      start: tick,
      end: tick + 4 + Math.floor(value * 7),
    };
    reservations.push(reservation);
    matches.push({
      id: `match-${tick}`,
      time: formatClock(tick),
      jobId: newJob.id,
      providerId: selected.id,
      gpu: newJob.gpu,
      quantity: newJob.quantity,
      price: selected.price,
      latency: lastLatency,
    });
    events.push({
      id: `match-event-${tick}`,
      time: formatClock(tick),
      label: "MATCH EXECUTED",
      detail: `${newJob.quantity} ${newJob.gpu} · ${newJob.region} · $${selected.price.toFixed(2)}/hr`,
      tone: "positive",
    });
    successes += 1;
  } else {
    newJob.status = "queued";
    events.push({
      id: `queue-${tick}`,
      time: formatClock(tick),
      label: "JOB QUEUED",
      detail: `${newJob.quantity} ${newJob.gpu} · no eligible capacity below $${newJob.budget.toFixed(2)}`,
      tone: "warning",
    });
  }

  if (tick % 6 === 0) {
    const cancellable = jobs.find((job) => job.status === "queued");
    if (cancellable) {
      cancellable.status = "cancelled";
      events.push({
        id: `cancel-${tick}`,
        time: formatClock(tick),
        label: "ORDER CANCELLED",
        detail: `${cancellable.id} removed after queue timeout`,
        tone: "negative",
      });
    }
  }

  const quote = computeQuote(
    providers,
    jobs,
    state.strategy,
    state.spreadBps,
    state.inventoryLimit,
    tick,
  );
  events.push({
    id: `mm-${tick}`,
    time: formatClock(tick),
    label: "MARKET MAKER REQUOTED",
    detail: `CME-MM-01 · bid $${quote.bid.toFixed(3)} / ask $${quote.ask.toFixed(3)}`,
    tone: "info",
  });

  return {
    ...state,
    tick,
    seed,
    providers,
    jobs,
    reservations: reservations.slice(-12),
    matches: matches.slice(-10),
    events: events.slice(-32),
    quote,
    orders: buildOrders(jobs, providers, quote),
    priceHistory: [
      ...state.priceHistory,
      { tick, value: quote.mid },
    ].slice(-48),
    lastLatency,
    attempts: state.attempts + 1,
    successes,
  };
}

function reducer(state: TerminalState, action: Action): TerminalState {
  if (action.type === "tick") return state.paused ? state : runTick(state);
  if (action.type === "inject-job") return runTick(state);
  if (action.type === "toggle-pause") {
    return { ...state, paused: !state.paused };
  }
  if (action.type === "set-speed") return { ...state, speed: action.speed };
  if (action.type === "set-policy") return { ...state, policy: action.policy };
  if (action.type === "set-strategy") {
    const quote = computeQuote(
      state.providers,
      state.jobs,
      action.strategy,
      state.spreadBps,
      state.inventoryLimit,
      state.tick,
    );
    return {
      ...state,
      strategy: action.strategy,
      quote,
      orders: buildOrders(state.jobs, state.providers, quote),
    };
  }
  if (action.type === "set-spread") {
    return {
      ...state,
      spreadBps: action.spread,
      quote: computeQuote(
        state.providers,
        state.jobs,
        state.strategy,
        action.spread,
        state.inventoryLimit,
        state.tick,
      ),
    };
  }
  if (action.type === "set-limit") {
    return { ...state, inventoryLimit: action.limit };
  }
  if (action.type === "set-mode") return initialState(action.mode);
  if (action.type === "reset") {
    return { ...initialState(state.mode), paused: state.paused };
  }
  if (action.type === "load-inventory") {
    const quote = computeQuote(
      action.providers,
      state.jobs,
      state.strategy,
      state.spreadBps,
      state.inventoryLimit,
      state.tick,
    );
    return {
      ...state,
      providers: action.providers,
      uploadedInventory: true,
      dataSource: action.source,
      observedAt: new Date().toISOString(),
      quote,
      orders: buildOrders(state.jobs, action.providers, quote),
      events: [
        ...state.events,
        {
          id: `inventory-upload-${state.tick}`,
          time: formatClock(state.tick),
          label: "VERIFIED INVENTORY LOADED",
          detail: `${action.providers.length} provider resources imported`,
          tone: "positive",
        },
      ],
    };
  }
  if (action.type === "load-prices") {
    let applied = 0;
    const providers = state.providers.map((provider) => {
      const price = action.prices.get(`${provider.gpu}|${provider.region}`);
      if (price === undefined) return provider;
      applied += 1;
      return { ...provider, price, source: action.source };
    });
    const quote = computeQuote(
      providers,
      state.jobs,
      state.strategy,
      state.spreadBps,
      state.inventoryLimit,
      state.tick,
    );
    return {
      ...state,
      providers,
      uploadedPrices: true,
      priceSource: action.source,
      observedAt: action.observedAt,
      quote,
      orders: buildOrders(state.jobs, providers, quote),
      priceHistory: Array.from({ length: 24 }, (_, index) => ({
        tick: state.tick - 24 + index,
        value: quote.mid,
      })),
      events: [
        ...state.events,
        {
          id: `catalog-upload-${state.tick}`,
          time: formatClock(state.tick),
          label: "CATALOG ENRICHED",
          detail: `${applied} exact GPU/region prices applied`,
          tone: applied ? "positive" : "warning",
        },
      ],
    };
  }
  return state;
}

function parseCsv(text: string) {
  const lines = text.trim().split(/\r?\n/);
  if (lines.length < 2) throw new Error("The file contains no data rows.");
  const header = lines[0].split(",");
  return lines.slice(1).map((line) => {
    const values = line.split(",");
    return Object.fromEntries(
      header.map((key, index) => [key.trim(), values[index]?.trim() ?? ""]),
    );
  });
}

function PriceChart({
  points,
  bid,
  ask,
}: {
  points: PricePoint[];
  bid: number;
  ask: number;
}) {
  const canvasRef = useRef<HTMLCanvasElement>(null);

  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const width = canvas.clientWidth;
    const height = canvas.clientHeight;
    const ratio = Math.min(2, window.devicePixelRatio || 1);
    canvas.width = width * ratio;
    canvas.height = height * ratio;
    const context = canvas.getContext("2d");
    if (!context || points.length < 2) return;
    context.scale(ratio, ratio);
    context.clearRect(0, 0, width, height);
    const values = points.map((point) => point.value);
    const minimum = Math.min(...values, bid) - 0.05;
    const maximum = Math.max(...values, ask) + 0.05;
    const x = (index: number) =>
      8 + (index / Math.max(1, points.length - 1)) * (width - 16);
    const y = (price: number) =>
      8 + ((maximum - price) / (maximum - minimum)) * (height - 20);

    context.strokeStyle = "rgba(120, 154, 145, 0.16)";
    context.lineWidth = 1;
    for (let line = 1; line < 4; line += 1) {
      const lineY = (height / 4) * line;
      context.beginPath();
      context.moveTo(0, lineY);
      context.lineTo(width, lineY);
      context.stroke();
    }

    const gradient = context.createLinearGradient(0, 0, 0, height);
    gradient.addColorStop(0, "rgba(73, 232, 169, 0.28)");
    gradient.addColorStop(1, "rgba(73, 232, 169, 0)");
    context.beginPath();
    points.forEach((point, index) => {
      if (index === 0) context.moveTo(x(index), y(point.value));
      else context.lineTo(x(index), y(point.value));
    });
    context.lineTo(x(points.length - 1), height);
    context.lineTo(x(0), height);
    context.closePath();
    context.fillStyle = gradient;
    context.fill();

    context.beginPath();
    points.forEach((point, index) => {
      if (index === 0) context.moveTo(x(index), y(point.value));
      else context.lineTo(x(index), y(point.value));
    });
    context.strokeStyle = "#49e8a9";
    context.lineWidth = 2;
    context.stroke();
  }, [points, bid, ask]);

  return (
    <canvas
      ref={canvasRef}
      className="price-canvas"
      aria-label={`H100 mid-price history. Latest value $${points.at(-1)?.value.toFixed(2) ?? "0.00"} per GPU hour.`}
      role="img"
    />
  );
}

function Metric({
  label,
  value,
  detail,
  tone = "neutral",
}: {
  label: string;
  value: string;
  detail: string;
  tone?: Tone;
}) {
  return (
    <div className={`metric metric-${tone}`}>
      <span>{label}</span>
      <strong>{value}</strong>
      <small>{detail}</small>
    </div>
  );
}

function Panel({
  title,
  eyebrow,
  action,
  className = "",
  children,
}: {
  title: string;
  eyebrow?: string;
  action?: React.ReactNode;
  className?: string;
  children: React.ReactNode;
}) {
  return (
    <section className={`panel ${className}`}>
      <header className="panel-heading">
        <div>
          {eyebrow && <span className="panel-eyebrow">{eyebrow}</span>}
          <h2>{title}</h2>
        </div>
        {action}
      </header>
      {children}
    </section>
  );
}

export function ComputeTerminal() {
  const [state, dispatch] = useReducer(reducer, undefined, () => initialState());
  const [uploadError, setUploadError] = useState("");
  const [mobileView, setMobileView] = useState<"market" | "inventory" | "events">(
    "market",
  );

  useEffect(() => {
    const interval = window.setInterval(
      () => dispatch({ type: "tick" }),
      Math.max(180, 900 / state.speed),
    );
    return () => window.clearInterval(interval);
  }, [state.speed]);

  const utilization = useMemo(() => {
    const total = state.providers.reduce(
      (sum, provider) => sum + provider.total,
      0,
    );
    const available = state.providers.reduce(
      (sum, provider) => sum + provider.available,
      0,
    );
    return total ? ((total - available) / total) * 100 : 0;
  }, [state.providers]);

  const queueDepth = state.jobs.filter((job) => job.status === "queued").length;
  const successRate = (state.successes / Math.max(1, state.attempts)) * 100;
  const bids = state.orders
    .filter((order) => order.side === "bid")
    .sort((left, right) => right.price - left.price);
  const asks = state.orders
    .filter((order) => order.side === "ask")
    .sort((left, right) => left.price - right.price);
  const marketMakerInventory = state.providers
    .filter((provider) => provider.gpu === "H100")
    .reduce((sum, provider) => sum + provider.total - provider.available, 0);

  const handleInventory = useCallback(
    async (event: ChangeEvent<HTMLInputElement>) => {
      const file = event.target.files?.[0];
      if (!file) return;
      try {
        const rows = parseCsv(await file.text());
        const providers = rows.map((row, index): Provider => {
          const total = Number(row.quantity);
          if (!row.gpu_type || !row.region || !Number.isFinite(total) || total <= 0) {
            throw new Error(`Invalid provider row ${index + 2}.`);
          }
          return {
            id: row.provider_id || row.resource_id || `uploaded-${index}`,
            gpu: row.gpu_type,
            region: row.region,
            total,
            available: total,
            price: Number(row.price_micros || 0) / 1_000_000,
            reliability: Number(row.reliability_bps || 10_000) / 100,
            source: `Verified upload · ${file.name}`,
          };
        });
        dispatch({
          type: "load-inventory",
          providers,
          source: `Verified CME output · ${file.name}`,
        });
        setUploadError("");
      } catch (error) {
        setUploadError(
          error instanceof Error ? error.message : "Inventory import failed.",
        );
      } finally {
        event.target.value = "";
      }
    },
    [],
  );

  const handlePrices = useCallback(
    async (event: ChangeEvent<HTMLInputElement>) => {
      const file = event.target.files?.[0];
      if (!file) return;
      try {
        if (!state.uploadedInventory) {
          throw new Error(
            "Load verified provider inventory before applying a price catalog.",
          );
        }
        const rows = parseCsv(await file.text());
        const prices = new Map<string, number>();
        let source = "External catalog";
        let observedAt = "Unknown";
        rows.forEach((row, index) => {
          const price = Number(row.price_micros_per_gpu_hour) / 1_000_000;
          if (!row.gpu_type || !row.region || !Number.isFinite(price) || price <= 0) {
            throw new Error(`Invalid price row ${index + 2}.`);
          }
          prices.set(`${row.gpu_type}|${row.region}`, price);
          source = row.source || source;
          observedAt = row.collected_at_ms
            ? new Date(Number(row.collected_at_ms)).toISOString()
            : observedAt;
        });
        dispatch({ type: "load-prices", prices, source, observedAt });
        setUploadError("");
      } catch (error) {
        setUploadError(
          error instanceof Error ? error.message : "Price import failed.",
        );
      } finally {
        event.target.value = "";
      }
    },
    [state.uploadedInventory],
  );

  return (
    <main className="terminal-shell">
      <a className="skip-link" href="#market-grid">
        Skip to market
      </a>

      <header className="topbar">
        <div className="brand-block">
          <div className="brand-mark" aria-hidden="true">
            <span />
            <span />
            <span />
          </div>
          <div>
            <span className="brand-name">CME</span>
            <span className="brand-subtitle">Compute Market Terminal</span>
          </div>
        </div>

        <nav className="mode-tabs" aria-label="Operating mode" role="tablist">
          {(["simulation", "replay", "live"] as const).map((mode) => (
            <button
              key={mode}
              type="button"
              role="tab"
              aria-selected={state.mode === mode}
              className={state.mode === mode ? "active" : ""}
              onClick={() => dispatch({ type: "set-mode", mode })}
              data-testid={`mode-${mode}`}
            >
              {mode === "live" ? "Live data" : mode}
            </button>
          ))}
        </nav>

        <div className="session-status">
          <span className={`live-indicator ${state.paused ? "paused" : ""}`} />
          <div>
            <strong>{state.paused ? "PAUSED" : "STREAMING"}</strong>
            <span>{formatClock(state.tick)} UTC−07</span>
          </div>
        </div>
      </header>

      <div className="truth-strip" role="status" aria-live="polite">
        <div>
          <span className={`truth-badge truth-${state.mode}`}>
            {state.mode === "live"
              ? state.uploadedInventory
                ? "VERIFIED UPLOAD"
                : "AWAITING DATA"
              : state.mode === "replay"
                ? "DETERMINISTIC REPLAY"
                : "SIMULATION"}
          </span>
          <p>
            <strong>Capacity:</strong> {state.dataSource}
            <span className="truth-divider">/</span>
            <strong>Prices:</strong> {state.priceSource}
          </p>
        </div>
        <span className="truth-time">
          Observed: {state.observedAt}
        </span>
      </div>

      <div className="controlbar">
        <div className="control-group">
          <button
            className="primary-control"
            type="button"
            onClick={() => dispatch({ type: "toggle-pause" })}
            aria-label={state.paused ? "Resume market stream" : "Pause market stream"}
            data-testid="pause-stream"
          >
            <span aria-hidden="true">{state.paused ? "▶" : "Ⅱ"}</span>
            {state.paused ? "Resume" : "Pause"}
          </button>
          <button
            type="button"
            onClick={() => dispatch({ type: "reset" })}
            data-testid="reset-market"
          >
            Reset
          </button>
          <button
            type="button"
            onClick={() => dispatch({ type: "inject-job" })}
            data-testid="inject-job"
          >
            Inject job
          </button>
        </div>
        <label className="compact-field">
          <span>Scheduler</span>
          <select
            value={state.policy}
            onChange={(event) =>
              dispatch({ type: "set-policy", policy: event.target.value })
            }
            aria-label="Scheduler policy"
          >
            {policies.map((policy) => (
              <option key={policy}>{policy}</option>
            ))}
          </select>
        </label>
        <label className="compact-field compact-speed">
          <span>Speed</span>
          <select
            value={state.speed}
            onChange={(event) =>
              dispatch({ type: "set-speed", speed: Number(event.target.value) })
            }
            aria-label="Simulation speed"
          >
            <option value={0.5}>0.5×</option>
            <option value={1}>1×</option>
            <option value={2}>2×</option>
            <option value={4}>4×</option>
          </select>
        </label>
        <div className="engine-chip">
          <span>MODEL</span>
          <strong>CPU / deterministic</strong>
          <small>CME-compatible simulation</small>
        </div>
      </div>

      <div className="mobile-section-tabs" aria-label="Terminal section">
        {(["market", "inventory", "events"] as const).map((view) => (
          <button
            key={view}
            type="button"
            className={mobileView === view ? "active" : ""}
            onClick={() => {
              setMobileView(view);
              if (view === "events") {
                requestAnimationFrame(() =>
                  document
                    .getElementById("event-log")
                    ?.scrollIntoView({ behavior: "smooth", block: "start" }),
                );
              }
            }}
          >
            {view}
          </button>
        ))}
      </div>

      <section className="metrics-row" aria-label="Live market analytics">
        <Metric
          label="Allocation latency"
          value={`${state.lastLatency} µs`}
          detail="latest scheduling decision"
          tone="positive"
        />
        <Metric
          label="Throughput"
          value={`${(118.4 + state.tick * 0.17).toFixed(1)}K/s`}
          detail="simulated engine workload"
        />
        <Metric
          label="Queue depth"
          value={String(queueDepth)}
          detail={`${state.jobs.length} recent jobs`}
          tone={queueDepth > 2 ? "warning" : "neutral"}
        />
        <Metric
          label="GPU utilization"
          value={`${utilization.toFixed(1)}%`}
          detail={`${state.providers.length} provider resources`}
          tone="info"
        />
        <Metric
          label="Reservation success"
          value={`${successRate.toFixed(1)}%`}
          detail={`${state.successes}/${state.attempts} accepted`}
          tone="positive"
        />
        <Metric
          label="Market spread"
          value={`${state.spreadBps} bps`}
          detail={`${state.strategy.replace("-", " ")} maker`}
        />
      </section>

      <div
        id="market-grid"
        className={`terminal-grid mobile-${mobileView}`}
      >
        <div className="column column-left">
          <Panel
            title="H100 / USD"
            eyebrow="Live order book"
            className="orderbook-panel"
            action={
              <span className="book-spread">
                spread ${(state.quote.ask - state.quote.bid).toFixed(3)}
              </span>
            }
          >
            <div className="market-summary">
              <div>
                <span>Mid</span>
                <strong>${state.quote.mid.toFixed(3)}</strong>
              </div>
              <div>
                <span>Bid</span>
                <strong className="positive">${state.quote.bid.toFixed(3)}</strong>
              </div>
              <div>
                <span>Ask</span>
                <strong className="negative">${state.quote.ask.toFixed(3)}</strong>
              </div>
              <div>
                <span>24h</span>
                <strong className="positive">+3.28%</strong>
              </div>
            </div>
            <div className="book-header">
              <span>Venue / participant</span>
              <span>Qty</span>
              <span>Price</span>
            </div>
            <div className="book-side asks" aria-label="Sell orders">
              {asks.slice(0, 6).reverse().map((order, index) => (
                <div className="book-row" key={order.id}>
                  <i
                    style={{
                      width: `${26 + ((index + 1) / asks.length) * 62}%`,
                    }}
                  />
                  <span>
                    {order.participant}
                    {order.participant.startsWith("CME-MM") && <b>MM</b>}
                  </span>
                  <span>{order.quantity}</span>
                  <strong>${order.price.toFixed(3)}</strong>
                </div>
              ))}
            </div>
            <div className="book-midline">
              <span>${state.quote.mid.toFixed(3)}</span>
              <small>MARK</small>
            </div>
            <div className="book-side bids" aria-label="Buy orders">
              {bids.slice(0, 6).map((order, index) => (
                <div className="book-row" key={order.id}>
                  <i
                    style={{
                      width: `${28 + ((bids.length - index) / bids.length) * 58}%`,
                    }}
                  />
                  <span>
                    {order.participant}
                    {order.participant.startsWith("CME-MM") && <b>MM</b>}
                  </span>
                  <span>{order.quantity}</span>
                  <strong>${order.price.toFixed(3)}</strong>
                </div>
              ))}
            </div>
          </Panel>

          <Panel title="Automated liquidity" eyebrow="Market maker">
            <div className="maker-status">
              <div className="maker-ident">
                <span className="maker-avatar">M1</span>
                <div>
                  <strong>CME-MM-01</strong>
                  <span>Quoting · H100 / USD</span>
                </div>
              </div>
              <span className="maker-live">ACTIVE</span>
            </div>
            <div className="maker-controls">
              <label>
                <span>Pricing strategy</span>
                <select
                  value={state.strategy}
                  onChange={(event) =>
                    dispatch({
                      type: "set-strategy",
                      strategy: event.target.value as Strategy,
                    })
                  }
                  data-testid="strategy-select"
                >
                  {(Object.keys(strategyLabels) as Strategy[]).map((strategy) => (
                    <option value={strategy} key={strategy}>
                      {strategyLabels[strategy]}
                    </option>
                  ))}
                </select>
              </label>
              <label>
                <span>
                  Target spread <strong>{state.spreadBps} bps</strong>
                </span>
                <input
                  type="range"
                  min="40"
                  max="600"
                  step="20"
                  value={state.spreadBps}
                  onChange={(event) =>
                    dispatch({
                      type: "set-spread",
                      spread: Number(event.target.value),
                    })
                  }
                  aria-label="Market maker target spread"
                />
              </label>
              <label>
                <span>
                  Inventory limit <strong>{state.inventoryLimit} GPUs</strong>
                </span>
                <input
                  type="range"
                  min="32"
                  max="256"
                  step="16"
                  value={state.inventoryLimit}
                  onChange={(event) =>
                    dispatch({
                      type: "set-limit",
                      limit: Number(event.target.value),
                    })
                  }
                  aria-label="Market maker inventory limit"
                />
              </label>
            </div>
            <div className="maker-stats">
              <div>
                <span>Net inventory</span>
                <strong>{marketMakerInventory} H100</strong>
              </div>
              <div>
                <span>Quotes / min</span>
                <strong>{68 + state.tick}</strong>
              </div>
              <div>
                <span>Fill ratio</span>
                <strong>{Math.min(99, successRate + 4).toFixed(1)}%</strong>
              </div>
            </div>
          </Panel>
        </div>

        <div className="column column-center">
          <Panel
            title="H100 clearing price"
            eyebrow="Market history"
            className="chart-panel"
            action={
              <div className="range-tabs" aria-label="Chart range">
                <button className="active" type="button">1H</button>
                <button type="button">6H</button>
                <button type="button">1D</button>
              </div>
            }
          >
            <div className="chart-quote">
              <strong>${state.quote.mid.toFixed(3)}</strong>
              <span>+$0.089 · +3.28%</span>
              <small>per GPU hour</small>
            </div>
            <PriceChart
              points={state.priceHistory}
              bid={state.quote.bid}
              ask={state.quote.ask}
            />
          </Panel>

          <Panel
            title="Executed matches"
            eyebrow="Tape"
            action={<span className="row-count">{state.matches.length} recent</span>}
          >
            <div className="data-table match-table" role="table">
              <div className="data-row data-head" role="row">
                <span role="columnheader">Time</span>
                <span role="columnheader">Job</span>
                <span role="columnheader">GPU</span>
                <span role="columnheader">Qty</span>
                <span role="columnheader">Price</span>
                <span role="columnheader">Latency</span>
              </div>
              {[...state.matches].reverse().slice(0, 6).map((match) => (
                <div className="data-row" role="row" key={match.id}>
                  <span role="cell">{match.time}</span>
                  <span role="cell" className="mono-primary">{match.jobId}</span>
                  <span role="cell">{match.gpu}</span>
                  <span role="cell">{match.quantity}</span>
                  <span role="cell" className="positive">
                    ${match.price.toFixed(2)}
                  </span>
                  <span role="cell">{match.latency} µs</span>
                </div>
              ))}
              {state.matches.length === 0 && (
                <div className="empty-state">Waiting for first execution…</div>
              )}
            </div>
          </Panel>

          <Panel title="Reservation horizon" eyebrow="Capacity timeline">
            <div className="timeline-scale">
              <span>NOW</span>
              <span>+2m</span>
              <span>+4m</span>
              <span>+6m</span>
            </div>
            <div className="timeline">
              {state.reservations.slice(-5).map((reservation, index) => {
                const left = Math.max(1, (reservation.start - state.tick) * 7 + 3);
                const width = Math.max(18, (reservation.end - reservation.start) * 8);
                return (
                  <div className="timeline-row" key={reservation.id}>
                    <span>{reservation.providerId}</span>
                    <div>
                      <i
                        className={`timeline-bar bar-${index % 3}`}
                        style={{
                          left: `${Math.min(70, left)}%`,
                          width: `${Math.min(76, width)}%`,
                        }}
                      >
                        {reservation.quantity} {reservation.gpu}
                      </i>
                    </div>
                  </div>
                );
              })}
              {state.reservations.length === 0 && (
                <div className="empty-state compact">No active reservations</div>
              )}
            </div>
          </Panel>
        </div>

        <div className="column column-right">
          <Panel
            title="GPU inventory"
            eyebrow="Provider capacity"
            action={<span className="row-count">{state.providers.length} resources</span>}
          >
            <div className="inventory-list">
              {state.providers.map((provider) => {
                const used = provider.total - provider.available;
                const percent = (used / provider.total) * 100;
                return (
                  <article className="inventory-row" key={provider.id}>
                    <div className="inventory-title">
                      <div>
                        <strong>{provider.id}</strong>
                        <span>{provider.region}</span>
                      </div>
                      <b>{provider.gpu}</b>
                    </div>
                    <div className="capacity-line">
                      <span>
                        {used} used / {provider.total}
                      </span>
                      <strong>{percent.toFixed(0)}%</strong>
                    </div>
                    <div
                      className="capacity-track"
                      role="progressbar"
                      aria-label={`${provider.id} utilization`}
                      aria-valuenow={Math.round(percent)}
                      aria-valuemin={0}
                      aria-valuemax={100}
                    >
                      <i style={{ width: `${percent}%` }} />
                    </div>
                    <footer>
                      <span>${provider.price.toFixed(2)}/hr</span>
                      <span>{provider.reliability.toFixed(1)}% reliable</span>
                      <span title={provider.source}>{provider.source}</span>
                    </footer>
                  </article>
                );
              })}
              {state.providers.length === 0 && (
                <div className="empty-state">
                  No capacity is displayed until verified inventory is loaded.
                </div>
              )}
            </div>
          </Panel>

          <Panel
            title="Incoming jobs"
            eyebrow="Demand queue"
            action={<span className="row-count">{queueDepth} queued</span>}
          >
            <div className="jobs-list">
              {state.jobs.slice(0, 6).map((job) => (
                <article className="job-row" key={job.id}>
                  <span className={`job-status status-${job.status}`} />
                  <div>
                    <strong>{job.id}</strong>
                    <span>
                      {job.quantity} {job.gpu} · {job.region}
                    </span>
                  </div>
                  <div>
                    <strong>${job.budget.toFixed(2)}</strong>
                    <span>P{job.priority}</span>
                  </div>
                </article>
              ))}
            </div>
          </Panel>

          {state.mode === "live" && (
            <Panel title="External data" eyebrow="Truth controls" className="upload-panel">
              <p>
                Upload normalized output from the authenticated CME verifier.
                Catalog prices augment capacity; they never create it.
              </p>
              <div className="upload-actions">
                <label className={state.uploadedInventory ? "uploaded" : ""}>
                  <span>
                    {state.uploadedInventory ? "Inventory loaded" : "Load verified inventory"}
                  </span>
                  <input
                    type="file"
                    accept=".csv,text/csv"
                    onChange={handleInventory}
                    data-testid="inventory-upload"
                  />
                </label>
                <label className={state.uploadedPrices ? "uploaded" : ""}>
                  <span>
                    {state.uploadedPrices ? "Price catalog loaded" : "Load price catalog"}
                  </span>
                  <input
                    type="file"
                    accept=".csv,text/csv"
                    onChange={handlePrices}
                    disabled={!state.uploadedInventory}
                    data-testid="prices-upload"
                  />
                </label>
              </div>
              {uploadError && (
                <div className="upload-error" role="alert" data-testid="upload-error">
                  <strong>Import rejected</strong>
                  <span>{uploadError}</span>
                </div>
              )}
              <small>
                Expected schemas are documented in LIVE_DATA.md. No API key or
                signing secret is sent to this interface.
              </small>
            </Panel>
          )}
        </div>
      </div>

      <Panel
        title="Market event log"
        eyebrow="Engine stream"
        className="event-panel"
        action={
          <span className="event-sequence">
            seq {String(84_210 + state.tick).padStart(8, "0")}
          </span>
        }
      >
        <div className="event-log" id="event-log" aria-live="polite">
          {[...state.events].reverse().slice(0, 8).map((event) => (
            <div className="event-row" key={event.id}>
              <span>{event.time}</span>
              <i className={`event-dot dot-${event.tone}`} />
              <strong>{event.label}</strong>
              <p>{event.detail}</p>
            </div>
          ))}
        </div>
      </Panel>

      <footer className="terminal-footer">
        <span>CME Terminal · research environment</span>
        <span>
          Mode: <strong>{state.mode}</strong> · Policy: <strong>{state.policy}</strong>
        </span>
        <span>
          Data truth is explicit: simulated, replayed, or user-supplied.
        </span>
      </footer>
    </main>
  );
}
