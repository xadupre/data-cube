(() => {
    "use strict";

    const root = document.getElementById("viewer");
    const reducers = ["min", "max", "mean", "median"];
    const axisNames = ["Rows", "Columns"];
    const pageSizes = [50, 30];
    const collator = new Intl.Collator(undefined, { numeric: true });
    const key = JSON.stringify;

    function element(tag, parent, text) {
        const node = document.createElement(tag);
        if (text !== undefined) node.textContent = text;
        parent.append(node);
        return node;
    }

    function label(value, missing = "(missing)") {
        return value === null ? missing : String(Array.isArray(value) ? value[1] : value);
    }

    function validate(snapshot) {
        const isNames = names => Array.isArray(names) && names.every(name => typeof name === "string")
            && new Set(names).size === names.length;
        const isCell = cell => cell === null || ["boolean", "number", "string"].includes(typeof cell)
            || (Array.isArray(cell) && cell.length === 2
                && ["integer", "temporal", "infinity"].includes(cell[0]) && typeof cell[1] === "string");
        const isRows = (rows, width) => Array.isArray(rows)
            && rows.every(row => Array.isArray(row) && row.length === width && row.every(isCell));
        if (snapshot?.version !== 1 || !isNames(snapshot.dimensions) || !isNames(snapshot.measures)
            || !snapshot.measures.length || !Array.isArray(snapshot.reductions)
            || snapshot.reductions.length !== snapshot.dimensions.length) {
            throw new Error("Unsupported or invalid cube snapshot.");
        }
        const width = snapshot.dimensions.length + snapshot.measures.length;
        if (!isRows(snapshot.rows, width)
            || !snapshot.reductions.every(item => reducers.every(op => isRows(item?.[op], width - 1)))) {
            throw new Error("Invalid rows or reductions in the cube snapshot.");
        }
        return snapshot;
    }

    function select(parent, name, options) {
        const control = element("label", parent, `${name} `);
        const input = element("select", control);
        for (const [value, text] of options) {
            element("option", input, text).value = value;
        }
        return input;
    }

    function button(parent, text, action, title = text) {
        const control = element("button", parent, text);
        control.type = "button";
        control.title = title;
        control.setAttribute("aria-label", title);
        control.addEventListener("click", action);
        return control;
    }

    function sortedTuples(tuples) {
        return [...tuples.values()].sort((a, b) => {
            for (let i = 0; i < a.length; i++) {
                const ak = key(a[i]);
                const bk = key(b[i]);
                if (ak === bk) continue;
                const order = collator.compare(label(a[i]), label(b[i]));
                return order || (ak < bk ? -1 : 1);
            }
            return 0;
        });
    }

    function project(rows, axes, measure) {
        const tuples = [new Map(), new Map()];
        const cells = new Map();
        for (const row of rows) {
            const pair = axes.map(axis => axis.map(index => row[index]));
            const keys = pair.map(tuple => key(tuple));
            keys.forEach((value, i) => tuples[i].set(value, pair[i]));
            if (!cells.has(keys[0])) cells.set(keys[0], new Map());
            cells.get(keys[0]).set(keys[1], row[measure]);
        }
        return { tuples: tuples.map(sortedTuples), cells };
    }

    function mount({ dimensions, measures, rows, reductions }) {
        const axes = [dimensions.map((_, i) => i).slice(1), dimensions.length ? [0] : []];
        const pages = [0, 0];
        let drag = null;
        const controls = element("div", root);
        controls.className = "controls";
        const measure = select(controls, "Measure", measures.map((name, i) => [i, name]));
        const reduced = select(controls, "Reduce dimension", [
            [-1, "None"], ...dimensions.map((name, i) => [i, name]),
        ]);
        const reducer = select(controls, "Operation", reducers.map(op => [op, op]));
        reducer.value = "mean";
        const axisBar = element("div", root);
        axisBar.className = "axes";
        const dropZones = axisNames.map(name => {
            const zone = element("fieldset", axisBar);
            zone.className = "axis";
            element("legend", zone, name);
            return [zone, element("div", zone)];
        });
        const pagination = element("div", root);
        pagination.className = "controls";
        const grid = element("div", root);
        grid.className = "grid";
        grid.tabIndex = 0;
        grid.setAttribute("role", "region");
        grid.setAttribute("aria-label", "Pivot grid");

        function move(dimension, targetAxis, before) {
            if (dimension === before) return;
            const source = axes.find(axis => axis.includes(dimension));
            source.splice(source.indexOf(dimension), 1);
            const dest = axes[targetAxis];
            dest.splice(before === undefined ? dest.length : dest.indexOf(before), 0, dimension);
            update();
            dropZones[targetAxis][1].querySelector(`[data-dimension="${dimension}"] button`)?.focus();
        }

        function droppable(target, axis, before) {
            target.addEventListener("dragover", event => {
                if (drag === null) return;
                event.preventDefault();
                event.stopPropagation();
                event.dataTransfer.dropEffect = "move";
            });
            target.addEventListener("drop", event => {
                if (drag === null) return;
                event.preventDefault();
                event.stopPropagation();
                const dimension = drag;
                drag = null;
                move(dimension, axis, before);
            });
        }

        dropZones.forEach(([zone], i) => droppable(zone, i));

        function renderAxes(visible) {
            dropZones.forEach(([, chips], i) => {
                chips.replaceChildren();
                if (!visible[i].length) element("span", chips, "Drop a dimension here");
                visible[i].forEach((dimension, position) => {
                    const name = dimensions[dimension];
                    const chip = element("span", chips);
                    chip.className = "chip";
                    chip.dataset.dimension = dimension;
                    chip.draggable = true;
                    element("span", chip, name);
                    chip.addEventListener("dragstart", event => {
                        drag = dimension;
                        event.dataTransfer.setData("text/plain", name);
                        event.dataTransfer.effectAllowed = "move";
                    });
                    chip.addEventListener("dragend", () => { drag = null; });
                    droppable(chip, i, dimension);
                    button(chip, i ? "To rows" : "To columns", () => move(dimension, 1 - i),
                        `Move ${name} to ${axisNames[1 - i].toLowerCase()}`);
                    if (position) {
                        button(chip, "Earlier", () => move(dimension, i, visible[i][position - 1]),
                            `Move ${name} earlier`);
                    }
                    if (position < visible[i].length - 1) {
                        button(chip, "Later", () => move(dimension, i, visible[i][position + 2]),
                            `Move ${name} later`);
                    }
                });
            });
        }

        function updateGrid() {
            const reduction = Number(reduced.value);
            const active = axes.map(axis => axis.filter(i => i !== reduction));
            const index = Number(measure.value);
            const records = reduction < 0 ? rows : reductions[reduction][reducer.value];
            const coords = active.map(axis => axis.map(i => reduction >= 0 && i > reduction ? i - 1 : i));
            const result = project(records, coords, dimensions.length - Number(reduction >= 0) + index);
            const caption = reduction < 0 ? measures[index]
                : `${reducer.value}(${measures[index]}) over ${dimensions[reduction]}`;
            renderGrid(result, active, caption);
        }

        function renderGrid(result, active, caption) {
            const { tuples, cells } = result;
            const view = tuples.map((values, i) => values.slice(
                pages[i] * pageSizes[i], (pages[i] + 1) * pageSizes[i],
            ));

            pagination.replaceChildren();
            grid.replaceChildren();
            const table = element("table", grid);
            element("caption", table, caption);
            if (!cells.size) {
                element("p", grid, "No cube rows to display.");
                return;
            }
            for (let i = 0; i < axes.length; i++) {
                if (tuples[i].length <= pageSizes[i]) continue;
                const pager = element("span", pagination);
                pager.dataset.axis = i;
                const start = pages[i] * pageSizes[i] + 1;
                element("span", pager, `${axisNames[i]} ${start}-${start + view[i].length - 1} of ${tuples[i].length} `);
                for (const [j, text] of ["Previous", "Next"].entries()) {
                    button(pager, `${text} ${axisNames[i].toLowerCase()}`, () => {
                        pages[i] += j ? 1 : -1;
                        renderGrid(result, active, caption);
                        const nextPager = pagination.querySelector(`[data-axis="${i}"]`);
                        const nextButton = nextPager.querySelectorAll("button")[j];
                        (nextButton.disabled ? nextPager.querySelector("button:enabled") : nextButton).focus();
                    }).disabled = j ? start + view[i].length > tuples[i].length : start === 1;
                }
            }

            const head = element("thead", table);
            const rowHead = active[0].length ? active[0].map(i => dimensions[i]) : ["Rows"];
            for (let level = 0; level < Math.max(1, active[1].length); level++) {
                const row = element("tr", head);
                if (level === 0) {
                    rowHead.forEach(name => {
                        const th = element("th", row, name);
                        th.scope = "col";
                        th.rowSpan = Math.max(1, active[1].length);
                    });
                }
                if (!active[1].length) {
                    element("th", row, "Value").scope = "col";
                    continue;
                }
                for (let i = 0; i < view[1].length;) {
                    const prefix = key(view[1][i].slice(0, level + 1));
                    let end = i + 1;
                    while (end < view[1].length && key(view[1][end].slice(0, level + 1)) === prefix) end++;
                    const th = element("th", row, `${dimensions[active[1][level]]}: ${label(view[1][i][level])}`);
                    th.colSpan = end - i;
                    if (th.colSpan === 1) th.scope = "col";
                    i = end;
                }
            }
            const body = element("tbody", table);
            for (const r of view[0]) {
                const row = element("tr", body);
                (r.length ? r : ["All"]).forEach(value => { element("th", row, label(value)).scope = "row"; });
                const values = cells.get(key(r));
                for (const c of view[1]) element("td", row, label(values.get(key(c)) ?? null, "\u2014"));
            }
        }

        function update() {
            pages.fill(0);
            const dimension = Number(reduced.value);
            reducer.disabled = dimension < 0;
            renderAxes(axes.map(axis => axis.filter(i => i !== dimension)));
            updateGrid();
        }

        measure.addEventListener("change", updateGrid);
        reducer.addEventListener("change", updateGrid);
        reduced.addEventListener("change", update);
        update();
    }

    try {
        mount(validate(JSON.parse(document.getElementById("snapshot").textContent)));
    } catch (error) {
        root.replaceChildren();
        element("p", root, `Cannot display the cube: ${error.message}`).setAttribute("role", "alert");
    }
})();
