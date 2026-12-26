# Testing

Move generation is verified with **perft**: the number of leaf nodes reachable from a position after
a given number of plies, counting only legal moves. Perft catches almost every move-generation bug
(missing or extra moves, wrong castling rights, wrong en passant handling, broken undo), and the
expected values for the standard positions are published and well known.

The harness lives in `tests/test_board.cpp` with its own `tests/Makefile`.

> **Performance note.** The default driver keeps one `Board` per position and recurses with
> `move_piece` / `undo_move`, and generates **legal** moves with `Board::get_legal_moves`, so it no
> longer rebuilds a `Board` from a FEN string at every node or makes/unmakes a candidate just to
> test legality. Since **Phase 5** (`Board` is bitboards + mailbox, attacks come from precomputed
> magic bitboard tables in `core/Bitboards`) the checked-in flags `-O2 -g -Wall -std=c++17` reach
> ~125 M nodes/s on the start position at depth 5 (~200x the original 0.63 M baseline), the full
> six-position depth-5 suite (469,080,960 nodes) finishes in ~2.70 s wall clock and the quick suite
> in 0.076 s wall clock; the old FEN-per-node driver took 7.8 s for depth 5 of the start position
> alone. Start position depth 6 takes ~0.92 s and depth 7 ~24.9 s. `Board` construction is a few
> microseconds; the shared attack tables (including the fixed magic multipliers) are built once per
> process before `main` and verified with assertions. The frozen array implementation is kept in
> `tests/BoardReference` as the independent oracle (`--compare`, `--selftest`). Measurements are in
> [`perft-spec.md`](perft-spec.md) and in the [performance baseline](#performance-baseline) below;
> the plan for the remaining phases is [`perft-plan.md`](perft-plan.md).

---

## Building and running

```powershell
cd tests
make
.\test_board.exe
```

With no arguments the binary runs the **quick suite** (positions 1..6 at the shallow depths listed
under [What the test suite runs](#what-the-test-suite-runs)), prints one line per position for its
last tested ply and returns exit code `1` if any count was wrong, `0` otherwise. A failing position
prints `Failed` and the ply loop for that position stops immediately (it does not try deeper depths).

`tests/Makefile` is dynamic: nothing is listed by hand. `test_board.cpp` is the entry point, every
other `.cpp` in `tests/` (`BoardReference.cpp`) and every `.cpp` in `../core/` is discovered with
`$(wildcard)` and linked in, header dependencies come from the compiler (`-MMD -MP`), and objects go
to `tests/build/<config>/` with their source subdirectory mirrored (`../core/Board.cpp` →
`build/O2/core/Board.o`). The default configuration links `test_board.exe` in `tests/`; the flags
are `-O2 -g -Wall -std=c++17` (`OPT ?= -O2`, `CXXFLAGS ?= $(OPT) -g -Wall -std=c++17`).

The optimisation level is the `OPT` variable, and each level owns its object directory. An
unoptimised build for stepping through a debugger is one command away — `make debug` runs the
Makefile with `OPT=-O0`, which compiles into `build/O0/` and links `build\O0\test_board.exe`; the
optimised objects in `build/O2/` are left alone, so the next plain `make` has nothing to rebuild.
`make OPT=-O0` does the same thing directly. Both binaries can coexist, and `make clean` removes
`build/` and the binary. (A plain MinGW-w64 install without MSYS/Git only provides the same GNU make
as `mingw32-make`; read `mingw32-make` wherever this page says `make`.)

`make bench` builds the binary if needed and runs the fixed benchmark
(`test_board.exe --bench`).

Without `make`, the test binary can be built directly (MinGW `g++` expands the wildcards itself):

```powershell
g++ -m64 -O2 -g -Wall -std=c++17 -IC:\SFML-2.6.1\include -o test_board.exe `
    test_board.cpp BoardReference.cpp ..\core\*.cpp `
    -LC:\SFML-2.6.1\lib -lsfml-graphics-s-d -lsfml-window-s-d -lsfml-system-s-d -lopengl32 -lfreetype -lwinmm -lgdi32
```

> The test binary still links SFML because `Renderer.cpp` (used only by `--render`) is part of it,
> but nothing on the perft path touches an SFML type: `Board.h` no longer includes SFML.

### Command line

| Flag | Meaning |
| --- | --- |
| (none) | Quick suite (positions 1..6 at the shallow depths listed below), exit `0`/`1` |
| `--all` | All six positions at the selected depth |
| `--position N` | Position 1..6 (with `--depth D`, default 5) |
| `--depth D` | Depth in plies for `--position` / `--all` / `--compare` (default 5) |
| `--verbose` | Per-root-move counts at the requested depth plus the total |
| `--divide` | Per-root-move counts at the requested depth only (no pass/fail line) |
| `--reference` | Use the FEN-per-node driver (pseudolegal + `move_is_legal`) instead of the make/unmake driver |
| `--array` | Use the frozen array engine (`tests/BoardReference`) instead of the bitboard `Board` |
| `--render` | Draw every position and sleep 500 ms per move (very slow; implies `--reference`) |
| `--bench` | Fixed benchmark (start position depth 5, Kiwipete depth 4), prints nodes/second |
| `--selftest` | Cross-check `Board`, the pseudolegal + `move_is_legal` oracle and `BoardReference` on positions 1..6 to depth 4 |
| `--compare` | Compare `Board` and `BoardReference` `--divide` root splits for positions 1..6, depths 1..D |
| `--hashtest` | Check `Board::get_hash()`: side to move, castling rights, en passant, FEN clone and two move orders reaching the same position |
| `--help`, `-h` | Print the usage line and the flag list |

Unknown flags, a missing value, a position outside 1..6 or a depth below 1 print the usage line and
return `2`. `--depth` and `--divide` need `--position N` or `--all`; `--bench` cannot be combined
with either, `--compare` takes only `--depth` (it runs positions 1..6 at depths 1..D, default 5),
`--array` cannot be combined with `--reference`, `--render`, `--bench`, `--selftest` or
`--compare`, and `--selftest` runs on its own (it cannot be combined with selectors or other
flags). A depth beyond the published counts for a position prints a message and returns `1`.
Exit code `0` means every compared count matched, `1` means a count failed (or a requested depth has
no published value) and `2` is a usage error.

Examples:

```powershell
.\test_board.exe                                     # quick suite, exit 0
.\test_board.exe --position 1 --depth 5              # 4,865,609
.\test_board.exe --position 2 --depth 5              # 193,690,690
.\test_board.exe --position 6 --depth 4              # 3,894,594
.\test_board.exe --all --depth 4                     # all six positions at depth 4
.\test_board.exe --all --depth 3 --reference         # slow oracle run over all six positions
.\test_board.exe --position 1 --depth 4 --reference  # same counts from the FEN-per-node oracle
.\test_board.exe --position 1 --depth 2 --divide     # 20 lines summing to 400
.\test_board.exe --position 2 --depth 3 --verbose    # divide output plus the result line
.\test_board.exe --bench                             # start depth 5 + Kiwipete depth 4
.\test_board.exe --selftest                          # bitboard vs array oracle vs BoardReference
.\test_board.exe --compare --depth 4                 # bitboard vs array --divide, positions 1..6
.\test_board.exe --array --all --depth 4             # run the frozen array engine instead
```

### Output format

A result line reports the position, the tested depth, the node count, the published count, the
elapsed time, the rate and `Passed`/`Failed`:

```text
Position: 1      Depth: 5 ply   Nodes: 4865609          Expected: 4865609          Time: 38ms           126.40 Mnps      Passed
```

The rate is printed as `Mnps`, `knps` or `nps` depending on its magnitude. As before, only the last
tested ply of a position and any failing ply produce a line.

`--divide` and `--verbose` print the root split first (one line per legal root move) and then the
total; `--verbose` adds the result line after it:

```text
a2a3: 20
a2a4: 20
...
g1h3: 20

Nodes searched: 400
```

`--bench` prints one line per benchmark case plus a combined line:

```text
Benchmark: start position   Depth: 5 ply        Nodes: 4865609          Time: 38ms           126.14 Mnps      Passed
Benchmark: Kiwipete         Depth: 4 ply        Nodes: 4085603          Time: 23ms           172.05 Mnps      Passed
Benchmark total: 8951212 nodes          Time: 62ms           143.63 Mnps
```

---

## Reference positions

| # | Name | FEN | Expected node counts per ply |
| --- | --- | --- | --- |
| 1 | Start position | `rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1` | 20, 400, 8,902, 197,281, 4,865,609, 119,060,324, 3,195,901,860, 84,998,978,956 |
| 2 | Kiwipete | `r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq -` | 48, 2,039, 97,862, 4,085,603, 193,690,690, 8,031,647,685 |
| 3 | Endgame (en passant / promotion heavy) | `8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - -` | 14, 191, 2,812, 43,238, 674,624, 11,030,083, 178,633,661, 3,009,794,393 |
| 4 | Promotions, checks, castling | `r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1` | 6, 264, 9,467, 422,333, 15,833,292, 706,045,033 |
| 5 | Promotion / castling edge cases | `rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8` | 44, 1,486, 62,379, 2,103,487, 89,941,194 |
| 6 | Quiet middlegame | `r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10` | 46, 2,079, 89,890, 3,894,594, 164,075,551, 6,923,051,137, 287,188,994,746, 11,923,589,843,526 |

The FEN strings are defined as macros (`POS2_FEN` … `POS6_FEN`, and `START_FEN` from
`core/Board.h`) at the top of `tests/test_board.cpp`, and the expected counts live in the
`legal_moves_ply[]` arrays inside each `test_move_generation_posN` function. Each array holds the
deepest published value for its position; a `--depth` beyond the array is rejected rather than
guessing a count.

Positions 4, 5 and 6 are the standard "position 4/5/6" suites used by most engines; positions 4 and
6 include a wide range of promotions, pins and castling cases, position 5 is a transposition of a
real game, and position 3 is the classic en-passant endgame.

> Position 5 stops at depth 5: when the arrays were extended, the published depth-6 value could not
> be retrieved (chessprogramming.org was unreachable), and EC-6 in `perft-spec.md` §3.4 forbids
> filling an expected count in from this engine's own output. Add it once a published or
> independently confirmed value is available.

---

## The `perft` drivers

`tests/test_board.cpp` contains the make/unmake driver (templated over the board type), the
FEN-per-node reference driver, the generator cross-check and the two-engine comparison. The
bitboard engine is `Board` (`core/Board.cpp`); the frozen array engine is `BoardReference`
(`tests/BoardReference.cpp`, a verbatim copy of the pre-Phase-5 `Board`), used as the independent
oracle and for `--array` / `--compare`.

### Make/unmake driver (`perft`, the default)

```cpp
template <typename BoardType>
long long perft(BoardType& board, int depth);
template <typename BoardType>
long long perft_root(BoardType& board, int depth, bool print_moves);
```

- `perft` generates the legal moves with the one-argument `get_legal_moves(board.turn)`, so every
  candidate is already legal and each move is made at most once (`move_piece`, recurse, `undo_move`)
  with no `move_is_legal` test. `BoardType` is `Board` (default, bitboard) or `BoardReference`
  (`--array`); both expose the same API.
- **Bulk counting at depth 1:** every legal move at the last ply is one leaf node, so `perft` counts
  the legal list and returns without making any move at all. `perft_root` likewise counts 1 per
  legal root move at depth 1.
- `perft_root` runs the same loop at the root; with `print_moves = true` it prints one coordinate
  line per legal root move plus the total. `--divide` and `--verbose` are built on it.
- One `BoardType` object is constructed per position in `run_board_driver`, **outside the timed
  region**, and reused for every tested ply. Nothing inside the recursion constructs a board, and
  the driver no longer round-trips positions through FEN strings — `get_fen()` / `load_fen()` are
  exercised only by the reference driver, `--compare` and `--selftest`'s FEN check.
- Counts are `long long`, because depth 6-8 of the start position overflows `int`.

### FEN driver (`perft_reference`, `--reference`)

```cpp
long long perft_reference(int depth, string fen_string, Renderer* renderer, bool verbose, Move last_move);
```

- The original driver, kept unchanged as the oracle: it rebuilds a `Board` from `fen_string` at
  every node, generates pseudolegal moves with the array generator `get_pseudolegal_moves` and
  filters them with `move_is_legal`, and recurses with `board.get_fen()`. `get_fen()` / `load_fen()`
  and the make/unmake legality test are therefore exercised on every node.
- A non-null `renderer` draws every position and sleeps 500 ms per move — useful for watching a line
  play out, far too slow for testing. `--render` implies `--reference`, and `run_position` creates
  the `Renderer` only when it was asked for (so the normal runs never open a window).
- `verbose = true` prints the root split in coordinate notation (`e2e4`, `e7e8q`, ...) followed by
  the total. `Move::end_square` for castling is the rook's square, so castling prints as `e1h1`
  rather than `e1g1`; the make/unmake driver's `move_to_string` helper keeps the same convention so
  the two outputs can be diffed.
- The `last_move` parameter is accepted for symmetry with a visited-move list and is unused.
- It is the oracle for the fast driver: the two must agree on every position and depth, which is
  checked with `--all --depth 3 --reference`, `--position 1 --depth 4 --reference` and
  `--divide --reference`. Deeper reference runs are very slow because of the per-node `Board`
  construction.

### Frozen array engine (`BoardReference`, `--array` and `--compare`)

- `tests/BoardReference.h` / `.cpp` are the pre-Phase-5 array/ray-walk `Board` preserved as a
  separate class (shared `Move`, `Pieces` and the guarded constants block of `core/Board.h`). It
  has the same public API (`get_pseudolegal_moves`, `get_legal_moves`, `move_piece`, `undo_move`,
  `move_is_legal`, `get_fen`, ...), so the driver templates and `selftest_node` work with it.
- `--array` runs the normal `--position` / `--all` / `--verbose` / `--divide` commands with
  `BoardReference` instead of `Board`. It is the slower engine (~35-100 M nodes/s depending on the
  position; depth 5 of the start position is ~66 ms at ~73 M nodes/s) and exists for cross-checking.
- `--compare --depth D` runs both engines side by side for positions 1..6 and depths 1..D: for each
  depth it computes the `--divide` root split (one entry per legal root move, in generation order)
  with `Board` and with `BoardReference` and requires identical root moves in the same order with
  identical sub-tree counts. `--compare --depth 5` checks 890 root moves across the six positions
  (~7.9 s wall clock) and passes; this is the Phase 5 (T5.5) acceptance check.

### Generator cross-check (`--selftest`)

- `selftest_node` walks the legal move tree of positions 1..6 to depth 4 on **both** boards in
  lockstep and checks three things at every node:
  1. the sorted move sets of `Board::get_legal_moves` and `Board::get_pseudolegal_moves` +
     `Board::move_is_legal` are identical (the original oracle);
  2. `Board::get_legal_moves` and `BoardReference::get_legal_moves` produce the same moves in the
     same generation order (the Phase 5 bitboard-vs-array check);
  3. `Board::get_fen()` and `BoardReference::get_fen()` agree, proving both make/unmake
     implementations restored the same position.
  Moves are compared on every field (including `moved_piece`, so the four promotion choices stay
  distinct).
- `run_selftest` runs positions 1..6 to depth 4 (277,955 compared nodes), prints one line and exits
  `0`/`1`. It is opt-in and never runs inside perft, so the hot path stays free of the oracles'
  make/unmake legality test and FEN strings.

---

## What the test suite runs

`main` in `tests/test_board.cpp` runs the quick suite, then returns `any_perft_failed ? 1 : 0`:

```cpp
test_move_generation_pos1(4, options); // 20, 400, 8902, 197281
test_move_generation_pos2(3, options); // 48, 2039, 97862
test_move_generation_pos3(4, options); // 14, 191, 2812, 43238
test_move_generation_pos4(3, options); // 6, 264, 9467
test_move_generation_pos5(3, options); // 44, 1486, 62379
test_move_generation_pos6(3, options); // 46, 2079, 89890
```

These finish in well under a second with the make/unmake driver (0.076 s wall clock, including
process start-up and the one-off attack-table build, after Phase 5 — the search itself is ~5 ms;
the 0.093 s measured after Phase 4 and 0.39 s after Phase 2 were dominated by `Board`
construction). Deeper runs are opt-in from the command line:

```powershell
.\test_board.exe --position 1 --depth 6   # 119,060,324
.\test_board.exe --position 2 --depth 5   # 193,690,690
.\test_board.exe --position 3 --depth 5   # 674,624
.\test_board.exe --position 4 --depth 5   # 15,833,292
.\test_board.exe --position 5 --depth 5   # 89,941,194
.\test_board.exe --position 6 --depth 4   # 3,894,594
.\test_board.exe --all --depth 5          # all six positions, 469,080,960 nodes
```

The deeper runs that were verified by hand during development are the same six: start position
depth 5, Kiwipete depth 5, position 3 depth 5, position 4 depth 5, position 5 depth 5 and position 6
depth 4. They now pass from the command line instead of commented-out code; after Phase 5 the
full `--all --depth 5` suite (469,080,960 nodes) finishes in ~2.70 s wall clock (~174 M nodes/s),
and `--position 1 --depth 6` takes ~0.92 s and `--position 1 --depth 7` (3,195,901,860 nodes)
~24.9 s.

---

## Performance baseline

Recorded as Phase 0 of [`perft-plan.md`](perft-plan.md), before any harness change, and
re-measured after each phase. Development machine: Windows, MinGW-w64, SFML 2.6.1 static debug
libraries, no other load. Absolute numbers differ elsewhere; the ratios matter.

**Date:** 2026-12-26. **Compiler:** `g++ 13.2.0` (MinGW-w64, MSYS2). **Flags for the Phase 0 and
Phase 1 rows:** `-g -Wall -std=c++17` (the Makefiles before Phase 2: **no `-O`**). The Phase 2 rows
below use the checked-in `-O2 -g -Wall -std=c++17`.

| Configuration | Position / depth | Nodes | Time | Nodes/s |
| --- | --- | --- | --- | --- |
| Original harness, board rebuilt from FEN per node, default flags | Start, 4 | 197,281 | 0.44 s | 0.44 M |
| Original harness, board rebuilt from FEN per node, default flags | Start, 5 | 4,865,609 | 7.78 s | 0.63 M |
| Original harness, `-O2` | Start, 4 | 197,281 | 0.20 s | 0.96 M |
| Original quick suite (`test_board.exe`, default flags) | all six positions, shallow (518,468 nodes) | 518,468 | 1.78 s | 0.29 M |
| Same move generator, one `Board`, make/unmake, default flags | Start, 5 | 4,865,609 | 3.10 s | 1.57 M |
| Same move generator, one `Board`, make/unmake, `-O2` | Start, 5 | 4,865,609 | 0.43 s | 11.2 M |
| Same, `-O2`, one make/unmake per move | Start, 5 | 4,865,609 | 0.37 s | 13.2 M |
| Same, `-O2`, one make/unmake + bulk counting at depth 1 | Start, 6 | 119,060,324 | 6.69 s | 17.8 M |
| Same, `-O2`, make/unmake | Kiwipete, 4 | 4,085,603 | 0.26 s | 16.0 M |

The quick-suite row was re-measured before the harness rewrite and matched (518,468 nodes in 1.78 s,
0.29 M nodes/s, three runs). The rows marked `-O2` are the rates recorded in
[`perft-spec.md`](perft-spec.md) §1 that Phase 2 has to reproduce.

**Measurement protocol** (from [`perft-spec.md`](perft-spec.md) §6 — keep using it so numbers stay
comparable):

1. **Build once, run three times, report the best.** Timing is noisy on a laptop; the spread
   observed was ±10 %.
2. **Time only the search.** Construct the `Board` before starting the clock — the first `Board` in
   a process pays ~100 ms of SFML initialisation, and a `Board` created and destroyed in isolation
   costs tens of milliseconds, none of which is perft work.
3. **Benchmark positions.** Report nodes/second, not just milliseconds, because the node counts
   differ.
4. **Record the compiler and flags** next to every number (`g++ 13.2.0`,
   `-g -Wall -std=c++17` versus `-O2 -g -Wall -std=c++17`).
5. **Never profile with a debugger attached**, and do not build while benchmarking.

**The two fixed benchmark cases** — also what `test_board.exe --bench` and `make bench` run:

| Case | Position / depth | Nodes |
| --- | --- | --- |
| Start position | 1 / 5 | 4,865,609 |
| Kiwipete | 2 / 4 | 4,085,603 |

Start position depth 6 (119,060,324 nodes) is the follow-up case once the rate allows it; Kiwipete
depth 4 adds castling, pins and en passant to the benchmark.

### After Phase 1 — make/unmake driver

Same machine, same `-g -Wall -std=c++17` flags (no `-O`; the optimised build is Phase 2). One
make/unmake per move, bulk counting at depth 1, one `Board` per position, three runs, best of each:

| Configuration | Position / depth | Nodes | Time | Nodes/s |
| --- | --- | --- | --- | --- |
| `--bench` | Start, 5 | 4,865,609 | 2.44 s | 1.99 M |
| `--bench` | Kiwipete, 4 | 4,085,603 | 1.56 s | 2.61 M |
| `--bench` combined line | both cases | 8,951,212 | 4.01 s | 2.23 M |
| `--all --depth 4` (wall clock) | positions 1..6, depth 4 | 10,746,536 | 4.65 s | 2.31 M |
| quick suite (wall clock) | positions 1..6, shallow | 518,468 | 0.62 s | 0.84 M |
| `--position 3 --depth 5` | 3 / 5 | 674,624 | 0.35 s | 1.93 M |
| `--position 4 --depth 5` | 4 / 5 | 15,833,292 | 8.42 s | 1.88 M |
| `--position 5 --depth 5` | 5 / 5 | 89,941,194 | 49.90 s | 1.80 M |
| `--position 6 --depth 4` | 6 / 4 | 3,894,594 | 1.41 s | 2.76 M |
| `--position 2 --depth 5` | 2 / 5 | 193,690,690 | 95.83 s | 2.02 M |
| `--position 1 --depth 6` | 1 / 6 | 119,060,324 | 46.67 s | 2.55 M |
| `--reference` | Start, 4 | 197,281 | 0.37 s | 0.54 M |

That is 3.2x the old 0.63 M nodes/s rate on the start position at depth 5 (PR-1 asked for
≥ 1.5 M nodes/s) and ~2.9x the old quick-suite wall clock. The quick-suite wall clock includes
process start-up and six `Board` constructions; the search itself accounts for ~0.24 s of it.

### After Phase 2 — optimised build (`-O2 -g`)

Phases 1 and 2 changed only the harness and the Makefiles; no line of the rules engine changed.
The checked-in flags are now `-O2 -g -Wall -std=c++17` (`OPT ?= -O2` in both Makefiles), with no new
`-Wall` warnings. Same machine, three runs, best of each; `--all --depth 5` is a single run. Every
count matched the published value, and `--all --depth 4` and `--all --depth 4 --reference` printed
identical counts:

| Configuration | Position / depth | Nodes | Time | Nodes/s |
| --- | --- | --- | --- | --- |
| `--bench` | Start, 5 | 4,865,609 | 0.358 s | 13.6 M |
| `--bench` | Kiwipete, 4 | 4,085,603 | 0.201 s | 20.3 M |
| `--bench` combined line | both cases | 8,951,212 | 0.560 s | 16.0 M |
| `--all --depth 4` (wall clock) | positions 1..6, depth 4 | 10,746,536 | 0.91 s | 11.8 M |
| quick suite (wall clock) | positions 1..6, shallow | 518,468 | 0.39 s | 1.3 M |
| `--position 3 --depth 5` | 3 / 5 | 674,624 | 0.055 s | 12.1 M |
| `--position 4 --depth 5` | 4 / 5 | 15,833,292 | 1.12 s | 14.1 M |
| `--position 5 --depth 5` | 5 / 5 | 89,941,194 | 6.53 s | 13.8 M |
| `--position 6 --depth 4` | 6 / 4 | 3,894,594 | 0.166 s | 23.4 M |
| `--position 2 --depth 5` | 2 / 5 | 193,690,690 | 12.45 s | 15.6 M |
| `--position 1 --depth 6` | 1 / 6 | 119,060,324 | 6.56 s | 18.1 M |
| `--all --depth 5` (wall clock, one run) | positions 1..6, depth 5 | 469,080,960 | 31.85 s | 14.7 M |
| `--reference` | Start, 4 | 197,281 | 0.094 s | 2.09 M |

That is 6.8x the Phase 1 rate on the start position at depth 5 (1.99 → 13.6 M nodes/s) and ~22x the
original 0.63 M nodes/s baseline, so PR-2 (≥ 11 M nodes/s) is met. The acceptance criteria that
depend on it also hold: the full six-position depth-5 suite (469,080,960 nodes) passes in 31.9 s
wall clock (PR-5 asked for ≤ 60 s) and start position depth 6 in 6.6 s (PR-6 asked for ≤ 15 s). The
other rows are the Phase 1 commands re-run unchanged: `--position 2 --depth 5` drops from 95.8 s to
12.5 s, `--position 5 --depth 5` from 49.9 s to 6.5 s, and the quick suite from 0.62 s to 0.39 s
wall clock. The quick-suite wall clock is dominated by process start-up (~0.35 s including six
`Board` constructions); the search itself is ~30 ms. `make debug` (or `OPT=-O0`) still
builds an unoptimised binary; its start-position depth-4 run takes 76 ms (2.57 M nodes/s) against
11 ms (17.5 M nodes/s) for `-O2`.

### After Phase 3 — core hot-path clean-up

Seven changes in `core/` (T3.1–T3.7 of [`perft-plan.md`](perft-plan.md)), applied in the order shown
and each measured on its own before the next one was applied. Same machine and flags
(`-O2 -g -Wall -std=c++17`, `g++ 13.2.0`); three runs each, best reported for the benchmark cases;
`--all --depth 5` is a single run.

| Task | Change | Start d5 | Kiwipete d4 | Benchmark total | Kept? |
| --- | --- | --- | --- | --- | --- |
| — | Phase 2 baseline | 13.41 M | 20.39 M | 15.84 M | — |
| T3.2 | `Move` constructors inline (`constexpr`) in `Move.h` | 16.03 M | 23.70 M | 18.80 M | yes (+16–20 %) |
| T3.1 | `get_pseudolegal_moves(const array<int,64>&, int)` + own-board overload | 16.14 M | 23.78 M | 18.91 M | yes (+0.5–0.7 %) |
| T3.3 | one terminator instead of `moves.fill(Move())` | 17.13 M | 24.90 M | 19.77 M | yes (+5–6 %) |
| T3.4 | tracked king squares, no 64-square scan in `is_in_check` | 26.88 M | 26.81 M | 26.76 M | yes (+35–57 %) |
| T3.5 | fixed-size history arrays + one depth counter | 26.66 M | 27.42 M | 26.88 M | yes (noise on start, +2 % Kiwipete; no allocation in search) |
| T3.6 | shared movement table and FEN symbol map (built once) | 26.93 M | 27.64 M | 27.25 M | yes (~+1 %; removes 3.8 µs + 4 KB per `Board`) |
| T3.7 | rendering moved to `core/Renderer.h/.cpp` | 26.09 M | 26.67 M | 26.34 M | yes (neutral for perft; `Board` construction ~320 µs → µs) |

Every task was checked with `--all --depth 4` (counts identical after each change), the quick suite
and `--reference`; after T3.7 the `Board` owns no SFML state any more, so `main.exe` was rebuilt and
played a full game to completion (checkmate, Black).

Final Phase 3 numbers (`-O2 -g -Wall -std=c++17`; the benchmark rows are the best of three runs):

| Configuration | Position / depth | Nodes | Time | Nodes/s |
| --- | --- | --- | --- | --- |
| `--bench` | Start, 5 | 4,865,609 | 0.186 s | 26.1 M |
| `--bench` | Kiwipete, 4 | 4,085,603 | 0.153 s | 26.7 M |
| `--bench` combined line | both cases | 8,951,212 | 0.340 s | 26.3 M |
| `--all --depth 4` (wall clock) | positions 1..6, depth 4 | 10,746,536 | 0.47 s | 22.9 M |
| quick suite (wall clock) | positions 1..6, shallow | 518,468 | 0.085 s | 6.1 M |
| `--position 3 --depth 5` | 3 / 5 | 674,624 | 0.033 s | 20.3 M |
| `--position 4 --depth 5` | 4 / 5 | 15,833,292 | 0.572 s | 27.7 M |
| `--position 5 --depth 5` | 5 / 5 | 89,941,194 | 3.75 s | 24.0 M |
| `--position 6 --depth 5` | 6 / 5 | 164,075,551 | 5.27 s | 31.1 M |
| `--position 2 --depth 5` | 2 / 5 | 193,690,690 | 7.02 s | 27.6 M |
| `--position 1 --depth 6` | 1 / 6 | 119,060,324 | 4.52 s | 26.3 M |
| `--all --depth 5` (wall clock, one run) | positions 1..6, depth 5 | 469,080,960 | 17.5 s | 26.8 M |
| `--reference` | Start, 4 | 197,281 | 0.020 s | 9.5 M |

That is 1.9x the Phase 2 rate on the start position at depth 5 (13.6 → 26.1 M nodes/s) and ~41x the
original 0.63 M nodes/s baseline, so PR-3 (≥ 20 M nodes/s) is met. The acceptance criteria that
depend on it also hold: the full six-position depth-5 suite (469,080,960 nodes) passes in 17.5 s
wall clock (PR-5 asked for ≤ 30 s) and start position depth 6 in 4.5 s (PR-6 asked for ≤ 7 s). The
quick-suite wall clock dropped from 0.39 s to 0.085 s and `--all --depth 4` from 0.91 s to 0.47 s,
which is the `Board` construction cost disappearing (T3.6 + T3.7) rather than perft getting faster.
`--position 1 --depth 4 --reference` and `--position 2 --depth 3 --reference` print the same counts
as the fast driver, `--position 1 --depth 2 --divide` and its `--reference` twin print identical
20-move splits summing to 400, and `RandomBot`, `NegamaxV1` and `IterativeDeepeningV2` all returned
legal moves from the start position (CR-4).

### After Phase 4 — legal move generator

Five changes of [`perft-plan.md`](perft-plan.md) T4.1–T4.5: a new `Board::get_legal_moves` that
filters the pseudolegal list with check and pin masks (plus an en passant simulation), the perft
driver switched to it with bulk counting that does not even make depth-1 moves, a `--selftest`
cross-check against `get_pseudolegal_moves` + `move_is_legal`, and all three bots switched to the
legal generator. `get_pseudolegal_moves` and `move_is_legal` are untouched and `--reference` still
points at the FEN-per-node oracle path. Same machine and flags (`-O2 -g -Wall -std=c++17`,
`g++ 13.2.0`); benchmark rows are the best of three runs, `--all --depth 5` is a single run.

| Configuration | Position / depth | Nodes | Time | Nodes/s |
| --- | --- | --- | --- | --- |
| `--bench` | Start, 5 | 4,865,609 | 0.071 s | 68.1 M |
| `--bench` | Kiwipete, 4 | 4,085,603 | 0.053 s | 76.6 M |
| `--bench` combined line | both cases | 8,951,212 | 0.125 s | 71.8 M |
| `--all --depth 4` (wall clock) | positions 1..6, depth 4 | 10,746,536 | 0.214 s | 50.2 M |
| quick suite (wall clock) | positions 1..6, shallow | 518,468 | 0.093 s | 5.6 M |
| `--position 3 --depth 5` | 3 / 5 | 674,624 | 0.016 s | 40.4 M |
| `--position 4 --depth 5` | 4 / 5 | 15,833,292 | 0.192 s | 82.4 M |
| `--position 5 --depth 5` | 5 / 5 | 89,941,194 | 1.186 s | 75.8 M |
| `--position 6 --depth 5` | 6 / 5 | 164,075,551 | 1.696 s | 96.7 M |
| `--position 2 --depth 5` | 2 / 5 | 193,690,690 | 2.295 s | 84.4 M |
| `--position 1 --depth 6` | 1 / 6 | 119,060,324 | 1.797 s | 66.2 M |
| `--position 1 --depth 7` (single run) | 1 / 7 | 3,195,901,860 | 45.885 s | 69.7 M |
| `--all --depth 5` (wall clock, one run) | positions 1..6, depth 5 | 469,080,960 | 5.975 s | 78.5 M |
| `--reference` | Start, 4 | 197,281 | 0.020 s | 9.5 M |
| `--selftest` | positions 1..6, depth 4 (277,955 nodes compared) | — | 1.02 s | — |

That is 2.6x the Phase 3 rate on the start position at depth 5 (26.1 → 68.1 M nodes/s; 2.8x against
the 24.7 M re-measured on this machine immediately before the change) and ~108x the original 0.63 M
baseline, so PR-4 (≥ 40 M nodes/s, stretch) is met. The full six-position depth-5 suite
(469,080,960 nodes) drops from 17.5 s to 6.0 s wall clock, start position depth 6 from 4.5 s to
1.8 s, `--position 2 --depth 5` from 7.02 s to 2.30 s, `--position 5 --depth 5` from 3.75 s to
1.19 s, `--position 6 --depth 5` from 5.27 s to 1.70 s and `--all --depth 4` from 0.47 s to 0.214 s.
The quick-suite wall clock is unchanged (0.085 → 0.093 s) because it is dominated by process
start-up; its search part is ~9 ms instead of ~30 ms.

Every count matched the published value: the quick suite, `--all --depth 4`, positions 1 (depth 5,
6 and 7), 2 (depth 5), 3 (depth 5), 4 (depth 5), 5 (depth 5) and 6 (depth 4 and 5); the start
position is now verified to depth 7 (3,195,901,860 nodes) in 45.9 s. `--all --depth 4`
and `--position 1 --depth 4 --reference` print identical counts; `--position 1 --depth 2 --divide`
and `--position 2 --depth 3 --divide` print exactly the same lines as their `--reference` twins
(20 moves summing to 400 for the start position). `--selftest` reports identical legal and
pseudolegal+`move_is_legal` move sets at all 277,955 compared nodes (positions 1..6, depth 4), and
`RandomBot`, `NegamaxV1` and `IterativeDeepeningV2` all returned legal moves from the start position
(CR-4); `main.exe` rebuilds and starts.

The remaining cost is the move list itself: every `get_pseudolegal_moves` / `get_legal_moves` call
returns a 5 KB `std::array<Move, 255>` by value (and `evaluate()` still generates two legal lists at
every leaf). A bitboard representation and attack tables (Phase 5 of `perft-plan.md`) are the next
step if more perft speed is needed; T4.6 (Zobrist hashing and `--threads`) was not implemented
because the six-position depth-5 suite now finishes in seconds. The `--reference` rate is unchanged
in nature (it still builds a `Board` and tests legality per move at every node); it is faster only
because a `Board` is cheap to construct.

### After Phase 5 — bitboard representation

Phase 5 of [`perft-plan.md`](perft-plan.md) (T5.1–T5.5): `Board` now stores the placement as
bitboards (nested `BitPosition`: `colour[2]`, `pieces[2][8]`, `occupied`) with a `mailbox` shadow
array kept in sync for lookups, rendering and the bots. Sliding attacks come from the magic
bitboard tables in `core/Bitboards.h` / `.cpp` (128 fixed magic multipliers verified at load;
knight/king/pawn/ray/between tables built once per process before `main`). `get_legal_moves` emits
legal moves directly from bitboard check/pin masks plus an en passant simulation, keeping the exact
pseudolegal generation order; `move_piece` / `undo_move` update both views around a 2-byte
`UndoState` undo stack; the king square is derived from the king bitboard (`lsb`). The pre-Phase-5
array engine is frozen in `tests/BoardReference.h/.cpp` as the independent oracle.

No count changed and no move order changed: `--selftest` reports identical `Board` and
`BoardReference` move lists (same order, same made/unmade FENs) and identical pseudolegal +
`move_is_legal` sets at all **277,955** compared nodes (positions 1..6, depth 4), and
`--compare --depth 5` reports identical `--divide` splits at all **890** root moves (positions
1..6, depths 1..5, 7.93 s wall clock). Same machine and flags (`-O2 -g -Wall -std=c++17`,
`g++ 13.2.0`); benchmark rows are the best of three runs, `--all --depth 5` and the depth-7 row are
single runs.

| Configuration | Position / depth | Nodes | Time | Nodes/s |
| --- | --- | --- | --- | --- |
| `--bench` | Start, 5 | 4,865,609 | 0.038 s | 126.1 M |
| `--bench` | Kiwipete, 4 | 4,085,603 | 0.023 s | 172.1 M |
| `--bench` combined line | both cases | 8,951,212 | 0.062 s | 143.6 M |
| `--all --depth 4` (wall clock) | positions 1..6, depth 4 | 10,746,536 | 0.158 s | 68.0 M |
| quick suite (wall clock) | positions 1..6, shallow | 518,468 | 0.076 s | 6.8 M |
| `--position 3 --depth 5` | 3 / 5 | 674,624 | 0.006 s | 100.1 M |
| `--position 4 --depth 5` | 4 / 5 | 15,833,292 | 0.097 s | 162.5 M |
| `--position 5 --depth 5` | 5 / 5 | 89,941,194 | 0.500 s | 179.6 M |
| `--position 6 --depth 5` | 6 / 5 | 164,075,551 | 0.886 s | 185.1 M |
| `--position 2 --depth 5` | 2 / 5 | 193,690,690 | 1.011 s | 191.6 M |
| `--position 1 --depth 6` | 1 / 6 | 119,060,324 | 0.915 s | 130.1 M |
| `--position 1 --depth 7` (single run) | 1 / 7 | 3,195,901,860 | 24.895 s | 128.4 M |
| `--all --depth 5` (wall clock, one run) | positions 1..6, depth 5 | 469,080,960 | 2.70 s | 173.9 M |
| `--reference` | Start, 4 | 197,281 | 0.018 s | 10.6 M |
| `--selftest` (three-way, positions 1..6, depth 4) | 277,955 nodes compared | — | 1.44 s | — |
| `--compare --depth 5` (both engines, positions 1..6, depths 1..5) | 890 root moves compared | — | 7.93 s | — |

That is 1.85x the Phase 4 rate on the start position at depth 5 (68.1 → 126.1 M nodes/s) and 2.0x
on the combined benchmark (71.8 → 143.6 M nodes/s), about **200x** the original 0.63 M baseline on
the start position at depth 5, so the Phase 5 goal of 100 M nodes/s+ is met. The full six-position
depth-5 suite drops from 5.975 s to **2.70 s** wall clock (~174 M nodes/s), start position depth 6
from 1.797 s to **0.915 s** and depth 7 from 45.885 s to **24.895 s**. Position-level rates are
100–192 M nodes/s depending on piece count and position (Kiwipete depth 5 and position 6 depth 5 are
the fastest); the `--all --depth 4` wall-clock rate is dominated by process start-up (~76 ms) plus
six tiny per-position searches. The quick-suite wall clock is 0.076 s including start-up and the
one-off table build; the search itself is ~5 ms.

The magic multipliers were originally searched at start-up (process start-up ~230 ms). They are now
embedded as constants and verified against the ray walk on every relevant occupancy subset when the
tables are built, which brings start-up back to ~76 ms. The locked-in numbers were re-checked after
embedding the constants: `--all --depth 4`, `--all --depth 5`, the quick suite, the benchmark and
`--selftest` all still pass, and `--all --depth 5` stays at ~173.9 M nodes/s wall clock.

Every count matched the published value: the quick suite, `--all --depth 4`, `--all --depth 5`,
positions 1 (depth 5, 6 and 7), 2 (depth 5), 3 (depth 5), 4 (depth 5), 5 (depth 5) and 6 (depth 4
and 5); `--position 1 --depth 4 --reference` and `--position 2 --depth 3 --reference` agree with
the fast driver; `--position 1 --depth 2 --divide`, `--divide --reference` and `--array --divide`
print the same 20 lines summing to 400; `--array` runs the quick suite green; `--selftest` and
`--compare --depth 4`/`--depth 5` pass; and `RandomBot`, `NegamaxV1` and `IterativeDeepeningV2` all
returned legal moves from the start position (CR-4), while `main.exe` rebuilt with no new warnings.

The remaining per-node cost is dominated by the move list itself: every `get_legal_moves` call
returns a 5 KB `std::array<Move, 255>` by value (the EC-3 contract), and `evaluate()` still
generates two legal lists at every leaf. Phase 6 (alpha-beta, a shared/incremental evaluation) is
the next track; the bitboard engine no longer limits perft.

---

## Adding a position

1. `#define POS7_FEN "..."` near the top of `tests/test_board.cpp`.
2. Copy one of the `test_move_generation_posN` functions, change the FEN, the expected array and the
   position number passed to `run_position`.
3. Add a `case` for the new number in `run_test_position`, and widen the `--position` range check in
   `main` (it currently accepts 1..6).
4. Add a call in `run_quick_suite` if the position should run with no arguments.
5. Add the FEN to the `cases[]` tables in `run_selftest` and `run_compare` so `--selftest` and
   `--compare` cross-check it too (the frozen array engine in `tests/BoardReference` needs no
   change: it implements the same rules).

Keep the expected counts as `long long` literals with `'` digit separators, matching the existing
style, and only ever take them from a published source or an independently confirmed engine (EC-6
in `perft-spec.md` §3.4). A `--depth` beyond the array is rejected, so the array length is the
deepest depth the position can be tested at.

---

## Other checks worth running by hand

- **Undo invariants** are exercised implicitly by perft: every recursive call does
  `move_piece` / `undo_move`, and a broken unmake changes the node count. `--selftest` additionally
  compares `Board::get_fen()` with `BoardReference::get_fen()` at every node, so both the bitboards
  and the mailbox are checked against the frozen array engine after every make and unmake.
- **Generator agreement**: `--selftest` must print `Selftest passed` (identical ordered move lists
  and FENs for `Board` and `BoardReference`, and identical move sets against `get_pseudolegal_moves`
  + `move_is_legal`, at every compared node to depth 4 for positions 1..6) and exit `0`.
- **Two-engine agreement**: `--compare --depth 4` (or `--depth 5`) must report identical `--divide`
  root splits for `Board` (bitboards) and `BoardReference` (array) at every root move of positions
  1..6 and every depth 1..D, and exit `0`. `--array --all --depth 4` must print the same counts as
  `--all --depth 4`.
- **Driver agreement**: `--all --depth 3 --reference` and `--position 1 --depth 4 --reference` must
  print exactly the counts the default driver prints, and
  `--position 1 --depth 2 --divide --reference` must print the same 20 lines as
  `--position 1 --depth 2 --divide` and `--array --position 1 --depth 2 --divide` (400 nodes in
  total). The reference driver uses the array `get_pseudolegal_moves` + `move_is_legal`, so this
  also cross-checks the bitboard legal generator and make/unmake.
- **Off-board reads**: after the attack-detection fixes, a board with a king on `a1` and a rook on
  `h2` / bishop on `h3` must report "not in check" — a classic wrap-around bug.
- **En passant**: after `1. a4 h5`, Black's move `a4xh6`-style bogus captures must not appear; after
  `1. e4 d5 2. e5 f5`, `exf6` (White) must appear.
- **Castling rights**: moving the rook out and back must clear the right permanently, and undo must
  restore it.
- **Bot smoke test**: `RandomBot`, `NegamaxV1` and `IterativeDeepeningV2` should all return a legal
  move from the start position.
