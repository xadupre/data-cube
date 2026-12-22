/** Loads the C++ addon computing the reductions of a cube snapshot. */
import * as path from "node:path";

/** A snapshot cell, see data_cube/_viewer.py. */
export type Cell = null | boolean | number | string | [string, string];

/** Reduced values of a measure: source rows (minimum or maximum only) or computed cells. */
export type Reduced = { rows: number[] } | { cells: Cell[] };

/** Source row of every group and one reduced item per shown measure. */
export interface Reduction {
  groups: number[];
  values: Reduced[];
}

/** A reduction step: the dimension index and the operation. */
export type Step = [number, string];

export interface NativeCube {
  reduce(shown: number[], steps: Step[]): Promise<Reduction>;
}

interface Addon {
  Cube: new (rows: Cell[][], dimensions: number, measures: number) => NativeCube;
}

let addon: Addon | undefined;

/** Returns the addon, it throws if the binary is missing or cannot be loaded. */
export function loadAddon(): Addon {
  addon ??= require(path.join(__dirname, "native", "data_cube_viewer.node")) as Addon;
  return addon;
}

export interface Snapshot {
  dimensions: string[];
  measures: string[];
  rows: Cell[][];
}

/** Creates the native cube for a parsed snapshot. */
export function createCube(snapshot: Snapshot): NativeCube {
  const { Cube } = loadAddon();
  return new Cube(snapshot.rows, snapshot.dimensions.length, snapshot.measures.length);
}
