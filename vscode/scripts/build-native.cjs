const { spawnSync } = require("node:child_process");
const { availableParallelism } = require("node:os");
const { join } = require("node:path");

const cmakeJs = require.resolve("cmake-js/bin/cmake-js");
const result = spawnSync(process.execPath, [
    cmakeJs, "build", "--directory", join(__dirname, ".."), "--out", join(__dirname, "..", "build", "native"),
    "--parallel", String(availableParallelism()),
], { stdio: "inherit" });
if (result.error) throw result.error;
process.exit(result.status ?? 1);
