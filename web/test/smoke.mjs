// Browser smoke test: serves web/ locally, opens it at 375, 1024 and 1200 px with Verdana
// forced in place of the design fonts, and checks every panel draws without sideways overflow.
// Usage: node web/test/smoke.mjs [screenshot-dir]
import { chromium } from "playwright";
import { createServer } from "node:http";
import { readFile } from "node:fs/promises";
import { extname, join, dirname } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const types = { ".html": "text/html", ".js": "text/javascript", ".css": "text/css", ".json": "application/json" };
const server = createServer(async (req, res) => {
  const path = join(root, decodeURIComponent(new URL(req.url, "http://x").pathname === "/" ? "/index.html" : new URL(req.url, "http://x").pathname));
  try {
    const body = await readFile(path);
    res.writeHead(200, { "content-type": types[extname(path)] || "application/octet-stream" });
    res.end(body);
  } catch {
    res.writeHead(404);
    res.end();
  }
});
await new Promise((r) => server.listen(0, "127.0.0.1", r));
const url = `http://127.0.0.1:${server.address().port}/`;
const shots = process.argv[2];
const browser = await chromium.launch({ args: ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"] });
let failures = 0;
const fail = (m) => { console.log("FAIL " + m); failures++; };

for (const width of [375, 1024, 1200]) {
  const page = await browser.newPage({ viewport: { width, height: 900 } });
  const errors = [];
  page.on("pageerror", (e) => errors.push(String(e)));
  page.on("console", (m) => { if (m.type() === "error") errors.push("console: " + m.text()); });
  await page.goto(url);
  await page.addStyleTag({ content: "*{font-family:Verdana !important}" });
  await page.getByRole("table", { name: "Depth ladder" }).locator("tbody tr").first().waitFor();
  // step into continuous trading so the tape has prints
  for (let i = 0; i < 40; i++) await page.getByRole("button", { name: "Step forward" }).click();
  const ladderRows = await page.getByRole("table", { name: "Depth ladder" }).locator("tbody tr").count();
  if (ladderRows < 5) fail(`${width}px: ladder has ${ladderRows} rows`);
  const tapeText = await page.getByRole("table", { name: "Time and sales" }).innerText();
  if (!/\d+\.\d\d/.test(tapeText)) fail(`${width}px: tape shows no prints`);
  const fixRows = await page.getByRole("table", { name: "FIX fields" }).locator("tbody tr").count();
  if (fixRows < 8) fail(`${width}px: FIX inspector has ${fixRows} rows`);
  const fixCheck = await page.locator("#fixcheck").innerText();
  if (!/Body length valid, checksum valid/.test(fixCheck)) fail(`${width}px: FIX check says "${fixCheck}"`);
  const painted = await page.evaluate(() => {
    const c = document.getElementById("curves");
    const d = c.getContext("2d").getImageData(0, 0, c.width, c.height).data;
    let n = 0;
    for (let i = 0; i < d.length; i += 4) if (d[i + 3] > 0) n++;
    return n;
  });
  if (painted < 500) fail(`${width}px: auction canvas nearly empty (${painted} px)`);
  const overflow = await page.evaluate(() => document.documentElement.scrollWidth - window.innerWidth);
  if (overflow > 0) fail(`${width}px: page overflows sideways by ${overflow}px`);
  const wide = await page.evaluate(() => [...document.querySelectorAll("body *")]
    .filter((e) => e.getBoundingClientRect().right > window.innerWidth + 0.5)
    .map((e) => e.tagName + "#" + e.id + "." + e.className).slice(0, 5));
  if (wide.length) fail(`${width}px: elements past the right edge: ${wide.join(", ")}`);
  if (errors.length) fail(`${width}px: page errors: ${errors.join("; ")}`);
  // play a moment, then scrub to the end (closing auction)
  await page.getByRole("button", { name: "Play" }).click();
  await page.waitForTimeout(600);
  await page.getByRole("button", { name: "Pause" }).click();
  await page.getByRole("slider", { name: "Message number" }).fill("100000");
  const phase = await page.locator("#phase").innerText();
  if (phase !== "Closed") fail(`${width}px: last frame phase is ${phase}`);
  const result = await page.locator("#auction-result").innerText();
  if (!/price \d+\.\d\d/.test(result)) fail(`${width}px: closing auction result missing: "${result}"`);
  if (shots) {
    await page.getByRole("slider", { name: "Message number" }).fill("90");
    await page.screenshot({ path: join(shots, `page-${width}.png`), fullPage: true });
    await page.screenshot({ path: join(shots, `hero-${width}.png`) });
  }
  await page.close();
}
await browser.close();
server.close();
console.log(failures ? `${failures} failure(s)` : "browser smoke test passed");
process.exit(failures ? 1 : 0);
