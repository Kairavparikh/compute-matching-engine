import AxeBuilder from "@axe-core/playwright";
import { expect, Page, test } from "@playwright/test";

type MonitoredPage = Page & { __terminalErrors?: string[] };

test.beforeEach(async ({ page }) => {
  const errors: string[] = [];
  page.on("console", (message) => {
    if (message.type() === "error") errors.push(message.text());
  });
  page.on("pageerror", (error) => errors.push(error.message));
  await page.goto("/");
  await expect(page.getByRole("heading", { name: "H100 / USD" })).toBeVisible();
  (page as MonitoredPage).__terminalErrors = errors;
});

test.afterEach(async ({ page }) => {
  const errors = (page as MonitoredPage).__terminalErrors ?? [];
  expect(errors).toEqual([]);
});

test("streams the complete market terminal and supports pause/reset", async ({
  page,
}) => {
  await expect(page.getByText("SIMULATION", { exact: true })).toBeVisible();
  await expect(
    page.getByRole("heading", { name: "Executed matches" }),
  ).toBeVisible();
  await expect(page.getByRole("heading", { name: "GPU inventory" })).toBeVisible();
  await expect(
    page.getByRole("heading", { name: "Market event log" }),
  ).toBeVisible();

  const sequence = page.locator(".event-sequence");
  await expect(sequence).not.toHaveText("seq 00084210", { timeout: 4_000 });
  await page.getByTestId("pause-stream").click();
  const pausedSequence = await sequence.textContent();
  await page.waitForTimeout(1_200);
  await expect(sequence).toHaveText(pausedSequence ?? "");
  await page.getByTestId("pause-stream").click();
  await expect(sequence).not.toHaveText(pausedSequence ?? "", { timeout: 3_000 });

  const jobs = page.locator(".jobs-list .job-row");
  const countBefore = await jobs.count();
  await page.getByTestId("inject-job").click();
  await expect.poll(() => jobs.count()).toBeGreaterThan(countBefore);
  await page.getByTestId("pause-stream").click();
  await page.getByTestId("reset-market").click();
  await expect(sequence).toHaveText("seq 00084210");
});

test("market maker strategies and scheduler policies are interactive", async ({
  page,
}) => {
  const bid = page.locator(".market-summary > div").nth(1).locator("strong");
  const originalBid = await bid.textContent();
  await page.getByTestId("strategy-select").selectOption("time");
  await page.getByLabel("Market maker target spread").fill("420");
  await expect(page.getByText("420 bps", { exact: true })).toBeVisible();
  await expect(bid).not.toHaveText(originalBid ?? "", { timeout: 3_000 });

  await page
    .getByLabel("Scheduler policy")
    .selectOption("Balanced utilization");
  await expect(page.locator(".terminal-footer")).toContainText(
    "Balanced utilization",
  );
});

test("replay mode resets deterministically", async ({ page }) => {
  await page.getByTestId("mode-replay").click();
  await expect(
    page.getByText("DETERMINISTIC REPLAY", { exact: true }),
  ).toBeVisible();
  await expect(page.getByText(/Deterministic recorded workload/)).toBeVisible();
  await page.getByTestId("pause-stream").click();
  await page.getByTestId("reset-market").click();
  await expect(page.locator(".event-sequence")).toHaveText("seq 00084210");
  await expect(page.getByText(/seed 2024061 loaded/)).toBeVisible();
});

test("live mode accepts verified data and rejects malformed files", async ({
  page,
}) => {
  await page.getByTestId("mode-live").click();
  await expect(page.getByText("AWAITING DATA", { exact: true })).toBeVisible();
  await expect(page.getByText(/No capacity is displayed/)).toBeVisible();

  await page.getByTestId("inventory-upload").setInputFiles({
    name: "verified-providers.csv",
    mimeType: "text/csv",
    buffer: Buffer.from(
      "provider_id,gpu_type,region,quantity,price_micros,latency_us,reliability_bps,nvlink,infiniband,rack,fault_domain\n" +
        "provider-live,H100,us-east-1,32,0,40,9980,1,1,rack-a,zone-a\n",
    ),
  });
  await expect(
    page.getByText("VERIFIED UPLOAD", { exact: true }),
  ).toBeVisible();
  await expect(page.getByText("provider-live", { exact: true })).toBeVisible();

  const now = Date.now();
  await page.getByTestId("prices-upload").setInputFiles({
    name: "google-prices.csv",
    mimeType: "text/csv",
    buffer: Buffer.from(
      "source,sku,gpu_type,region,currency,price_micros_per_gpu_hour,effective_at_ms,collected_at_ms\n" +
        `google-cloud-catalog,sku-1,H100,us-east-1,USD,3120000,${now - 1000},${now}\n`,
    ),
  });
  await expect(page.getByText(/google-cloud-catalog/)).toBeVisible();
  await expect(page.getByText("$3.12/hr", { exact: true })).toBeVisible();

  await page.getByTestId("inventory-upload").setInputFiles({
    name: "bad.csv",
    mimeType: "text/csv",
    buffer: Buffer.from("bad,data\none,two\n"),
  });
  await expect(page.getByTestId("upload-error")).toContainText(
    "Import rejected",
  );
});

test("has no serious accessibility violations", async ({ page }) => {
  const results = await new AxeBuilder({ page }).analyze();
  const serious = results.violations.filter(
    (violation) =>
      violation.impact === "serious" || violation.impact === "critical",
  );
  expect(serious).toEqual([]);
});

test("desktop layout has no clipped primary panels", async ({
  page,
}, testInfo) => {
  test.skip(testInfo.project.name !== "desktop-chromium");
  const box = await page.locator("#market-grid").boundingBox();
  expect(box).not.toBeNull();
  expect(box?.width).toBeGreaterThan(1200);
  await expect(page.locator(".column-left")).toBeVisible();
  await expect(page.locator(".column-center")).toBeVisible();
  await expect(page.locator(".column-right")).toBeVisible();
  await page.screenshot({
    path: testInfo.outputPath("desktop-terminal.png"),
    fullPage: true,
  });
});

test("mobile navigation avoids horizontal overflow", async ({
  page,
}, testInfo) => {
  test.skip(testInfo.project.name !== "mobile-chromium");
  const overflow = await page.evaluate(
    () =>
      document.documentElement.scrollWidth -
      document.documentElement.clientWidth,
  );
  expect(overflow).toBeLessThanOrEqual(1);
  await page.getByRole("button", { name: "inventory", exact: true }).click();
  await expect(page.getByRole("heading", { name: "GPU inventory" })).toBeVisible();
  await page.getByRole("button", { name: "events", exact: true }).click();
  await expect(
    page.getByRole("heading", { name: "Market event log" }),
  ).toBeVisible();
  await page.screenshot({
    path: testInfo.outputPath("mobile-terminal.png"),
    fullPage: true,
  });
});
