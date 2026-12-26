# Bot ladder specification

This document specifies the **bot ladder**: a sequence of new bot versions, each in its own files,
each adding one well-known search or evaluation technique on top of the previous version so that
playing strength increases version by version and every increment can be measured with the match
manager ([`match-manager-spec.md`](match-manager-spec.md)). The task-level implementation plan lives
in [`bot-ladder-plan.md`](bot-ladder-plan.md).

The ladder continues the version numbering already in `bots/`: `NegamaxV1` (fixed-depth negamax) and
`IterativeDeepeningV2` (iterative deepening + time budget + previous-best-move ordering), both of
which search with plain negamax and no pruning (see [`bots.md`](bots.md)).

---

## 1. Problem statement

The current bots share three fundamental weaknesses:

- **Draw blindness.** A stalemate is scored as a draw because it is a terminal node, but the bots
  cannot see threefold repetition or the fifty-move rule at all: `Board` does not keep the halfmove
  clock (`load_fen` discards it, `get_fen` does not emit it) and the bots never receive the game's
  move history (`Match::positions` and `Match::halfmove_clock` are private to `Match`). The search
  therefore values a repeating line as if it were a fresh position, and can neither avoid a draw
  when it is winning nor take one when it is losing.
- **No pruning.** `NegamaxV1` searches depth 3 and `IterativeDeepeningV2` reaches depth ~3–4 in its
  budget because every node visits every move. Alpha-beta alone typically buys 2–4 extra plies at
  the same cost.
- **A slow, shallow evaluation.** `evaluate()` calls `get_legal_moves` for both colours at every
  leaf (material + mobility + king-mobility penalty). This dominates the leaf cost and contains no
  positional knowledge beyond mobility, so the bots have no idea what a good square is, that a
  piece is hanging at the horizon, or that a passed pawn matters.

Without a stepped ladder, improvements arrive bundled together and cannot be attributed or measured;
and without new bot files each step, previous strengths cannot be re-played for comparison.

---

## 2. Goals

### 2.1 Goals (must have)

| # | Goal |
| --- | --- |
| G1 | Each ladder step is a **new, self-contained bot** (`bots/<Class>.h/.cpp`), snapshotting its predecessor rather than modifying it, so every version stays playable. |
| G2 | Each step adds **one technique** (or one tight group), so the arena can attribute the strength change to that addition. |
| G3 | Every ladder bot is registered in `BotRegistry` and measurable with `main.exe --arena`. |
| G4 | Each ladder bot scores clearly better than its predecessor in a recorded arena match, and its win is appended to `results/arena_results.csv`. |
| G5 | The bot order follows the standard engine-improvement order (draw awareness → search pruning → move ordering → quiescence → evaluation → hashing → selective search → refined evaluation). |
| G6 | Every ladder bot from V3 on scores drawn lines correctly (stalemate, threefold repetition, fifty-move rule) so it avoids handing out draws when winning and takes them when losing. |

### 2.2 Stretch goals

| # | Goal |
| --- | --- |
| S1 | An opening book or small book of lines so the stronger bots avoid repeating the same first moves. |
| S2 | Insufficient-material and dead-position detection in the search (neither `Match` nor the bots detect them today; repetition and fifty-move awareness are required, see V3). |
| S3 | A uniform "nodes searched" / "depth reached" statistic per move that the arena can report. |
| S4 | UCI wrapper so the ladder can be run in external GUIs and rating tools. |

### 2.3 Non-goals

- No NNUE, no machine learning, no external libraries.
- No rewrite of `Board`: the V8 hashing step is strictly additive (a hash function, not a change to
  make/unmake semantics).
- No breaking change to the `Bot` interface: ladder bots satisfy the existing methods, and any new
  hook (such as `set_game_history`, added by V3) is an additive virtual with a default no-op body,
  exactly like `set_time_control`.
- No change to `RandomBot`, `NegamaxV1` or `IterativeDeepeningV2` beyond the optional constructor
  parameter described in the match-manager plan (their behaviour must stay identical; the new hook
  has a no-op default, so they are untouched).

---

## 3. Common requirements for every ladder bot

| # | Requirement |
| --- | --- |
| LR-1 | Lives in `bots/<ClassName>.h/.cpp`, derived from `Bot`, include guard `UPPER_SNAKE_CASE`, Doxygen on every public declaration, one class per file pair (per [`contributing.md`](contributing.md)). |
| LR-2 | Constructor: `explicit <ClassName>(int move_time_ms = 2000)` — a **per-move** think-time budget in milliseconds. `0` or negative means "no clock" is not allowed; use a sane minimum. The match manager passes `--think-ms` here. |
| LR-2b | **Clock awareness.** Override `Bot::set_time_control(int remaining_ms, int increment_ms)` (added by the match manager, see [`match-manager-spec.md`](match-manager-spec.md) FR-20): store the remaining time and clamp the per-move search budget to it (`min(budget, remaining_ms)`); when a clock is supplied and no explicit per-move cap was set, derive the budget from the remaining time (for example `remaining_ms / 25`, never more than `remaining_ms`). A ladder bot must never lose on time under the arena's default **1-minute-per-player** clock (CR-11 of the match-manager spec). |
| LR-3 | Snapshot rule: the bot is self-contained (its own `search`/`evaluate`/helpers); it may copy code from its predecessor but must not `#include` or call it. The duplication is intentional, as between V1 and V2. |
| LR-4 | Per-game state is reset in the constructor, never between `get_move` calls only partially: a fresh instance per game must behave like a new bot (arena creates fresh bots per game). |
| LR-5 | `get_move` always returns a legal move (or `Move()` if none exists); every `move_piece` has a matching `undo_move` on every path, including timeouts and early exits. |
| LR-6 | The clock is checked inside recursive search (and inside quiescence, once introduced) so a game can never hang; an iteration interrupted by the clock is discarded, never played. |
| LR-7 | `Bot::search` implements the interface contract (index into the root legal move list + score from the side to move): ladder bots run an internal root search returning a `Move`+score and map it back to an index in their `search` wrapper. Document this in the header. |
| LR-8 | Registered in `bots/BotRegistry.cpp` (`make_default`) so `--list-bots` and `--arena` see it; a section is added to [`bots.md`](bots.md); the module map in [`architecture.md`](architecture.md) and the bot list in `README.md` gain the new bot. |
| LR-9 | `evaluate` returns centipawn-like values positive for White; mate scores use `MATE_SCORE` (2,000,000,000) minus/plus ply so a faster mate is preferred once search handles distances. |
| LR-10 | No new `-Wall` warnings; `tests/test_board.exe` keeps passing; `main.exe` with no arguments still runs the legacy game. |
| LR-11 | **Draw awareness.** A stalemate, a threefold repetition and the fifty-move rule are draws (score `0`). From V3 (`DrawAwareV3`) on, every ladder bot reads the game history and halfmove clock supplied through `Bot::set_game_history`, tracks both inside its own search (resetting the clock on pawn moves, promotions and captures) and scores drawn lines as `0`; checkmate always takes precedence over the fifty-move draw, matching `Match`. |

---

## 4. The ladder

| Version | Class / files | Addition | Why at this point |
| --- | --- | --- | --- |
| V3 | `DrawAwareV3` (`bots/DrawAwareV3.h/.cpp`) | Draw awareness: in-search repetition table, fifty-move counter, `Bot::set_game_history` hook | Must come before pruning/TT: every later score assumes drawn lines evaluate to `0`, and repetition detection is the same position-identity machinery the TT needs |
| V4 | `AlphaBetaV4` (`bots/AlphaBetaV4.h/.cpp`) | Alpha-beta pruning + simple move ordering | Biggest strength-per-line win; everything after it assumes a pruned search |
| V5 | `KillerV5` (`bots/KillerV5.h/.cpp`) | Killer moves + history heuristic ordering | Ordering only pays off once alpha-beta exists; fewer nodes at equal depth |
| V6 | `QuiescenceV6` (`bots/QuiescenceV6.h/.cpp`) | Quiescence search (captures/promotions at the horizon) | Needs good capture ordering (V5); removes horizon blunders |
| V7 | `PieceSquareV7` (`bots/PieceSquareV7.h/.cpp`) | Piece-square tables; evaluation without move generation | Positional knowledge + a much faster leaf evaluation |
| V8 | `TranspositionV8` (`bots/TranspositionV8.h/.cpp`) | Zobrist hash + transposition table | Needs stable move ordering (V5) and cheap eval (V7) to pay off; reuses work between depths and branches |
| V9 | `NullMoveV9` (`bots/NullMoveV9.h/.cpp`) | Null-move pruning + late move reductions + PVS | Selective search on top of a correct alpha-beta + TT base |
| V10 | `EndgameEvalV10` (`bots/EndgameEvalV10.h/.cpp`) | Pawn structure, bishop pair, king safety, tapered evaluation | Refines the evaluation once the search is strong enough to exploit it |

Each bot keeps everything from its predecessor unless a later row says otherwise.

### V3 — `DrawAwareV3`: draw awareness

Everything from V2 (same negamax core, evaluation, iterative deepening and clock handling), plus
correct scoring of the three drawn outcomes:

- **Game-state hook.** `Bot` gains one additive virtual, `set_game_history(const
  std::vector<std::string>& fens, int halfmove_clock)`, default no-op (like `set_time_control`).
  `Match::play_game` calls it before every `get_move` with the ordered FEN of every position in the
  game so far (including the current one) and `Match::halfmove_clock`. Existing bots are unchanged
  and can ignore it.
- **Threefold repetition.** The bot keeps a `std::unordered_map<string, int>` position table seeded
  from the history (one count per FEN) and incremented/decremented around every `move_piece` /
  `undo_move` in the search, keyed on `board.get_fen()`. A node whose position has occurred three
  times (including the game history) — or twice inside the search itself — returns score `0`.
- **Fifty-move rule.** Track the halfmove clock through the search: start from the value from the
  hook, reset on a pawn move, promotion or capture, increment otherwise; at `>= 100` the position is
  a draw (`0`). Keep checkmate detection first so a mate on the 100th half-move still wins.
- **Stalemate.** Already `0` via the terminal `legal_moves == 0 && !in_check` check; keep it and
  verify it with K+Q vs K / K+R vs K (no stalemate blunders when winning).
- Performance note: one `get_fen()` per node is slow but correct for this unpruned bot; V8
  (`TranspositionV8`) replaces the FEN keys with `Board::get_hash()`.
- Expected: beats V2 and produces fewer `Threefold` / `FiftyMove` draws when winning (and more when
  losing, because it takes the draw).

### V4 — `AlphaBetaV4`: alpha-beta pruning

- Replace negamax with fail-soft alpha-beta: `search(board, depth, alpha, beta, ...)`.
  Root keeps the iterative-deepening loop (depth 1, 2, … until `move_time_ms` is spent).
- Keep V2's evaluation (material + mobility + king-mobility penalty); switch from the game budget to
  the per-move budget (LR-2).
- Move ordering at every node, cheapest useful first:
  1. promotions and captures ordered by a simple MVV-LVA-style score (`get_piece_value(captured) -
     get_piece_value(mover)`),
  2. remaining quiet moves in generation order.
- At the root, the previous iteration's best move is searched first (as in V2).
- Mate score becomes distance-aware: return `MATE_SCORE - ply` (negated for the side to move) so a
  mate in 1 beats a mate in 3 once two mate lines compete.
- Clock check once per node (cheap counter or timestamp check every N nodes) with the same
  "discard incomplete iteration" rule as V2.
- Expected: +2–4 plies effective depth within the same budget; comfortably beats V2.

### V5 — `KillerV5`: killer moves and history heuristic

Everything from V4, plus better move ordering:

- **Killer moves**: two slots per ply (`killer_moves[ply][2]`, bounded by the maximum search ply, or
  a fixed array of size `MAX_HISTORY`); a quiet move that causes a beta cutoff is stored in the
  slot, shifting the previous killer to slot 2. Cleared at the start of each `get_move`.
- **History heuristic**: `history[from_square][to_square]` bonus added on a beta cutoff by a quiet
  move, with a bonus that prefers deeper cutoffs (e.g. `depth * depth`); halved or reset at the start
  of each `get_move` to keep values fresh.
- Ordering becomes: previous best move (root, and TT move once V8 exists) → promotions/captures
  (MVV-LVA) → killer moves → quiet moves by `history[from][to]` descending → generation order.
- Deterministic tie-breaking (`std::stable_sort` or explicit comparison with index as last key) so
  the bot stays deterministic.
- Expected: measurably fewer nodes for the same depth (record nodes at a fixed depth vs V4), and a
  higher score against V4 at equal time.

### V6 — `QuiescenceV6`: quiescence search

Everything from V5, plus:

- When `depth == 0`, call `quiesce(board, alpha, beta)` instead of `evaluate()` directly:
  - `stand_pat = evaluate(board)` (side-to-move relative); if `stand_pat >= beta` return it;
    `alpha = max(alpha, stand_pat)`.
  - Generate captures and promotions only, order them by MVV-LVA, and search each with the negamax
    window; stand-pat returns the best of the quiet result and the capture lines.
  - Safety guards: a maximum quiescence depth (e.g. 8 plies) and the clock check inside quiescence
    (LR-6); a "delta pruning" guard is optional.
  - Mate/stalemate: if no legal capture exists quiesce returns the stand-pat score; checkmate
    detection stays in the main search (`legal_moves == 0 && in_check`).
- Ordering for captures in quiescence can reuse V5's MVV-LVA helper.
- Expected: the bot stops hanging pieces at the horizon; the largest single jump after alpha-beta.

### V7 — `PieceSquareV7`: piece-square tables

Everything from V6, but the evaluation is replaced:

- `evaluate` = material (`get_piece_value` per piece from `board.mailbox`) + piece-square-table value
  for each piece, plus a small king-safety term if desired (the king PST covers castled placement).
- **No move generation inside `evaluate`** — this removes the mobility-by-move-generation cost that
  currently dominates the leaf. This alone is a large nodes-per-second win.
- Tables are `constexpr int PST[7][64]` (indexed by piece type, `PAWN..KING`, `0` unused), oriented
  for White with `0 = a8`, so for Black mirror the square with `square ^ 56` (flip rank). Do **not**
  use `63 - square`: that also mirrors files and breaks king/queen-side symmetry. Sanity check: a
  White pawn on e2 and a Black pawn on e7 must have the same value.
- Values in centipawns, small compared to material (e.g. ±50 for pawns, ±30 for pieces, king table
  discouraging the centre in the middlegame).
- Terminal detection stays in the search (`legal_moves == 0`), not in `evaluate`; the `evaluate`
  doc comment must be updated accordingly.

### V8 — `TranspositionV8`: Zobrist hashing and transposition table

Everything from V7, plus:

- **`core/Zobrist.h/.cpp`** (new, additive; `core/` stays free of bot dependencies): a fixed table of
  pseudo-random 64-bit keys for `(piece, square)`, side to move, castling rights and en passant
  file. Keys are generated deterministically at start-up (fixed seed, splitmix64/mt19937 with a
  constant seed, never `time()`) so hash values are stable and testable.
- **Hash access on `Board`**: a `uint64_t get_hash()` that XORs the keys for the current placement,
  side to move, castling rights and en passant square, computed from the bitboards/mailbox. This
  first version is computed from scratch (no make/unmake changes, so perft semantics are untouched);
  an incremental hash inside `move_piece`/`undo_move` is an optional later optimisation with its own
  perft verification.
- **Transposition table** (owned by the bot, allocated in its constructor):
  - fixed power-of-two size (e.g. `1 << 20` entries), index `hash & (size - 1)`;
  - entry: `uint64_t key`, `int depth`, `int score`, `Move best_move`, `enum Flag { Exact, Lower,
    Upper }` with a validity sentinel for empty entries;
  - probe after the `depth == 0`/terminal checks; return immediately on an exact hit with enough
    depth, narrow alpha/beta on bound hits; use the stored move for ordering at every node;
  - store on exit; replace when the slot is empty, when the key differs and `new_depth >=
    old_depth`, or when the key matches (always refresh);
  - **mate-score normalisation**: store `score` ply-adjusted (e.g. `MATE_SCORE - distance`) and undo
    it on probe, otherwise mates are reported at the wrong distance.
- Expected: fewer nodes at fixed depth, deeper search in the same time, clear win over V7.

### V9 — `NullMoveV9`: selective search

Everything from V8, plus the standard selective-search trio:

- **Null-move pruning**: when `depth >= 3`, not in check, the side to move has a non-pawn piece and
  the previous move was not a null move, make a "null move" (flip the side to move without moving a
  piece) and search with `depth - 1 - R` (R = 2); if the result is `>= beta` return beta. Never
  return a mate score from a null-move cutoff. `Board` has no null-move support today, so either
  flip/restore `board.turn` around the call (safe: `get_legal_moves`/`move_piece` only read `turn`),
  or add a `Board` helper if the flip turns out to affect castling/ep state — document the choice.
- **Late move reductions (LMR)**: in the move loop, quiet moves after the first few (e.g. index >= 3
  at depth >= 3) are searched with a reduced depth (`depth - 2`), and re-searched at full depth only
  if the reduced search beats alpha.
- **Principal variation search (PVS)**: after the first move, search the rest with a zero window
  `(alpha, alpha + 1)` and re-search at full window on a fail-high.
- Keep the clock check inside every loop (LR-6).
- Expected: another 1–2 plies effective depth; beats V8.

### V10 — `EndgameEvalV10`: refined, tapered evaluation

Everything from V9, plus an evaluation upgrade on top of the V7 piece-square tables:

- **Pawn structure**: doubled pawns (per extra pawn on a file), isolated pawns, passed pawns with a
  rank-based bonus (bonus grows as the pawn advances); computed from the pawn bitboards if exposed
  by `Board`, otherwise by scanning `board.mailbox` for pawns and their files/ranks.
- **Bishop pair** bonus (+30–50 for having both bishops).
- **King safety**: pawn shield in front of a castled king in the middlegame; king activity bonus in
  the endgame (no enemy queens / low material).
- **Tapered evaluation**: interpolate between a middlegame and an endgame score using a phase value
  derived from remaining material (e.g. `phase = knights + bishops + 2*rooks + 4*queens`, clamped),
  so the king PST can be aggressive in the endgame and cautious in the middlegame.
- Optional cheap mobility from attack masks (using `square_mobility` per piece) only if the leaf
  cost stays acceptable — measure before keeping.
- Add a tempo bonus (+10–20 for the side to move).
- Expected: better endgame and positional play; beats V9.

### Optional V11 (stretch, not required by this initiative)

- Opening book (S1).
- Insufficient-material / dead-position detection in the search (S2).
- Aspiration windows in iterative deepening (narrow window around the previous score, widen on
  fail).
- Extensions (check extension, singular extension) and futility pruning.
- UCI wrapper (S4).

---

## 5. Measuring a step

Every ladder bot is evaluated with the match manager:

```powershell
make
.\main.exe --arena IterativeDeepeningV2 DrawAwareV3 --games 40 --think-ms 200
.\main.exe --arena DrawAwareV3 AlphaBetaV4 --games 40 --think-ms 200
.\main.exe --arena AlphaBetaV4 KillerV5 --games 40 --think-ms 200
```

- **Time control.** The arena plays every game with a per-player clock that defaults to **1 minute
  per player** (`--time-ms 60000`, `--increment-ms 0`); running out of time is a loss (`Timeout`).
  Ladder matches normally add `--think-ms 200` (or similar) to keep them fast; either way, any
  `Timeout` in the `--verbose` output is a bug in the bot's clock handling (LR-2b), not a result —
  fix the bot before recording the match.
- **Equal think time** per move (`--think-ms`) makes the match a fair strength comparison. Games are
  independent, so `--threads N` can be added to speed long ladder matches up (the per-game results
  depend only on the game index; clocked bots may vary slightly per game with thread scheduling, so
  re-run a borderline match sequentially before rejecting a bot). Use `--watch` instead when you
  want to see the new bot play.
- **Acceptance per step**: the new bot scores **at least 60 %** over the previous bot in at least 40
  games (20 openings x 2 colours through the arena's alternate-colours/opening scheme), with no
  illegal moves and no abnormal terminations (`NoLegalMove` or `PlyCap` games must be investigated).
  With deterministic bots 40 games is 20 distinct positions played from both sides; treat a score
  below 55 % as "re-run with more openings/time before accepting".
- Record the result row via the arena (the row is appended automatically) and paste the summary in
  `docs/bots.md` (a "Ladder results" table, one row per step: date, match, games, score %, nodes/s
  or depth reached at 200 ms if measured).
- Secondary, non-game evidence per step (record in the same table):
  - **nodes/s** or **depth reached in 200 ms** from a fixed test position (start position and a
    tactical midgame position), which shows whether a step improved search efficiency;
  - for ordering-only steps (V5), **nodes at fixed depth** vs the predecessor (should drop);
  - for evaluation changes (V7, V10), a quick tactical sanity set (does the bot still find a mate
    in 1 and avoid losing a hanging queen);
  - for **V3 (`DrawAwareV3`)**, the count of `Threefold` and `FiftyMove` results in the
    `--verbose` arena output (a winning V3 should draw fewer games by repetition/fifty-move than
    V2) and the four draw-awareness scenarios in the plan's Phase 1 verification (break a
    repetition when winning, take one when losing, reset a near-100 halfmove clock, no K+Q/K+R
    stalemate blunder).

---

## 6. Acceptance criteria

1. For every step V3–V10: the bot exists in its own `bots/<Class>.h/.cpp` pair, is registered in
   `BotRegistry`, is listed by `main.exe --list-bots`, and is documented in `docs/bots.md`
   (section per bot, plus a row in the ladder results table).
2. Each step beats its predecessor in a recorded arena match with the score threshold above, and
   the appended row is visible in `main.exe --show-records`.
3. Every ladder bot returns legal moves only; an arena run shows no `NoLegalMove` terminations and
   no hangs (time checks honoured).
4. `make` builds without new warnings, `tests/test_board.exe` still passes (especially after the V8
   `Board::get_hash` addition), and `main.exe` with no arguments still plays the legacy game.
5. `docs/bots.md`, `docs/architecture.md` (module map) and `README.md` (bot list) list every new
   bot; the ladder results table in `docs/bots.md` has one row per step with real measured numbers.

---

## 7. Risks and pitfalls

| Risk | Why it matters here | Mitigation |
| --- | --- | --- |
| **Piece-square table orientation** | Squares are `0 = a8 .. 63 = h1`, so a table written for "rank 1 at the bottom" is upside down; Black needs a rank mirror (`square ^ 56`, *not* `63 - square`, which also mirrors files and breaks king/queen side symmetry) | Sanity-test one White and one Black piece on mirrored squares; keep tables `constexpr` and documented |
| **Mate scores in the transposition table / alpha-beta** | Storing a raw `MATE_SCORE ± n` and retrieving it at a different ply reports the mate at the wrong distance, and a null-move cutoff can fabricate a mate | Store ply-adjusted scores and undo on probe; never return mate scores from null-move cutoffs |
| **Quiescence blow-up / hangs** | Capture chains can explode, and a missing clock check inside quiescence freezes a game | Cap quiescence depth and check the clock in the quiescence loop; the arena's `--ply-cap` bounds a game but not a single move |
| **Killer/history arrays out of bounds** | Ply depth can exceed a small fixed array | Size killer arrays by `MAX_HISTORY` (1024) or by the bot's maximum search depth, and guard with `ply < size` |
| **History heuristic noise** | History values grow unbounded and overflow or drown MVV-LVA | Cap/age values (halve at move start or use a bounded bonus); keep captures before killers in ordering |
| **Zobrist hash incomplete** | A hash missing side-to-move, castling rights or en passant causes false TT hits and illegal/bizarre moves | Include all four components; add a test that positions differing only in each component hash differently; never hash only the placement |
| **TT entry size / collision** | Wrong replacement or stale entries silently corrupt search results | Verify the stored 64-bit key on probe; use exact hits only up to stored depth; replace on `depth >= stored`; keep the TT per bot instance |
| **Copy-paste drift between snapshots** | Each bot is a copy with one addition; a bug fixed in V6 may still live in V5 | Keep each snapshot frozen as a historical version (like V1/V2); fix forward in the newest bot and note it in the docs |
| **Deterministic identical games** | The arena must vary openings/colours or 40 games would be one game repeated 40 times | Covered by the match manager spec (FR-7/FR-8); always use `--arena` defaults (not `--fen`) for ladder matches |
| **Clock granularity too coarse** | Checking `high_resolution_clock` at every node is slow; checking only at the root overshoots the budget | Check the clock every N nodes (e.g. 1024) or once per node on a cached counter; discard incomplete iterations |
| **Evaluation changes silently breaking terminal logic** | V7/V10 remove the mate/stalemate branch from `evaluate`; if the search also drops it, a bot will walk into mate | Keep terminal detection (`legal_moves == 0`) in the search; test a mate-in-1 position per ladder bot |
| **Draw perception costs too much** | Keying repetition detection on `get_fen()` strings is one FEN serialisation per search node, which is slow at depth and makes the bot weaker in the arena | Measure V3's nodes/s against V2 and record it; V8 replaces the FEN keys with `Board::get_hash()` (`T6.6` of the plan); never drop the draw checks, only speed up the key |
| **Draw rule ordering differs from `Match`** | `Match` checks checkmate, then the fifty-move rule, then threefold repetition (fifty-move takes precedence) — a bot that tests them in another order can disagree with the referee about the result of a line | Mirror `Match`'s order and reset rule exactly (reset the clock on pawn moves, promotions and captures; checkmate first), and cover the near-100 halfmove-clock scenarios in the Phase 1 verification |

---

## 8. Related documents

- [`bot-ladder-plan.md`](bot-ladder-plan.md) — phase-per-bot implementation plan, tasks and verification.
- [`match-manager-spec.md`](match-manager-spec.md) — the arena and results file used to measure each step.
- [`bots.md`](bots.md) — the `Bot` interface, the existing bots, adding a new bot.
- [`architecture.md`](architecture.md) — module responsibilities and known limitations.
- [`contributing.md`](contributing.md) — conventions and the pre-commit checklist.




