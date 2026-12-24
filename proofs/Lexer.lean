/-! Model of `_step`, `lex_try`, `lex_run` (src/lexer.c), over any grammar, text and hooks.
Proves that they end, for a grammar that passes the checks of src/post_process.c.
Regexps are abstract: `pat start stop` says whether the line's regexp matches that range of the text. -/
namespace Nest

inductive Eff | tok (id : Nat) | begin | fin | fail
  deriving DecidableEq, Repr
/-- An action unit. Effects of user hooks are builtins or tokens only (`_effects`, src/parse.c). -/
inductive Act | eff (e : Eff) | hook (h : Nat)
  deriving DecidableEq, Repr

inductive Look (n : Nat) | none | re (f : Nat → Bool) | hook (h : Nat) | scope (x : Fin n)

/-- A line of a scope. A scope call is the inlined leader, `callee` is what `.begin` opens. -/
structure Line (n : Nat) where
  pat : Nat → Nat → Bool
  canBeEmpty : Bool := false
  look : Look n := .none
  neg : Bool := false
  acts : List Act
  callee : Option (Fin n) := none

structure Scope (n : Nat) where
  lines : List (Line n)
  eof : Option (List Act) := none

/-- A grammar applied to a text of `size` codepoints. -/
structure Grammar where
  n : Nat
  scope : Fin n → Scope n
  effects : Nat → List Eff := fun _ => []
  size : Nat

variable {G : Grammar} {σ : Type}

/-- User hooks with a state. Any behaviour, but effects are declared ones, in that order. -/
structure Hooks (G : Grammar) (σ : Type) where
  act : Nat → Nat → Nat → σ → List Eff × σ
  pred : Nat → Nat → Nat → σ → Bool
  declared : ∀ h a b s, (act h a b s).1.Sublist (G.effects h)

/-! ## The checks of src/post_process.c -/

def NoBegin (G : Grammar) (acts : List Act) : Prop :=
  ∀ a ∈ acts, match a with | .eff e => e ≠ .begin | .hook h => Eff.begin ∉ G.effects h

def Leaves (acts : List Act) : Prop := .eff .fin ∈ acts ∨ .eff .fail ∈ acts

/-- All effects an action may have, in order -/
def flat (G : Grammar) (us : List Act) : List Eff := us.flatMap fun | .eff e => [e] | .hook h => G.effects h

/-- No `.fail` behind an `.end` -/
def Tidy (G : Grammar) (us : List Act) : Prop := (flat G us).Pairwise fun a b => ¬(a = .fin ∧ b = .fail)

/-- The actions of a line that can match nothing -/
structure Still (G : Grammar) (acts : List Act) : Prop where
  /-- ".begin is only for the start of a scope", and that "must begin with at least one character" -/
  noBegin : NoBegin G acts
  /-- "this line can match nothing, so it needs .end or .fail" -/
  leaves : Leaves acts
  /-- "this line can match nothing, so .fail can't stand behind .end" -/
  tidy : Tidy G acts

def Look.scope? {n} : Look n → Option (Fin n) | .scope x => some x | _ => .none

/-- `_first_trial` -/
def firstTrial (G : Grammar) (s : Fin G.n) : Option (Fin G.n) :=
  (G.scope s).lines.findSome? fun l => if l.canBeEmpty then l.look.scope? else none

/-- The trial after `i` rounds of the loop in `_check_first_trials` -/
def nthTrial (G : Grammar) : Nat → Fin G.n → Option (Fin G.n)
  | 0, s => some s
  | i + 1, s => (firstTrial G s).bind (nthTrial G i)

structure Valid (G : Grammar) : Prop where
  /-- `_can_be_empty` is right -/
  empty : ∀ s, ∀ l ∈ (G.scope s).lines, ∀ p, l.pat p p → l.canBeEmpty
  still : ∀ s, ∀ l ∈ (G.scope s).lines, l.canBeEmpty → Still G l.acts
  eof : ∀ s, ∀ acts, (G.scope s).eof = some acts → Still G acts
  /-- "more than one line that can match nothing" -/
  one : ∀ s, ((G.scope s).lines.filter (·.canBeEmpty)).length ≤ 1
  /-- "starts itself again before it reads anything" -/
  trials : ∀ s, ∀ i < G.n, nthTrial G (i + 1) s ≠ some s

/-! ## Actions -/

structure Run (G : Grammar) (σ : Type) where
  stack : List (Fin G.n)
  hs : σ
  failed : Bool := false
  toks : List (Nat × Nat × Nat) := [] -- newest first

def Run.done (r : Run G σ) : Bool := r.failed || r.stack.isEmpty

def eff (callee : Option (Fin G.n)) (a b : Nat) (r : Run G σ) (e : Eff) : Run G σ :=
  if r.done then r else
  match e with
  | .tok t => { r with toks := (t, a, b) :: r.toks }
  | .begin => { r with stack := callee.toList ++ r.stack }
  | .fin => { r with stack := r.stack.tail }
  | .fail => { r with failed := true }

def act (H : Hooks G σ) (callee : Option (Fin G.n)) (a b : Nat) (r : Run G σ) (u : Act) : Run G σ :=
  if r.done then r else
  match u with
  | .eff e => eff callee a b r e
  | .hook h => (H.act h a b r.hs).1.foldl (eff callee a b) { r with hs := (H.act h a b r.hs).2 }

/-- `lex_act` -/
def acts (H : Hooks G σ) (callee : Option (Fin G.n)) (a b : Nat) (us : List Act) (r : Run G σ) : Run G σ :=
  us.foldl (act H callee a b) r

theorem foldl_inv {α β} {P : β → Prop} {f : β → α → β} (l : List α) (b : β) (h0 : P b)
    (h : ∀ b, ∀ a ∈ l, P b → P (f b a)) : P (l.foldl f b) := by
  induction l generalizing b with
  | nil => exact h0
  | cons a l ih =>
    exact ih _ (h b a (by simp) h0) fun b a' m => h b a' (by simp [m])

/-- What holds of a run without `.begin`: scopes only close, and `.fail` leaves one open. -/
def Shrinks (s0 : List (Fin G.n)) (r : Run G σ) : Prop :=
  r.stack <:+ s0 ∧ (r.failed → r.stack ≠ [])

theorem eff_shrinks {s0 : List (Fin G.n)} {callee a b} {r : Run G σ} {e : Eff} (he : e ≠ .begin)
    (h : Shrinks s0 r) : Shrinks s0 (eff callee a b r e) := by
  unfold eff
  split
  · exact h
  · rename_i hd
    simp [Run.done] at hd
    cases e with
    | tok t => exact h
    | begin => exact absurd rfl he
    | fin => exact ⟨(List.tail_suffix _).trans h.1, by simp [hd.1]⟩
    | fail => exact ⟨h.1, fun _ => hd.2⟩

theorem act_shrinks {H : Hooks G σ} {s0 : List (Fin G.n)} {callee a b} {r : Run G σ} {us : List Act}
    (hb : NoBegin G us) {u : Act} (hu : u ∈ us) (h : Shrinks s0 r) : Shrinks s0 (act H callee a b r u) := by
  have hu' := hb u hu
  unfold act
  split
  · exact h
  · cases u with
    | eff e => exact eff_shrinks hu' h
    | hook k =>
      apply foldl_inv (P := Shrinks s0)
      · exact h
      · intro r' e he hr'
        exact eff_shrinks (fun hbegin => hu' (hbegin ▸ (H.declared _ _ _ _).subset he)) hr'

/-- An action that may match nothing fails or closes a scope. -/
theorem acts_leave (H : Hooks G σ) (callee : Option (Fin G.n)) (a b : Nat) {us : List Act} (hb : NoBegin G us)
    (hl : Leaves us) (r : Run G σ) (hr : r.failed = false) (hs : r.stack ≠ []) :
    let r' := acts H callee a b us r
    Shrinks r.stack r' ∧ (r'.failed ∨ r'.stack.length < r.stack.length) := by
  let Q : Run G σ → Prop := fun r' => Shrinks r.stack r' ∧ (r'.failed ∨ r'.stack.length < r.stack.length)
  have h0 : Shrinks r.stack r := ⟨List.suffix_refl _, by simp [hr]⟩
  have keepEff : ∀ r' e, e ≠ .begin → Q r' → Q (eff callee a b r' e) := by
    intro r' e he hq
    refine ⟨eff_shrinks he hq.1, ?_⟩
    have := hq.2
    unfold eff
    split
    · exact this
    · rename_i hd
      simp [Run.done] at hd
      have hlt := this.resolve_left (by simp [hd.1])
      cases e with
      | tok t => exact .inr hlt
      | begin => exact absurd rfl he
      | fin => exact .inr (by simp; omega)
      | fail => exact .inl rfl
  have keep : ∀ r', ∀ u ∈ us, Q r' → Q (act H callee a b r' u) := by
    intro r' u hu hq
    have hu' := hb u hu
    unfold act
    split
    · exact hq
    · cases u with
      | eff e => exact keepEff _ _ hu' hq
      | hook k =>
        apply foldl_inv (P := Q)
        · exact hq
        · intro r'' e he hr''
          exact keepEff _ _ (fun hbegin => hu' (hbegin ▸ (H.declared _ _ _ _).subset he)) hr''
  -- the unit that leaves
  obtain ⟨e, he, hmem⟩ : ∃ e, (e = Eff.fin ∨ e = Eff.fail) ∧ Act.eff e ∈ us := by
    rcases hl with h | h
    · exact ⟨_, .inl rfl, h⟩
    · exact ⟨_, .inr rfl, h⟩
  obtain ⟨pre, post, rfl⟩ := List.append_of_mem hmem
  show Q (acts H callee a b _ r)
  unfold acts
  rw [List.foldl_append, List.foldl_cons]
  apply foldl_inv (P := Q)
  · have hpre : Shrinks r.stack (pre.foldl (act H callee a b) r) :=
      foldl_inv (P := Shrinks r.stack) pre r h0 fun r' u hu h => act_shrinks hb (by simp [hu]) h
    refine ⟨act_shrinks hb hmem hpre, ?_⟩
    generalize pre.foldl (act H callee a b) r = m at hpre
    have hlen := hpre.1.length_le
    have hpos : 0 < r.stack.length := List.length_pos_iff.mpr hs
    unfold act eff
    by_cases hf : m.failed
    · simp [Run.done, hf]
    · by_cases hst : m.stack = []
      · simp [Run.done, hst, hpos]
      · have : 0 < m.stack.length := List.length_pos_iff.mpr hst
        rcases he with rfl | rfl <;> simp [Run.done, hf, hst] <;> omega
  · intro r' u hu
    exact keep r' u (by simp [hu])

/-! ## Trials that start where they are end: `_check_first_trials` is enough -/

theorem pigeonhole : ∀ (n : Nat) (f : Nat → Nat), (∀ i ≤ n, f i < n) → ∃ i j, i < j ∧ j ≤ n ∧ f i = f j
  | 0, f, h => absurd (h 0 (Nat.le_refl _)) (Nat.not_lt_zero _)
  | n + 1, f, h => by
    by_cases hex : ∃ i, i ≤ n ∧ f i = f (n + 1)
    · obtain ⟨i, hi, he⟩ := hex
      exact ⟨i, n + 1, by omega, Nat.le_refl _, he⟩
    · -- close the gap that f (n + 1) leaves
      let g := fun i => if f i > f (n + 1) then f i - 1 else f i
      have hne : ∀ i ≤ n, f i ≠ f (n + 1) := fun i hi he => hex ⟨i, hi, he⟩
      have hlast := h (n + 1) (Nat.le_refl _)
      obtain ⟨i, j, hij, hj, he⟩ := pigeonhole n g (by
        intro i hi
        have := h i (by omega)
        have := hne i hi
        simp only [g]
        split <;> omega)
      refine ⟨i, j, hij, by omega, ?_⟩
      have := hne i (by omega)
      have := hne j hj
      simp only [g] at he
      split at he <;> split at he <;> omega

theorem nthTrial_add (i j : Nat) (s : Fin G.n) : nthTrial G (i + j) s = (nthTrial G i s).bind (nthTrial G j) := by
  induction i generalizing s with
  | zero => simp [nthTrial]
  | succ i ih =>
    rw [show i + 1 + j = (i + j) + 1 by omega]
    simp only [nthTrial]
    cases firstTrial G s with
    | none => rfl
    | some x => simpa using ih x

theorem trials_end (V : Valid G) (s : Fin G.n) : nthTrial G G.n s = none := by
  cases hn : nthTrial G G.n s with
  | none => rfl
  | some y =>
    have all : ∀ i ≤ G.n, ∃ x, nthTrial G i s = some x := by
      intro i hi
      have h := nthTrial_add i (G.n - i) s
      rw [show i + (G.n - i) = G.n by omega, hn] at h
      cases hx : nthTrial G i s with
      | none => simp [hx] at h
      | some x => exact ⟨x, rfl⟩
    obtain ⟨i, j, hij, hj, he⟩ := pigeonhole G.n (fun i => ((nthTrial G i s).getD s).val) (fun i _ => Fin.isLt _)
    obtain ⟨x, hx⟩ := all i (by omega)
    obtain ⟨x', hx'⟩ := all j hj
    simp only [hx, hx', Option.getD_some] at he
    have hxx : x = x' := Fin.ext he
    have h := nthTrial_add i (j - i) s
    rw [show i + (j - i) = j by omega, hx, hx', ← hxx] at h
    have := V.trials x (j - i - 1) (by omega)
    rw [show j - i - 1 + 1 = j - i by omega] at this
    exact absurd h.symm this

/-- How many trials can start one after the other without reading. -/
def rankTo (G : Grammar) : Nat → Fin G.n → Nat
  | 0, _ => 0
  | k + 1, s => match firstTrial G s with | none => 0 | some x => rankTo G k x + 1

def rank (G : Grammar) (s : Fin G.n) : Nat := rankTo G G.n s

theorem rankTo_stable (k : Nat) (s : Fin G.n) (h : nthTrial G k s = none) : rankTo G (k + 1) s = rankTo G k s := by
  induction k generalizing s with
  | zero => simp [nthTrial] at h
  | succ k ih =>
    rw [rankTo, rankTo]
    cases hx : firstTrial G s with
    | none => rfl
    | some x =>
      simp only [nthTrial, hx, Option.bind_some] at h
      simp only [ih x h]

theorem rank_lt (V : Valid G) {s x : Fin G.n} (h : firstTrial G s = some x) : rank G x < rank G s := by
  have hs := rankTo_stable G.n s (trials_end V s)
  unfold rank
  rw [← hs, rankTo, h]
  exact Nat.lt_succ_self _

/-- Decreases when a scope closes, and from a scope to the trial that starts at the same place. -/
def weight (G : Grammar) (st : List (Fin G.n)) : Nat := (st.map (rank G · + 1)).sum

theorem weight_lt {a b : List (Fin G.n)} (h : a <:+ b) (hl : a.length < b.length) : weight G a < weight G b := by
  obtain ⟨t, rfl⟩ := h
  cases t with
  | nil => simp at hl
  | cons x t => simp [weight]; omega

/-! ## Scanning -/

/-- When a line of scope `s` at `p` may ask a trial of `x` at `q`. -/
def Asks (G : Grammar) (s : Fin G.n) (p : Nat) (x : Fin G.n) (q : Nat) : Prop :=
  (p < q ∧ q ≤ G.size) ∨ (q = p ∧ firstTrial G s = some x)

theorem asks_empty (V : Valid G) {s x} {l : Line G.n} (hl : l ∈ (G.scope s).lines) (he : l.canBeEmpty)
    (hx : l.look.scope? = some x) : firstTrial G s = some x := by
  have hm : l ∈ (G.scope s).lines.filter (·.canBeEmpty) := List.mem_filter.mpr ⟨hl, he⟩
  have only : ∀ l' ∈ (G.scope s).lines, l'.canBeEmpty → l' = l := by
    intro l' hl' he'
    have hm' : l' ∈ (G.scope s).lines.filter (·.canBeEmpty) := List.mem_filter.mpr ⟨hl', he'⟩
    have h1 := V.one s
    generalize (G.scope s).lines.filter (·.canBeEmpty) = es at h1 hm hm'
    match es, h1 with
    | [y], _ => rw [List.mem_singleton.mp hm, List.mem_singleton.mp hm']
  unfold firstTrial
  cases hf : (G.scope s).lines.findSome? fun l => if l.canBeEmpty then l.look.scope? else none with
  | none =>
    have := List.findSome?_eq_none_iff.mp hf l hl
    simp [he, hx] at this
  | some y =>
    obtain ⟨l', hl', hy⟩ := List.exists_of_findSome?_eq_some hf
    split at hy
    · rename_i he'
      rw [only l' hl' he', hx] at hy
      exact hy.symm
    · simp at hy

/-- The greedy match -/
def longest (s : Scope G.n) (p : Nat) : Nat → Option Nat
  | 0 => if p = 0 ∧ s.lines.any (·.pat p 0) then some 0 else none
  | k + 1 => if k + 1 < p then none else if s.lines.any (·.pat p (k + 1)) then some (k + 1) else longest s p k

theorem longest_le {s : Scope G.n} {p k q : Nat} (h : longest s p k = some q) : p ≤ q ∧ q ≤ k := by
  induction k with
  | zero => simp only [longest] at h; split at h <;> simp at h; omega
  | succ k ih =>
    simp only [longest] at h
    split at h
    · simp at h
    · split at h
      · simp at h; omega
      · have := ih h; omega

/-- The first line that matches `p..q` and whose lookahead holds -/
def pick (V : Valid G) (H : Hooks G σ) (s : Fin G.n) (p q : Nat) (hq : p ≤ q ∧ q ≤ G.size) (hs : σ)
    (trial : (x : Fin G.n) → (q : Nat) → Asks G s p x q → Bool) :
    (ls : List (Line G.n)) → (∀ l ∈ ls, l ∈ (G.scope s).lines) → Option { l // l ∈ (G.scope s).lines ∧ l.pat p q }
  | [], _ => none
  | l :: ls, hls =>
    if hp : l.pat p q then
      let holds : Bool := match hk : l.look with
        | .none => true
        | .re f => f q != l.neg
        | .hook h => H.pred h p q hs != l.neg
        | .scope x => trial x q (by
            by_cases h : q = p
            · subst h
              exact .inr ⟨rfl, asks_empty V (hls l (by simp)) (V.empty s l (hls l (by simp)) _ hp) (by simp [hk, Look.scope?])⟩
            · exact .inl ⟨by omega, hq.2⟩) != l.neg
      if holds then some ⟨l, hls l (by simp), hp⟩
      else pick V H s p q hq hs trial ls fun l h => hls l (by simp [h])
    else pick V H s p q hq hs trial ls fun l h => hls l (by simp [h])

structure Chosen (G : Grammar) (p : Nat) where
  stop : Nat
  acts : List Act
  callee : Option (Fin G.n)
  le : p ≤ stop ∧ stop ≤ G.size
  stay : stop = p → Still G acts

/-- `lex_eof`, else `lex_scan`: the longest match, then the empty one -/
def choose (V : Valid G) (H : Hooks G σ) (s : Fin G.n) (p : Nat) (hp : p ≤ G.size) (hs : σ)
    (trial : (x : Fin G.n) → (q : Nat) → Asks G s p x q → Bool) : Option (Chosen G p) :=
  let line (q : Nat) (hq : p ≤ q ∧ q ≤ G.size) : Option (Chosen G p) :=
    (pick V H s p q hq hs trial (G.scope s).lines fun _ h => h).map fun ⟨l, hl, hm⟩ =>
      ⟨q, l.acts, l.callee, hq, fun h => by
        subst h
        exact V.still s l hl (V.empty s l hl _ hm)⟩
  let scan : Option (Chosen G p) :=
    match h : longest (G.scope s) p G.size with
    | none => none
    | some q => (line q (longest_le h)).or (line p ⟨Nat.le_refl _, hp⟩)
  if p = G.size then
    match h : (G.scope s).eof with
    | some us => some ⟨p, us, none, ⟨Nat.le_refl _, hp⟩, fun _ => V.eof s us h⟩
    | none => scan
  else scan

/-- The state after the chosen action, in scope `s` with `rest` around it -/
def Chosen.run {p} (c : Chosen G p) (H : Hooks G σ) (s : Fin G.n) (rest : List (Fin G.n)) (hs : σ) : Run G σ :=
  Nest.acts H c.callee p c.stop c.acts { stack := s :: rest, hs }

theorem Chosen.run_stay {p} (c : Chosen G p) (H : Hooks G σ) (s : Fin G.n) (rest : List (Fin G.n)) (hs : σ)
    (h : c.stop = p) : Shrinks (s :: rest) (c.run H s rest hs) ∧
      ((c.run H s rest hs).failed ∨ (c.run H s rest hs).stack.length < (s :: rest).length) :=
  acts_leave H c.callee p c.stop (c.stay h).noBegin (c.stay h).leaves { stack := s :: rest, hs } rfl (by simp)

/-! ## The loops. That Lean accepts these two is the proof that they end. -/

/-- `lex_try`: `stack` holds the scopes of the trial only -/
def trial (V : Valid G) (H : Hooks G σ) (p : Nat) (hp : p ≤ G.size) (stack : List (Fin G.n)) (hs : σ) : Bool :=
  match stack with
  | [] => true
  | s :: rest =>
    match choose V H s p hp hs fun x q hx => trial V H q (by rcases hx with h | h <;> omega) [x] hs with
    | none => false
    | some c =>
      let r := c.run H s rest hs
      if hf : r.failed then false else trial V H c.stop c.le.2 r.stack r.hs
termination_by (G.size - p, weight G stack)
decreasing_by
  · rcases hx with h | ⟨rfl, h⟩
    · exact Prod.Lex.left _ _ (by omega)
    · apply Prod.Lex.right
      have := rank_lt V h
      simp [weight]; omega
  · by_cases h : c.stop = p
    · rw [h]
      have hr := c.run_stay H s rest hs h
      exact Prod.Lex.right _ (weight_lt hr.1.1 (hr.2.resolve_left hf))
    · have := c.le
      exact Prod.Lex.left _ _ (by omega)

inductive Error (n : Nat)
  | skipped (blamed : Fin n) (start stop : Nat)
  /-- At the end of input: the scope in the message, and the one that is closed for it -/
  | unclosed (blamed closed : Fin n)
  deriving Repr, DecidableEq

/-- `lex_run`: the errors, in order -/
def run (V : Valid G) (H : Hooks G σ) (p : Nat) (hp : p ≤ G.size) (stack : List (Fin G.n)) (hs : σ) :
    List (Error G.n) :=
  match stack with
  | [] => []
  | s :: rest =>
    match choose V H s p hp hs fun x q hx => trial V H q (by rcases hx with h | h <;> omega) [x] hs with
    | none =>
      if he : p = G.size then .unclosed s s :: run V H p hp rest hs
      else .skipped s p (p + 1) :: run V H (p + 1) (by omega) (s :: rest) hs
    | some c =>
      let r := c.run H s rest hs
      if hf : r.failed then
        if he : p = G.size then
          match hr : r.stack with
          | [] => [] -- never: `Shrinks`
          | top :: around => .unclosed s top :: run V H p hp around r.hs
        else if hc : c.stop = p then .skipped s p (p + 1) :: run V H (p + 1) (by omega) r.stack r.hs
        else .skipped s p c.stop :: run V H c.stop c.le.2 r.stack r.hs
      else run V H c.stop c.le.2 r.stack r.hs
termination_by (G.size - p, weight G stack)
decreasing_by
  · exact Prod.Lex.right _ (weight_lt (List.suffix_cons _ _) (by simp))
  · exact Prod.Lex.left _ _ (by omega)
  · have hs' : c.stop = p := by have := c.le; omega
    have h := (c.run_stay H s rest hs hs').1.1
    have hr' : (c.run H s rest hs).stack = top :: around := hr
    rw [hr'] at h
    exact Prod.Lex.right _ (weight_lt ((List.suffix_cons _ _).trans h) (by have := h.length_le; simp at this ⊢; omega))
  · exact Prod.Lex.left _ _ (by omega)
  · exact Prod.Lex.left _ _ (by have := c.le; omega)
  · by_cases h : c.stop = p
    · rw [h]
      have hr := c.run_stay H s rest hs h
      exact Prod.Lex.right _ (weight_lt hr.1.1 (hr.2.resolve_left hf))
    · exact Prod.Lex.left _ _ (by have := c.le; omega)

/-- info: 'Nest.trial' depends on axioms: [propext, Classical.choice, Quot.sound] -/
#guard_msgs in
#print axioms trial

/-- info: 'Nest.run' depends on axioms: [propext, Classical.choice, Quot.sound] -/
#guard_msgs in
#print axioms run

end Nest
