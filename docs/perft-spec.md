# Perft performance specification

This document specifies what "make perft fast enough to be useful" means for Chengine++. It records
the measured baseline, states the requirements the work has to satisfy, and defines when the work is
done. The step-by-step implementation plan lives in [`perft-plan.md`](perft-plan.md).

The move generator itself is **correct**: all six reference positions pass at the depths listed in
[`testing.md`](testing.md). The problem is purely one of speed, and it is concentrated in the test
harness rather than in the move generator.

---

## 1. Problem statement

Perft is the project's correctness oracle. Being unable to run it deeper than depth 5 means:

- Only the first 4.9 million nodes of the start position are checked. Deeper runs surface bugs that
  shallow runs cannot reach (long castling-rights histories, en passant pins, promotion/capture
  interactions late in a line).
- The six-position suite cannot be run in full at depth 5 (469,080,960 nodes in total) in a single
  sitting, so verification is done by hand, one position at a time, and the results are not
  reproducible in CI.
- Perft throughput is the same code path the search uses (`get_pseudolegal_moves`, `move_piece`,
  `undo_move`, `is_in_check`). A perft rate of ~0.6 million nodes/second leaves the search roughly an
  order of magnitude below what the same move generator can sustain, which caps search depth and
  therefore playing strength.

### Measured baseline

Measured on the development machine (Windows, MinGW-w64 `g++` 13.2.0, SFML 2.6.1 static debug
libraries, no other load). Absolute numbers will differ elsewhere; the ratios matter.

| Configuration | Position / depth | Nodes | Time | Nodes/s |
| --- | --- | --- | --- | --- |
| Current harness (`tests/test_board.cpp`, default flags `-g`, no `-O`) | Start, 4 | 197,281 | 0.44 s | 0.44 M |
| Current harness, default flags | Start, 5 | 4,865,609 | 7.78 s | 0.63 M |
| Current harness, `-O2` | Start, 4 | 197,281 | 0.20 s | 0.96 M |
| Current fast suite (`test_board.exe`, default flags) | all six positions, shallow (518,468 nodes over plies 1..d) | 518,468 | 1.78 s | 0.29 M |
| Same move generator, one `Board`, make/unmake, default flags | Start, 5 | 4,865,609 | 3.10 s | 1.57 M |
| Same move generator, one `Board`, make/unmake, `-O2` | Start, 5 | 4,865,609 | 0.43 s | 11.2 M |
| Same, `-O2`, one make/unmake per move | Start, 5 | 4,865,609 | 0.37 s | 13.2 M |
| Same, `-O2`, one make/unmake + bulk counting at depth 1 | Start, 6 | 119,060,324 | 6.69 s | 17.8 M |
| Same, `-O2`, make/unmake | Kiwipete, 4 | 4,085,603 | 0.26 s | 16.0 M |

### Where the time goes

Instrumenting the current perft driver (`fen_perft(3, START_FEN)`, 421 calls, 139 ms total) gives:

| Operation | Cost |
| --- | --- |
| `Board board(fen, false)` (constructor + `load_fen`) | 320 µs per call — **97 % of the total** |
| `get_pseudolegal_moves(...)` | 0.76 µs |
| `move_is_legal(...)` | 0.09 µs |
| `get_fen()` | 0.58 µs |

Breakdown of the `Board` constructor itself:

| Component | Cost |
| --- | --- |
| `sf::RenderWindow` constructed and destroyed one at a time | ~41 ms |
| `std::array<sf::Texture, 13>` constructed and destroyed one at a time | ~39 ms |
| `preprocess_steps_in_direction_squares()` | 3.5 µs |
| `unordered_map<char, int>` member (6 entries) | 0.33 µs |
| `std::stringstream` FEN parse | 0.28 µs |

The first two rows were measured on their own, and they dominate whenever a `Board` is created and
destroyed in isolation (the SFML debug static libraries make a GL-resource create/destroy cycle very
expensive); inside the perft recursion, where boards overlap, the whole `Board` constructor still
averages 320 µs per call.

So the ceiling is not the move generator at all: it is `Board` construction, which today means
constructing an SFML window, thirteen textures, a hash map and a 4 KB movement table — and doing it
once per node because the driver round-trips every position through a FEN string.

### What the numbers imply

Wall-clock time for the standard positions, extrapolated from the measured rates (17.8 M/s is
measured; 50 M/s is the target with a legal move generator):

| Position, depth | Nodes | 0.63 M/s (today) | 11.2 M/s (harness rewrite + `-O2`) | 17.8 M/s (bulk counting) | 50 M/s (legal movegen) |
| --- | --- | --- | --- | --- | --- |
| Start, 5 | 4,865,609 | 7.8 s | 0.43 s | 0.27 s | 0.10 s |
| Start, 6 | 119,060,324 | 3.2 min | 10.6 s | 6.7 s | 2.4 s |
| Start, 7 | 3,195,901,860 | 84 min | 4.8 min | 3.0 min | 1.1 min |
| Kiwipete, 5 | 193,690,690 | 5.1 min | 17.3 s | 10.9 s | 3.9 s |
| Kiwipete, 6 | 8,031,647,685 | 3.5 h | 12 min | 7.5 min | 2.7 min |
| Position 6, 6 | 6,923,051,137 | 3.1 h | 10.3 min | 6.5 min | 2.3 min |
| Position 6, 7 | 287,188,994,746 | 126 h | 7.1 h | 4.5 h | 1.6 h |

The whole depth-5 suite (469,080,960 nodes) takes about 12 minutes today, 42 s at the 11.2 M/s rate
and 9 s at the 50 M/s rate.

---

## 2. Goals

### 2.1 Goals (must have)

| # | Goal |
| --- | --- |
| G1 | Perft runs on a single `Board` with make/unmake instead of rebuilding a `Board` from a FEN string at every node. |
| G2 | The perft binary can be pointed at any position and any depth from the command line, reports nodes, elapsed time and nodes/second, and exits non-zero on a mismatch. |
| G3 | One command verifies **all six reference positions to depth 5** (469,080,960 nodes) in under 60 seconds on the development machine. |
| G4 | The start position is verified to **depth 6** (119,060,324 nodes) without manual editing of the test source. |
| G5 | The core hot path is faster for the *search* as well: no `Board` construction, no SFML member construction, and no 64-square king scan per legality test in normal play. |

### 2.2 Stretch goals

| # | Goal |
| --- | --- |
| S1 | Kiwipete depth 5 (193,690,690 nodes) in under 15 seconds. |
| S2 | Start position depth 7 (3,195,901,860 nodes) in under 5 minutes. |
| S3 | A legal move generator (pin/check masks) replaces make/unmake legality testing for both perft and search. |
| S4 | Perft divide output (`--divide`) that can be diffed against a reference engine to localise a bug to one root move. |
| S5 | Optional multi-threaded root split for long verification runs. |

### 2.3 Non-goals

- Rewriting the engine around bitboards is **not** part of this work. It is parked in Phase 5 of the
  plan, to be attempted only if S2 cannot be reached with the array board.
- No change to the public behaviour of `Bot`, `Match` or the rules of chess.
- No new external dependencies. The engine stays C++17 + SFML (and moving rendering out of `Board`
  is allowed to *reduce* the SFML coupling, not increase it).
- No UCI protocol and no search improvements (alpha-beta, transposition table, evaluation) in this
  iteration; those are the follow-on track listed in the plan.

---

## 3. Requirements

### 3.1 Functional requirements

| # | Requirement |
| --- | --- |
| FR-1 | `tests/test_board.cpp` must contain a make/unmake perft: construct the `Board` once per position/depth run and recurse with `move_piece` / `undo_move`. |
| FR-2 | The FEN-per-node driver must be kept, selectable at run time (for example `--reference`), so the fast driver can be cross-checked against the current, known-good implementation. |
| FR-3 | The binary must accept at least: `--position N` (1..6), `--depth D`, `--verbose` (per-root-move counts), `--divide` (per-root-move counts only), `--reference`, `--all` (the default quick suite). With no arguments it must keep today's behaviour of running the quick suite and exiting non-zero on failure. |
| FR-4 | Every result line must report position, depth, node count, expected node count, elapsed milliseconds, nodes/second and `Passed`/`Failed`, keeping the current column layout where practical. |
| FR-5 | Node counts must be 64-bit (`long long` / `int64_t`) everywhere; depth 8 of position 6 is 11,923,589,843,526 and must not overflow. |
| FR-6 | `--divide` must print one line per legal root move with its subtree count and the total, in coordinate notation (castling keeps printing as `e1h1`/`e1a1` for compatibility with the current `--verbose` output; if that is changed, both prints must change together and the docs updated). |
| FR-7 | Both Makefiles must be able to build an optimised binary, and `tests/Makefile` must gain a `bench` target that runs a fixed benchmark and prints nodes/second. |
| FR-8 | `docs/testing.md` and `README.md` must be updated with the new commands, the new baseline numbers and the new correctness table. |
| FR-9 | Any new source file must be built by `Makefile` and `tests/Makefile` per [`contributing.md`](contributing.md). Both Makefiles are dynamic (sources are globbed and header dependencies come from `-MMD -MP`), so dropping a file into `core/`, `bots/` or `tests/` is enough — no Makefile edit. |
| FR-10 | Public API additions/changes in `core/` must carry Doxygen comments in the existing style, and behaviour that changes must be reflected in `docs/board.md`. |

### 3.2 Performance requirements

All rates are for the start position at depth 5 on the development machine.

| # | Requirement | Threshold |
| --- | --- | --- |
| PR-1 | Perft rate after the harness rewrite, default compiler flags | ≥ 1.5 M nodes/s |
| PR-2 | Perft rate with an optimised build | ≥ 11 M nodes/s |
| PR-3 | Perft rate after the core hot-path clean-up | ≥ 20 M nodes/s |
| PR-4 | Perft rate with a legal move generator | ≥ 40 M nodes/s (stretch) |
| PR-5 | Full six-position depth-5 suite | ≤ 60 s (PR-2), ≤ 30 s (PR-3) |
| PR-6 | Start position depth 6 | ≤ 15 s (PR-2), ≤ 7 s (PR-3) |
| PR-7 | Constructing a `Board` from a FEN string, warm, inside a search | ≤ 5 µs (today: ~320 µs) |
| PR-8 | Batch self-play (`Match` with two `IterativeDeepeningV2` bots) must not get slower; each move's `Board` clone must drop from ~35 ms to well under 1 ms. |

### 3.3 Correctness requirements

| # | Requirement |
| --- | --- |
| CR-1 | Every node count currently produced by `tests/test_board.cpp` must still be produced, exactly, by the new driver at the same depths (positions 1 and 3 at depth 4; positions 2, 4, 5 and 6 at depth 3). |
| CR-2 | The fast driver and the `--reference` FEN driver must agree on all six positions at depths 1..4 before the fast driver is trusted. |
| CR-3 | The counts already verified by hand (position 1 depth 5, position 2 depth 5, position 3 depth 5, position 4 depth 5, position 5 depth 5, position 6 depth 4) must pass from the command line, not from commented-out code. |
| CR-4 | Every phase must leave `main.exe` able to start and play a game, and all three bots must still return legal moves from the start position. |
| CR-5 | No new `-Wall` warnings; `-Wextra` should stay as clean as it is today. |
| CR-6 | `move_piece` / `undo_move` stay exact inverses: any state added by an optimisation (king squares, history arrays, cached tables) must be restored on undo, and perft is the acceptance test for that. |
| CR-7 | `move_is_legal` must still leave the board unchanged on return. |

### 3.4 Engineering constraints

| # | Constraint |
| --- | --- |
| EC-1 | `core/` must not depend on `bots/`. |
| EC-2 | The naming, comment and layout conventions in [`contributing.md`](contributing.md) apply unchanged. |
| EC-3 | The move-list contract (`std::array<Move, 255>` terminated by `moved_piece == EMPTY`) may only change together with every caller; if it changes, `docs/architecture.md`, `docs/board.md` and `docs/bots.md` must be updated in the same change. |
| EC-4 | Optimisations must be measured, not assumed: each phase records before/after numbers in the commit message or in `docs/testing.md`. |
| EC-5 | The default build must stay buildable with the unmodified Makefiles on a machine where SFML lives at `C:\SFML-2.6.1`; flag improvements are welcome but must keep that build working. |
| EC-6 | Expected node-count arrays may only be extended with values from a published source (the Chess Programming Wiki perft results page) or confirmed with an independent engine; never from this engine's own output. |

---

## 4. Acceptance criteria

The work is done when **all** of the following hold:

1. `make` in `tests/` builds without new warnings and `test_board.exe` with no arguments runs
   the quick suite, prints nodes/time/nodes-per-second per line, and exits `0`.
2. `test_board.exe --position 1 --depth 6` prints `Passed` with 119,060,324 nodes in under 15 seconds
   (PR-2) or 7 seconds (PR-3).
3. `test_board.exe --all --depth 5` verifies all six positions (469,080,960 nodes) in under 60
   seconds and exits `0`.
4. `test_board.exe --position 1 --depth 4 --reference` produces the same node counts as the fast
   path (CR-2).
5. `test_board.exe --position 1 --depth 2 --divide` prints 20 lines whose sum equals 400 and whose
   per-move counts match the reference values for the start position.
6. Documented rates in the `README.md` "Correctness status" table and in [`testing.md`](testing.md)
   match a fresh run of the commands above.
7. `main.exe` still plays a game, and `NegamaxV1`, `IterativeDeepeningV2` and `RandomBot` all return
   legal moves from the start position.
8. `docs/testing.md`, `docs/board.md`, `docs/architecture.md` and `docs/bots.md` are updated wherever
   behaviour or measured numbers changed.

---

## 5. Recommended approach (and why)

The techniques below are ordered by return on effort. Each is described in more detail, with tasks,
in [`perft-plan.md`](perft-plan.md).

| # | Technique | Expected effect | Evidence | Risk / blast radius |
| --- | --- | --- | --- | --- |
| 1 | Rebuild the board **once per position**, recurse with `move_piece` / `undo_move` | 0.63 → 1.57 M nodes/s with today's flags (~2.5x); combined with item 2, ~18x | 3.10 s vs 7.78 s for start depth 5 | None — test-harness only |
| 2 | Compile with `-O2` (keep `-g`) | 1.57 → 11.2 M nodes/s (~7x) | 3.10 s → 0.43 s | None — Makefiles only |
| 3 | One make/unmake per move instead of `move_is_legal()` + `move_piece()` | +18 % (11.2 → 13.2 M nodes/s) | measured at depth 5 | Low — perft loop and any similar search loop |
| 4 | Bulk counting at depth 1 (count legal moves, do not make them) | 13.2 → 17.8 M nodes/s at depth 6 | measured | None — perft only |
| 5 | Track the king square instead of scanning 64 squares in `is_in_check()` | Not measured separately; removes a 64-iteration scan from every legality test (35+ per node) | `Board.cpp` `is_in_check` | Medium — touches `load_fen`, `move_piece`, `undo_move` (castling, promotion) |
| 6 | Inline `Move`'s constructors; stop `moves.fill(Move())` of 255 entries | Not measured separately; removes 255 out-of-line constructor calls per node | `Move.cpp` constructors are out-of-line; `Board.cpp` `get_pseudolegal_moves` | Medium — payload/list contract and every caller |
| 7 | Pass the piece array by `const&` to `get_pseudolegal_moves` | Not measured; removes a 256-byte copy per node | `Board.h` signature takes `array<int, 64>` by value | Low |
| 8 | Replace the two `std::vector` history stacks with fixed arrays + depth index | Not measured; removes per-move `push_back`/`pop_back` and mid-search reallocation | `Board.h` `castling_history`, `en_passant_history` | Low/Medium — must mirror in `undo_move` |
| 9 | Share the movement tables (and FEN symbol map) instead of rebuilding per `Board` | 3.5 µs + 0.33 µs per construction; also shrinks `Board` by ~4 KB | measured | Low |
| 10 | Move rendering out of `Board` into a `Renderer` | `Board` construction ~320 µs → a few µs; removes a ~40 ms landmine when boards are created one at a time; `core/` stops needing SFML | measured | Medium — touches `Match`, `tests/test_board.cpp`, `docs/` |
| 11 | Legal move generator (pin masks + check masks) | Typically 2-4x on top of item 4; removes the make/unmake legality test entirely | not measured here | High — new rules code, must be validated against the pseudolegal generator |
| 12 | Optional: transposition-table-backed perft, multi-threaded root split | Large constants at high depth; MT is near-linear | n/a | Medium — hashing must cover turn/castling/en passant |
| 13 | Optional: bitboards + magic bitboards | 3-10x more, but a rewrite of move generation and make/unmake | n/a | Very high — keep the array board as reference |

Two rules govern the order:

- **Items 1-4 are free wins.** They are either test-only or one-line changes, and together they take
  the start position from 0.63 M to ~17.8 M nodes/s — depth 6 of the start position in ~7 seconds and
  the full depth-5 suite in ~27 seconds. They should be done before anything in `core/` is touched.
- **Items 5-10 only pay off if the search gets faster too.** They are still worth doing (the bots run
  the same code), but they must be measured after each step and reverted if a step does not help;
  perft is the regression test for all of them.

---

## 6. Measurement protocol

Numbers in this document and in the plan were produced with the following rules; keep using them so
results stay comparable.

1. **Build once, run three times, report the best.** Timing is noisy on a laptop; the spread observed
   was ±10 %.
2. **Time only the search.** Construct the `Board` before starting the clock — the first `Board` in a
   process pays ~100 ms of SFML initialisation, and a `Board` created and destroyed in isolation
   costs tens of milliseconds, none of which is perft work.
3. **Benchmark positions:** start position depth 5 (and depth 6 once the rate allows) and Kiwipete
   depth 4. Report nodes/second, not just milliseconds, because the node counts differ.
4. **Record the compiler and flags** next to every number (`g++ 13.2.0`, `-g -Wall -std=c++17` versus
   `-O2 -g -Wall -std=c++17`).
5. **Never profile with a debugger attached** and do not run the benchmark and the build at the same
   time.

---

## 7. Risks and pitfalls

These are the places where this code base bites back; each one is called out again next to the task
that triggers it in the plan.

| Risk | Why it matters here | Mitigation |
| --- | --- | --- |
| **`get_pseudolegal_moves` reads `this->en_passant_square`, not the board it was given** | The parameter `board` may belong to another position (`Board.h` says so); passing a different array silently breaks en passant generation | Keep using the member; do not "clone" boards for move generation without also copying the en passant square; if the signature changes, pass the whole position |
| **Dropping `moves.fill(Move())`** | `Move` has a user-provided default constructor, so `std::array<Move, 255> moves;` still constructs 255 objects; callers currently rely on a terminator *and* on unused slots being `EMPTY` | Keep the terminator contract (`moves[n_moves] = Move()`); audit every caller (`is_checkmate`, `has_legal_moves`, `NegamaxV1`, `IterativeDeepeningV2`, `RandomBot`, `tests/test_board.cpp`) — all of them stop at the first `EMPTY` |
| **Adding king-square tracking** | It must be updated in `load_fen`, `move_piece` (king moves *and* castling, where the king jumps two squares) and `undo_move`; promotions and en passant never move a king | Update all three together; perft fails loudly if undo forgets it |
| **Removing SFML members from `Board`** | `Match` and the perft driver touch `board.window` / `board.update_render()` directly | Move those call sites to a `Renderer` in the same change; keep the rendering behaviour of `Match` identical (window created, events pumped, 2 s/10 s pauses) |
| **Changing `get_fen()`'s output** | `Match` keys threefold repetition on the 4-field FEN, and perft round-trips through it | Do not change the emitted format |
| **Changing move generation order** | `--verbose`/`--divide` output and the bots' behaviour depend on generation order | Keep the per-piece, per-square order when optimising; if it must change, update the docs and expect different split output |
| **32-bit node counts** | Position 6 depth 8 is 11,923,589,843,526 | `long long` everywhere, including any new counter or hash |
| **Deep runs in the default test suite** | Depth 7+ of most positions is hours of CPU | Keep the default suite fast; deep runs are opt-in via `--depth` |
| **Unmeasurable "optimisations"** | Several of the listed micro-optimisations may be in the noise once the harness is fixed | Measure after each change (Section 6); revert what does not help |
| **Optimised builds hiding bugs** | `-O2` can mask or expose undefined behaviour (for example uninitialised `steps_in_direction` entries) | Run the suite in both configurations; `-fsanitize=undefined` is worth one run if the toolchain supports it |

---

## 8. Related documents

- [`perft-plan.md`](perft-plan.md) — phased tasks, estimates and verification steps for this spec.
- [`testing.md`](testing.md) — the existing perft positions, expected counts and driver description.
- [`board.md`](board.md) — board representation, make/unmake and the move lists the perft driver uses.
- [`architecture.md`](architecture.md) — module responsibilities and the known limitations list.
- [`contributing.md`](contributing.md) — conventions and the pre-commit checklist.



