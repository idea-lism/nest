import Lexer
/-! conformance.nest in the model. Prints the errors for each line of stdin, see scripts/prove. -/
namespace Nest

/-- A line that matches one of some words -/
def words (text : List Char) (ws : List (List Char)) (acts : List Act) (look : Look 5 := .none)
    (callee : Option (Fin 5) := none) : Line 5 where
  pat a b := ws.any fun w => a + w.length == b && (text.drop a).take w.length == w
  canBeEmpty := ws.any (·.isEmpty)
  acts := acts
  look := look
  callee := callee

theorem words_empty {text ws acts look callee p} (h : (words text ws acts look callee).pat p p) :
    (words text ws acts look callee).canBeEmpty := by
  simp [words] at h ⊢
  obtain ⟨w, hw, h, _⟩ := h
  exact h ▸ hw

def names : List String := ["main", "lam", "blk", "w", "head"]

def aStarC (text : List Char) (at_ : Nat) : Bool := ((text.drop at_).dropWhile (· == 'a')).head? == some 'c'

-- 0 main, 1 lam, 2 blk, 3 w, 4 head
def tScope (text : List Char) : Fin 5 → Scope 5 :=
  let tok := [Act.eff (.tok 1)]
  let fin := [Act.eff .fin]
  let begin := [Act.eff .begin]
  let lam := words text [['(']] begin (.scope 4) (some 1)
  let blk := words text [['(']] begin .none (some 2)
  let w := words text [['b']] begin .none (some 3)
  let a := words text [['a']] tok
  let close := words text [[')']] fin
  fun
  | 0 => ⟨[lam, blk, w, a, words text [['a', 'b']] tok], some fin⟩
  | 1 => ⟨[blk, a, close], some [.eff .fail]⟩
  | 2 => ⟨[lam, blk, w, a, close, words text [['c']] [.eff .fin, .eff .fail]], some [.eff .fail]⟩
  | 3 => ⟨[a, words text [['a', 'b']] fin, words text [['c'], []] fin (.re (aStarC text))], some [.eff .fail]⟩
  | 4 => ⟨[blk, words text [['a']] [], words text [['c']] fin], none⟩

abbrev t (text : List Char) : Grammar := { n := 5, scope := tScope text, size := text.length }

theorem t_valid (text : List Char) : Valid (t text) where
  empty := by
    intro (s : Fin 5) l hl p h
    match (s : Fin 5) with
    | 0 | 1 | 2 | 3 | 4 =>
      simp only [t, tScope, List.mem_cons, List.not_mem_nil, or_false] at hl
      rcases hl with rfl | rfl | rfl | rfl | rfl | rfl <;> exact words_empty h
  still := by
    intro (s : Fin 5) l hl h
    match s with
    | 0 | 1 | 2 | 3 | 4 =>
      simp [t, tScope] at hl
      rcases hl with rfl | rfl | rfl | rfl | rfl | rfl <;> first
        | simp [words] at h; done
        | constructor <;> simp [words, NoBegin, Leaves, Tidy, flat]
  eof := by
    intro (s : Fin 5) us h
    match s with
    | 0 | 1 | 2 | 3 | 4 => simp [t, tScope] at h <;> subst h <;> constructor <;> simp [NoBegin, Leaves, Tidy, flat]
  one := by
    intro (s : Fin 5)
    match (s : Fin 5) with
    | 0 | 1 | 2 | 3 | 4 => simp [t, tScope, words]
  trials := by
    intro (s : Fin 5) i _
    match (s : Fin 5) with
    | 0 | 1 | 2 | 3 | 4 => simp [nthTrial, firstTrial, t, tScope, words, Look.scope?]

def noHooks (text : List Char) : Hooks (t text) Unit where
  act _ _ _ s := ([], s)
  pred _ _ _ _ := false
  declared := by simp

/-- Neighbouring skips in one scope are one error, as in `_skip`. -/
def merge {n} : List (Error n) → List (Error n)
  | .skipped s a b :: es => match merge es with
    | .skipped s' a' b' :: es' => if s = s' ∧ b = a' then .skipped s a b' :: es' else .skipped s a b :: .skipped s' a' b' :: es'
    | es' => .skipped s a b :: es'
  | e :: es => e :: merge es
  | [] => []

def errors (text : List Char) : String :=
  let es := run (t_valid text) (noHooks text) 0 (Nat.zero_le _) [(0 : Fin 5)] ()
  " | ".intercalate <| (merge es).map fun
    | .skipped _ a _ => s!"1:{a + 1}: token error"
    | .unclosed s _ => s!"1:{text.length + 1}: unclosed {names[s.val]!}"

end Nest

def main : IO Unit := do
  let mut line ← (← IO.getStdin).getLine
  while line != "" do
    IO.println (Nest.errors (line.toList.filter (· != '\n')))
    line ← (← IO.getStdin).getLine
