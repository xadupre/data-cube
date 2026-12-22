const { execFileSync } = require("node:child_process");
const { mkdtempSync, readFileSync, rmSync, writeFileSync, copyFileSync } = require("node:fs");
const { createServer } = require("node:http");
const { tmpdir } = require("node:os");
const { join, resolve } = require("node:path");
const { test, expect } = require("@playwright/test");
const { webviewHtml } = require("../../vscode/dist/webview.js");
const { createCube } = require("../../vscode/dist/native.js");

const repo = resolve(__dirname, "../..");
const python = process.env.PYTHON || "python";
const assets = join(repo, "data_cube", "_viewer_assets");
const demo = join(repo, "docs", "viewer-demo.cube.json");

async function hideMemory(viewer) {
    await viewer.locator('.chip:text-is("memory")').dragTo(viewer.getByRole("group", { name: "Hide" }));
    await expect(viewer.locator(".title")).toHaveText("latency");
}

test("Dummy export pivots by dragging dimension headers", async ({ page }) => {
    const dir = mkdtempSync(join(tmpdir(), "data-cube-demo-"));
    try {
        execFileSync(join(repo, "test-dummy.sh"), [dir], { env: { ...process.env, PYTHON: python, OPEN: "0" } });
        await page.setContent(readFileSync(join(dir, "demo.html"), "utf8"));
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
    const viewer = page.frameLocator('iframe[title="Interactive data cube"]');
    await hideMemory(viewer);
    const dimension = name => viewer.locator(`th.dimension:text-is("${name}")`);
    await expect(viewer.getByLabel("Reduce dimension")).toHaveCount(0);
    await expect(viewer.locator("tbody tr").first().locator("td")).toHaveText(["2", "6", "10", "30"]);

    const rowDimensions = viewer.locator("thead tr").last().locator("th.dimension");
    await expect(rowDimensions).toHaveText(["device", "model"]);

    await dimension("model").dragTo(dimension("date"));
    await expect(viewer.locator("thead th.dimension")).toHaveText(["model", "date", "device"]);
    await expect(viewer.locator('thead th.value:text-is("A")')).toHaveAttribute("colspan", "4");
    await expect(viewer.locator("tbody th")).toHaveText(["cpu", "gpu"]);
    await expect(viewer.locator("tbody td")).toHaveText(["2", "6", "10", "30", "8", "1", "3", "4", "12", "5"]);

    await dimension("date").dragTo(viewer.locator("tbody th").first());
    await expect(rowDimensions).toHaveText(["device", "date"]);
    await expect(viewer.locator("tbody tr").first().locator("td")).toHaveText(["2", "8"]);

    await dimension("model").focus();
    await page.keyboard.press("Enter");
    await expect(rowDimensions).toHaveText(["device", "date", "model"]);
    await expect(viewer.locator("th.placeholder")).toHaveText("Drop here for columns");
    await expect(viewer.locator("tbody td")).toHaveCount(10);
});

test("Pivot table sorts dimensions and rows", async ({ page }) => {
    const dir = mkdtempSync(join(tmpdir(), "data-cube-sort-"));
    try {
        execFileSync(join(repo, "test-dummy.sh"), [dir], { env: { ...process.env, PYTHON: python, OPEN: "0" } });
        await page.setContent(readFileSync(join(dir, "demo.html"), "utf8"));
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
    const viewer = page.frameLocator('iframe[title="Interactive data cube"]');
    await hideMemory(viewer);
    const rowLabels = viewer.locator("tbody th");
    const firstColumn = viewer.locator("tbody tr td:first-of-type");
    const dates = viewer.locator("thead tr").last().locator("th.value");

    await viewer.locator('th.dimension:text-is("model")').click();
    await expect(rowLabels).toHaveText(["cpu", "B", "cpu", "A", "gpu", "B", "gpu", "A"]);
    await viewer.locator('th.dimension:text-is("date")').click();
    await expect(dates.first()).toHaveText("2026-01-04T00:00:00");
    await expect(viewer.locator('th.dimension:text-is("date")')).toHaveAttribute("aria-sort", "descending");

    await viewer.locator('th.dimension:text-is("date")').dragTo(viewer.locator("tbody th").first());
    await viewer.locator('th.dimension:text-is("model")').dragTo(viewer.locator("th.placeholder"));
    const latencyByModel = viewer.locator("thead tr").last().locator("th.sortable");
    const lastColumn = viewer.locator("tbody tr td:last-of-type");
    await expect(latencyByModel).toHaveText(["B", "A"]);
    await expect(firstColumn).toHaveText(["\u2014", "\u2014", "\u2014", "8", "\u2014", "\u2014", "\u2014", "5"]);
    await latencyByModel.last().locator("button.sort").click();
    await expect(lastColumn).toHaveText(["30", "12", "10", "6", "4", "3", "2", "1"]);
    await latencyByModel.last().locator("button.sort").click();
    await expect(lastColumn).toHaveText(["1", "2", "3", "4", "6", "10", "12", "30"]);
    await latencyByModel.last().locator("button.sort").click();
    await expect(lastColumn).toHaveText(["30", "10", "6", "2", "12", "4", "3", "1"]);
});

test("Pivot table selects cells, rows, columns and zones, then copies them", async ({ page }) => {
    const dir = mkdtempSync(join(tmpdir(), "data-cube-select-"));
    try {
        execFileSync(join(repo, "test-dummy.sh"), [dir], { env: { ...process.env, PYTHON: python, OPEN: "0" } });
        await page.setContent(readFileSync(join(dir, "demo.html"), "utf8"));
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
    const viewer = page.frameLocator('iframe[title="Interactive data cube"]');
    await hideMemory(viewer);
    const cell = (r, c) => viewer.locator(`td[data-r="${r}"][data-c="${c}"]`);
    const chosen = viewer.locator("td.selected");
    const copy = () => viewer.locator("body").evaluate(() => {
        const event = new ClipboardEvent("copy", { clipboardData: new DataTransfer(), cancelable: true });
        document.dispatchEvent(event);
        return event.clipboardData.getData("text/plain");
    });

    await cell(0, 1).dragTo(cell(2, 2));
    await expect(chosen).toHaveText(["6", "10", "\u2014", "\u2014", "3", "4"]);
    expect(await copy()).toBe("6\t10\n\t\n3\t4");

    await viewer.locator("tbody tr").nth(2).locator("th").first().click();
    await expect(chosen).toHaveText(["1", "3", "4", "12"]);
    await viewer.locator("tbody tr").nth(3).locator("th").last().click({ modifiers: ["Shift"] });
    await expect(chosen).toHaveCount(8);

    const dates = viewer.locator("thead tr").last().locator("th.value");
    await dates.nth(3).click();
    await expect(chosen).toHaveText(["30", "\u2014", "12", "\u2014"]);
    await cell(0, 0).click({ modifiers: ["Control"] });
    expect(await copy()).toBe("2\t30\n\t\n\t12\n\t");

    await viewer.locator("th.corner").click();
    await expect(chosen).toHaveCount(16);
    await page.keyboard.press("Escape");
    await expect(chosen).toHaveCount(0);
    await cell(1, 0).click();
    await cell(3, 1).click({ modifiers: ["Shift"] });
    await expect(chosen).toHaveText(["8", "\u2014", "1", "3", "5", "\u2014"]);
});

function inlineViewer(snapshot) {
    const style = readFileSync(join(assets, "viewer.css"), "utf8");
    const script = readFileSync(join(assets, "viewer.js"), "utf8");
    return `<!doctype html><html><head><meta charset="utf-8"><style>${style}</style></head>
<body><main id="viewer"></main><script type="application/json" id="snapshot">${JSON.stringify(snapshot)}</script>
<script>${script}</script></body></html>`;
}

test("Reduction zone combines the shown values and Hide removes values", async ({ page }) => {
    const dir = mkdtempSync(join(tmpdir(), "data-cube-reduce-"));
    try {
        execFileSync(join(repo, "test-dummy.sh"), [dir], { env: { ...process.env, PYTHON: python, OPEN: "0" } });
        await page.setContent(readFileSync(join(dir, "demo.html"), "utf8"));
    } finally {
        rmSync(dir, { recursive: true, force: true });
    }
    const viewer = page.frameLocator('iframe[title="Interactive data cube"]');
    const zone = viewer.getByRole("group", { name: "Reduction" });
    const values = viewer.locator("tbody td");
    await expect(viewer.locator(".title")).toHaveText("latency, memory");
    await expect(viewer.locator("tbody tr").first().locator("td"))
        .toHaveText(["2", "100", "6", "110", "10", "120", "30", "130"]);

    await viewer.locator('th.dimension:text-is("date")').dragTo(zone);
    await expect(zone.locator(".chip")).toHaveText(["\u2211date"]);
    await expect(viewer.locator("thead th.measure-name")).toHaveText(["latency", "memory"]);
    await expect(values).toHaveText(["48", "460", "8", "90", "20", "860", "5", "180"]);

    await zone.locator(".chip").click({ button: "right" });
    await expect(viewer.getByRole("menuitemradio")).toHaveCount(5);
    await viewer.getByRole("menuitemradio", { name: /mean/ }).click();
    await expect(zone.locator(".chip")).toHaveText(["x\u0304date"]);
    await expect(values).toHaveText(["12", "115", "8", "90", "5", "215", "5", "180"]);

    await viewer.locator('.chip:text-is("memory")').dragTo(viewer.getByRole("group", { name: "Hide" }));
    await expect(viewer.locator(".title")).toHaveText("latency");
    await expect(values).toHaveText(["12", "8", "5", "5"]);
    await viewer.locator('.chip:text-is("memory")').dragTo(viewer.locator('.chip:text-is("latency")'));
    await expect(viewer.locator(".title")).toHaveText("memory, latency");
    await expect(values).toHaveText(["115", "12", "90", "8", "215", "5", "180", "5"]);

    await zone.locator(".chip").dragTo(viewer.locator("th.placeholder"));
    await expect(zone.locator(".chip")).toHaveCount(0);
    await expect(viewer.locator("tbody tr").first().locator("td"))
        .toHaveText(["100", "2", "110", "6", "120", "10", "130", "30"]);
});

test("Text values only allow minimum or maximum reductions", async ({ page }) => {
    const empty = { min: [], max: [], mean: [], median: [] };
    await page.setContent(inlineViewer({
        version: 1,
        dimensions: ["batch", "model"],
        measures: ["latency", "status"],
        rows: [[1, "A", 2, "ok"], [2, "A", 6, "fail"], [4, "A", 7, "ok"], [1, "B", 8, "ok"], [2, "B", null, null]],
        reductions: [empty, empty],
    }));
    const zone = page.getByRole("group", { name: "Reduction" });
    await page.locator('th.dimension:text-is("batch")').dragTo(zone);
    await expect(zone.locator(".chip")).toHaveText(["\u22C1batch"]);
    await expect(page.locator("tbody td")).toHaveText(["7", "ok", "8", "ok"]);
    await zone.locator(".chip").click({ button: "right" });
    await expect(page.getByRole("menuitemradio")).toHaveText(["\u22C0  minimum", "\u22C1  maximum"]);
    await page.getByRole("menuitemradio", { name: /minimum/ }).click();
    await expect(page.locator("tbody td")).toHaveText(["2", "fail", "8", "ok"]);

    await page.locator('.chip:text-is("status")').dragTo(page.getByRole("group", { name: "Hide" }));
    await expect(zone.locator(".chip")).toHaveText(["\u22C0batch"]);
    for (const [name, expected] of [["sum", ["15", "8"]], ["median", ["6", "8"]]]) {
        await zone.locator(".chip").click({ button: "right" });
        await expect(page.getByRole("menuitemradio")).toHaveCount(5);
        await page.getByRole("menuitemradio", { name: new RegExp(name) }).click();
        await expect(page.locator("tbody td")).toHaveText(expected);
    }
    await zone.locator(".chip").focus();
    await page.keyboard.press("Enter");
    await expect(zone.locator(".chip")).toHaveCount(0);
    await expect(page.locator("thead tr").last().locator("th.dimension")).toHaveText(["model", "batch"]);
    await expect(page.locator("tbody td")).toHaveText(["2", "6", "7", "8", "\u2014"]);
});

test("Sphinx builds the directive into an interactive, self-contained view", async ({ page }) => {
    const dir = mkdtempSync(join(tmpdir(), "data-cube-sphinx-"));
    try {
        writeFileSync(join(dir, "conf.py"), 'extensions = ["data_cube.sphinx_viewer"]\n');
        writeFileSync(join(dir, "index.rst"), "Viewer\n======\n\n.. cube-viewer:: viewer-demo.cube.json\n");
        copyFileSync(demo, join(dir, "viewer-demo.cube.json"));
        execFileSync(python, ["-m", "sphinx", "-qW", "-b", "html", dir, join(dir, "out")], { cwd: repo });
        await page.setContent(readFileSync(join(dir, "out", "index.html"), "utf8"));
        const viewer = page.frameLocator('iframe[title="Interactive data cube"]');
        await expect(viewer.locator("tbody tr").first().locator("td"))
            .toHaveText(["2", "100", "6", "110", "10", "120", "30", "130"]);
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
        await expect(page.locator(".title")).toHaveText(`latency, memory, ${name}`);
        await expect(page.locator("img")).toHaveCount(0);
        await expect(page.locator("tbody tr").first().locator("td"))
            .toHaveText(["2", "100", "100", "6", "110", "100", "10", "120", "100", "30", "130", "100"]);
        await page.goto(`${origin}/invalid`);
        await expect(page.getByRole("alert")).toContainText("invalid cube snapshot");
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
});

test("VS Code webview computes the reductions with the C++ addon", async ({ page }) => {
    const json = readFileSync(demo, "utf8");
    const cube = createCube(JSON.parse(json));
    const requests = [];
    // Stands for the extension host: messages go to the real addon, as in src/extension.ts.
    await page.exposeFunction("extensionHost", async ({ id, shown, steps }) => {
        requests.push(steps);
        try {
            return { type: "reduced", id, result: await cube.reduce(shown, steps) };
        } catch (error) {
            return { type: "reduced", id, error: error.message };
        }
    });
    await page.addInitScript(() => {
        globalThis.acquireVsCodeApi = () => ({
            postMessage: message => globalThis.extensionHost(message).then(reply => window.postMessage(reply, "*")),
        });
    });
    const files = {
        "/viewer.js": [join(assets, "viewer.js"), "text/javascript"],
        "/viewer.css": [join(assets, "viewer.css"), "text/css"],
        "/host.js": [join(repo, "vscode", "host.js"), "text/javascript"],
    };
    const server = createServer((request, response) => {
        const file = files[request.url];
        response.writeHead(200, { "Content-Type": file ? file[1] : "text/html" });
        response.end(file ? readFileSync(file[0]) : webviewHtml(json, "'self'", "/viewer.js", "/viewer.css", "/host.js"));
    });
    await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
    try {
        await page.goto(`http://127.0.0.1:${server.address().port}`);
        const zone = page.getByRole("group", { name: "Reduction" });
        await page.locator('th.dimension:text-is("date")').dragTo(zone);
        await expect(page.locator("tbody td")).toHaveText(["48", "460", "8", "90", "20", "860", "5", "180"]);
        await page.locator('th.dimension:text-is("device")').dragTo(zone);
        await zone.locator(".chip").last().click({ button: "right" });
        await page.getByRole("menuitemradio", { name: /maximum/ }).click();
        await expect(page.locator("tbody td")).toHaveText(["48", "860", "8", "180"]);
        expect(requests).toEqual([[[0, "sum"]], [[0, "sum"], [1, "sum"]], [[0, "sum"], [1, "max"]]]);
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
});

test("The TypeScript example application mounts the viewer and reduces with the C++ addon", async ({ page }) => {
    const { start } = require("../../examples/viewer_app/dist/server.js");
    const server = await start(demo);
    try {
        await page.goto(`http://127.0.0.1:${server.address().port}`);
        await expect(page.locator("tbody td").first()).toHaveText("2");
        await page.locator('th.dimension:text-is("date")').dragTo(page.getByRole("group", { name: "Reduction" }));
        await expect(page.locator("tbody td")).toHaveText(["48", "460", "8", "90", "20", "860", "5", "180"]);
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
});

test("Another application mounts several viewers and reduces with the C++ addon", async ({ page }) => {
    const { start } = require("../../examples/embed_viewer/server.cjs");
    const server = await start([demo, demo]);
    try {
        await page.goto(`http://127.0.0.1:${server.address().port}`);
        const [first, second] = [0, 1].map(i => page.locator("section").nth(i));
        await expect(second.locator("tbody td").first()).toHaveText("2");
        await first.locator('th.dimension:text-is("date")').dragTo(first.getByRole("group", { name: "Reduction" }));
        await expect(first.locator("tbody td")).toHaveText(["48", "460", "8", "90", "20", "860", "5", "180"]);
        await expect(second.getByRole("group", { name: "Reduction" }).locator(".chip")).toHaveCount(0);
        await expect(second.locator("tbody tr").first().locator("td").first()).toHaveText("2");

        await second.locator("tbody td").first().click();
        await first.locator("tbody td").first().click();
        const copied = await page.evaluate(() => {
            const data = new DataTransfer();
            document.dispatchEvent(new ClipboardEvent("copy", { clipboardData: data }));
            return data.getData("text/plain");
        });
        expect(copied).toBe("48");
        // Remounting replaces the previous viewer: its selection is gone and its handle no longer acts.
        const remounted = await page.evaluate(async () => {
            const root = document.querySelector("section div");
            const snapshot = await (await fetch("/cubes/0")).text();
            const old = DataCubeViewer.mount(root, snapshot);
            const current = DataCubeViewer.mount(root, snapshot);
            root.querySelector(".grid").focus();
            const data = new DataTransfer();
            document.dispatchEvent(new ClipboardEvent("copy", { clipboardData: data }));
            old.destroy();
            const kept = root.childElementCount > 0;
            current.destroy();
            return [data.getData("text/plain"), kept, root.childElementCount];
        });
        expect(remounted).toEqual(["", true, 0]);
    } finally {
        await new Promise(resolve => server.close(resolve));
    }
});
