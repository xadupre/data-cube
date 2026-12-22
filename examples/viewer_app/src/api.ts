// Types shared by the server and the page, see docs/viewer.rst for the host contract.
export type Cell = null | boolean | number | string | [string, string];

export interface Snapshot {
  dimensions: string[];
  measures: string[];
  rows: Cell[][];
}

/** A reduction step: the index of a dimension and the operation. */
export type Step = [number, string];

/** The reduced measures: source rows (minimum, maximum) or computed cells. */
export type Reduced = { rows: number[] } | { cells: Cell[] };

export interface Reduction {
  groups: number[];
  values: Reduced[];
}

/** What the viewer calls to compute the reductions. */
export interface Host {
  reduce(shown: number[], steps: Step[]): Promise<Reduction>;
}
