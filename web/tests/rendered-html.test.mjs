import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import test from "node:test";

async function render() {
  const workerUrl = new URL("../dist/server/index.js", import.meta.url);
  workerUrl.searchParams.set("test", `${process.pid}-${Date.now()}`);
  const { default: worker } = await import(workerUrl.href);

  return worker.fetch(
    new Request("http://localhost/", {
      headers: { accept: "text/html" },
    }),
    {
      ASSETS: {
        fetch: async () => new Response("Not found", { status: 404 }),
      },
    },
    {
      waitUntil() {},
      passThroughOnException() {},
    },
  );
}

test("server-renders the compute market terminal", async () => {
  const response = await render();
  assert.equal(response.status, 200);
  assert.match(response.headers.get("content-type") ?? "", /^text\/html\b/i);

  const html = await response.text();
  assert.match(html, /<title>Compute Market Terminal · CME Terminal<\/title>/i);
  assert.match(html, /Compute Market Terminal/);
  assert.match(html, /Live order book/);
  assert.match(html, /Automated liquidity/);
  assert.match(html, /GPU inventory/);
  assert.match(html, /Market event log/);
  assert.match(html, /SIMULATION/);
  assert.doesNotMatch(html, /codex-preview|react-loading-skeleton/i);
});

test("keeps data provenance and accessibility controls in source", async () => {
  const [terminal, layout, css, packageJson] = await Promise.all([
    readFile(new URL("../app/terminal.tsx", import.meta.url), "utf8"),
    readFile(new URL("../app/layout.tsx", import.meta.url), "utf8"),
    readFile(new URL("../app/globals.css", import.meta.url), "utf8"),
    readFile(new URL("../package.json", import.meta.url), "utf8"),
  ]);

  assert.match(terminal, /Data truth is explicit/);
  assert.match(terminal, /Catalog prices augment capacity; they never create it/);
  assert.match(terminal, /role="tablist"/);
  assert.match(terminal, /aria-live="polite"/);
  assert.match(terminal, /role="progressbar"/);
  assert.match(css, /prefers-reduced-motion/);
  assert.match(layout, /themeColor:\s*"#07100f"/);
  assert.doesNotMatch(packageJson, /react-loading-skeleton/);
});
