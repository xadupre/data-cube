/** Custom editor displaying `.cube.json` snapshots, reductions run in the C++ addon. */
import * as vscode from "vscode";
import { createCube, loadAddon, NativeCube, Snapshot, Step } from "./native";
import { webviewHtml } from "./webview";

interface ReduceMessage {
  type: "reduce";
  id: number;
  shown: number[];
  steps: Step[];
}

function isReduceMessage(message: unknown): message is ReduceMessage {
  const item = message as ReduceMessage;
  return item?.type === "reduce" && Number.isInteger(item.id) && Array.isArray(item.shown)
    && Array.isArray(item.steps);
}

export function activate(context: vscode.ExtensionContext): void {
  const assets = vscode.Uri.joinPath(context.extensionUri, "media");
  const output = vscode.window.createOutputChannel("Data Cube Viewer");
  context.subscriptions.push(output);
  let native = true;
  try {
    loadAddon();
  } catch (error) {
    native = false;
    output.appendLine(`The C++ addon cannot be loaded, the page computes the reductions: ${error}`);
  }

  const provider: vscode.CustomTextEditorProvider = {
    async resolveCustomTextEditor(document, panel) {
      const { webview } = panel;
      webview.options = { enableScripts: true, localResourceRoots: [assets] };
      const uri = (name: string) => webview.asWebviewUri(vscode.Uri.joinPath(assets, name)).toString();
      let cube: { version: number; value: Promise<NativeCube> } | undefined;
      const current = () => {
        if (cube?.version !== document.version) {
          const version = document.version;
          const value = (async () => createCube(JSON.parse(document.getText()) as Snapshot))();
          cube = { version, value };
        }
        return cube.value;
      };
      const render = () => {
        webview.html = webviewHtml(document.getText(), webview.cspSource, uri("viewer.js"),
          uri("viewer.css"), native ? uri("host.js") : undefined);
      };
      render();
      const messages = webview.onDidReceiveMessage(async (message: unknown) => {
        if (!isReduceMessage(message)) return;
        const { id, shown, steps } = message;
        try {
          const result = await (await current()).reduce(shown, steps);
          await webview.postMessage({ type: "reduced", id, result });
        } catch (error) {
          const text = error instanceof Error ? error.message : String(error);
          await webview.postMessage({ type: "reduced", id, error: text });
        }
      });
      const change = vscode.workspace.onDidChangeTextDocument(event => {
        if (event.document === document) render();
      });
      panel.onDidDispose(() => {
        change.dispose();
        messages.dispose();
      });
    },
  };
  context.subscriptions.push(vscode.window.registerCustomEditorProvider("dataCube.viewer", provider, {
    supportsMultipleEditorsPerDocument: true,
  }));
}
