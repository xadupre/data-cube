const { execFileSync } = require("node:child_process");
const { mkdtempSync, readFileSync, rmSync, writeFileSync, copyFileSync } = require("node:fs");
const { createServer } = require("node:http");
const { tmpdir } = require("node:os");
const { join, resolve } = require("node:path");
const { test, expect } = require("@playwright/test");
const { webviewHtml } = require("../../vscode/webview.cjs");

const repo = resolve(__dirname, "../..");
const python = process.env.PYTHON || "python";
const assets = join(repo, "data_cube", "_viewer_assets");
const demo = join(repo, "docs", "viewer-demo.cube.json");

test("Dummy export supports dragging, reordering and native reductions", async ({ page }) => {
    const dir = mkdtempSync(join(tmpdir(), "data-cube-demo-"));
    try {
        execFileSync(join(repo, "test-dummy.sh"), [dir], { env: { ...process.env, PYTHON: python } });
        await page.setContent(readFileSync(join(dir, "demo.html"), "utf8"));
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
    const viewer = page.frameLocator('iframe[title="Interactive data cube"]');
    let rows = viewer.getByRole("group", { name: "Rows", exact: true });
    const columns = viewer.getByRole("group", { name: "Columns", exact: true });
    await expect(rows.getByRole("button", { name: "Move model to columns" })).toBeVisible();
    await expect(viewer.locator("tbody tr").first().locator("td")).toHaveText(["2", "6", "10", "30"]);
    await expect(viewer.getByLabel("Operation")).toBeDisabled();

    await rows.locator(".chip").dragTo(columns.locator(".chip").first());
    await expect(columns.locator(".chip > span")).toHaveText(["model", "date"]);
    await expect(viewer.getByRole("columnheader", { name: "model: A" })).toHaveAttribute("colspan", "4");
    await columns.getByRole("button", { name: "Move model later" }).click();
    await expect(columns.locator(".chip > span")).toHaveText(["date", "model"]);
    await columns.getByRole("button", { name: "Move model to rows" }).click();
    rows = viewer.getByRole("group", { name: "Rows", exact: true });

    await viewer.getByLabel("Reduce dimension").selectOption({ label: "date" });
    await expect(columns.locator(".chip")).toHaveCount(0);
    await expect(viewer.locator("caption")).toHaveText("mean(latency) over date");
    for (const [operation, value] of Object.entries({ min: "2", max: "30", mean: "12", median: "8" })) {
        await viewer.getByLabel("Operation").selectOption(operation);
        await expect(viewer.locator("tbody td")).toHaveText([value, "8"]);
    }
    await viewer.getByLabel("Reduce dimension").selectOption({ label: "None" });
    await expect(rows.locator(".chip > span")).toHaveText(["model"]);
    await expect(columns.locator(".chip > span")).toHaveText(["date"]);
});

test("Sphinx builds the directive into an interactive, self-contained view", async ({ page }) => {
    const dir = mkdtempSync(join(tmpdir(), "data-cube-sphinx-"));
    try {
        writeFileSync(join(dir, "conf.py"), 'extensions = ["data_cube.sphinx_viewer"]\n');
        copyFileSync(join(repo, "docs", "viewer.rst"), join(dir, "index.rst"));
        copyFileSync(demo, join(dir, "viewer-demo.cube.json"));
        execFileSync(python, ["-m", "sphinx", "-qW", "-b", "html", dir, join(dir, "out")], { cwd: repo });
        await page.setContent(readFileSync(join(dir, "out", "index.html"), "utf8"));
        const viewer = page.frameLocator('iframe[title="Interactive data cube"]');
        await viewer.getByLabel("Reduce dimension").selectOption({ label: "model" });
        await expect(viewer.locator("tbody td")).toHaveText(["5", "6", "10", "30"]);
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
});

test("VS Code webview displays file data as text and rejects invalid snapshots", async ({ page }) => {
    const snapshot = JSON.parse(readFileSync(demo, "utf8"));
    const name = '</script><img src=x onerror="globalThis.injected=true">';
    snapshot.measures.push(name);
    for (const row of snapshot.rows) row.push(100);
    for (const reduction of snapshot.reductions) {
        for (const rows of Object.values(reduction)) for (const row of rows) row.push(100);
    }
    const server = createServer((request, response) => {
        const asset = { "/viewer.js": ["viewer.js", "text/javascript"], "/viewer.css": ["viewer.css", "text/css"] }[request.url];
        if (asset) {
            response.writeHead(200, { "Content-Type": asset[1] });
            response.end(readFileSync(join(assets, asset[0])));
        } else {
            response.writeHead(200, { "Content-Type": "text/html" });
            const json = request.url === "/invalid" ? '{"version":0}' : JSON.stringify(snapshot);
            response.end(webviewHtml(json, "'self'", "/viewer.js", "/viewer.css"));
        }
    });
    await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
    try {
        const origin = `http://127.0.0.1:${server.address().port}`;
        await page.goto(origin);
        await page.getByLabel("Measure").selectOption("1");
        await expect(page.locator("caption")).toHaveText(name);
        await expect(page.locator("img")).toHaveCount(0);
        await expect(page.locator("tbody tr").first().locator("td")).toHaveText(["100", "100", "100", "100"]);
        await page.goto(`${origin}/invalid`);
        await expect(page.getByRole("alert")).toContainText("invalid cube snapshot");
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
});
