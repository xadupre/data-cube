// Runs in the webview: forwards the reductions requested by viewer.js to the extension.
(() => {
    "use strict";
    const vscode = acquireVsCodeApi();
    const pending = new Map();
    let next = 0;
    window.addEventListener("message", ({ data }) => {
        const request = data?.type === "reduced" && pending.get(data.id);
        if (!request) return;
        pending.delete(data.id);
        if (data.error !== undefined) request.reject(new Error(data.error));
        else request.resolve(data.result);
    });
    globalThis.dataCubeHost = {
        reduce(shown, steps) {
            const id = ++next;
            return new Promise((resolve, reject) => {
                pending.set(id, { resolve, reject });
                vscode.postMessage({ type: "reduce", id, shown, steps });
            });
        },
    };
})();
