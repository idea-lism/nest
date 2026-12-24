import Lexer
/-! At the end of input, the error "unclosed s" closes `s` itself: no `.fail` behind an `.end`. -/
namespace Nest
variable {G : Grammar} {σ : Type}

/-- `todo` is still to run; `s0` was the stack before the action -/
def Inv (s0 : List (Fin G.n)) (r : Run G σ) (todo : List Eff) : Prop :=
  if r.failed then r.stack = s0 else r.stack = s0 ∨ .fail ∉ todo

theorem inv_eff {s0 : List (Fin G.n)} {callee a b} {r : Run G σ} {e todo}
    (hp : (e :: todo).Pairwise fun a b => ¬(a = Eff.fin ∧ b = Eff.fail)) (hb : e ≠ .begin)
    (h : Inv s0 r (e :: todo)) : Inv s0 (eff callee a b r e) todo := by
  have weaken : Inv s0 r todo := by
    unfold Inv at h ⊢
    split <;> simp_all
    rcases h with h | h
    · exact .inl h
    · exact .inr h.2
  unfold eff
  split
  · exact weaken
  · rename_i hd
    simp [Run.done] at hd
    cases e with
    | tok => simpa [Inv, hd.1] using weaken
    | begin => exact absurd rfl hb
    | fin =>
      have : Eff.fail ∉ todo := fun hm => (List.pairwise_cons.mp hp).1 _ hm ⟨rfl, rfl⟩
      simp [Inv, hd.1, this]
    | fail => simpa [Inv, hd.1] using h

theorem inv_effs {s0 : List (Fin G.n)} {callee a b} (es : List Eff) {r : Run G σ} {todo}
    (hp : (es ++ todo).Pairwise fun a b => ¬(a = Eff.fin ∧ b = Eff.fail)) (hb : .begin ∉ es)
    (h : Inv s0 r (es ++ todo)) : Inv s0 (es.foldl (eff callee a b) r) todo := by
  induction es generalizing r with
  | nil => exact h
  | cons e es ih =>
    simp at hb
    exact ih (List.pairwise_cons.mp hp).2 hb.2 (inv_eff hp (Ne.symm hb.1) h)

theorem Inv.sub {s0 : List (Fin G.n)} {r : Run G σ} {t t'} (hs : t'.Sublist t) (h : Inv s0 r t) : Inv s0 r t' := by
  unfold Inv at h ⊢
  split <;> simp_all
  exact h.imp_right fun h hm => h (hs.subset hm)

theorem inv_acts (H : Hooks G σ) {s0 : List (Fin G.n)} {callee a b} (us : List Act) {r : Run G σ}
    (hp : Tidy G us) (hb : NoBegin G us) (h : Inv s0 r (flat G us)) : Inv s0 (acts H callee a b us r) [] := by
  induction us generalizing r with
  | nil => exact h
  | cons u us ih =>
    have hb' : NoBegin G us := fun a ha => hb a (by simp [ha])
    have hu := hb u (by simp)
    have hf : flat G (u :: us) = flat G [u] ++ flat G us := by simp [flat]
    unfold Tidy at hp
    rw [hf] at hp h
    refine ih (List.pairwise_append.mp hp).2.1 hb' ?_
    unfold act
    split
    · exact h.sub (List.sublist_append_right _ _)
    · cases u with
      | eff e => simp [flat] at hp h; exact inv_eff (by simpa [flat] using hp) hu (by simpa [flat] using h)
      | hook k =>
        have hs := H.declared k a b r.hs
        simp only [flat, List.flatMap_cons, List.flatMap_nil, List.append_nil] at hp h
        refine inv_effs _ (hp.sublist (hs.append_right _)) (fun hm => hu (hs.subset hm)) ?_
        exact (Inv.sub (hs.append_right _) h)

theorem unclosed_closes_itself (V : Valid G) (H : Hooks G σ) (p hp stack hs) :
    ∀ a b, Error.unclosed a b ∈ run V H p hp stack hs → a = b := by
  fun_induction run V H p hp stack hs <;> intro a b hm
  case case2 ih =>
    rcases List.mem_cons.mp hm with h | h
    · cases h; rfl
    · exact ih _ _ h
  case case5 s rest _ _ _ c _ r hf hr ih =>
    rcases List.mem_cons.mp hm with h | h
    · have hstop : c.stop = G.size := by have := c.le; omega
      have hi : Inv (s :: rest) r [] :=
        inv_acts H c.acts (c.stay hstop).tidy (c.stay hstop).noBegin (by simp [Inv])
      simp [Inv, hf, hr] at hi
      cases h
      exact hi.1.symm
    · exact ih _ _ h
  all_goals simp_all
  all_goals (rename_i ih; exact ih _ _ hm)

/-- info: 'Nest.unclosed_closes_itself' depends on axioms: [propext, Classical.choice, Quot.sound] -/
#guard_msgs in
#print axioms unclosed_closes_itself

end Nest
