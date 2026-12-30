/** A rule, scope or token. Positions are offsets in `Version.text`. */
export interface Node {
  readonly $start: number;
  readonly $end: number;
  readonly $text: string;
  /** A scope with a syntax error: it has no fields. */
  readonly $failed: boolean;
}

export interface ParseError {
  kind: "rejected" | "skipped" | "unclosed";
  scope: string;
  /** Where the scope was opened. */
  scopeStart: number;
  /** Of "rejected": a token or scope, or null if the scope ended too early. */
  term: string | null;
  /** Of "rejected": the innermost rule that is not complete, or null if it is the one of the scope. */
  rule: string | null;
  /** Of "rejected": a token, scope or rule, or null if there is none. */
  expected: string | null;
  start: number;
  end: number;
  message: string;
}

/** A token or scope. */
export interface Term {
  name: string;
  isScope: boolean;
  isIgnored: boolean;
  start: number;
  end: number;
}

export interface Version {
  readonly text: string;
  readonly errors: ParseError[];
  readonly root: Rules["main"];
}

export interface Parser {
  parse(text: string): Version;
  /** Like parse, but keeps the scopes that are the same as in `version`. */
  edit(version: Version, text: string): Version;
  /** For highlighting: all tokens and scopes, sorted by start. */
  tokens(text: string): { terms: Term[]; errors: ParseError[] };
}

export interface Options {
  hooks?: Hooks;
  /** The state of the hooks as a 32-bit integer. The same number always means the same state. */
  save?(): number;
  load?(state: number): void;
}
