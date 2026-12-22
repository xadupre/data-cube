// Mounts the viewer on the snapshot served by server.ts; the server computes the reductions.
import type { Host, Reduction, Snapshot, Step } from "./api";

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
