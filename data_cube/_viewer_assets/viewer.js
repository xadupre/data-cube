(() => {
    "use strict";

    const reducers = ["min", "max", "mean", "median"];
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

    function sortable(cell) {
        if (Array.isArray(cell)) {
            if (cell[0] === "integer") return Number(cell[1]);
            if (cell[0] === "infinity") return cell[1].startsWith("-") ? -Infinity : Infinity;
            return cell[1];
        }
        return typeof cell === "boolean" ? Number(cell) : cell;
    }

    // Missing values always come last, whatever the direction.
    function compareCells(a, b, direction = 1) {
        if (a === null || b === null) return a === b ? 0 : a === null ? 1 : -1;
        const [x, y] = [sortable(a), sortable(b)];
        const order = typeof x === "number" && typeof y === "number"
            ? (x > y) - (x < y) : collator.compare(String(x), String(y));
        return direction * (order || (key(a) < key(b) ? -1 : key(a) > key(b) ? 1 : 0));
    }

    const operations = {
        sum: ["\u2211", "sum"],
        min: ["\u22C0", "minimum"],
        max: ["\u22C1", "maximum"],
        mean: ["x\u0304", "mean"],
        median: ["x\u0303", "median"],
    };

    function isNumeric(cell) {
        return typeof cell === "number" || (Array.isArray(cell) && cell[0] !== "temporal");
    }

    function numericCell(value) {
        if (Number.isNaN(value)) return null;
        return Number.isFinite(value) ? value : ["infinity", value > 0 ? "inf" : "-inf"];
    }

    function aggregate(values, operation) {
        const present = values.filter(value => value !== null);
        if (!present.length) return null;
        if (operation === "min" || operation === "max") {
            const direction = operation === "min" ? 1 : -1;
            return present.reduce((best, value) => (compareCells(value, best, direction) < 0 ? value : best));
        }
        const numbers = present.map(sortable);
        if (operation === "median") {
            numbers.sort((a, b) => a - b);
            const middle = numbers.length >> 1;
            return numericCell(numbers.length % 2 ? numbers[middle] : (numbers[middle - 1] + numbers[middle]) / 2);
        }
        const total = numbers.reduce((a, b) => a + b, 0);
        return numericCell(operation === "mean" ? total / numbers.length : total);
    }

    // Reduces the dimensions in order; each step groups by every remaining coordinate
    // and combines every shown measure separately.
    function reduce(rows, width, shown, steps) {
        let records = rows.map(row => [...row.slice(0, width), ...shown.map(m => row[width + m])]);
        for (const [dimension, operation] of steps) {
            const groups = new Map();
            for (const record of records) {
                const coords = record.slice(0, width);
                coords[dimension] = null;
                const id = key(coords);
                if (!groups.has(id)) groups.set(id, [coords, shown.map(() => [])]);
                groups.get(id)[1].forEach((values, k) => values.push(record[width + k]));
            }
            records = [...groups.values()].map(([coords, values]) => [
                ...coords, ...values.map(items => aggregate(items, operation)),
            ]);
        }
        return records;
    }

    // Rebuilds the records from the host result: the source row of every group gives
    // the coordinates, minimum and maximum also refer to source rows.
    function fromHost(result, rows, width, shown, reduced) {
        return result.groups.map((first, g) => {
            const coords = rows[first].slice(0, width);
            for (const dimension of reduced) coords[dimension] = null;
            return [...coords, ...result.values.map((item, k) => (item.rows
                ? rows[item.rows[g]][width + shown[k]] : item.cells[g]))];
        });
    }

    function sortedTuples(tuples, directions) {
        return [...tuples.values()].sort((a, b) => {
            for (let i = 0; i < a.length; i++) {
                const order = compareCells(a[i], b[i], directions[i]);
                if (order) return order;
            }
            return 0;
        });
    }

    function project(records, axes, width, directions) {
        const tuples = [new Map(), new Map()];
        const cells = new Map();
        for (const record of records) {
            const pair = axes.map(axis => axis.map(index => record[index]));
            const keys = pair.map(tuple => key(tuple));
            keys.forEach((value, i) => tuples[i].set(value, pair[i]));
            if (!cells.has(keys[0])) cells.set(keys[0], new Map());
            cells.get(keys[0]).set(keys[1], record.slice(width));
        }
        return {
            tuples: tuples.map((values, i) => sortedTuples(values, axes[i].map(d => directions.get(d) ?? 1))),
            cells,
        };
    }

    function build(root, { dimensions, measures, rows }, host, signal) {
        const width = dimensions.length;
        const axes = [dimensions.map((_, i) => i).slice(1), width ? [0] : [], []];
        const lists = { shown: measures.map((_, i) => i), hidden: [] };
        const numericMeasures = measures.map((_, m) => rows.every(row => row[width + m] === null
            || isNumeric(row[width + m])));
        const chosen = new Map();
        const directions = new Map();
        const pages = [0, 0];
        let rowOrder = null;
        let drag = null;
        const results = new Map();
        let wanted = null;

        // Returns the reduced records, or null while the host computes them.
        function records(shown, steps) {
            wanted = host && steps.length ? key([shown, steps]) : null;
            if (!wanted) return reduce(rows, width, shown, steps);
            const id = wanted;
            if (results.has(id)) return results.get(id);
            if (results.size > 16) results.clear();
            results.set(id, null);
            host.reduce(shown, steps).then(
                result => fromHost(result, rows, width, shown, steps.map(([dimension]) => dimension)),
                error => error,
            ).then(value => {
                results.set(id, value);
                if (wanted === id && !signal.aborted) render();
            });
            return null;
        }

        const allowed = () => (lists.shown.every(m => numericMeasures[m])
            ? ["sum", "min", "max", "mean", "median"] : ["min", "max"]);
        const operationOf = dimension => {
            const options = allowed();
            const value = chosen.get(dimension);
            return options.includes(value) ? value : options.includes("sum") ? "sum" : "max";
        };

        element("p", root, "Drag a dimension name between the row and column headers to pivot the table, "
            + "or into Reduction to reduce the values over it (right-click it there to change the reduction). "
            + "Drag values between Values and Hide to show or hide them. "
            + "Click a dimension name to reverse its order, or a column arrow to sort the rows. "
            + "Click or drag over cells and headers to select them (Shift extends, Ctrl adds), "
            + "then Ctrl+C copies the selection.")
            .className = "hint";
        const title = element("div", root);
        title.className = "title";
        const zones = element("div", root);
        zones.className = "zones";
        const zone = (name, empty) => {
            const box = element("div", zones);
            box.className = "zone";
            box.setAttribute("role", "group");
            box.setAttribute("aria-label", name);
            element("span", box, name).className = "zone-label";
            const items = element("span", box);
            items.className = "items";
            return { box, items, empty };
        };
        const reductionZone = zone("Reduction", "Drop a dimension here to reduce it");
        const valuesZone = zone("Values", "Drop a value here to show it");
        const hideZone = zone("Hide", "Drop a value here to hide it");
        const menu = element("div", root);
        menu.className = "menu";
        menu.setAttribute("role", "menu");
        menu.hidden = true;
        const pagination = element("div", root);
        pagination.className = "pager";
        const grid = element("div", root);
        grid.className = "grid";
        grid.tabIndex = 0;
        grid.setAttribute("role", "region");
        grid.setAttribute("aria-label", "Pivot table");

        function focusItem(kind, index) {
            root.querySelector(`[data-${kind}="${index}"]`)?.focus();
        }

        function move(dimension, axis, before) {
            if (dimension === before) return;
            const source = axes.find(item => item.includes(dimension));
            source.splice(source.indexOf(dimension), 1);
            const dest = axes[axis];
            dest.splice(before === undefined ? dest.length : dest.indexOf(before), 0, dimension);
            pages.fill(0);
            rowOrder = null;
            render();
            focusItem("dimension", dimension);
        }

        function moveMeasure(measure, list, before) {
            if (measure === before) return;
            for (const items of Object.values(lists)) {
                if (items.includes(measure)) items.splice(items.indexOf(measure), 1);
            }
            const dest = lists[list];
            dest.splice(before === undefined ? dest.length : dest.indexOf(before), 0, measure);
            rowOrder = null;
            render();
            focusItem("measure", measure);
        }

        function dropTarget(target, kind, action) {
            target.addEventListener("dragover", event => {
                if (drag?.kind !== kind) return;
                event.preventDefault();
                event.dataTransfer.dropEffect = "move";
                target.classList.add("drop");
            });
            target.addEventListener("dragleave", () => target.classList.remove("drop"));
            target.addEventListener("drop", event => {
                if (drag?.kind !== kind) return;
                event.preventDefault();
                const { index } = drag;
                drag = null;
                action(index);
            });
        }

        const dimensionTarget = (node, axis, before) => dropTarget(node, "dimension",
            dimension => move(dimension, axis, before));
        const measureTarget = (node, list, before) => dropTarget(node, "measure",
            measure => moveMeasure(measure, list, before));

        function draggable(node, kind, index, name) {
            node.classList.add(kind);
            node.dataset[kind] = index;
            node.draggable = true;
            node.tabIndex = 0;
            node.addEventListener("dragstart", event => {
                drag = { kind, index };
                event.dataTransfer.setData("text/plain", name);
                event.dataTransfer.effectAllowed = "move";
            });
            node.addEventListener("dragend", () => {
                drag = null;
                root.querySelectorAll(".drop").forEach(item => item.classList.remove("drop"));
            });
        }

        function dimensionNode(node, dimension, axis) {
            draggable(node, "dimension", dimension, dimensions[dimension]);
            node.addEventListener("keydown", event => {
                if (event.key.toLowerCase() === "r" && axis !== 2) move(dimension, 2);
                else if (event.key === "Enter" || event.key === " ") move(dimension, axis === 2 ? 0 : 1 - axis);
                else return;
                event.preventDefault();
            });
            dimensionTarget(node, axis, dimension);
        }

        function dimensionHeader(row, dimension, axis) {
            const name = dimensions[dimension];
            const th = element("th", row, name);
            dimensionNode(th, dimension, axis);
            th.title = `Click to reverse the order of ${name}. Drag it to the ${axis ? "row" : "column"} headers `
                + "or to Reduction, or press Enter (R reduces it)";
            th.setAttribute("aria-label", `${name} (${axis ? "column" : "row"} dimension)`);
            th.setAttribute("aria-sort", directions.get(dimension) === -1 ? "descending" : "ascending");
            th.addEventListener("click", () => {
                directions.set(dimension, -(directions.get(dimension) ?? 1));
                pages.fill(0);
                render();
                focusItem("dimension", dimension);
            });
            return th;
        }

        function closeMenu() {
            if (menu.hidden) return;
            menu.hidden = true;
            menu.replaceChildren();
        }

        function openMenu(dimension, x, y) {
            menu.replaceChildren();
            for (const operation of allowed()) {
                const [symbol, name] = operations[operation];
                const item = element("button", menu, `${symbol}  ${name}`);
                item.type = "button";
                item.setAttribute("role", "menuitemradio");
                item.setAttribute("aria-checked", operation === operationOf(dimension));
                item.addEventListener("click", () => {
                    chosen.set(dimension, operation);
                    closeMenu();
                    render();
                    focusItem("dimension", dimension);
                });
            }
            menu.hidden = false;
            menu.style.left = `${x + 4}px`;
            menu.style.top = `${y + 4}px`;
            menu.querySelector('[aria-checked="true"]')?.focus();
        }

        menu.addEventListener("keydown", event => {
            const items = [...menu.querySelectorAll("button")];
            const index = items.indexOf(document.activeElement);
            if (event.key === "Escape") closeMenu();
            else if (event.key === "ArrowDown") items[(index + 1) % items.length].focus();
            else if (event.key === "ArrowUp") items[(index - 1 + items.length) % items.length].focus();
            else return;
            event.preventDefault();
        });
        document.addEventListener("mousedown", event => {
            if (!menu.contains(event.target)) closeMenu();
        }, { signal });

        dimensionTarget(reductionZone.box, 2);
        measureTarget(valuesZone.box, "shown");
        measureTarget(hideZone.box, "hidden");

        function renderZones() {
            for (const { items, empty } of [reductionZone, valuesZone, hideZone]) items.replaceChildren();
            for (const dimension of axes[2]) {
                const name = dimensions[dimension];
                const [symbol, description] = operations[operationOf(dimension)];
                const chip = element("span", reductionZone.items);
                dimensionNode(chip, dimension, 2);
                chip.classList.add("chip");
                chip.dataset.operation = operationOf(dimension);
                element("span", chip, symbol).className = "symbol";
                element("span", chip, name);
                chip.title = `${description} of the values over ${name}. Right-click to change the reduction; `
                    + "drag it back to the rows or columns to restore it";
                chip.setAttribute("aria-label", `${name} reduced by ${description}`);
                chip.setAttribute("aria-haspopup", "menu");
                chip.addEventListener("contextmenu", event => {
                    event.preventDefault();
                    const box = chip.getBoundingClientRect();
                    openMenu(dimension, event.clientX || box.left, event.clientY || box.bottom);
                });
            }
            for (const [list, target] of [["shown", valuesZone], ["hidden", hideZone]]) {
                for (const measure of lists[list]) {
                    const chip = element("span", target.items, measures[measure]);
                    draggable(chip, "measure", measure, measures[measure]);
                    chip.classList.add("chip");
                    chip.title = `Drag ${measures[measure]} to ${list === "shown" ? "Hide" : "Values"}, or press Enter`;
                    chip.addEventListener("keydown", event => {
                        if (event.key !== "Enter" && event.key !== " ") return;
                        event.preventDefault();
                        moveMeasure(measure, list === "shown" ? "hidden" : "shown");
                    });
                    measureTarget(chip, list, measure);
                }
            }
            for (const { items, empty } of [reductionZone, valuesZone, hideZone]) {
                if (!items.childElementCount) element("span", items, empty).className = "empty";
            }
        }

        function sortColumn(th, column) {
            th.scope = "col";
            th.classList.add("sortable");
            if (rowOrder?.column === column) {
                th.setAttribute("aria-sort", rowOrder.direction < 0 ? "descending" : "ascending");
            }
            const button = element("button", th);
            button.type = "button";
            button.className = "sort";
            button.dataset.column = column;
            button.title = "Sort the rows by this column";
            button.setAttribute("aria-label", `Sort rows by ${th.textContent}`);
            button.addEventListener("click", () => {
                const direction = rowOrder?.column === column ? rowOrder.direction : 0;
                rowOrder = direction < 0 ? { column, direction: 1 } : direction > 0 ? null : { column, direction: -1 };
                pages[0] = 0;
                render();
                grid.querySelector(`button[data-column="${CSS.escape(column)}"]`)?.focus();
            });
        }

        function placeholder(row, axis) {
            const th = element("th", row, `Drop here for ${axis ? "columns" : "rows"}`);
            th.className = "placeholder";
            dimensionTarget(th, axis);
            return th;
        }

        function pager(tuples, view) {
            pagination.replaceChildren();
            for (let i = 0; i < 2; i++) {
                const total = tuples[i].length;
                if (total <= pageSizes[i]) continue;
                const group = element("span", pagination);
                const start = pages[i] * pageSizes[i] + 1;
                const name = i ? "columns" : "rows";
                element("span", group, `${i ? "Columns" : "Rows"} ${start}-${start + view[i].length - 1} of ${total} `);
                for (const [step, text] of [[-1, "Previous"], [1, "Next"]]) {
                    const control = element("button", group, `${text} ${name}`);
                    control.type = "button";
                    control.disabled = step < 0 ? start === 1 : start + view[i].length > total;
                    control.addEventListener("click", () => {
                        pages[i] += step;
                        render();
                    });
                }
            }
        }

        let ranges = [];
        let anchor = null;
        let extending = false;
        let size = [0, 0];
        let texts = [];

        function bounds(a, b) {
            return {
                r0: Math.min(a.r0, b.r0), r1: Math.max(a.r1, b.r1),
                c0: Math.min(a.c0, b.c0), c1: Math.max(a.c1, b.c1),
            };
        }

        function selected(r, c) {
            return ranges.some(x => x.r0 <= r && r <= x.r1 && x.c0 <= c && c <= x.c1);
        }

        function target(node) {
            const cell = node?.closest?.("td, th");
            if (!cell || !grid.contains(cell) || node.closest("button")) return null;
            const [rowsEnd, colsEnd] = [size[0] - 1, size[1] - 1];
            const d = cell.dataset;
            if (d.r !== undefined && d.c !== undefined) return { r0: +d.r, r1: +d.r, c0: +d.c, c1: +d.c };
            if (d.r !== undefined) return { r0: +d.r, r1: +d.r, c0: 0, c1: colsEnd };
            if (d.c0 !== undefined) return { r0: 0, r1: rowsEnd, c0: +d.c0, c1: +d.c1 };
            if (cell.classList.contains("corner")) return { r0: 0, r1: rowsEnd, c0: 0, c1: colsEnd };
            return null;
        }

        function paint() {
            grid.querySelectorAll("td[data-c]").forEach(td => {
                const on = selected(+td.dataset.r, +td.dataset.c);
                td.classList.toggle("selected", on);
                td.setAttribute("aria-selected", on);
            });
            grid.querySelectorAll("th[data-r]").forEach(th => {
                const r = +th.dataset.r;
                th.classList.toggle("selected", ranges.some(x => x.r0 <= r && r <= x.r1));
            });
            grid.querySelectorAll("th[data-c0]").forEach(th => {
                const [c0, c1] = [+th.dataset.c0, +th.dataset.c1];
                th.classList.toggle("selected", ranges.some(x => x.c0 <= c1 && c0 <= x.c1));
            });
        }

        function choose(rect, event) {
            if (event.shiftKey && anchor) {
                ranges[Math.max(0, ranges.length - 1)] = bounds(anchor, rect);
            } else if (event.ctrlKey || event.metaKey) {
                anchor = rect;
                ranges.push(rect);
            } else {
                anchor = rect;
                ranges = [rect];
            }
            paint();
        }

        grid.addEventListener("mousedown", event => {
            const rect = event.button === 0 ? target(event.target) : null;
            if (!rect) return;
            event.preventDefault();
            grid.focus({ preventScroll: true });
            extending = true;
            choose(rect, event);
        });
        grid.addEventListener("mouseover", event => {
            const rect = extending && anchor ? target(event.target) : null;
            if (!rect) return;
            ranges[ranges.length - 1] = bounds(anchor, rect);
            paint();
        });
        document.addEventListener("mouseup", () => { extending = false; }, { signal });
        grid.addEventListener("keydown", event => {
            if (event.target !== grid) return;
            if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "a") {
                event.preventDefault();
                anchor = { r0: 0, r1: size[0] - 1, c0: 0, c1: size[1] - 1 };
                ranges = [anchor];
                paint();
            } else if (event.key === "Escape") {
                ranges = [];
                anchor = null;
                paint();
            }
        });
        document.addEventListener("copy", event => {
            if (!ranges.length || !root.contains(document.activeElement)) return;
            const rowsUsed = [...Array(size[0]).keys()].filter(r => ranges.some(x => x.r0 <= r && r <= x.r1));
            const colsUsed = [...Array(size[1]).keys()].filter(c => ranges.some(x => x.c0 <= c && c <= x.c1));
            const tsv = rowsUsed.map(r => colsUsed.map(c => (selected(r, c) ? texts[r][c] : "")).join("\t"))
                .join("\n");
            event.clipboardData.setData("text/plain", tsv);
            event.preventDefault();
        }, { signal });

        function render() {
            const [rowDims, colDims] = axes;
            const shown = lists.shown;
            title.textContent = shown.length ? shown.map(m => measures[m]).join(", ") : "No value shown";
            renderZones();
            ranges = [];
            anchor = null;
            grid.replaceChildren();
            if (!shown.length) {
                pagination.replaceChildren();
                size = [0, 0];
                element("p", grid, "Drag a value from Hide to Values to display it.");
                return;
            }
            const steps = axes[2].map(dimension => [dimension, operationOf(dimension)]);
            const reduced = records(shown, steps);
            if (!Array.isArray(reduced)) {
                pagination.replaceChildren();
                size = [0, 0];
                const message = reduced ? `Cannot reduce the values: ${reduced.message}` : "Computing\u2026";
                const status = element("p", grid, message);
                status.setAttribute("role", reduced ? "alert" : "status");
                return;
            }
            const { tuples, cells } = project(reduced, axes.slice(0, 2), width, directions);
            const valueAt = (r, [c, k]) => cells.get(key(r))?.get(key(c))?.[k] ?? null;
            if (rowOrder) {
                const leaf = JSON.parse(rowOrder.column);
                tuples[0].sort((a, b) => compareCells(valueAt(a, leaf), valueAt(b, leaf), rowOrder.direction));
            }
            const view = tuples.map((values, i) => values.slice(
                pages[i] * pageSizes[i], (pages[i] + 1) * pageSizes[i],
            ));
            pager(tuples, view);
            const count = shown.length;
            const leaves = view[1].flatMap(c => shown.map((_, k) => [c, k]));
            size = [view[0].length, leaves.length];
            texts = view[0].map(r => leaves.map(leaf => label(valueAt(r, leaf), "")));
            const table = element("table", grid);
            if (!cells.size) {
                element("p", grid, "No cube rows to display.");
                return;
            }

            const head = element("thead", table);
            const measureLevel = count > 1 || !colDims.length;
            const total = (colDims.length ? 2 * colDims.length : 1) + Number(measureLevel);
            let index = 0;
            const headerRow = () => {
                const tr = element("tr", head);
                index++;
                if (index === 1) {
                    const corner = element("th", tr);
                    corner.className = "corner";
                    corner.colSpan = Math.max(1, rowDims.length);
                    corner.rowSpan = total - 1;
                }
                if (index === total) {
                    if (rowDims.length) rowDims.forEach(dimension => dimensionHeader(tr, dimension, 0));
                    else placeholder(tr, 0);
                }
                return tr;
            };
            if (!colDims.length) placeholder(headerRow(), 1).colSpan = leaves.length;
            colDims.forEach((dimension, level) => {
                dimensionHeader(headerRow(), dimension, 1).colSpan = leaves.length;
                const tr = headerRow();
                for (let i = 0; i < view[1].length;) {
                    const prefix = key(view[1][i].slice(0, level + 1));
                    let end = i + 1;
                    while (end < view[1].length && key(view[1][end].slice(0, level + 1)) === prefix) end++;
                    const th = element("th", tr, label(view[1][i][level]));
                    th.className = "value";
                    th.colSpan = (end - i) * count;
                    Object.assign(th.dataset, { c0: i * count, c1: end * count - 1 });
                    if (!measureLevel && level === colDims.length - 1) sortColumn(th, key(leaves[i]));
                    dimensionTarget(th, 1);
                    i = end;
                }
            });
            if (measureLevel) {
                const tr = headerRow();
                leaves.forEach((leaf, j) => {
                    const th = element("th", tr, measures[shown[leaf[1]]]);
                    th.className = "value measure-name";
                    Object.assign(th.dataset, { c0: j, c1: j });
                    sortColumn(th, key(leaf));
                    dimensionTarget(th, 1);
                });
            }

            const body = element("tbody", table);
            view[0].forEach((r, i) => {
                const row = element("tr", body);
                (r.length ? r : ["All"]).forEach(value => {
                    const th = element("th", row, label(value));
                    th.scope = "row";
                    th.className = "value";
                    th.dataset.r = i;
                    dimensionTarget(th, 0);
                });
                leaves.forEach((_, j) => {
                    const td = element("td", row, texts[i][j] || "\u2014");
                    Object.assign(td.dataset, { r: i, c: j });
                });
            });
        }

        render();
    }

    /**
     * Renders *snapshot* (an object or its JSON text) into *root* and returns a handle whose
     * destroy() empties *root* and removes the listeners. *host*, when given, computes the
     * reductions: host.reduce(shown, steps) returns a promise of {groups, values}.
     */
    const mounted = new WeakMap();

    function mount(root, snapshot, { host } = {}) {
        mounted.get(root)?.abort();
        const controller = new AbortController();
        mounted.set(root, controller);
        root.replaceChildren();
        try {
            const value = typeof snapshot === "string" ? JSON.parse(snapshot) : snapshot;
            build(root, validate(value), host, controller.signal);
        } catch (error) {
            root.replaceChildren();
            element("p", root, `Cannot display the cube: ${error.message}`).setAttribute("role", "alert");
        }
        return {
            destroy() {
                if (mounted.get(root) !== controller) return;
                controller.abort();
                mounted.delete(root);
                root.replaceChildren();
            },
        };
    }

    globalThis.DataCubeViewer = { mount };
    if (typeof module === "object" && module.exports) module.exports = { mount };

    // Pages exported by data-cube contain the snapshot and the element to render it in.
    // The VS Code extension sets dataCubeHost to compute the reductions in C++.
    const root = typeof document === "undefined" ? null : document.getElementById("viewer");
    const source = root && document.getElementById("snapshot");
    if (source) mount(root, source.textContent, { host: globalThis.dataCubeHost });
})();
