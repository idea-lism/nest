# Plan

Only what is left; finished phases are in the git history. Specs are user area: propose changes, don't rewrite unilaterally.

Nothing is open. Postponed: faster edits in large flat scopes, since a scope is parsed again as a whole.

## Rules for specs

Spec: key idea; key data structures & interfaces (a code sketch when it clarifies). Don't spec: anything inferable from the requirement; constraints nobody asked for; noise with no implementation effect. No C pseudocode of whole loops; no enum tables that duplicate headers 1:1; no transformation case-law (that belongs in code comments).

## Working method

- Read the specs of a phase before editing. Update its state here, and delete it when it is done.
- Hit an unspecified behavior? Ask the user. Don't infer design from deleted code.
- Tests assert what the spec says, by running the code: boundary tables, error messages + position, property checks. No tests of emitted text.
