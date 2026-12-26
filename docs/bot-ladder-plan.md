# Bot ladder implementation plan

This is the task-level plan for the specification in [`bot-ladder-spec.md`](bot-ladder-spec.md). It
is one phase per bot version: each phase produces a new, registered, documented bot and ends with a
recorded arena match against its predecessor.

**Prerequisite:** the match manager plan
([`match-manager-plan.md`](match-manager-plan.md), Phases 1–3) must be done first: headless `Match`
with result details, `BotRegistry`, `--arena` and `--show-records` are what every phase here uses
for verification.

Estimated effort is in developer-days and assumes familiarity with the code base; treat it as a
rough guide, not a commitment.

---

## Phase overview

| Phase | Bot | Addition | Est. effort | Risk |
| --- | --- | --- | --- | --- |
| 0 | — | Baseline measurements for `IterativeDeepeningV2` | 0.25 d | none |
| 1 | `DrawAwareV3` | Draw awareness: repetition table, fifty-move counter, `Bot::set_game_history` hook | 0.5–1 d | low |
| 2 | `AlphaBetaV4` | Alpha-beta pruning + MVV-LVA ordering + distance-aware mate scores | 1 d | medium |
| 3 | `KillerV5` | Killer moves + history heuristic ordering | 0.5 d | low |
| 4 | `QuiescenceV6` | Quiescence search (captures/promotions) | 1 d | medium |
| 5 | `PieceSquareV7` | Piece-square tables, no move generation in `evaluate` | 1 d | medium |
| 6 | `TranspositionV8` | `core/Zobrist`, `Board::get_hash`, transposition table | 2–3 d | high |
| 7 | `NullMoveV9` | Null-move pruning + LMR + PVS | 1–2 d | high |
| 8 | `EndgameEvalV10` | Pawn structure, bishop pair, king safety, tapered eval | 1.5–2 d | medium |

Cumulative: roughly 9–12 developer-days.

---

## Repeating recipe for every phase

1. Copy the previous bot's `bots/<Prev>.h/.cpp` to `bots/<New>.h/.cpp`, rename the class and guard,
   and apply the one addition from the spec. Do **not** modify the previous bot.
2. Add the constructor `explicit <New>(int move_time_ms = 2000)` (LR-2), reset all per-game state
   in it (LR-4), and override `set_time_control` (LR-2b) so the per-move budget is clamped to the
   remaining clock (the arena's default clock is 1 minute per player).
3. Register the bot in `bots/BotRegistry.cpp::make_default()`.
4. Run the verification block below (build, legacy game, ladder match, record).
5. Update `docs/bots.md` (new bot section + one row in the ladder results table),
   `docs/architecture.md` module map and the `README.md` bot list.
6. Commit, then move to the next phase only once the match threshold is met.

### Common verification block

```powershell
make                                    # no new -Wall warnings
.\main.exe --list-bots                  # new bot is listed
.\main.exe --arena <Previous> <New> --games 40 --think-ms 200
.\main.exe --show-records --bot <New>   # the new row is recorded
.\main.exe                              # legacy rendered game still works
cd tests; make; .\test_board.exe        # perft suite still passes
```

Expected: the new bot scores ≥ 60 % (≥ 55 % minimum) over the previous bot, every game ends with a
legal result (no `NoLegalMove`, investigate any `PlyCap`), no game hangs, and no game ends in
`Timeout` (the arena's default per-player clock is 1 minute; add `--verbose` on one short run to
confirm the bot times its moves inside its remaining clock).

---

## Phase 0 — Baseline

- **T0.1** Measure `IterativeDeepeningV2` at `--think-ms 200`: record the average move time, the
  depth reached in the start position and one tactical midgame position, and a rough nodes/second
  figure (temporary instrumentation is fine; do not commit debug prints in the search path).
- **T0.2** Add a "Ladder results" table skeleton to [`bots.md`](bots.md) with the columns: date,
  match (`A vs B`), games, score %, depth @ 200 ms, notes. Fill the `IterativeDeepeningV2` baseline
  row.
- **T0.3** Verify the arena's default opening list produces distinct games for a deterministic
  pairing (run `--arena NegamaxV1 IterativeDeepeningV2 --games 4 --verbose` and confirm different
  openings/colours; this is the sanity check every later phase relies on).

---

## Phase 1 — `DrawAwareV3`: draw awareness (stalemate, repetition, fifty-move rule)

**Goal:** make the search score drawn lines correctly — stalemate, threefold repetition and the
fifty-move rule are all draws (score `0`) — so the bot never walks into a draw when it is winning
and always takes one when it is losing.

Background: `IterativeDeepeningV2` already scores a **stalemate** as `0` (the terminal
`legal_moves == 0 && !in_check` check in `search` and in `evaluate`), so stalemate-in-1 is handled
today. It is blind to the other two draws, in two separate ways:

- **Inside the search** a line that repeats positions is valued as an ordinary position, so the bot
  thinks a repeating manoeuvre is winning (or misses that it is only drawing).
- **In the actual game** the bot only receives a `Board` cloned from the current 4-field FEN. It
  never sees the moves that led there, `Board` does not store the halfmove clock (`load_fen`
  discards it and `get_fen` does not emit it), and `Match` keeps its repetition table
  (`Match::positions`) and `Match::halfmove_clock` private. Even a perfect search therefore cannot
  know that a move completes a threefold repetition or the fifty-move draw.

This phase is deliberately first: every later search improvement (pruning, TT, selective search)
assumes a drawn line scores `0`, and the transposition table is keyed on position identity, which
is the same machinery repetition detection needs.

### Tasks

- **T1.1** Add the additive game-state hook to `Bot` (mirrors `Bot::set_time_control`):

  ```cpp
  virtual void set_game_history(const std::vector<std::string>& fens, int halfmove_clock) {}
  ```

  `fens` holds the 4-field FEN of every position the game has had so far, oldest first, ending with
  the current position; `halfmove_clock` is `Match::halfmove_clock` (half-moves since the last pawn
  move or capture). The default body is a no-op, so `RandomBot`, `NegamaxV1` and
  `IterativeDeepeningV2` are unchanged. Document the hook in `bots/Bot.h` and `docs/bots.md`.
- **T1.2** Call the hook from `Match::play_game` immediately before `get_move` (next to
  `set_time_control`), with the ordered position history and `this->halfmove_clock`. `Match`
  already keeps `positions` for threefold detection; add a `std::vector<string> position_history`
  (push the starting FEN and every position after a move) so the hook gets the ordered list. Update
  `docs/match.md` (loop steps and the `Match` fields). Existing bots are unaffected.
- **T1.3** Create `bots/DrawAwareV3.h/.cpp` from `IterativeDeepeningV2` (snapshot; do not modify
  V2), renaming class and guard (`DRAWAWAREV3_H`), keeping the iterative-deepening loop, the clock
  handling (`set_time_control`) and the plain negamax search.
- **T1.4** Repetition in the search: keep a position table in the bot
  (`std::unordered_map<string, int> repetition`), seeded at the start of `get_move` from the FEN
  history passed to the hook (one count per FEN), and add/remove one count around every
  `move_piece` / `undo_move` in `search` keyed on `board.get_fen()`. At node entry, if the current
  position's count reaches the draw threshold, return `{0, 0}` (a repetition is a draw). Use the
  same rule `Match` uses: three occurrences including the game history ends the game, so score it
  as a draw; a repeat that occurs entirely inside the search (two occurrences in the search stack)
  is also scored `0` so the search does not chase its own tail. Document the choice.
  *Note:* FEN-string keys are slow (one `get_fen()` per node). That is acceptable for an unpruned
  bot; the later transposition phase adds `Board::get_hash()` and the repetition table switches to
  the 64-bit key there (see T6.6).
- **T1.5** Fifty-move rule in the search: track the halfmove clock through the search — seed it
  from the `halfmove_clock` passed to the hook, reset it to `0` after a pawn move, promotion or
  capture, increment otherwise (the same rule as `Match`). When the count reaches `100` (or
  `count + ply >= 100` for the node being scored) return a draw score `0`. Checkmate still takes
  precedence over the fifty-move draw, exactly as in `Match` (keep the terminal check first).
- **T1.6** Stalemate: keep the existing terminal handling (`legal_moves == 0 && !in_check` → `0`)
  and add verification positions (K+Q vs K, K+R vs K, winning side to move) confirming the bot never
  plays a stalemating move while a win is available — the terminal `0` must be strictly worse than
  the winning material score.
- **T1.7** Register `DrawAwareV3` in `BotRegistry`, document it in `docs/bots.md` and record the
  ladder match.

### Verification

- Common verification block against `IterativeDeepeningV2`. Expect a win; the arena results should
  also show **fewer** `Threefold` / `FiftyMove` draws than V2 when V3 is winning, and more of them
  when V3 is losing (it should take the draw).
- Dedicated scenarios (use `--fen` plus a short scripted game, or a temporary unit check):
  - winning position where the only non-repeating move gives up material: the bot must break the
    repetition;
  - losing position with a perpetual/repetition available: the bot must take the draw;
  - halfmove clock at 98–99 with a winning side to move: the bot must reset the counter (pawn move
    or capture) or mate rather than allow a `FiftyMove` draw;
  - K+Q vs K and K+R vs K: no stalemate blunders, mate found.
- `make`, `main.exe --list-bots`, legacy `main.exe`, `tests/test_board.exe` all still pass.

---

## Phase 2 — `AlphaBetaV4`: alpha-beta pruning

**Goal:** search far deeper by pruning, without changing the evaluation.

### Tasks

- **T2.1** Create `bots/AlphaBetaV4.h/.cpp` from `IterativeDeepeningV2`, renaming class and guard
  (`ALPHABETAV4_H`). Keep the iterative-deepening loop in `get_move`; use the per-move `move_time_ms`
  constructor parameter (LR-2) as the search budget and override `set_time_control` (LR-2b) to clamp
  it to the remaining arena clock.
- **T2.2** Replace `search` with fail-soft alpha-beta:

  ```cpp
  int search(Board& board, int depth, int alpha, int beta, int ply, int isWhite);
  // leaf: depth == 0 -> evaluate * sign
  // for each ordered move:
  //     make; score = -search(board, depth - 1, -beta, -alpha, ply + 1, -isWhite); undo;
  //     if (score > best) { best = score; best_index = i; }
  //     if (best > alpha) alpha = best;
  //     if (alpha >= beta) break;                  // beta cutoff
  ```

  Return `{best_index, best}` through the existing `Bot::search` wrapper (LR-7); the wrapper maps
  the internal best `Move` back to its index in the root legal move list.
- **T2.3** Move ordering helper: build an indexed array of the legal moves, score each
  (promotion `get_piece_value(promoted)`; capture `get_piece_value(captured) - get_piece_value(mover)`;
  quiet `0`), and sort descending with the original index as a stable tie-breaker. Reuse the helper
  in the root and at internal nodes. Keep the root previous-best-move-first rule (search it first,
  then the sorted list) so the index of `best_move_last_iteration` stays valid.
- **T2.4** Distance-aware mate scores: terminal nodes return `-MATE_SCORE + ply` (side to move
  mated), the negation propagates, and `NEG_INF` stays below `-MATE_SCORE`.
- **T2.5** Clock: keep the `think_timeout` flag, check the clock at the top of the move loop (or
  every N nodes with a node counter); discard the interrupted iteration exactly as V2 does.
- **T2.6** Register `AlphaBetaV4` in `BotRegistry`; document it in `docs/bots.md` (search + ordering
  + mate distance + budget) and add a row to the ladder results table.

### Verification

- Common verification block against `IterativeDeepeningV2`. Expect a large score (this is the
  biggest jump in the ladder) and a deeper fixed-depth reach at 200 ms; record both in the table.
- Check a forced mate-in-1 position: the bot plays the mate.

---

## Phase 3 — `KillerV5`: killer moves and history heuristic

**Goal:** fewer nodes at the same depth through better quiet-move ordering.

### Tasks

- **T3.1** Create `bots/KillerV5.h/.cpp` from `AlphaBetaV4`.
- **T3.2** Add `int killer_moves[MAX_HISTORY][2]` (move-encoded or `Move`+valid flags) and
  `int history[64][64]`, both cleared at the start of each `get_move` (LR-4). Encode moves for the
  killer table as `from * 64 + to` (plus a promotion/flag tag if needed) so a slot is one `int`.
- **T3.3** On every beta cutoff by a **quiet** move: shift the ply's killer slots, insert the move,
  and add `depth * depth` to `history[from][to]`. Cap or age history if it grows large (halve on
  `get_move`, or clamp to `INT_MAX / 2`).
- **T3.4** Extend the ordering comparator: previous best (root) → captures/promotions (MVV-LVA) →
  killers (slot 1, then slot 2) → quiet moves by `history[from][to]` descending → original order.
  Note: never let a killer that is also a capture be double-counted; check captures first.
- **T3.5** Guarantee deterministic behaviour: total order with the original index as last key.
- **T3.6** Register, document, and record the ladder match.

### Verification

- Common verification block against `AlphaBetaV4`.
- Secondary evidence: count nodes at fixed depth 4 on a test position for V4 vs V5 (temporary
  instrumentation; expect a clear reduction). Record it in the docs table.

---

## Phase 4 — `QuiescenceV6`: quiescence search

**Goal:** eliminate horizon blunders by extending captures and promotions at the leaves.

### Tasks

- **T4.1** Create `bots/QuiescenceV6.h/.cpp` from `KillerV5`.
- **T4.2** Add `int quiesce(Board& board, int alpha, int beta, int ply, int isWhite)`:
  - `stand_pat = evaluate(board) * sign(isWhite)`; if `stand_pat >= beta` return it;
    `alpha = max(alpha, stand_pat)`; `best = stand_pat`.
  - Generate legal moves, keep only captures (`captured_piece != EMPTY`), en passant captures and
    promotions; order them with the V5 MVV-LVA helper.
  - For each: clock check (LR-6), `depth` guard (max quiescence depth e.g. 8 plies), make, recurse
    negamax `-quiesce(...)`, undo, update `best`/`alpha`, beta-cutoff break.
  - Do not call the main search terminal mate logic here; no moves to search simply returns
    `best`.
- **T4.3** In the main search, replace the `depth == 0` return with
  `return quiesce(board, alpha, beta, ply, isWhite);`.
- **T4.4** Keep the timeout discipline: a timeout inside quiescence sets the same `think_timeout`
  flag the iterative-deepening loop checks, and the partial iteration is discarded.
- **T4.5** Register, document, record the match.

### Verification

- Common verification block against `KillerV5`.
- Tactical sanity: a position where a free capture is available at the horizon must be taken; a
  position where the opponent can win a piece on the next move after a quiet capture chain must be
  avoided.

---

## Phase 5 — `PieceSquareV7`: piece-square tables

**Goal:** add positional knowledge and remove move generation from the leaf evaluation.

### Tasks

- **T5.1** Create `bots/PieceSquareV7.h/.cpp` from `QuiescenceV6`.
- **T5.2** Define `constexpr int PST[7][64]` in the `.cpp` anonymous namespace, one table per piece
  type (`PAWN..KING`, index `0` unused), oriented so index `0 = a8` (White's side at the bottom of
  the table). Standard compact centre/development tables; keep values small relative to material.
- **T5.3** Rewrite `evaluate`: loop `board.mailbox[0..63]`; for each non-empty piece add
  `sign * (get_piece_value(piece) + PST[type][oriented_square])`, where `oriented_square` is the
  square itself for White and `square ^ 56` for Black. No `get_legal_moves` calls; no terminal
  mate/stalemate branch (terminal detection stays in the search).
- **T5.4** Confirm the search still detects mate/stalemate (`legal_moves == 0` check before the
  leaf branch — keep it from V6).
- **T5.5** Sanity check the mirroring (`square ^ 56` for Black), e.g. by printing the eval of a
  position and its colour-mirrored copy (should be exactly negated).
- **T5.6** Register, document, record the match.

### Verification

- Common verification block against `QuiescenceV6`.
- Expect a large nodes/s improvement (evaluate no longer generates moves). Record it in the table.

---

## Phase 6 — `TranspositionV8`: Zobrist hashing and transposition table

**Goal:** stop re-searching positions that were already searched, and reuse depth across branches.

### Tasks

- **T6.1** Add `core/Zobrist.h/.cpp`: a deterministically generated key table (fixed seed, never
  `time()`), with keys for `(piece, square)` (12 pieces x 64 squares), side to move, 4 castling
  rights, and 8 en passant files. Build it once in a static/const accessor or at start-up.
- **T6.2** Add `uint64_t Board::get_hash()` (Doxygen-documented) that XORs the keys of every piece on
  the mailbox, the side-to-move key, the castling-rights keys and the en passant-file key. Do not
  change `move_piece`/`undo_move` or any state. This keeps perft semantics untouched — confirm with
  `tests/test_board.exe` and `--selftest`.
- **T6.3** Create `bots/TranspositionV8.h/.cpp` from `PieceSquareV7` with a fixed-size table
  allocated in the constructor (`std::vector<TTEntry>` of `1 << 20` entries is fine): key, depth,
  score, best `Move`, flag (`Exact`/`Lower`/`Upper`), and an occupied marker.
- **T6.4** Probe/store as in the spec: probe after terminal/leaf checks; narrow the window for bound
  entries; order the TT move first at internal nodes; store on exit; replace if empty/key mismatch
  with `new_depth >= old_depth`/key match. Normalise mate scores around storage (`score >=
  MATE_SCORE - MAX_PLY` → `score + ply` stored, `- ply` on probe, sign handled consistently).
- **T6.5** Add a small standalone sanity test (temporary, not in the search path): two positions
  differing only in side to move / castling / en passant must hash differently; a position reached
  by two move orders must hash identically (this is what makes the TT sound).
- **T6.6** Switch the repetition table introduced in V3 from FEN strings to `Board::get_hash()` keys
  (the table now gets a cheap 64-bit key per node instead of a `get_fen()` string); keep the
  halfmove-clock tracking and the draw scoring exactly as in V3.
- **T6.7** Register, document, record the match.

### Verification

- Common verification block against `PieceSquareV7`.
- `cd tests; make; .\test_board.exe; .\test_board.exe --selftest` — `Board` semantics unchanged.
- Run `.\main.exe --arena TranspositionV8 PieceSquareV7 --games 40 --think-ms 200` twice to check
  determinism (same score both times, TT does not introduce nondeterminism).

### Rollback

`core/Zobrist.*` and `Board::get_hash()` are additive: if the TT underperforms, the bot can be kept
out of the ladder without touching `core/`.

---

## Phase 7 — `NullMoveV9`: selective search

**Goal:** search deeper by pruning obviously-bad lines and reducing late quiet moves.

### Tasks

- **T7.1** Create `bots/NullMoveV9.h/.cpp` from `TranspositionV8`.
- **T7.2** Null-move pruning: `if (depth >= 3 && !in_check && has_non_pawn_material(side) &&
  !previous_was_null)` — make a null move by flipping `board.turn`, search with `-search(...,
  depth - 1 - R, ...)`, restore `board.turn`, and if the score `>= beta` return `beta` without
  propagating mate scores. Use `R = 2` (optionally `R = 2 + depth / 6`). Confirm the turn flip does
  not disturb `get_legal_moves`/`move_piece`/`undo_move` (they read `turn`) and test castling/ep
  positions explicitly; if any interaction appears, add a `Board` null-move helper instead.
- **T7.3** PVS: first move full window; subsequent moves `(alpha, alpha + 1)`, re-search on
  fail-high (`score > alpha && score < beta`).
- **T7.4** LMR: in the move loop, quiet moves with index >= 3 at `depth >= 3` searched at
  `depth - 2`; re-search full depth if the reduced result beats alpha.
- **T7.5** Make sure TT stores remain correct when searches are pruned/reduced (store the actual
  returned bound, never mark a reduced search as an exact search at full depth).
- **T7.6** Register, document, record the match.

### Verification

- Common verification block against `TranspositionV8`.
- Mate-in-1 / tactical sanity positions still solved (null-move must not hide a mate).
- No hang with `--ply-cap` games: any `PlyCap` in the arena output is a red flag.

---

## Phase 8 — `EndgameEvalV10`: refined, tapered evaluation

**Goal:** improve positional and endgame play with a real evaluation.

### Tasks

- **T8.1** Create `bots/EndgameEvalV10.h/.cpp` from `NullMoveV9`.
- **T8.2** Compute a `phase` value from remaining material (e.g. `knights + bishops + 2*rooks +
  4*queens`, clamped to `[0, 24]`) and evaluate each piece with two tables (middlegame, endgame),
  interpolating `(mg * phase + eg * (24 - phase)) / 24`.
- **T8.3** Pawn structure from `board.mailbox`: per file pawn counts (doubled, isolated) and passed
  pawn detection per pawn (no enemy pawn on the same or adjacent files ahead of it), with a
  rank-scaled bonus. Add a bishop-pair bonus.
- **T8.4** King safety: pawn-shield/shelter term for the king in the middlegame and king-activity
  term in the endgame (the middlegame/endgame king tables interpolated by phase).
- **T8.5** Tempo bonus for the side to move; all terms symmetric between colours (write a quick
  mirror sanity check as in T5.5).
- **T8.6** Register, document, record the match.

### Verification

- Common verification block against `NullMoveV9`.
- Record whether the evaluation still keeps nodes/s acceptable (compare with V9 at 200 ms).
- Final full pass: `make`, `main.exe` (legacy), `cd tests; make; .\test_board.exe`,
  `main.exe --list-bots` shows all bots V1–V10, `main.exe --show-records` shows one ladder row per
  step.

---

## Verification matrix

| After phase | Command | Expected |
| --- | --- | --- |
| 0 | `main.exe --arena NegamaxV1 IterativeDeepeningV2 --games 4 --verbose` | four games, varied openings/colours |
| 1 | `main.exe --arena IterativeDeepeningV2 DrawAwareV3 --games 40 --think-ms 200` | `DrawAwareV3` ≥ 60 %; no new `Timeout`/`NoLegalMove`; fewer `Threefold`/`FiftyMove` draws for a winning V3 |
| 2 | `main.exe --arena IterativeDeepeningV2 AlphaBetaV4 --games 40 --think-ms 200` | `AlphaBetaV4` ≥ 60 % |
| 3 | `main.exe --arena AlphaBetaV4 KillerV5 --games 40 --think-ms 200` | `KillerV5` ≥ 60 % |
| 4 | `main.exe --arena KillerV5 QuiescenceV6 --games 40 --think-ms 200` | `QuiescenceV6` ≥ 60 % |
| 5 | `main.exe --arena QuiescenceV6 PieceSquareV7 --games 40 --think-ms 200` | `PieceSquareV7` ≥ 60 % |
| 6 | `main.exe --arena PieceSquareV7 TranspositionV8 --games 40 --think-ms 200` + `.\test_board.exe --selftest` | `TranspositionV8` ≥ 60 %; selftest passes |
| 7 | `main.exe --arena TranspositionV8 NullMoveV9 --games 40 --think-ms 200` | `NullMoveV9` ≥ 60 % |
| 8 | `main.exe --arena NullMoveV9 EndgameEvalV10 --games 40 --think-ms 200` | `EndgameEvalV10` ≥ 60 % |
| any | `main.exe --list-bots` | every built bot listed |
| any | `main.exe` (no args) | legacy rendered game works |
| any | `cd tests; make; .\test_board.exe` | perft passes, exit 0 |

---

## Exit criteria for the bot ladder

1. `bots/` contains `DrawAwareV3`, `AlphaBetaV4`, `KillerV5`, `QuiescenceV6`, `PieceSquareV7`,
   `TranspositionV8`, `NullMoveV9` and `EndgameEvalV10`, each in its own `.h/.cpp` pair, each
   registered and documented.
2. Every step has a recorded match in `results/arena_results.csv` showing it beating its predecessor,
   and a row in the ladder results table in `docs/bots.md`.
3. `make`, the legacy `main.exe` game and `tests/test_board.exe` all still work; no bot returns an
   illegal move or hangs in an arena run.
4. `docs/bots.md`, `docs/architecture.md` and `README.md` list every new bot and the ladder order.

---

## Related documents

- [`bot-ladder-spec.md`](bot-ladder-spec.md) — the ladder, per-bot specifications, measurement rules, risks.
- [`match-manager-plan.md`](match-manager-plan.md) — the prerequisite arena plan.
- [`match-manager-spec.md`](match-manager-spec.md) — the arena design and results file.
- [`bots.md`](bots.md) — existing bots and how to add a new one.
- [`architecture.md`](architecture.md) — module map and known limitations.
- [`contributing.md`](contributing.md) — conventions and the pre-commit checklist.




