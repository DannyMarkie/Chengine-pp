# Chengine++

Chengine++ is a small chess engine written in C++17. It contains a complete and perft-verified
move generator, a pluggable bot framework with three reference bots, an SFML based renderer, and a
`Match` runner that plays two bots against each other while applying the standard draw rules.

The project is intentionally compact: the whole engine lives in a handful of source files and the
only external dependency is SFML (used for drawing the board, not for chess logic).

---

## Table of contents

- [Features](#features)
- [Requirements](#requirements)
- [Building](#building)
- [Running](#running)
- [Running the tests](#running-the-tests)
- [Project structure](#project-structure)
- [Documentation](#documentation)
- [Correctness status](#correctness-status)
- [Roadmap](#roadmap)

---

## Features

- **Board representation** — bitboards (`uint64_t` masks per colour and piece type) with a mailbox
  shadow array for square lookups, see [`core/Board.h`](core/Board.h), [`core/Bitboards.h`](core/Bitboards.h)
  and [`core/Pieces.h`](core/Pieces.h).
- **Precomputed attack tables** — knight/king/pawn attack tables, ray and between masks, and magic
  bitboard lookup tables for rook and bishop sliders are built once per process (with fixed magic
  multipliers verified at load). Move generation, attack detection and legality never walk the
  board edges or scan 64 squares.
- **Full FEN support** — `Board::load_fen` / `Board::get_fen` handle piece placement, side to move,
  castling rights and the en passant target square.
- **Complete chess rules** — castling (including "cannot castle through / out of / into check"),
  en passant, promotion (all four pieces), check, checkmate and stalemate detection.
- **Legal move generator** — `Board::get_legal_moves` computes checkers and pinned pieces once from
  the bitboards and emits legal moves directly from attack masks (plus an en passant simulation),
  preserving the original move order. `get_pseudolegal_moves` + `move_is_legal` remain as the array
  reference path and oracle (`--reference`, `--selftest`).
- **Make / unmake** — `Board::move_piece` and `Board::undo_move` are inverses; they update the
  bitboards and mailbox together and save castling rights / the en passant square on a fixed-size
  undo stack, so nesting and recursive search work without allocating.
- **Pluggable bots** — `Bot` is an abstract interface; `RandomBot`, `NegamaxV1` and
  `IterativeDeepeningV2` are the original bots, and the ladder bots `DrawAwareV3`, `AlphaBetaV4`,
  `KillerV5`, `QuiescenceV6`, `PieceSquareV7`, `TranspositionV8`, `NullMoveV9` and
  `EndgameEvalV10` form the version ladder (each a snapshot of its predecessor plus one technique).
- **Draw awareness** — from `DrawAwareV3` on, bots see the position history and halfmove clock
  through the additive `Bot::set_game_history` hook and score stalemate, threefold repetition and
  the fifty-move rule as draws.
- **Zobrist hashing** — `core/Zobrist` (fixed-seed keys) and `Board::get_hash()`, used by
  `TranspositionV8`'s transposition table and hash-keyed repetition table.
- **Match runner** — `Match` plays two bots, enforces the fifty-move rule and threefold repetition,
  tracks a per-player clock (default 1 minute in the arena), and optionally renders every position.
- **Match manager / arena** — `main.exe --arena BotA BotB --games N` plays headless batch games
  with varied openings and alternating colours, records one CSV row per run in
  `results/arena_results.csv`, and `--show-records` displays the history. `--watch` spectates
  games live in the dark match-manager window (sidebar with bot names, wins/draws, search depth
  and TT hit rate, flanked by `bot A eval` / `bot B eval` bars around the board); `--threads N`
  plays games in parallel.
- **Polyglot opening books** — `core/OpeningBook.h/.cpp` reads standard Polyglot `.bin` books
  (e.g. `gm2001.bin`). Drop a `.bin` into `books/` and it is used automatically, or pass
  `--book PATH` / `--book-plies N` to control the book file and how deep the game follows it.
- **Bot registry** — `bots/BotRegistry.h/.cpp` maps bot names to factories; `--list-bots` lists the
  registered bots and the arena selects bots by name.
- **Renderer** — `core/Renderer.h/.cpp` owns the SFML window, the piece textures and the drawing;
  `Board` is pure rules code with no SFML dependency, and a headless `Match` constructs no SFML
  object at all.
- **Perft test suite** — six standard perft positions, see [`docs/testing.md`](docs/testing.md).

---

## Requirements

| Requirement | Notes |
| --- | --- |
| Compiler | `g++` from MinGW-w64 (the Makefiles assume `g++ -m64`), C++17 or newer |
| SFML | 2.6.1, statically linked debug libraries (`-lsfml-graphics-s-d`, ...) |
| Make | GNU make as `make` (MSYS2, Git Bash, Unix); a plain MinGW-w64 install names the same tool `mingw32-make` |
| Assets | `assets/white*.png` and `assets/black*.png`, loaded relative to the working directory |

Both Makefiles default to `SFML_DIR ?= C:/SFML-2.6.1` (`-I$(SFML_DIR)/include`, `-L$(SFML_DIR)/lib`).
If SFML lives somewhere else, pass the path on the command line instead of editing the Makefile:
`make SFML_DIR=D:/libs/SFML-2.6.1` (same for `make` inside `tests/`). `OPT` (`-O2` by default) and
`CXXFLAGS` work the same way.

> Chess logic does **not** need SFML: only `core/Renderer.h` includes it. The binaries are still
> linked against SFML because they contain `Renderer.o`, but `Board.h` and everything a bot or the
> perft driver touches is SFML-free, and constructing a `Board` opens no window.

---

## Building

From the repository root:

```powershell
make          # builds main.exe from main.cpp, core/*.cpp and bots/*.cpp
make run      # builds if needed, then starts the engine
make debug    # builds the unoptimised binary build\O0\main.exe
make clean    # removes build\ and the binary
```

> The examples use `make` (MSYS2, Git Bash, Unix). A plain MinGW-w64 install with no MSYS/Git shell
> only provides the same GNU make under the name `mingw32-make`; use `mingw32-make` wherever these
> docs say `make`.

Both Makefiles are **dynamic**: no source, header or object file is listed in them. `main.cpp` plus
every `.cpp` in `core/` and `bots/` is picked up with `$(wildcard)`, header dependencies are written
by the compiler (`-MMD -MP`), and the objects go to `build/<config>/` with their source
subdirectory mirrored (`core/Board.cpp` → `build/O2/core/Board.o`), so two files with the same name
cannot collide and adding a file needs no Makefile change. The compile flags are
`-O2 -g -Wall -std=c++17` (`OPT ?= -O2`, `CXXFLAGS ?= $(OPT) -g -Wall -std=c++17`).

Each optimisation level gets its own object directory, so configurations never share objects: the
default `-O2` build produces `main.exe` in the repository root, while `make debug` (or
`make OPT=-O0`) compiles into `build/O0/` and produces `build\O0\main.exe`. The optimised objects
in `build/O2/` are left untouched, so the next plain `make` has nothing to rebuild. Changing
`CXXFLAGS`/`SFML_DIR` directly instead of `OPT` reuses the same object directory — run `make clean`
after doing that.

If `make` is not on your `PATH`, the same build can be run by hand (MinGW `g++` expands the
wildcards itself):

```powershell
g++ -m64 -O2 -g -Wall -std=c++17 -IC:\SFML-2.6.1\include -o main.exe main.cpp core\*.cpp bots\*.cpp `
    -LC:\SFML-2.6.1\lib -lsfml-graphics-s-d -lsfml-window-s-d -lsfml-system-s-d `
    -lopengl32 -lfreetype -lwinmm -lgdi32
```

---

## Running

```powershell
.\main.exe        # or: make run
```

`make run` builds the engine if needed and starts it from the repository root, which is also the
working directory the `assets/` lookup expects. The unoptimised build lives in `build\O0\main.exe`
(`make debug`).

[`main.cpp`](main.cpp) currently starts a `Match` between `RandomBot` (White) and
`IterativeDeepeningV2` (Black). To play a different pairing, change the two bot arguments:

```cpp
Match match(new NegamaxV1(), new IterativeDeepeningV2());
match.play();
```

`Match` takes ownership of the bots and deletes them when it is destroyed.

The window is opened by the `Renderer` owned by `Match` (`core/Renderer.h`), which draws the board
whenever `board.render` is set; the legacy no-argument game always renders. Rendering needs the
`assets/` directory next to the executable's working directory, otherwise the board is drawn
without pieces (the engine keeps running).

### Arena mode

```powershell
.\main.exe --list-bots                                     # list registered bots
.\main.exe --arena NegamaxV1 RandomBot --games 20          # headless, records a CSV row
.\main.exe --show-records                                  # per-run, head-to-head and per-bot tables
.\main.exe --show-records --bot NegamaxV1                  # filtered to one bot
.\main.exe --arena NegamaxV1 RandomBot --games 10 --watch  # watch the games live
.\main.exe --arena IterativeDeepeningV2 AlphaBetaV4 --games 10 --watch --book books\gm2001.bin
.\main.exe --arena NegamaxV1 NegamaxV1 --games 40 --threads 4 --no-record
.\main.exe --arena NegamaxV1 RandomBot --games 10 --fen "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
```

- Every arena game has a **per-player clock defaulting to 1 minute** (`--time-ms 60000`,
  `--increment-ms 0`); overrunning the clock is a loss on time (`Timeout`), and `--time-ms 0`
  disables it. The time control is shown in the summary (`@ 1m+0s`) and stored in the CSV.
- Runs append one row to `results/arena_results.csv` (created with a header on first write);
  `--no-record` skips the write. Results are append-only and kept in the repository.
- Openings: a built-in list of six short openings, or `--openings FILE` (one FEN per line,
  `#` comments), or `--fen FEN` for a single position; every FEN is validated before play.
- Opening book: drop any Polyglot `.bin` (for example `gm2001.bin`) into `books/` and the arena
  auto-detects it, or pass `--book PATH` (a `.bin` file or a directory of books) and
  `--book-plies N` (default 20; `0` = until out of book). Book moves are chosen by weighted
  random draw seeded per game, so games vary while `--threads` runs stay reproducible.
  `--book books\gm2001.bin` example:
- `--watch` renders each game sequentially with `--move-delay-ms` / `--end-delay-ms` pacing and
  falls back to headless if the window is closed; it cannot be combined with `--threads > 1`.
- `--threads N` (default 1, `0` = hardware concurrency) plays up to N games concurrently; for
  deterministic bots (e.g. `NegamaxV1`) the aggregate matches a sequential run.
- Other options: `--think-ms N`, `--ply-cap N`, `--results-file PATH`, `--verbose`, `--help`.
  See [`docs/match-manager.md`](docs/match-manager.md) for the full reference.

The arena is headless and silent: no window, no 12 s pauses per game.

---

## Running the tests

The test suite lives in [`tests/`](tests) and has its own Makefile:

```powershell
cd tests
make
.\test_board.exe
```

`tests/Makefile` is dynamic in the same way: `test_board.cpp` is the entry point, every other `.cpp`
in `tests/` (`BoardReference.cpp`) and every `.cpp` in `../core/` is compiled and linked in, header
dependencies come from `-MMD -MP`, and objects go to `tests\build\O2\` (or `tests\build\O0\` for
`make debug`, which produces `tests\build\O0\test_board.exe`). `make clean` removes `tests\build\`
and the binary.

`test_board.exe` prints one line per depth/position and exits with a non-zero status code if any
perft node count does not match the expected value. See [`docs/testing.md`](docs/testing.md) for the
positions, node counts and command line flags.

The same binary can be pointed at one position, at the whole suite or at the fixed benchmark:

```powershell
.\test_board.exe --position 1 --depth 5     # 4,865,609 nodes
.\test_board.exe --position 2 --depth 5     # 193,690,690 nodes
.\test_board.exe --all --depth 4            # all six positions at depth 4
.\test_board.exe --position 1 --depth 2 --divide
.\test_board.exe --bench                    # start depth 5 + Kiwipete depth 4, prints nodes/s
.\test_board.exe --selftest                 # cross-check bitboard, oracle and BoardReference
.\test_board.exe --compare --depth 4        # bitboard vs frozen array engine root splits
.\test_board.exe --array --all --depth 4    # run a perft with the frozen array engine
```

`make bench` builds and runs the fixed benchmark. `--reference` switches back to the old
FEN-per-node driver that the fast driver is checked against, `--array` runs the frozen array engine
(`tests/BoardReference`), `--compare --depth D` compares the `--divide` root splits of `Board` and
`BoardReference` for positions 1..6 at depths 1..D, `--selftest` compares the bitboard generator with
both the pseudolegal + `move_is_legal` oracle and `BoardReference` at every node to depth 4 (sorted
move sets, generation order and FENs), and `--help` lists every flag.

---

## Project structure

```text
Chengine-pp/
├── main.cpp                    Entry point: creates a Match and plays it
├── Makefile                    Dynamic build of the engine executable (globs core/ and bots/)
├── assets/                     Piece sprites (white/black pawn, bishop, knight, rook, queen, king)
├── build/                      Generated: objects and .d files per optimisation level (build/O2, build/O0)
├── bots/
│   ├── Bot.h                   Abstract bot interface (incl. set_time_control and set_game_history hooks)
│   ├── BotRegistry.h/.cpp      Name -> factory catalog; registers the shipped bots
│   ├── RandomBot.h/.cpp        Plays a random legal move (per-instance mt19937)
│   ├── NegamaxV1.h/.cpp        Fixed-depth negamax search (depth 3), material + mobility eval
│   ├── IterativeDeepeningV2.h/.cpp  Negamax with iterative deepening, time budget and clock hook
│   ├── DrawAwareV3.h/.cpp      V3: draw awareness (repetition, fifty-move rule, stalemate)
│   ├── AlphaBetaV4.h/.cpp      V4: alpha-beta + MVV-LVA ordering + distance-aware mates
│   ├── KillerV5.h/.cpp         V5: killer moves + history heuristic
│   ├── QuiescenceV6.h/.cpp     V6: quiescence search (captures/promotions)
│   ├── PieceSquareV7.h/.cpp    V7: piece-square tables, no move generation in evaluate
│   ├── TranspositionV8.h/.cpp  V8: Zobrist hashing + transposition table
│   ├── NullMoveV9.h/.cpp       V9: null-move pruning + LMR + PVS
│   └── EndgameEvalV10.h/.cpp   V10: tapered evaluation (pawn structure, bishop pair, king shield)
├── core/
│   ├── Board.h/.cpp            Board state (bitboards + mailbox), move generation, rules (no SFML)
│   ├── Bitboards.h/.cpp        Attack tables and magic bitboard lookup tables (shared, built once)
│   ├── Zobrist.h/.cpp          Deterministic Zobrist key table for Board::get_hash()
│   ├── Renderer.h/.cpp         SFML window, textures and drawing of a Board
│   ├── Match.h/.cpp            One game: options, structured result, clock, book moves, lazy Renderer
│   ├── MatchManager.h/.cpp     Arena: batch games, parallel workers, CSV results, records display
│   ├── OpeningBook.h/.cpp      Polyglot .bin reader, Polyglot hash, weighted move picker
│   ├── Move.h/.cpp             Move value type and move flags
│   └── Pieces.h/.cpp           Piece encoding, masks and material values
├── books/
│   └── README.md               Drop Polyglot .bin opening books here (auto-detected by the arena)
├── results/
│   └── arena_results.csv       Append-only arena results history
├── docs/                       Design and usage documentation (see below)
└── tests/
    ├── Makefile                Dynamic build of the perft test binary (globs tests/ and ../core/)
    ├── test_board.cpp          Perft driver and the six reference positions
    └── BoardReference.h/.cpp   Frozen array/ray-walk engine used as the independent oracle
```

---

## Documentation

| Document | Contents |
| --- | --- |
| [docs/architecture.md](docs/architecture.md) | Module responsibilities, dependencies, how a move flows through the engine |
| [docs/board.md](docs/board.md) | Board representation (bitboards + mailbox), FEN, attack/magic tables, move generation, make/unmake, rendering (`Renderer`) |
| [docs/bots.md](docs/bots.md) | `Bot` contract, the three bots, registry, time control, thread safety, adding a new bot |
| [docs/match.md](docs/match.md) | Match loop, options, structured results, clock, draw rules, ownership and rendering behaviour |
| [docs/match-manager.md](docs/match-manager.md) | Arena usage: `--arena`, per-player clock, `--watch`, `--threads`, results CSV, `--show-records`, openings |
| [docs/match-manager-spec.md](docs/match-manager-spec.md) | Match manager specification: headless batch games, per-player clock (default 1 minute), live `--watch` spectating, `--threads` parallel games, bot registry, CSV results file, `--arena` / `--show-records` CLI |
| [docs/match-manager-plan.md](docs/match-manager-plan.md) | Plan for the match manager (headless `Match`, `BotRegistry`, `MatchManager`, results file) |
| [docs/bot-ladder-spec.md](docs/bot-ladder-spec.md) | Bot ladder specification: V3–V9 bot versions (alpha-beta, killer moves, quiescence, piece-square, transposition, selective search, endgame eval) |
| [docs/bot-ladder-plan.md](docs/bot-ladder-plan.md) | Plan for the bot ladder, one phase per bot version, verified with the arena |
| [docs/testing.md](docs/testing.md) | Perft harness, reference positions, expected node counts |
| [docs/perft-spec.md](docs/perft-spec.md) | Perft performance specification: measurements, goals, requirements, acceptance criteria |
| [docs/perft-plan.md](docs/perft-plan.md) | Phased plan for the perft performance work (harness, build flags, hot path, legal move generator) |
| [docs/contributing.md](docs/contributing.md) | Coding conventions, comment style, change checklist |

The source files are documented in place with Doxygen-style comments (`@brief`, `@param`,
`@return`), so a Doxygen run over the repository will produce API documentation as well.

---

## Correctness status

The move generator is verified with [perft](https://www.chessprogramming.org/Perft_Results):

| Position | Depth | Nodes | Result |
| --- | --- | --- | --- |
| Start position | 5 | 4,865,609 | pass |
| Kiwipete (pos 2) | 5 | 193,690,690 | pass |
| Position 3 | 5 | 674,624 | pass |
| Position 4 | 5 | 15,833,292 | pass |
| Position 5 | 5 | 89,941,194 | pass |
| Position 6 | 4 | 3,894,594 | pass |

The test suite shipped in `tests/test_board.cpp` runs a faster subset of the same positions
(depth 4 for positions 1 and 3, depth 3 for positions 2, 4, 5 and 6) so it finishes in well under a
second. Every row of the table above can be re-run from the command line, for example
`.\test_board.exe --position 2 --depth 5` or `.\test_board.exe --all --depth 5` (all six positions
at depth 5: 469,080,960 nodes in ~2.70 s with the checked-in `-O2 -g` flags). After Phase 5
(bitboards + magic attack tables) the driver keeps a single bitboard `Board` per position, generates
legal moves with `get_legal_moves` and counts the last ply without making moves: ~125 M nodes/s on
the start position at depth 5 (~200x the original 0.63 M baseline), ~190 M nodes/s on Kiwipete
depth 5 / position 6 depth 5, start position depth 6 in ~0.92 s and depth 7 in ~24.9 s. The full
depth-5 suite runs at ~174 M nodes/s wall clock. `--selftest` cross-checks the bitboard legal
generator against both `get_pseudolegal_moves` + `move_is_legal` and the frozen array engine
`tests/BoardReference` at every node to depth 4 (277,955 nodes), and `--compare --depth 5` checks
identical `--divide` root splits between both engines for positions 1..6 at depths 1..5 (890 root
moves). The measured numbers are in
[`docs/testing.md`](docs/testing.md#performance-baseline).

---

## Roadmap

- Faster perft and search (see [`docs/perft-plan.md`](docs/perft-plan.md)): the harness rewrite,
  `-O2` builds, the core hot-path clean-up and the legal move generator (Phase 4) are done, and
  Phase 5 (bitboards, magic attack tables and a bitboard legal generator) is in: ~125 M nodes/s on
  the start position at depth 5, ~174 M nodes/s wall clock for the full depth-5 suite (~2.7 s).
- Bot ladder: `DrawAwareV3` through `EndgameEvalV10` are implemented (see
  [`docs/bot-ladder-plan.md`](docs/bot-ladder-plan.md) and the ladder table in
  [`docs/bots.md`](docs/bots.md)); the arena supports Polyglot opening books and the dark
  spectator view; remaining stretch items are insufficient-material detection and UCI.
- Threaded search inside a single game (the arena already plays whole games in parallel).

See [`docs/bots.md`](docs/bots.md) for where these fit into the existing code.

