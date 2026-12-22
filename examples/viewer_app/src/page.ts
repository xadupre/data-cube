// Mounts the viewer on the snapshot served by server.ts; the server computes the reductions.
// The page loads this file as a plain script: a top-level import would make tsc emit a
// CommonJS module, which browsers cannot run.
type Host = import("./api").Host;
type Reduction = import("./api").Reduction;
type Snapshot = import("./api").Snapshot;
type Step = import("./api").Step;

declare const DataCubeViewer: {
  mount(element: HTMLElement, snapshot: Snapshot, options: { host: Host }): { destroy(): void };
};

async function json<T>(response: Response): Promise<T> {
  const body = await response.json();
  if (!response.ok) throw new Error(body.error);
  return body as T;
}

const host: Host = {
  reduce: async (shown: number[], steps: Step[]) =>
    json<Reduction>(await fetch("/reduce", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ shown, steps }),
    })),
};

(async () => {
  const snapshot = await json<Snapshot>(await fetch("/snapshot"));
  DataCubeViewer.mount(document.getElementById("viewer")!, snapshot, { host });
})();
