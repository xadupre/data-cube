const { copyFileSync, mkdirSync } = require("node:fs");
const { join } = require("node:path");

const root = join(__dirname, "..");
const assets = join(__dirname, "media");
mkdirSync(assets, { recursive: true });
for (const name of ["viewer.js", "viewer.css"]) {
    copyFileSync(join(root, "data_cube", "_viewer_assets", name), join(assets, name));
}
copyFileSync(join(__dirname, "host.js"), join(assets, "host.js"));
copyFileSync(join(root, "LICENSE"), join(__dirname, "LICENSE"));
