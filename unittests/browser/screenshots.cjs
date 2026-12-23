// Generates the pictures of docs/viewer.rst from the demo snapshot, so that they stay in sync
// with the viewer. Usage (after `npm run compile` in vscode/):
//   node screenshots.cjs [output-directory]     default: docs/_static/viewer
// Every picture exists in a -light and a -dark variant (the viewer follows prefers-color-scheme).
// The picture of examples/viewer_app needs `npm run bundle` in vscode/ and `npm run build` in
// examples/viewer_app.
const { mkdirSync, readFileSync } = require("node:fs");
const { createServer } = require("node:http");
const { join, resolve } = require("node:path");
const { chromium, expect } = require("@playwright/test");
const { webviewHtml } = require("../../vscode/dist/webview.js");
const { createCube } = require("../../vscode/dist/native.js");

const repo = resolve(__dirname, "../..");
const assets = join(repo, "data_cube", "_viewer_assets");
const json = readFileSync(join(repo, "docs", "viewer-demo.cube.json"), "utf8");
const out = resolve(process.argv[2] ?? join(repo, "docs", "_static", "viewer"));
mkdirSync(out, { recursive: true });

const files = {
    "/viewer.js": [join(assets, "viewer.js"), "text/javascript"],
    "/viewer.css": [join(assets, "viewer.css"), "text/css"],
    "/host.js": [join(repo, "vscode", "host.js"), "text/javascript"],
};
const themes = {
    light: `
    :root { --vscode-editor-background: #ffffff; --vscode-editor-foreground: #3b3b3b; }
    body { margin: 0; }
    .tab { background: #f3f3f3; color: #3b3b3b; font: 13px sans-serif; padding: 8px 14px; }
`,
    dark: `
    :root { --vscode-editor-background: #1e1e1e; --vscode-editor-foreground: #cccccc; }
    body { margin: 0; }
    .tab { background: #2d2d2d; color: #cccccc; font: 13px sans-serif; padding: 8px 14px; }
`,
};
let theme = themes.light;
let colorScheme = "light";
let suffix = "";
const server = createServer((request, response) => {
    if (request.url === "/theme.css") {
        response.writeHead(200, { "Content-Type": "text/css" });
        return response.end(theme);
    }
    const file = files[request.url];
    const host = request.url === "/vscode" ? "/host.js" : undefined;
    response.writeHead(200, { "Content-Type": file ? file[1] : "text/html" });
    response.end(file ? readFileSync(file[0]) : webviewHtml(json, "'self'", "/viewer.js", "/viewer.css", host));
});

async function open(browser, path, width = 760, height = 420) {
    const page = await browser.newPage({ viewport: { width, height }, colorScheme });
    await page.goto(`http://127.0.0.1:${server.address().port}${path}`);
    await page.locator("tbody td").first().waitFor();
    return page;
}

async function main() {
    await new Promise(resolve => server.listen(0, "127.0.0.1", resolve));
    const browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH });
    try {
      for (const scheme of ["light", "dark"]) {
        colorScheme = scheme;
        theme = themes[scheme];
        suffix = `-${scheme}`;
        // The pivot table with its title and the Reduction, Values and Hide zones.
        let page = await open(browser, "/");
        await page.screenshot({ path: join(out, `pivot${suffix}.png`) });

        // Dragging a dimension from the rows to the columns.
        await page.locator('th.dimension:text-is("model")').dragTo(page.locator('th.dimension:text-is("date")'));
        await page.locator("thead th.dimension").nth(1).waitFor();
        await page.screenshot({ path: join(out, `drag-dimension${suffix}.png`) });

        // A reduction with its symbol and the right-click menu.
        page = await open(browser, "/");
        const zone = page.getByRole("group", { name: "Reduction" });
        await page.locator('th.dimension:text-is("date")').dragTo(zone);
        await zone.locator(".chip").last().click({ button: "right" });
        await page.getByRole("menuitemradio", { name: /maximum/ }).waitFor();
        await page.screenshot({ path: join(out, `reduction-menu${suffix}.png`) });

        // A hidden value and a selected zone.
        page = await open(browser, "/");
        await page.locator('.chip:text-is("memory")').dragTo(page.getByRole("group", { name: "Hide" }));
        await page.locator("tbody td").first().click();
        await page.locator("tbody td").nth(2).click({ modifiers: ["Shift"] });
        await page.screenshot({ path: join(out, `hide-select${suffix}.png`) });

        // The webview of the VS Code extension, reducing with the C++ addon.
        const cube = createCube(JSON.parse(json));
        page = await browser.newPage({ viewport: { width: 760, height: 460 }, colorScheme });
        await page.exposeFunction("extensionHost", async ({ id, shown, steps }) =>
            ({ type: "reduced", id, result: await cube.reduce(shown, steps) }));
        await page.addInitScript(() => {
            globalThis.acquireVsCodeApi = () => ({
                postMessage: message => globalThis.extensionHost(message).then(reply => window.postMessage(reply, "*")),
            });
        });
        await page.goto(`http://127.0.0.1:${server.address().port}/vscode`);
        await page.evaluate(() => {
            document.head.append(Object.assign(document.createElement("link"), { rel: "stylesheet", href: "/theme.css" }));
            const tab = document.createElement("div");
            tab.className = "tab";
            tab.textContent = "viewer-demo.cube.json — Data Cube Viewer";
            document.body.prepend(tab);
        });
        await page.locator('th.dimension:text-is("date")').dragTo(page.getByRole("group", { name: "Reduction" }));
        // The addon answers asynchronously: the picture must show the reduced table.
        await expect(page.locator("tbody tr").first().locator("td")).toHaveText(["48", "460"]);
        await page.screenshot({ path: join(out, `vscode${suffix}.png`) });

        // The example application (examples/viewer_app), reducing on its server.
        const { start } = require("../../examples/viewer_app/dist/server.js");
        const app = await start(join(repo, "docs", "viewer-demo.cube.json"));
        try {
            page = await browser.newPage({ viewport: { width: 760, height: 460 }, colorScheme });
            await page.goto(`http://127.0.0.1:${app.address().port}/`);
            await page.locator("tbody td").first().waitFor();
            await page.locator('th.dimension:text-is("date")').dragTo(page.getByRole("group", { name: "Reduction" }));
            await expect(page.locator("tbody tr").first().locator("td")).toHaveText(["48", "460"]);
            await page.screenshot({ path: join(out, `app${suffix}.png`) });
        } finally {
            await new Promise(resolve => app.close(resolve));
        }
      }
    } finally {
        await browser.close();
        server.close();
    }
    console.log(out);
}

main();
