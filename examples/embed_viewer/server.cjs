// Embeds the cube viewer in another application: a Node server computes the reductions
// with the C++ addon and a page mounts one viewer per snapshot. Nothing is compiled: the
// viewer and the addon come from the data-cube-viewer-<platform> archive of a GitHub release.
//
//   DATA_CUBE_VIEWER=path/to/data-cube-viewer node server.cjs [snapshot.cube.json ...]
//
// Inside the repository, `npm run compile && npm run bundle` in vscode/ builds the same
// directory in vscode/build/data-cube-viewer, the default location.
const { readFileSync } = require("node:fs");
const { createServer } = require("node:http");
const { basename, join, resolve } = require("node:path");

const repo = resolve(__dirname, "../..");
const viewer = resolve(process.env.DATA_CUBE_VIEWER ?? join(repo, "vscode", "build", "data-cube-viewer"));
const { createCube } = require(join(viewer, "native.js"));
const files = {
    "/": [join(__dirname, "index.html"), "text/html"],
    "/page.js": [join(__dirname, "page.js"), "text/javascript"],
    "/viewer.js": [join(viewer, "viewer.js"), "text/javascript"],
    "/viewer.css": [join(viewer, "viewer.css"), "text/css"],
};

function send(response, status, body, type = "application/json") {
    response.writeHead(status, { "Content-Type": type });
    response.end(typeof body === "string" || Buffer.isBuffer(body) ? body : JSON.stringify(body));
}

/** Starts the server on *port* (0 picks a free one) for the given snapshot files. */
function start(paths, port = 0) {
    const cubes = paths.map(path => {
        const text = readFileSync(path, "utf8");
        return { name: basename(path, ".cube.json"), text, cube: createCube(JSON.parse(text)) };
    });
    const server = createServer((request, response) => {
        const file = files[request.url];
        if (file && request.method === "GET") return send(response, 200, readFileSync(file[0]), file[1]);
        if (request.url === "/cubes") return send(response, 200, cubes.map(({ name }) => name));
        const match = /^\/cubes\/(\d+)(\/reduce)?$/.exec(request.url);
        const item = match && cubes[Number(match[1])];
        if (!item) return send(response, 404, { error: "Not found." });
        if (!match[2]) return send(response, 200, item.text);
        let body = "";
        request.on("data", chunk => { body += chunk; });
        request.on("end", async () => {
            try {
                const { shown, steps } = JSON.parse(body);
                send(response, 200, await item.cube.reduce(shown, steps));
            } catch (error) {
                send(response, 400, { error: error.message });
            }
        });
    });
    return new Promise(done => server.listen(port, "127.0.0.1", () => done(server)));
}

module.exports = { start };

if (require.main === module) {
    const paths = process.argv.slice(2);
    start(paths.length ? paths : [join(repo, "docs", "viewer-demo.cube.json")], 8000).then(server => {
        console.log(`Open http://127.0.0.1:${server.address().port}`);
    });
}
