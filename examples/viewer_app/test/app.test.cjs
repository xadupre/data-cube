const assert = require("node:assert/strict");
const { join } = require("node:path");
const test = require("node:test");
const { start } = require("../dist/server.js");

const demo = join(__dirname, "..", "..", "..", "docs", "viewer-demo.cube.json");

test("the server hands out the snapshot and reduces it with the C++ addon", async () => {
    const server = await start(demo);
    const base = `http://127.0.0.1:${server.address().port}`;
    try {
        const snapshot = await (await fetch(`${base}/snapshot`)).json();
        assert.deepEqual(snapshot.dimensions, ["date", "device", "model"]);
        const response = await fetch(`${base}/reduce`, {
            method: "POST",
            headers: { "Content-Type": "application/json" },
            body: JSON.stringify({ shown: [0], steps: [[0, "sum"]] }),
        });
        const result = await response.json();
        assert.deepEqual(result.values[0].cells, [48, 8, 20, 5]);
        const page = await (await fetch(`${base}/page.js`)).text();
        assert.match(page, /DataCubeViewer\.mount/);
        assert.equal((await fetch(`${base}/other`)).status, 404);
    } finally {
        await new Promise((resolve) => server.close(resolve));
    }
});
