# Data Cube Viewer for VS Code

Open `.cube.json` snapshots exported by `cube.viewer().to_json()` in the **Data Cube Viewer** editor. Drag a dimension name between the row and column headers of the pivot table to move it, drag it into the Reduction zone to reduce the shown values over it (right-click it there to pick ∑, ⋀, ⋁, x̄ or x̃ for numeric values, ⋀ or ⋁ otherwise), drag values between the Values and Hide zones to show or hide them, click a dimension name to reverse its order, or click a column arrow to sort the rows. Select cells, rows, columns or zones with the mouse (Shift extends, Ctrl adds) and copy them with Ctrl+C. The data is already in the snapshot; VS Code does not need a Python kernel. The reductions run in the data-cube C++ core, compiled into a Node-API addon shipped with the extension. Use **Reopen Editor With → Text Editor** if you want to edit the JSON itself.

Build and install locally from this directory:

```sh
npx --yes @vscode/vsce@4.1.1 package
code --install-extension data-cube-viewer-0.1.1.vsix
```

From the repository root, run `./test-dummy.sh`: it packages and installs this extension, then opens `dist/viewer-demo/demo.cube.json` in VS Code. Set `OPEN=0` to only write the files.

## Build

The extension is written in TypeScript (`src/`) and its addon (`native/addon.cc`) links the C++ core of this repository with cmake-js. `npm ci && npm run compile` builds both into `dist/`, `npm test` also runs the addon tests, and `bash ../test-dummy.sh` packages, installs and opens the extension.
