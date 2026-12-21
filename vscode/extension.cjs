const vscode = require("vscode");
const { webviewHtml } = require("./webview.cjs");

function activate(context) {
    const assets = vscode.Uri.joinPath(context.extensionUri, "media");
    const provider = {
        async resolveCustomTextEditor(document, panel) {
            const { webview } = panel;
            webview.options = { enableScripts: true, localResourceRoots: [assets] };
            const uri = name => webview.asWebviewUri(vscode.Uri.joinPath(assets, name)).toString();
            const render = () => {
                webview.html = webviewHtml(document.getText(), webview.cspSource, uri("viewer.js"), uri("viewer.css"));
            };
            render();
            const change = vscode.workspace.onDidChangeTextDocument(event => {
                if (event.document === document) render();
            });
            panel.onDidDispose(() => change.dispose());
        },
    };
    context.subscriptions.push(vscode.window.registerCustomEditorProvider("dataCube.viewer", provider, {
        supportsMultipleEditorsPerDocument: true,
    }));
}

module.exports = { activate };
