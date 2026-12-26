# Architecture

This document describes how Chengine++ is put together: which module owns which responsibility, how
the modules depend on each other, and what happens from "a bot is asked for a move" to "the board
has been updated".

---

## Module map

| Layer | Files | Responsibility |
| --- | --- | --- |
| Data model | `core/Pieces.h`, `core/Pieces.cpp` | Piece encoding (colour + type in one int), bit masks, material values |
| Data model | `core/Move.h`, `core/Move.cpp` | Move value type: start/end square, moved/captured piece, flags |
| Data model | `core/Bitboards.h`, `core/Bitboards.cpp` | Shared 64-bit attack tables (leaper/pawn/knight/king, rays, between) and magic bitboard lookup tables |
| Data model | `core/Zobrist.h`, `core/Zobrist.cpp` | Deterministic Zobrist key table (fixed seed) for `Board::get_hash()`; read-only after start-up |
| Engine | `core/Board.h`, `core/Board.cpp` | Position state (bitboards + mailbox), FEN, `get_hash()`, move generation, legality, make/unmake, rules |
| View | `core/Renderer.h`, `core/Renderer.cpp` | SFML window, piece textures, legacy board view and the dark spectator layout (sidebar + eval bars) |
| Orchestration | `core/Match.h`, `core/Match.cpp` | Plays one game between two bots: options, structured result, per-player clock, opening-book moves, lazy `Renderer` |
| Orchestration | `core/MatchManager.h`, `core/MatchManager.cpp` | Batch arena: N games, openings/Polyglot books, parallel workers, CSV append and records display |
| Data | `core/OpeningBook.h`, `core/OpeningBook.cpp` | Polyglot `.bin` book reader (single file or directory), Polyglot position hash, weighted move picker |
| Players | `bots/Bot.h` | Abstract interface implemented by every bot (incl. the additive `set_time_control`, `set_game_history` and `search_info` hooks) |
| Players | `bots/BotRegistry.h`, `bots/BotRegistry.cpp` | Composition root: maps bot names to factories and registers the shipped bots |
| Players | `bots/RandomBot.*` | Uniform random legal move (per-instance `std::mt19937`; sparring partner / smoke test) |
| Players | `bots/NegamaxV1.*` | Fixed-depth negamax (depth 3) with material + mobility evaluation |
| Players | `bots/IterativeDeepeningV2.*` | Negamax with iterative deepening, previous-best-move ordering, time budget, clock hook |
| Players | `bots/DrawAwareV3.*` | Ladder V3: V2 + draw awareness (threefold repetition, fifty-move rule, stalemate) via `set_game_history` |
| Players | `bots/AlphaBetaV4.*` | Ladder V4: V3 + fail-soft alpha-beta, MVV-LVA ordering, distance-aware mate scores |
| Players | `bots/KillerV5.*` | Ladder V5: V4 + killer moves and the history heuristic |
| Players | `bots/QuiescenceV6.*` | Ladder V6: V5 + quiescence search (captures and promotions) |
| Players | `bots/PieceSquareV7.*` | Ladder V7: V6 + piece-square tables (no move generation in `evaluate`) |
| Players | `bots/TranspositionV8.*` | Ladder V8: V7 + Zobrist-keyed transposition table and hash-keyed repetition table |
| Players | `bots/NullMoveV9.*` | Ladder V9: V8 + null-move pruning, late move reductions, PVS |
| Players | `bots/EndgameEvalV10.*` | Ladder V10: V9 + tapered evaluation (two PSTs, pawn structure, bishop pair, king shield, tempo) |
| Entry point | `main.cpp` | CLI parsing: legacy rendered game, `--list-bots`, `--arena`, `--show-records` |
| Verification | `tests/test_board.cpp` | Perft driver, the six reference positions, `--compare` and `--selftest` |
| Verification | `tests/BoardReference.h`, `tests/BoardReference.cpp` | Frozen array/ray-walk engine, independent oracle for the bitboard `Board` |

---

## Dependency graph

```text
                             main.cpp (CLI parsing)
                     /                |                  \
                    v                 v                   v
              core/Match     core/MatchManager     bots/BotRegistry
                    |               |                    |
                    |               +--> bots/Bot.h     +--> bots/RandomBot
                    |               |                    |    bots/NegamaxV1
                    v               v                    |    bots/IterativeDeepeningV2
              bots/Bot.h <----------+                    |
                    |                                    v
                    v                               bots/Bot.h
              core/Board.h
               /    |    \
              v     v     v
   core/Pieces.h core/Move.h core/Bitboards.h

  Match.cpp includes core/Renderer.h (SFML) and creates the Renderer lazily via unique_ptr only
  when MatchOptions::render is true, so headless games and worker threads never construct SFML.
```

Notes:

- `Board` does not know about bots, matches, search or SFML. It is the only module that knows the
  rules.
- `Bot` depends on `Board` (search needs to make and unmake moves) and on `Move`.
- `Match` depends on `Bot`, `Board` and `Renderer` (in its `.cpp` only); it is the only place where
  two bots play one game.
- `MatchManager` depends on `Match.h` and on the `BotCreator` callable type from `BotRegistry.h`,
  never on a concrete bot class (EC-1). Concrete bots are referenced only in
  `bots/BotRegistry.cpp`.
- `BotRegistry` is the composition root and the documented exception to "bots never depend on
  each other": it includes every concrete bot header, but no bot includes the registry.
- `Bitboards.h` has no dependencies of its own; every `Board` shares its attack tables, which are
  built once per process before `main`.
- `Pieces.h` and `Move.h` have no dependencies of their own.
- `Renderer.h` is the only header that includes SFML. Both binaries still link SFML (because they
  link `Renderer.o`), but nothing on the search or perft path touches an SFML type, and a headless
  `Match` constructs no SFML object at all.

---

## Core data representations

| Concept | Representation |
| --- | --- |
| Square | `int` in `[0, 63]`, `0 = a8`, `7 = h8`, `56 = a1`, `63 = h1`. `rank = square / 8` (0 = rank 8), `file = square % 8` (0 = file a). |
| Piece | `int` with colour in bits 3-4 and type in bits 0-2 (`PIECE_MASK = 0b00111`, `COLOR_MASK = 0b11000`). `WHITE = 8`, `BLACK = 16`, so `WHITE | PAWN` is `9` and `BLACK | QUEEN` is `21`. `EMPTY = 0`. |
| Side to move | `Board::turn` holds `WHITE` or `BLACK`; flipping is `~turn & COLOR_MASK`. |
| Placement | `Board::bitboards` (`BitPosition`): `colour[2]`, `pieces[2][8]` and `occupied`, one bit per square, with `Board::mailbox` (`array<int, 64>`) as the square lookup shadow. |
| Attack tables | `core/Bitboards`: knight/king/pawn tables, ray and between masks, and magic bitboard tables for rook/bishop sliders (fixed magic constants, tables built once before `main`). |
| Move | `Move` with `start_square`, `end_square`, `moved_piece`, `captured_piece` and a `flag` bitmask (`Move::Flag::en_passant`, `castle`, `promote`). |
| Move list | `std::array<Move, 255>` terminated by a default-constructed `Move` whose `moved_piece == EMPTY`. 255 is an upper bound on the number of legal moves in a legal position (the maximum is 218); `get_legal_moves` keeps the same contract and generation order as before Phase 5. |

The direction constants used everywhere are square deltas: `+8` moves one rank down (toward rank 1),
`-8` moves one rank up, `+1` moves toward the h-file, `-1` toward the a-file. Diagonal and knight
deltas are defined in `Board.h`.

---

## How a position is loaded

```text
Board(fen, render)
   |
   +-> load_fen(fen)
   |       +-> clear mailbox and bitboards, reset undo stack (history_size = 0)
   |       +-> parse placement / turn / castling / en passant
   |       +-> add every piece to the mailbox and the bitboards together
   |
   +-> (nothing else: attack tables are shared statics, the render flag is just stored)
```

`Board()` uses `START_FEN` and no rendering. `Board(fen, render)` is the general constructor used by
`Match`, the perft driver and the tests; it no longer opens a window — `Renderer::update()` does
that. There is no king-square state to initialise: the king square is read from the king bitboard
whenever it is needed.

---

## How a move is produced and applied

```text
  caller (bot / Match / perft)
        |
        |  1. moves = board.get_legal_moves(board.turn)
        |  2. for each legal move: board.move_piece(move)
        |  3. ... recurse / evaluate / render ...
        |  4. board.undo_move(move)
        v
   next position
```

1. **Generation** is bitboard-based: `get_legal_moves` computes the enemy checkers of the king and
   the pinned pieces once from the bitboards of the position, then scans the occupied squares of the
   side to move in ascending order and emits each legal move directly from attack masks
   (`knight_attacks`, `king_attacks`, `pawn_attacks`, `rook_attacks`, `bishop_attacks` with the
   occupancy filtered by the check/pin destination mask). King moves test each destination with the
   king removed from its origin so a revealed slider is seen; en passant is verified by simulating
   the capture on a copy of the bitboards; castling keeps its attack pre-filter (king start, passing
   and destination squares unattacked). The emission order is identical to the old pseudolegal
   order, so `--divide` output and the bots' move-index contract are unchanged.
   `get_pseudolegal_moves` (array/ray walks) stays as the reference implementation and oracle.
2. **Legality** for a single candidate stays available as `move_is_legal` (make, `is_in_check()`,
   unmake), used by the `--reference` FEN-per-node driver, the `--selftest` cross-check, `Match`'s
   move validation and the bots' root ordering guard. `is_checkmate` and `has_legal_moves` use the
   bitboard legal list directly. `is_in_check()` derives the king square from the king bitboard
   (`lsb`) and tests it with the attack tables.
3. **Make/unmake** must be exact inverses, because the search recurses many plies deep on a single
   `Board` object. Every piece move updates the bitboards and the mailbox shadow together; state
   that is not derivable from the placement (castling rights and the en passant square) is pushed
   onto the fixed-size `undo_stack` in `move_piece` and read back in `undo_move`.

Each step is described in detail in [`board.md`](board.md).

---

## Design decisions and known limitations

- **The arena is a separate layer (`core/MatchManager`).** `Match` stays a single-game runner;
  `MatchManager` handles openings, colour alternation, the per-player clock options, parallel
  workers, the CSV results file and the `--show-records` tables. `BotRegistry` (in `bots/`) is the
  only place that knows concrete bot classes, and `main.cpp` parses the CLI. The registry is the
  documented exception to "bots never depend on each other".
- **Game-level parallelism only.** `--threads N` runs whole games on worker threads (each with its
  own bots, `Match` and `Board`), pulling indices from an atomic counter and folding outcomes in
  index order on the main thread. There is no threaded search inside one game, and `--watch`
  forces sequential play because one SFML window lives on the main thread.
- **Lazy renderer.** A headless `Match` holds a null `std::unique_ptr<Renderer>` and never
  constructs SFML, which is what makes the worker threads safe and keeps the headless arena fast.
- **Per-player clock in `Match`.** `MatchOptions::initial_time_ms` enables two clocks inside the
  match; each `get_move` is measured with `high_resolution_clock` and charged only to the mover.
  Clock-aware bots receive the remaining time through the additive `Bot::set_time_control` hook
  and clamp their search budget to it; display delays are outside the measured region.
- **Bitboards with a mailbox shadow (Phase 5 of `perft-plan.md`).** `Board::bitboards` is the
  source of truth for move generation, attacks, legality and make/unmake; `Board::mailbox` is kept
  in sync for square lookups, rendering and the bots. Sliding attacks come from magic bitboards with
  fixed multipliers in `core/Bitboards.cpp` (verified at load), and the leaper/pawn/ray/between
  tables are built once per process. Perft went from ~68 M to ~125-190 M nodes/s in this change;
  the full depth-5 suite takes ~2.7 s instead of ~6.0 s. The frozen array implementation stays in
  `tests/BoardReference` as the independent oracle (`--compare`, `--selftest`).
- **No incremental evaluation state.** `evaluate()` recomputes material and mobility from scratch at
  every leaf. That is the main reason the search is slow, and the first thing to optimise.
- **Legal move generation instead of make/unmake per candidate.** `get_legal_moves` computes
  checkers and pinned pieces once from bitboards and emits legal moves directly from attack masks;
  en passant is simulated on a bitboard copy. `get_pseudolegal_moves` (array) and `move_is_legal`
  remain as the reference path and oracle (`--reference`, `--selftest`).
- **Rendering lives in `Renderer`, not in `Board`.** The window, the textures and the drawing code
  used to be `Board` members, which cost ~320 µs per `Board` construction and pulled SFML into every
  translation unit that included `Board.h`. Now `core/Renderer.h` is the only SFML include and
  `Board` is a plain value type.
- **`Bot::search` returns an index, not a move.** `search` returns
  `{index into the legal move array of the current position, score}`. Callers re-generate the
  legal move list and index into it; `get_move` is the public, move-returning entry point.
- **V1/V2 search is unpruned negamax.** The ladder bots V4+ use alpha-beta with ordering,
  quiescence, a Zobrist-keyed transposition table and selective search; V1 and V2 stay as the
  historical baselines. See [`bot-ladder-plan.md`](bot-ladder-plan.md).
- **Draw awareness lives in the ladder bots (V3+).** `Match` hands every bot the position history
  and the fifty-move counter through the additive `Bot::set_game_history` hook (fed by
  `Match::position_history` and `Match::halfmove_clock`); `DrawAwareV3` and every bot after it
  score stalemate, threefold repetition and the fifty-move rule as `0`. `RandomBot`, `NegamaxV1`
  and `IterativeDeepeningV2` ignore the hook and keep their original behaviour.
- **`Board::get_hash()` is computed from scratch.** No incremental hash is kept in
  `move_piece`/`undo_move`, so perft semantics are untouched; `core/Zobrist` keys are generated once
  per process from a fixed seed and are read-only afterwards (thread-safe).
- **`Match` clones the board for the bot.** Each ply the bot receives a `Board` built from the
  current FEN (`Board board_clone(this->board.get_fen(), false)`), which keeps bots from corrupting
  the real game state at the cost of one FEN round-trip per move. `Board` is copyable, so this can
  become a plain copy (T6.7 in `perft-plan.md`).
- **History is a fixed-size undo stack.** `undo_stack` holds `MAX_HISTORY` (1024) `UndoState`
  entries (packed castling rights and previous en passant square) addressed by one `history_size`
  counter, so a search never allocates.
- **The tables are shared.** `Board::steps_in_direction`, the `Bitboards` attack/magic tables and
  the FEN symbol map are built once per process; every `Board` shares them, so constructing a
  `Board` only parses the FEN.
- **Move list still returns a 5 KB array by value.** `std::array<Move, 255>` is the move-list
  contract (EC-3) and is kept unchanged; it is the largest remaining per-node cost after Phase 5.
- **`using namespace std;` in public headers.** `Board.h` and `Match.h` bring `std::` into scope for
  every includer. It is convenient for this code base but should eventually be removed.

---

## Where to start reading

1. [`core/Pieces.h`](../core/Pieces.h) — the piece encoding everything else relies on.
2. [`core/Move.h`](../core/Move.h) — the move type.
3. [`core/Board.h`](../core/Board.h) — the public API of the engine.
4. [`docs/board.md`](board.md) — how that API is implemented.
5. [`docs/bots.md`](bots.md) — how the API is used to search.
6. [`docs/match.md`](match.md) — how a whole game is played.

