// Mounts one viewer per snapshot listed by server.cjs; the server computes the reductions.
(async () => {
    "use strict";
    const json = async response => {
        const body = await response.json();
        if (!response.ok) throw new Error(body.error);
        return body;
    };
    const container = document.getElementById("cubes");
    const names = await json(await fetch("/cubes"));
    for (const [index, name] of names.entries()) {
        const section = document.createElement("section");
        section.setAttribute("aria-label", name);
        section.append(Object.assign(document.createElement("h2"), { textContent: name }));
        const root = section.appendChild(document.createElement("div"));
        container.append(section);
        const host = {
            reduce: async (shown, steps) => json(await fetch(`/cubes/${index}/reduce`, {
                method: "POST",
                headers: { "Content-Type": "application/json" },
                body: JSON.stringify({ shown, steps }),
            })),
        };
        DataCubeViewer.mount(root, await json(await fetch(`/cubes/${index}`)), { host });
    }
})();
