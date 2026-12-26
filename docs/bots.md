# Bots and search

A *bot* is anything that can answer "what move should I play in this position?". Bots live in
`bots/` and implement the interface declared in `bots/Bot.h`.

---

## The `Bot` interface

```cpp
class Bot {
    public:
        virtual ~Bot() = default;

        virtual Move get_move(Board& board) = 0;

        virtual void set_time_control(int remaining_ms, int increment_ms) {}

        virtual std::pair<int, int> search(Board& board, int start_depth, int depth,
                                          Move last_move, int isWhite) = 0;

        virtual int evaluate(Board& board) = 0;
};
```

| Member | Contract |
| --- | --- |
| `get_move(Board&)` | **Required.** Returns a legal move for `board.turn`, or a default `Move()` (`moved_piece == EMPTY`) when there is none to return. This is what `Match` calls. |
| `set_time_control(int remaining_ms, int increment_ms)` | Optional clock hook (default no-op). Called by `Match` before each move when a per-player clock is active; clock-aware bots override it and clamp their search budget to `remaining_ms`. |
| `set_game_history(const std::vector<std::string>& fens, int halfmove_clock)` | Optional draw-awareness hook (default no-op, added by ladder V3). Called by `Match` before every move with the ordered 4-field FEN of every position in the game so far (including the current one) and `Match::halfmove_clock`. Bots that override it can see threefold repetition and the fifty-move rule. |
| `search_info()` | Optional report hook (default `{0, -1}`) returning `SearchInfo{ depth, tt_hit_percent }` for the spectator sidebar. Every iterative-deepening bot reports its last completed depth; `TranspositionV8`, `NullMoveV9` and `EndgameEvalV10` also report the TT hit percentage of their last search. |
| `search(Board&, int start_depth, int depth, Move last_move, int isWhite)` | Returns `{index, score}`: `index` is a position in the **legal** move list (`get_legal_moves`) generated for the root position, `score` is the negamax score of that line from the perspective of the side to move. |
| `evaluate(Board&)` | Static evaluation of a position in centipawn-like units. Positive is good for White. |
| `virtual ~Bot()` | Bots are deleted through a `Bot*` by `Match`, so the destructor must be virtual. |

Notes:

- Bots receive a **reference** to a `Board`. Recursive search mutates that board with `move_piece`
  and must restore it with `undo_move` before returning; `Match` additionally hands the bot a clone
  so a buggy bot cannot corrupt the real game.
- Bots generate moves with `Board::get_legal_moves`, which since Phase 5 computes checkers and pins
  once from the bitboards and emits legal moves directly; every entry in the returned list is
  already legal and no `move_is_legal` filter is needed. The generation order is unchanged, so the
  root-list index contract below still holds. `get_pseudolegal_moves` + `move_is_legal` remains
  available as the array reference path.
- **Index contract:** `search` returns an index into the legal move list generated at the root, and
  `get_move` indexes its own legal list generated for the same root position. Both must use the same
  generator (currently `get_legal_moves`) for the index to be meaningful.
- Bots call the one-argument form `board.get_legal_moves(board.turn)` (or
  `board.get_legal_moves(WHITE)` / `(BLACK)` when evaluating both sides).
- `Bot` depends on `Board` only; neither includes SFML since rendering moved to `core/Renderer.h`.

---

## `RandomBot` (`bots/RandomBot.h`, `bots/RandomBot.cpp`)

The simplest implementation and a useful smoke test.

- Each instance owns a `std::mt19937` seeded from a process-wide `std::random_device` base plus an
  atomic per-instance counter (no shared `rand()` state, so parallel games are race-free).
- `RandomBot(unsigned int seed)` gives a reproducible stream for tests.
- Generates the legal move list for `board.turn` and returns one uniformly random entry from it.
- Returns `Move()` when the legal list is empty (checkmate or stalemate).
- `search` and `evaluate` are stubs returning `{0, 0}` and `0`.

---

## `NegamaxV1` (`bots/NegamaxV1.h`, `bots/NegamaxV1.cpp`)

Fixed-depth negamax without any pruning.

### `Move get_move(Board& board)`

- Generates the root legal move list once and calls `search(board, 3, 3, Move(), isWhite)` — the
  depth is hard-coded to **3**.
- If the returned index is invalid (`< 0`, `>= 255`) or points at a terminator entry, it falls back
  to the first move in the legal root list (or `Move()` when none exists). This makes the bot robust
  when the search cannot return a usable index.

### `std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move, int isWhite)`

```text
search(board, start_depth, depth, last_move, isWhite)
  depth == 0                -> {0, evaluate(board) * (isWhite == 1 ? +1 : -1)}
  otherwise
      value = -inf, best_index = 0, legal_moves = 0
      for each legal move m (from get_legal_moves):
          legal_moves++
          move_piece(m)
          child = search(..., depth - 1, m, -isWhite)
          undo_move(m)
          candidate = -child.second                // negamax
          if candidate > value: value = candidate; best_index = i
      if legal_moves == 0:
          return {0, is_in_check(side_to_move) ? -MATE_SCORE : 0}
      return {best_index, value}
```

- `MATE_SCORE = 2000000000`, `NEG_INF = -2000000001` (file-local constants in an anonymous
  namespace).
- A checkmate node returns `-MATE_SCORE`, a stalemate node returns `0`. The mate score is not
  depth-adjusted, so a mate found sooner is not preferred over a mate found later.
- `start_depth` and `last_move` are accepted for interface compatibility (and for the iterative
  deepening bot); `NegamaxV1` ignores them.

### `int evaluate(Board& board)`

```text
eval = 0
white_moves, black_moves = legal move lists for both colours
n_white_moves, n_black_moves = number of moves in each list
if the side to move has no legal move:
    return is_in_check(side to move) ? ±MATE_SCORE : 0
mobility = (n_white_moves - n_black_moves) / 10
eval += Σ over squares: (colour == WHITE ? +1 : -1) * get_piece_value(piece)
king_mobility = square_mobility(white_king) - square_mobility(black_king)
mobility -= king_mobility / 6                      // penalises an exposed king
eval += mobility
```

Both king squares come from `board.get_king_square(WHITE)` / `board.get_king_square(BLACK)`; since
the bitboard rewrite that is the `lsb` of the colour's king bitboard, so `evaluate()` does not scan
all 64 squares looking for the kings (a missing king yields `-1`, for which `square_mobility()`
returns `0`). Material is summed from `board.mailbox[i]`; the bitboards themselves are private to
`Board`.

- Material values come from `core/Pieces.h` (`PAWN_VALUE = 100`, `BISHOP_VALUE = 330`,
  `KNIGHT_VALUE = 320`, `ROOK_VALUE = 500`, `QUEEN_VALUE = 900`, `KING_VALUE = 20000`).
- Mobility is divided by 10 so that it acts as a tie-breaker rather than dominating material.
- King mobility is subtracted at 1/6 weight to discourage the king from walking out into the open.
- `evaluate` calls `get_legal_moves` twice (once per colour), so it is still the most expensive part
  of the search by far even with the faster bitboard generator (and subject of T6.2 in
  [`perft-plan.md`](perft-plan.md)). Any optimisation here pays off immediately.

---

## `IterativeDeepeningV2` (`bots/IterativeDeepeningV2.h`, `bots/IterativeDeepeningV2.cpp`)

The same negamax core as `NegamaxV1` plus a time budget and iterative deepening.

### Time management

| Member | Meaning |
| --- | --- |
| `total_time_ms` | Budget for the whole game (constructor parameter, default `60000` ms) and decreased after every move when no clock is active |
| `think_time_ms` | Budget for the current move, `total_time_ms / 30` (see `get_think_time`) |
| `search_start_time` | `std::chrono::high_resolution_clock::time_point` set at the start of `get_move` |
| `think_timeout` | Set by the search when the current move's budget is exhausted |
| `best_move_last_iteration` | Move that scored best in the previous, fully completed iteration |
| `best_move_index` | Index of that move in the root move list |
| `clock_remaining_ms` | Remaining clock reported by `set_time_control`, or `-1` when no clock was set |
| `clock_increment_ms` | Increment reported by `set_time_control` (informational) |
| `explicit_think_ms` | Explicit per-move cap from `--think-ms` (`0` = derive the budget from the clock) |

`get_think_time()` returns `0` once `total_time_ms <= 0`, which makes the bot fall back to the first
legal move instead of hanging.

The constructor is `explicit IterativeDeepeningV2(int total_time_ms = 60000, int explicit_think_ms = 0)`.
`BotRegistry::make_default()` maps `--think-ms N` to `total_time_ms = N * 30` and passes `N` as the
explicit per-move cap.

**Clocked play.** When `set_time_control` has been called (a per-player clock is active), `get_move`
ignores the cumulative `total_time_ms` budget and instead sets `think_time_ms` to:

- `min(explicit_think_ms, remaining_ms)` when an explicit `--think-ms` cap was given, or
- `min(remaining_ms / 25, remaining_ms)` otherwise, so a game under the default one-minute clock
  never forfeits by accident.

When no clock was set the original `total_time_ms / 30` behaviour is unchanged.

### `void set_time_control(int remaining_ms, int increment_ms)`

Stores the clock the move is played under. `Match` calls it before every `get_move` when
`MatchOptions::initial_time_ms > 0`; the match itself performs the time accounting.

### `Move get_move(Board& board)`

1. Generate the root move list, compute `think_time_ms`, reset `think_timeout`, start the clock,
   clear the previous iteration's best move.
2. Loop with `depth = 1, 2, 3, ...` calling `search(board, depth, depth, Move(), isWhite)`.
   - If `think_timeout` became `true` during the iteration, discard that iteration's result
     (partial results are not trustworthy) and stop.
   - If the returned index does not point at a real move, stop.
   - Otherwise remember the result as `best_move_and_eval`, `best_move_index` and
     `best_move_last_iteration`, and continue one ply deeper.
3. Subtract the elapsed time from `total_time_ms` and clear `think_timeout`.
4. If no iteration completed, fall back to the first legal move (or `Move()`).

Because only completed iterations are stored, the bot always returns a fully searched move.

### `std::pair<int, int> search(...)`

Identical to `NegamaxV1::search` with three additions:

1. **Previous best move first (root only).** When `depth == start_depth` and
   `best_move_last_iteration` is a legal move, it is searched before the generated list. This is a
   cheap form of move ordering and is the main benefit of iterative deepening.
2. **Timeout checks.** At the top of the move loop the elapsed time is compared against
   `think_time_ms`; when it exceeds the budget, `think_timeout` is set to `true` and the loop is
   abandoned.
3. **Timeout-aware terminal detection.** The `legal_moves == 0` check only runs when
   `!think_timeout`, so an aborted node is not mistakenly reported as checkmate or stalemate.

### `int evaluate(Board& board)`

Byte-for-byte the same evaluation as `NegamaxV1::evaluate` (material + mobility + king-mobility
penalty + mate/stalemate detection). The duplication is intentional for now: the two bots are kept
as independent snapshots so changes to one do not silently change the other. Extracting a shared
evaluator into `core/` is an obvious refactor.

---

## Draw handling

- **Stalemate** is a terminal node and is scored as a draw (`0`): the `legal_moves == 0 &&
  !is_in_check` branch in the search. Because a draw is `0`, a winning bot prefers a positive
  material score over a stalemating move and a losing bot prefers a stalemate over a negative score.
- **Threefold repetition** and the **fifty-move rule** are visible to the ladder bots from V3
  (`DrawAwareV3`) on. `Match` hands every bot the ordered position history and its halfmove clock
  through the additive `Bot::set_game_history(fens, halfmove_clock)` hook before each move (fed by
  `Match::position_history` and `Match::halfmove_clock`). A draw-aware bot seeds its repetition
  table from that history, tracks the halfmove clock through its own search (reset on pawn moves,
  promotions and captures) and scores a drawn line as `0` — checkmate still takes precedence over
  the fifty-move draw, exactly as the referee does. `RandomBot`, `NegamaxV1` and
  `IterativeDeepeningV2` ignore the hook, so their behaviour is unchanged.
- **Insufficient material / dead positions** are not detected anywhere (neither `Match` nor the
  bots; stretch goal S2 in [`bot-ladder-spec.md`](bot-ladder-spec.md)).

---

## Bot ladder (V3–V10)

The ladder bots are frozen snapshots: each adds one technique to its predecessor and never includes
or calls it (see [`bot-ladder-spec.md`](bot-ladder-spec.md) and
[`bot-ladder-plan.md`](bot-ladder-plan.md)). All of them take a per-move budget in the constructor
(`explicit <Name>(int move_time_ms = 2000)`; `0` = derive it from the clock), override
`set_time_control` and `set_game_history`, and search with iterative deepening until the budget is
spent (an interrupted iteration is discarded). Shared behaviour:

- **Draw awareness** (from V3): repetition table seeded from the game history and updated around
  every make/unmake, halfmove clock tracked through the search; checkmate first, then the
  fifty-move rule and repetition as `0`.
- **Clock**: a per-node check of `high_resolution_clock` against the move budget; the budget is
  `min(explicit, remaining)` with an explicit cap, `remaining / 25` with only a clock, and the
  explicit cap (or 2000 ms) with no clock.
- **Interface**: `get_move` drives the iterative deepening over an internal root search that
  returns a `Move`, and `Bot::search` maps that move back to its index in the root legal move list.

| Bot | Addition over its predecessor |
| --- | --- |
| `DrawAwareV3` | V2's plain negamax + draw awareness: an in-search repetition table (`get_fen()` keys) and a halfmove clock seeded from `set_game_history`. |
| `AlphaBetaV4` | Fail-soft alpha-beta, MVV-LVA-style move ordering (promotions/captures first) and distance-aware mate scores (`MATE_SCORE - ply`). |
| `KillerV5` | Two killer-move slots per ply plus a `history[from][to]` table, both cleared per move; ordering: promotions/captures → killers → quiet by history → generation order. |
| `QuiescenceV6` | Quiescence search at the horizon: stand pat plus captures and promotions only, MVV-LVA ordered, capped at 8 plies, clock-checked. |
| `PieceSquareV7` | Piece-square tables (`PST[7][64]`, Black mirrored with `square ^ 56`); `evaluate` no longer generates moves, so the search checks `legal_moves == 0` at every node. |
| `TranspositionV8` | `core/Zobrist` + `Board::get_hash()`, a `1 << 18`-entry transposition table (key, depth, score, move, bound, ply-normalised mate scores) and a hash-keyed repetition table. |
| `NullMoveV9` | Null-move pruning (`depth >= 3`, not in check, non-pawn material, no consecutive null moves, TT probe/store skipped on null nodes), late move reductions and PVS. |
| `EndgameEvalV10` | Tapered evaluation: middlegame/endgame PSTs interpolated by material phase (0..24), doubled/isolated/passed pawns, bishop pair, pawn-shield king safety and a tempo bonus. |

### Ladder results

Matches use `--arena <previous> <new> --games 40 --think-ms 200` (1 minute per player clock) on the
built-in opening list; each row is recorded in `results/arena_results.csv`.

| Date | Match (A vs B) | Games | Score % (B) | Result (A–B–draws) | Notes |
| --- | --- | --- | --- | --- | --- |
| 2026-12-26 | baseline `IterativeDeepeningV2` | — | — | — | Depth 4 in 200 ms (start position and Kiwipete), ~201 ms per move |
| 2026-12-26 | `IterativeDeepeningV2` vs `DrawAwareV3` | 40 | 48.8 % | 18–17–5 | Draw awareness is an enabling step, not a strength gain: equal within noise, below the 60 % target. Recorded row in `results/arena_results.csv` (`A +18 B +17 =5`) |
| 2026-12-26 | `DrawAwareV3` vs `AlphaBetaV4` | 40 | **100.0 %** | 0–40–0 | Alpha-beta is the biggest jump of the ladder |
| 2026-12-26 | `AlphaBetaV4` vs `KillerV5` | 40 | 47.5 % | 17–15–8 | Ordering refinement only: a wash at 200 ms, below the 60 % target (no `NoLegalMove`, no `Timeout`) |
| 2026-12-26 | `KillerV5` vs `QuiescenceV6` | 40 | **93.8 %** | 0–35–5 | Quiescence removes horizon blunders |
| 2026-12-26 | `QuiescenceV6` vs `PieceSquareV7` | 40 | **71.2 %** | 8–25–7 | One 512-ply `PlyCap` draw (game 17); no illegal moves, no timeouts |
| 2026-12-26 | `PieceSquareV7` vs `TranspositionV8` | 40 | **73.8 %** | 3–22–15 | 15 draws (TT makes the search draw-aware and drawish); 22 wins to 3 |
| 2026-12-26 | `TranspositionV8` vs `NullMoveV9` | 40 | **62.5 %** | 8–18–14 | Selective search; null-move nodes skip TT probe/store |
| 2026-12-26 | `NullMoveV9` vs `EndgameEvalV10` | 40 | **65.0 %** | 9–21–10 | Tapered evaluation (pawn structure, bishop pair, king shield, tempo) |

All ladder games were played at `--think-ms 200` with the default 1-minute-per-player clock and
`--threads 10` on the built-in opening list. Six of the eight steps clear the 60 % acceptance
threshold; `DrawAwareV3` and `KillerV5` finish within noise of their predecessors (draw awareness
and killer ordering add no tactical strength at equal time), which is worth knowing before
treating every ladder step as a rating jump. The raw rows are in `results/arena_results.csv` and
can be shown with `main.exe --show-records`.

---

## Adding a new bot

1. Create `bots/MyBot.h` / `bots/MyBot.cpp` with a class deriving from `Bot`, and implement
   `get_move`, `search` and `evaluate` (stubs are fine if the bot does not search).
2. Use the include-guard naming convention already in place: `#ifndef MYBOT_H` / `#define MYBOT_H`.
3. Nothing to add to `Makefile`: `bots/*.cpp` is globbed, so the new file is compiled into
   `build/O2/bots/MyBot.o` and linked into `main.exe` automatically (header dependencies are
   generated by the compiler).
4. Override `set_time_control(int remaining_ms, int increment_ms)` if the bot can think for longer
   than a few milliseconds, so it never forfeits by accident under the arena clock (see
   [Time control](#time-control)).
5. Register the bot in `BotRegistry::make_default()` so `--list-bots` and the arena can find it:
   ```cpp
   registry.register_bot("MyBot", [](int think_time_ms) { return new MyBot(); });
   ```
6. Try it in the arena:
   ```powershell
   .\main.exe --arena MyBot NegamaxV1 --games 10
   ```
7. Run the perft suite if you touched anything in `Board`, and play a game to make sure every move
   the new bot returns is legal.

### Checklist for a correct bot

- Every returned move comes from `get_legal_moves` (or from `get_pseudolegal_moves` filtered with
  `move_is_legal`).
- Every `move_piece` has a matching `undo_move` on all code paths, including early exits.
- `get_move` never returns an uninitialised `Move` when a legal move exists.
- The abort flag (such as `think_timeout`) does not turn an aborted node into a bogus mate score.
- The bot does not keep mutable state that assumes `get_move` is called only once per game
  (`IterativeDeepeningV2::total_time_ms` is deliberately cumulative; the arena creates fresh bots
  per game, so reset any cumulative state if you reuse an instance yourself).
- If the bot uses randomness, it owns its own generator (like `RandomBot`'s per-instance
  `std::mt19937`) instead of `rand()`.

---

## Bot registry

`bots/BotRegistry.h/.cpp` maps bot names to factory callables
(`using BotCreator = std::function<Bot*(int think_time_ms)>`):

```cpp
class BotRegistry {
    public:
        void register_bot(const string& name, BotCreator creator);
        Bot* create(const string& name, int think_time_ms = 0) const;  // nullptr if unknown
        bool contains(const string& name) const;
        vector<string> names() const;                                  // sorted
        static BotRegistry make_default();                             // all shipped bots
};
```

- `BotRegistry::make_default()` is the single place that includes every concrete bot header and
  registers every shipped bot (`RandomBot`, `NegamaxV1`, `IterativeDeepeningV2`). Adding a bot is
  one `register_bot` line.
- `create` returns `nullptr` for an unknown name; `main.cpp` prints
  `unknown bot '<name>'; valid bots: ...` and exits non-zero.
- The `think_time_ms` argument is the optional `--think-ms` cap (`0` = bot default).
  `IterativeDeepeningV2` maps it to `think_time_ms * 30` and also passes it as the explicit
  per-move cap for clocked play.
- The registry is the **documented exception** to the rule that bots never depend on each other:
  `BotRegistry.cpp` includes the concrete bot headers, but no bot includes `BotRegistry.h`.
  `core/MatchManager` takes `BotCreator` callables instead of concrete classes, so `core/` still
  never depends on a concrete bot.

---

## Time control

`Bot` has exactly one additive virtual for clocks:

```cpp
virtual void set_time_control(int remaining_ms, int increment_ms) {}
```

The default body is a no-op, so existing bots compile unmodified. Behaviour:

- `Match` calls `set_time_control` before every `get_move` when
  `MatchOptions::initial_time_ms > 0` (the arena default is 60000 ms = 1 minute per player).
- `Match` measures only the `get_move` call and subtracts the elapsed milliseconds from the
  **mover's** clock; display delays are never charged. A move that delivers checkmate stands even
  if it used the last of the time; otherwise a clock that reaches `<= 0` loses on time (`Timeout`)
  and the opponent is credited the win. The increment is added after the flag check.
- `IterativeDeepeningV2` overrides the hook: with a clock set, its per-move budget is
  `min(explicit_think_ms, remaining_ms)` when `--think-ms` was given, otherwise
  `min(remaining_ms / 25, remaining_ms)`. It no longer relies on the cumulative `total_time_ms`
  budget. With no clock set the old `total_time_ms / 30` behaviour is unchanged.
- `RandomBot` and `NegamaxV1` ignore the hook; they are fast enough to never forfeit under the
  default clock.

New ladder bots should override `set_time_control` and clamp their per-move search budget to the
remaining clock, and must never spend more than `remaining_ms`.

---

## Thread safety

Parallel games (`--threads`) run `BotRegistry::create` and bot instances from several worker
threads. The obligations are:

- `BotRegistry::create` is `const` and only reads the registry; factories are captureless lambdas
  that just `new` a bot, so concurrent creation is safe.
- Bots must not share mutable state: everything a bot mutates lives in the instance, and each game
  gets its own fresh instances (the arena never reuses a bot).
- `RandomBot` uses a per-instance `std::mt19937` instead of the process-global `rand()`.
- Read-only shared tables (`Board::steps_in_direction`, `Bitboards`, `Zobrist` keys) are safe to
  read from every worker; `core/` stays silent and SFML-free on the headless path.


