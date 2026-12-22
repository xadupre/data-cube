const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join, resolve } = require("node:path");
const test = require("node:test");
// DATA_CUBE_VIEWER tests the directory archived in the releases (see scripts/bundle.cjs).
const native = process.env.DATA_CUBE_VIEWER ? join(resolve(process.env.DATA_CUBE_VIEWER), "native.js") : "../dist/native.js";
const { createCube } = require(native);

const demo = JSON.parse(readFileSync(join(__dirname, "..", "..", "docs", "viewer-demo.cube.json"), "utf8"));
const cells = (snapshot, result, k) => {
    const item = result.values[k];
    const width = snapshot.dimensions.length;
    return item.cells ?? item.rows.map(row => snapshot.rows[row][width + k]);
};

test("the C++ addon combines the shown values over the reduced dimensions", async () => {
    const cube = createCube(demo);
    const date = demo.dimensions.indexOf("date");
    const sum = await cube.reduce([0, 1], [[date, "sum"]]);
    const width = demo.dimensions.length;
    const coords = sum.groups.map(row => demo.rows[row].slice(0, width).filter((_, d) => d !== date));
    const totals = Object.fromEntries(coords.map((c, g) => [c.join(","), [cells(demo, sum, 0)[g], cells(demo, sum, 1)[g]]]));
    assert.deepEqual(totals, { "cpu,A": [48, 460], "cpu,B": [8, 90], "gpu,A": [20, 860], "gpu,B": [5, 180] });

    const steps = [[date, "mean"], [demo.dimensions.indexOf("device"), "max"]];
    const chained = await cube.reduce([1], steps);
    assert.deepEqual(chained.groups.map(row => demo.rows[row][demo.dimensions.indexOf("model")]), ["A", "B"]);
    assert.deepEqual(chained.values[0].cells, [215, 180]);
});

test("minimum and maximum return the source rows, missing groups stay missing", async () => {
    const snapshot = {
        dimensions: ["batch", "model"],
        measures: ["status", "latency"],
        rows: [[1, "A", "ok", 2], [2, "A", "fail", ["infinity", "inf"]], [1, "B", null, null], [2, "B", null, null]],
    };
    const cube = createCube(snapshot);
    const result = await cube.reduce([0, 1], [[0, "max"]]);
    assert.deepEqual(result.values[0].rows.map(row => snapshot.rows[row][2]), ["ok", null]);
    assert.deepEqual(result.values[1].rows.map(row => snapshot.rows[row][3]), [["infinity", "inf"], null]);
    const sum = await cube.reduce([1], [[0, "sum"]]);
    assert.deepEqual(sum.values[0].cells, [["infinity", "inf"], null]);
    await assert.rejects(cube.reduce([0], [[0, "sum"]]), /minimum and maximum/);
    assert.throws(() => cube.reduce([5], []), /Invalid measure index/);
});
