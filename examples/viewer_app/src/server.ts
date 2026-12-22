// Serves a page mounting the cube viewer on a snapshot exported by
// ``cube.viewer().to_json()``. The reductions are computed here with the C++ addon.
//
//   DATA_CUBE_VIEWER=path/to/data-cube-viewer node dist/server.js [snapshot.cube.json]
//
// The viewer directory is the data-cube-viewer-<platform> archive of a GitHub release or,
// in a checkout, vscode/build/data-cube-viewer (``npm run compile && npm run bundle`` in vscode/).
import { readFileSync } from "node:fs";
import { createServer, Server, ServerResponse } from "node:http";
import { join, resolve } from "node:path";
import type { Reduction, Snapshot, Step } from "./api";

const repo = resolve(__dirname, "../../..");
const viewer = resolve(process.env.DATA_CUBE_VIEWER ?? join(repo, "vscode", "build", "data-cube-viewer"));
const { createCube } = require(join(viewer, "native.js")) as {
  createCube(snapshot: Snapshot): { reduce(shown: number[], steps: Step[]): Promise<Reduction> };
};

const page = join(__dirname, "..", "index.html");
const files: Record<string, [string, string]> = {
  "/": [page, "text/html"],
  "/page.js": [join(__dirname, "page.js"), "text/javascript"],
  "/viewer.js": [join(viewer, "viewer.js"), "text/javascript"],
  "/viewer.css": [join(viewer, "viewer.css"), "text/css"],
};

function send(response: ServerResponse, status: number, body: unknown, type = "application/json"): void {
  response.writeHead(status, { "Content-Type": type });
  response.end(typeof body === "string" || Buffer.isBuffer(body) ? body : JSON.stringify(body));
}

/** Starts the server on *port* (0 picks a free one) for a snapshot file. */
export function start(path: string, port = 0): Promise<Server> {
  const text = readFileSync(path, "utf8");
  const cube = createCube(JSON.parse(text) as Snapshot);
  const server = createServer((request, response) => {
    const file = files[request.url ?? ""];
    if (file && request.method === "GET") return send(response, 200, readFileSync(file[0]), file[1]);
    if (request.url === "/snapshot" && request.method === "GET") return send(response, 200, text);
    if (request.url !== "/reduce" || request.method !== "POST") return send(response, 404, { error: "Not found." });
    let body = "";
    request.on("data", (chunk) => { body += chunk; });
    request.on("end", async () => {
      try {
        const { shown, steps } = JSON.parse(body) as { shown: number[]; steps: Step[] };
        send(response, 200, await cube.reduce(shown, steps));
      } catch (error) {
        send(response, 400, { error: (error as Error).message });
      }
    });
  });
  return new Promise((done) => server.listen(port, "127.0.0.1", () => done(server)));
}

if (require.main === module) {
  const path = process.argv[2] ?? join(repo, "docs", "viewer-demo.cube.json");
  start(path, 8000).then((server) => {
    console.log(`Open http://127.0.0.1:${(server.address() as { port: number }).port}`);
  });
}
