// Assembles the viewer and the compiled addon into build/data-cube-viewer, the directory
// archived in the GitHub releases. Run `npm run compile` first.
const { copyFileSync, mkdirSync, rmSync, writeFileSync } = require("node:fs");
const { join } = require("node:path");

const vscode = join(__dirname, "..");
const root = join(vscode, "..");
const out = process.argv[2] ?? join(vscode, "build", "data-cube-viewer");
const files = [
    [join(root, "data_cube", "_viewer_assets", "viewer.js"), "viewer.js"],
    [join(root, "data_cube", "_viewer_assets", "viewer.css"), "viewer.css"],
    [join(vscode, "dist", "native.js"), "native.js"],
    [join(vscode, "dist", "native.d.ts"), "native.d.ts"],
    [join(vscode, "dist", "native", "data_cube_viewer.node"), join("native", "data_cube_viewer.node")],
    [join(root, "LICENSE"), "LICENSE"],
];
rmSync(out, { recursive: true, force: true });
mkdirSync(join(out, "native"), { recursive: true });
for (const [source, target] of files) copyFileSync(source, join(out, target));
// native.js is CommonJS, even when the directory is extracted inside an ES module package.
writeFileSync(join(out, "package.json"), `${JSON.stringify({ type: "commonjs" }, null, 2)}\n`);
console.log(out);
