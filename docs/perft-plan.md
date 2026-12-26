# Perft performance implementation plan

This is the task-level plan for the specification in [`perft-spec.md`](perft-spec.md). It is ordered so
that every phase is independently shippable, independently measurable, and verified by perft before
the next one starts.

Estimated effort is in developer-days and assumes familiarity with the code base; treat it as a
rough guide, not a commitment.

---

## Phase overview

| Phase | Scope | Rate after (start, depth 5) | Est. effort | Risk | Touches |
| --- | --- | --- | --- | --- | --- |
| 0 | Record the baseline | 0.63 M/s | 0.25 d | none | docs |
| 1 | Make/unmake perft driver, CLI, timing, divide, reference mode | 1.57 M/s (same flags) | 1–1.5 d | low | `tests/` |
| 2 | Optimised build (`-O2 -g`) | 11.2 M/s | 0.25 d | none | both Makefiles |
| 3 | Core hot-path clean-up (seven small changes) | target ≥ 20 M/s | 1.5–2 d | medium | `core/`, `bots/`, `tests/` |
| 4 | Legal move generator (+ optional hashing / threads) | 13.2–17.8 M/s measured in Phase 1; 40 M/s+ target | 2–4 d | medium/high | `core/`, `tests/` |
| 5 | Optional: bitboards, attack tables, representation rewrite | 100 M/s+ | 10–20 d | very high | `core/` |
| 6 | Follow-on: search work unlocked by a fast `Board` | n/a | 3–6 d | medium | `bots/` |

Phases 1 and 2 alone deliver the headline result: **the full six-position depth-5 suite in ~42
seconds, and the start position at depth 6 in ~11 seconds**, without touching a single line of the
rules engine.

---

## Phase 0 — Record the baseline

**Goal:** have a written reference point before anything changes.

- **T0.1** Add a "Performance baseline" table to [`testing.md`](testing.md) with the numbers from
  `perft-spec.md` §1, including date, compiler version and flags.
- **T0.2** Note the measurement protocol (`perft-spec.md` §6) next to the table so future numbers stay
  comparable.
- **T0.3** Decide and write down the two benchmark cases used throughout: start position depth 5 and
  Kiwipete depth 4.

**Verification:** none needed (documentation only).

---

## Phase 1 — Make/unmake perft driver

**Goal:** stop rebuilding the board from a FEN string at every node, and make the harness usable from
the command line.

### Tasks

- **T1.1** Add a `Board&`-based perft to `tests/test_board.cpp`, keeping the current algorithm
  (legality via `move_is_legal` first, so this task changes *one* thing):

  ```cpp
  /**
   * @brief Counts the leaf nodes reachable from @p board by making and unmaking moves.
   *
   * @param board Position to search; restored to its original state on return.
   * @param depth Number of plies to search.
   * @return Number of leaf nodes found.
   */
  long long perft(Board& board, int depth) {
      if (depth == 0) {
          return 1;
      }
      long long total = 0;
      array<Move, 255> moves = board.get_pseudolegal_moves(board.board, board.turn);
      for (int i = 0; i < 255; i++) {
          Move move = moves[i];
          if (move.moved_piece == EMPTY) break;
          if (!board.move_is_legal(move)) continue;
          board.move_piece(move);
          total += perft(board, depth - 1);
          board.undo_move(move);
      }
      return total;
  }
  ```

  Construct the `Board` **once** in `test_move_generation_posN` (outside the timed region) and pass
  it in. Do not construct a `Board` inside the recursion.

- **T1.2** Rename the existing FEN-per-node driver to
  `perft_reference(int depth, string fen_string, bool render, bool verbose, Move last_move)` and keep
  it working unchanged; it is the oracle for CR-2 and the only way to produce the old verbose output
  with `render = true`.

- **T1.3** Add argument parsing in `main(int argc, char** argv)`:

  | Flag | Meaning |
  | --- | --- |
  | (none) | Today's quick suite, exit `0`/`1` |
  | `--all` | All six positions at the default depth |
  | `--position N` | Position 1..6 (with `--depth D`, default 5) |
  | `--depth D` | Depth for `--position` / `--all` |
  | `--verbose` | Per-root-move counts plus the total |
  | `--divide` | Per-root-move counts only |
  | `--reference` | Use the FEN-per-node driver instead of the fast one |
  | `--bench` | Fixed benchmark (start depth 5, Kiwipete depth 4) printing nodes/second |

  Print a usage line and return a non-zero code for unknown flags or out-of-range positions.

- **T1.4** Add nodes/second to the result line, e.g.

  ```text
  Position: 1   Depth: 5 ply   Nodes: 4865609   Expected: 4865609   Time: 433ms   11.2 Mnps   Passed
  ```

  Keep the existing column style, keep `Passed`/`Failed` at the end, and keep the "stop the loop at the
  first failing ply" behaviour.

- **T1.5** Use one make/unmake per move instead of `move_is_legal()` + `move_piece()`:

  ```cpp
  int mover = board.turn;
  ...
  board.move_piece(move);
  if (board.is_in_check(mover)) {
      board.undo_move(move);
      continue;
  }
  total += perft(board, depth - 1);
  board.undo_move(move);
  ```

  Measured effect: +18 % (11.2 → 13.2 M nodes/s). `move_is_legal` takes the moving colour from
  `board[move.start_square]`; `board.turn` before the move is that same colour, so the two checks are
  equivalent.

- **T1.6** Add bulk counting at depth 1: when `depth == 1`, add 1 and continue instead of recursing.
  Measured: depth 6 of the start position at 17.8 M nodes/s (no measurable change at depth 5).

- **T1.7** Implement `--divide` by running the same loop at the root and printing each legal move with
  its subtree count. Reuse the existing coordinate formatting from the `verbose` block (including the
  `e1h1` castling convention) — move it into a helper rather than duplicating it.

- **T1.8** Extend the `legal_moves_ply[]` arrays where published values are missing (position 5 stops
  at depth 5; position 6 already has depths 1..8) — per EC-6, take values from the Chess Programming
  Wiki perft page or an independent engine, never from this engine's own output.

- **T1.9** Update [`testing.md`](testing.md): new commands, new output format, the fact that the
  driver no longer round-trips through FEN, and the new timings.

### Verification

```powershell
cd tests
make
.\test_board.exe                                  # quick suite, exit 0
.\test_board.exe --position 1 --depth 5           # 4,865,609 in a few seconds
.\test_board.exe --position 2 --depth 5           # 193,690,690
.\test_board.exe --position 6 --depth 4           # 3,894,594
.\test_board.exe --all --depth 4 --reference      # slow oracle run
.\test_board.exe --all --depth 4                  # must match the reference run exactly
.\test_board.exe --position 1 --depth 2 --divide  # 20 lines summing to 400
```

Expected: every count identical to the values already in the arrays (CR-1, CR-2).

### Rollback

Test-only change; `git revert` restores the previous harness.

---

## Phase 2 — Optimised build

**Goal:** stop leaving a 7x speed-up on the table.

- **T2.1** Change `CFLAGS` in [`Makefile`](../Makefile) and [`tests/Makefile`](../tests/Makefile) to
  `-O2 -g -Wall -std=c++17` (keep the SFML include/library paths exactly as they are, per EC-5).
- **T2.2** Optional: add a `debug` target (or an `OPT ?= -O2` variable) so an unoptimised build stays
  one command away when stepping through a debugger.
- **T2.3** Re-run the Phase 1 verification in the new build and record the numbers in the
  `testing.md` baseline table — expectation: 1.57 → 11.2 M nodes/s on start depth 5.

Do **not** add `-march=native` to the checked-in Makefiles: it makes the binaries non-portable and the
gain on a move generator this size is small.

### Verification

Same commands as Phase 1; every count must still match. Optimisation can expose latent undefined
behaviour, so this is a real check, not a formality.

---

## Phase 3 — Core hot-path clean-up

**Goal:** make the rules engine itself cheap enough that the search — not just perft — benefits. Every
task below is independent: do them one at a time, measure after each, and keep only what pays.

| Task | Change | Expected effect | Notes |
| --- | --- | --- | --- |
| **T3.1** | `get_pseudolegal_moves(const array<int, 64>& board, int turn)`, plus an overload that uses `this->board` | removes a 256-byte copy per node | Keep the existing "reads `this->en_passant_square`" behaviour; `Board.h` documents it |
| **T3.2** | Move `Move::Move()` and `Move::Move(int, int, int, int, int)` into `Move.h` (inline / `constexpr`); leave `operator==` in `Move.cpp` | removes 255 out-of-line constructor calls per node from `moves.fill(Move())`, plus one per generated move | Keep `Move.cpp` in both Makefiles; no file churn |
| **T3.3** | Write one terminator (`moves[n_moves] = Move()`) instead of `moves.fill(Move())` | small on its own; larger once a counted `MoveList` exists | Every caller already stops at the first `EMPTY`; re-audit the list in `perft-spec.md` §7 |
| **T3.4** | Track `white_king_square` / `black_king_square`; make `is_in_check(color)` use them instead of the 64-square scan | removes a 64-iteration scan per candidate move | Update `load_fen`, `move_piece` (king move **and** castling) and `undo_move`; also lets `evaluate()` drop its own king search |
| **T3.5** | Fixed-size history (`std::array<unsigned char, MAX_HISTORY>` + `std::array<int, MAX_HISTORY>` + a size counter) instead of the two `std::vector` members | no allocation or reallocation inside search | Add `MAX_HISTORY` (1024 is plenty) and reset the counter in `load_fen` |
| **T3.6** | Share `steps_in_direction` and the FEN symbol map between all `Board` objects (file-local static table, built once) | 3.8 µs and ~4 KB per `Board` construction | The table is a pure function of the square; assert it once against the current loop |
| **T3.7** | Extract rendering into `core/Renderer.h/.cpp` (owns the `sf::RenderWindow`, textures, `setup_render`, `update_render`, texture loading); `Board` keeps at most a `bool render` | `Board` construction ~320 µs → a few µs; `core/` no longer needs SFML | Update `Match` (window setup, event pumping, 2 s / 10 s pauses), the render path in `tests/test_board.cpp`, `main.cpp`, both Makefiles, and `architecture.md` / `board.md` |

### Order inside the phase

1. T3.1, T3.2, T3.3 — mechanical, no behaviour change.
2. T3.4, T3.5 — new state in `Board`; perft proves the make/unmake symmetry immediately.
3. T3.6 — shared tables.
4. T3.7 — the refactor; do it last, on its own commit, so it is easy to review and revert.

### Verification

After **each** task:

```powershell
cd tests
make
.\test_board.exe --all --depth 4      # counts must match exactly
.\test_board.exe --bench              # record nodes/second
cd ..
make                                  # main.exe must build
.\main.exe                            # must still start a game
```

Expect the first four tasks to be worth a combined 1.5–2x. If a task measures as noise, drop it and
say so in the commit message (EC-4).

---

## Phase 4 — Legal move generator

**Goal:** stop making and unmaking a move just to find out whether it is legal. This is the last big
win available without a board-representation rewrite, and it speeds up the search as much as perft.

### Tasks

- **T4.1** Add a legal generator alongside the existing one rather than replacing it:

  ```cpp
  /**
   * @brief Generates every legal move for @p turn on @p board.
   */
  array<Move, 255> get_legal_moves(const array<int, 64>& board, int turn);
  ```

  Keep `get_pseudolegal_moves` untouched — it stays the reference implementation and the oracle that
  the legal generator is tested against.

- **T4.2** Implement the legality filter. The usual design, in order of cost:

  1. Find the king of `turn`, then collect the squares that attack it (`target_is_attacked` already
     exists for a single square) and the enemy pieces that could pin a piece to it.
  2. If the side to move is in check: only king moves (king may not step onto an attacked square),
     captures of the checker, and blocks on the ray between checker and king are legal. Two checkers
     means king moves only.
  3. If not in check: a move is illegal when it moves a pinned piece off its pin ray, and when the
     king moves onto an attacked square.
  4. En passant needs special handling: removing the captured pawn can uncover a check along the
     rank of the two pawns, even when the capturing pawn is not pinned on a diagonal.
  5. Castling keeps its existing pre-filter (start, passing and destination squares must be
     unattacked); the rook's destination may be attacked.

- **T4.3** Cross-check the two generators on every node: for depths 1..4 on all six positions, the
  sorted legal-move sets from both generators must be identical. A temporary assert or a `--selftest`
  flag is enough; keep it out of the hot path.

- **T4.4** Switch the perft driver to `get_legal_moves` with a single make per legal move, and keep
  `--reference` pointing at the old path so the counts can always be re-derived. Measure.

- **T4.5** Switch the bots to the legal generator. Careful: `Bot::search` returns an *index* into the
  pseudolegal list generated at the root, and `get_move` indexes the same list, so both must use the
  same generator — or `search` should return a `Move`. Update [`bots.md`](bots.md) with whichever
  contract is chosen (EC-3).

- **T4.6** Optional, only if long verification runs are still wanted:
  - `--hash`: Zobrist-keyed transposition table for perft counts. The key must include side to move,
    castling rights and en passant (and the stored count is only valid when the position is fully
    determined by the key).
  - `--threads N`: split the root moves across `std::thread`s and sum the results. The `Board` object
    per thread must be constructed inside the thread (they are independent), and node counts stay
    `long long`.

### Verification

```powershell
.\test_board.exe --all --depth 4                  # unchanged counts
.\test_board.exe --position 1 --depth 5           # 4,865,609
.\test_board.exe --position 2 --depth 4           # 4,085,603  (castling, pins, en passant)
.\test_board.exe --position 3 --depth 5           # 674,624    (en passant endgame)
.\test_board.exe --position 4 --depth 5           # 15,833,292 (promotions, checks)
.\test_board.exe --position 5 --depth 5           # 89,941,194
.\test_board.exe --position 6 --depth 4           # 3,894,594
```

---

## Phase 5 — Optional: representation rewrite

**Status: implemented** (T5.1–T5.5) — bitboards + mailbox, magic attack tables, bitboard legal
generation, undo-stack make/unmake, and the frozen `tests/BoardReference` oracle. Measurements and
the `--compare`/`--selftest` results are in
[`testing.md`](testing.md#after-phase-5--bitboard-representation).

Only attempt this if Phase 4 cannot reach PR-4/S2, or if the search work in Phase 6 is clearly limited
by move-generation cost.

- **T5.1** Wrap the board in bitboards (`uint64_t` per piece type and colour) for move generation
  only, keeping the `array<int, 64>` as the source of truth at first. Validate against the array
  generator on every perft node.
- **T5.2** Replace the ray walks with precomputed attack tables (magic bitboards or hyperbola
  quintessence for sliders; plain lookup for knight/king/pawn).
- **T5.3** Generate legal moves from bitboard masks (pins/checks are cheap bit operations).
- **T5.4** Replace `Board::board` with bitboards + a mailbox for fast lookup, and rewrite
  `move_piece` / `undo_move` around a small undo stack.
- **T5.5** Keep the array implementation as `BoardReference` in `tests/` and run both perft
  implementations side by side (compare `--divide` at depth 1..5) before deleting anything.

This phase changes almost every file in `core/`; budget for it accordingly and do not start it in the
same iteration as any other phase.

---

## Phase 6 — Follow-on: search work

Perft speed is a means, not the end. Once `Board` is cheap, the search is the next bottleneck, and
none of the following is fixed by perft work:

| Task | Why |
| --- | --- |
| **T6.1** Alpha-beta with move ordering (captures, promotions, previous best move) | The bots currently search every move at every node; this is the single biggest playing-strength win |
| **T6.2** Remove move generation from `evaluate()` | `evaluate()` generates and legality-tests moves for *both* colours at every leaf (`NegamaxV1.cpp`, `IterativeDeepeningV2.cpp`); incremental material/mobility, or a mobility term derived from the search's own move lists, removes most of the leaf cost |
| **T6.3** Zobrist hashing + transposition table | Needs a stable incremental hash; pairs well with iterative deepening |
| **T6.4** Shared evaluation module | Both negamax bots duplicate `evaluate()`; extract it once the shape settles |
| **T6.5** Piece-square tables | Cheap evaluation improvement |
| **T6.6** UCI protocol | Lets a GUI drive the engine and run standard test suites |
| **T6.7** `Match` should clone by copy, not by FEN | `Match.cpp` builds a `Board` from `get_fen()` every ply; copying a `Board` becomes cheap (and SFML-free) after T3.7 |

---

## Verification matrix

| After phase | Command | Expected |
| --- | --- | --- |
| 1 | `test_board.exe` (no args) | quick suite, `Passed`, exit 0, in well under a second |
| 1 | `test_board.exe --all --depth 4` and `--reference` | identical counts |
| 1 | `test_board.exe --position 1 --depth 5` | 4,865,609 |
| 1 | `test_board.exe --position 1 --depth 2 --divide` | 20 moves, sum 400, per-move values match the reference |
| 2 | Phase 1 commands in the `-O2` build | identical counts, ~7x faster |
| 3 | `test_board.exe --all --depth 4` after every task | identical counts |
| 3 | `main.exe` | starts, both bots return legal moves |
| 4 | `test_board.exe --all --depth 5` | 469,080,960 nodes total, exit 0 |
| 4 | `test_board.exe --position 1 --depth 6` | 119,060,324 |
| 4 | `test_board.exe --position 2 --depth 5` | 193,690,690 |
| 4 | two `IterativeDeepeningV2` bots in `main.exe` | games still complete, no illegal moves |

---

## Effort summary

| Phase | Estimate | Cumulative | Result |
| --- | --- | --- | --- |
| 0 | 0.25 d | 0.25 d | Written baseline |
| 1 | 1–1.5 d | 1.25–1.75 d | Depth 5 in seconds; usable CLI; ~2.5x |
| 2 | 0.25 d | 1.5–2 d | ~18x total; full depth-5 suite in ~42 s; start depth 6 in ~11 s |
| 3 | 1.5–2 d | 3–4 d | Target ≥ 20 M nodes/s; `Board` construction cheap; `core/` SFML-free |
| 4 | 2–4 d | 5–8 d | Target ≥ 40 M nodes/s; depth 7 of the start position reachable in minutes |
| 5 | 10–20 d | 15–28 d | Optional; only if needed |
| 6 | 3–6 d | — | Separate track: playing strength |

---

## Exit criteria for the perft initiative

The perft work is finished when the acceptance criteria in `perft-spec.md` §4 all hold, specifically:

1. `test_board.exe --all --depth 5` passes in under 60 seconds (Phases 1–2 minimum; under 30 seconds
   after Phase 3).
2. `test_board.exe --position 1 --depth 6` passes in under 15 seconds.
3. `--reference` still agrees with the fast path, and `--divide` works.
4. `README.md` "Correctness status" and `docs/testing.md` show the new numbers and commands.
5. `main.exe` plays a game with the bots unchanged in behaviour.

Phase 4 (legal move generator) and Phase 5 (bitboards) are optional extensions; the initiative is not
blocked on them.

---

## Related documents

- [`perft-spec.md`](perft-spec.md) — goals, requirements, acceptance criteria, measurements, risks.
- [`testing.md`](testing.md) — perft positions, expected counts, how to build and run the suite.
- [`board.md`](board.md) — board representation, move generation and make/unmake.
- [`architecture.md`](architecture.md) — module responsibilities and known limitations.
- [`contributing.md`](contributing.md) — conventions and the checklist before committing.
