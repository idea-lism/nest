// Compiled, not run: scripts/test_types
import { open, exampleHooks } from "./sums.mjs";
import type { Hooks, Node, ParseError, Parser, Rules, Term, Version } from "./sums.mjs";
import { open as openWithoutHooks } from "./json.mjs";

const hooks: Hooks = { is_known: (start, end, text) => text.length === end - start, count: () => {} };
const calc: Parser = await open({ hooks, save: () => 0, load: (state: number) => {} });
await openWithoutHooks();

const first: Version = calc.parse("1+a 2");
const version: Version = calc.edit(first, "1+a 3");
const errors: ParseError[] = version.errors;
const terms: Term[] = calc.tokens(version.text).terms;
const kind: "rejected" | "skipped" | "unclosed" | undefined = errors[0]?.kind;

const sum: Rules["sum"] | null = version.root.sum; // main can fail
for (const item of sum?.item ?? []) {
  const isConstant: boolean = item.$is.constant;
  const power: Node | null = item.number;
  const numbers: string[] = Array.from(item.list?.number ?? [], (number) => number.$text);
  const { $start, $end, $failed }: { $start: number; $end: number; $failed: boolean } = item;
}
for (const op of sum?.op ?? []) {
  op.$text.trim();
}

// @ts-expect-error: the hooks are missing
await open();
// @ts-expect-error: one is missing
await open({ hooks: { count() {} } });
// @ts-expect-error: .is_known has no example
await open({ hooks: exampleHooks });
await open({ hooks: { ...exampleHooks, is_known: () => true } });
// @ts-expect-error: its result matters
const wrong: Hooks = { ...hooks, is_known: () => {} };
// @ts-expect-error: no such field
sum?.name;
// @ts-expect-error: a list has no text
sum?.item.$text;
