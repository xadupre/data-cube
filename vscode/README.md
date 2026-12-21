# Data Cube Viewer for VS Code

Open `.cube.json` snapshots exported by `cube.viewer().to_json()` in the **Data Cube Viewer** editor. Move dimensions between axes and choose `min`, `max`, `mean` or `median` to reduce a dimension. The calculations are already in the snapshot; VS Code does not need a Python kernel. Use **Reopen Editor With → Text Editor** if you want to edit the JSON itself.

Build and install locally from this directory:

```sh
npx --yes @vscode/vsce@4.1.1 package
code --install-extension data-cube-viewer-0.1.1.vsix
```

From the repository root, run `./test-dummy.sh` and open `dist/viewer-demo/demo.cube.json` to try it.
