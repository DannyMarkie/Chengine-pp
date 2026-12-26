# Match

`core/Match.h` and `core/Match.cpp` own the game loop: they hold two bots, a board, and the draw
bookkeeping, and they decide when the game is over.

---

## Class layout

```cpp
class Match {
    public:
        Match(Bot* bot1, Bot* bot2, const MatchOptions& options = MatchOptions());
        ~Match();

        int play();                  // returns play_game().winner
        MatchResult play_game();     // winner, reason and ply count
        bool render_closed() const;  // user closed the window during this game

    private:
        Bot* bot1;                                             // plays WHITE
        Bot* bot2;                                             // plays BLACK
        MatchOptions options;                                  // render, start FEN, ply cap, clock, pacing
        Board board;                                           // loaded from options.start_fen in the constructor
        std::unique_ptr<Renderer> renderer;                    // only created when options.render is true
        std::unordered_map<string, int> positions;             // FEN -> occurrence count
std::vector<string> position_history;                  // every FEN so far (passed to set_game_history)
        int winner = 0;                                        // 0 = none/draw, WHITE, BLACK
        int halfmove_clock = 0;                                // fifty-move rule counter
        bool window_closed = false;                            // renderer window closed by the user
};
```

### `MatchOptions`

| Field | Default | Meaning |
| --- | --- | --- |
| `render` | `true` | Draw the game in a `Renderer` window. `false` is fully headless. |
| `start_fen` | `START_FEN` | Opening position to play from. |
| `max_plies` | `0` | `0` = no cap; otherwise a draw with reason `PlyCap`. |
| `move_delay_ms` | `0` | Extra pause after each rendered move (pacing only). |
| `start_delay_ms` | `2000` | Pause before the first move when rendering. |
| `end_delay_ms` | `10000` | Pause on the final position when rendering. |
| `initial_time_ms` | `0` | Per-player clock in ms; `0` = no clock (legacy default). |
| `increment_ms` | `0` | Per-move increment added after each completed move. |
| `opening_book` | `nullptr` | Optional `OpeningBook`; while inside the book depth the game plays weighted legal book moves instead of asking the bots (free of clock charge). |
| `book_max_plies` | `0` | Max plies taken from the book; `<= 0` = follow the book until out of book. |
| `book_seed` | `0` | Seed for the book's weighted random choice (per game index in the arena). |
| `show_spectator` | `false` | Render the dark match-manager layout (`Renderer::update_spectator`) instead of the legacy board view. |
| `bot_a_name`, `bot_b_name`, `a_wins`, `draws`, `b_wins`, `game_number`, `total_games`, `bot_a_is_white` | empty / `0` / `true` | Values shown in the spectator sidebar (filled by `MatchManager` in `--watch` mode). |

### Construction and ownership

- `Match(Bot* bot1, Bot* bot2, const MatchOptions& options = MatchOptions())` stores the two raw
  pointers and the options. **The match takes ownership of both bots**: the destructor calls
  `delete bot1; delete bot2;`.
- Because `Bot` has a virtual destructor, deleting through `Bot*` destroys the concrete bot type.
- Do not share a bot instance between two matches, and do not delete a bot that was handed to a
  match.
- The constructor loads the board with `Board(options.start_fen, options.render)`. The `Renderer` is
  a `std::unique_ptr` created only when `options.render` is true, so a headless `Match` constructs
  no SFML object at all (EC-6) and is safe to use in parallel worker threads. Constructing a
  `Renderer` opens no window: the window is created by the first `renderer->update(board)` call.

---

## `MatchResult Match::play_game()` (and `int Match::play()`)

`play()` is a one-line wrapper: `return this->play_game().winner;`. `play_game()` returns the
structured result:

```cpp
enum class MatchResultReason { Checkmate, Stalemate, FiftyMove, Threefold, NoLegalMove, Timeout, PlyCap };

struct MatchResult {
    int winner;                // WHITE, BLACK or 0
    MatchResultReason reason;  // why the game ended
    int plies;                 // half-moves played
};
```

### 1. Start-up

- When rendering: print `Game starting in 2 seconds.` (for the default `start_delay_ms = 2000`),
  draw the initial position (`renderer->update`), sleep `start_delay_ms` and pump events
  (`renderer->poll_events`).
- Record the starting position: `positions[board.get_fen()]++` and
  `position_history.push_back(board.get_fen())`.
- An already-terminal starting position is classified as `Checkmate` or `Stalemate`.

### 2. Main loop

Body of one iteration:

1. **Ply cap** — if `max_plies > 0 && plies >= max_plies`, end with reason `PlyCap` (`winner = 0`).
2. **Clone the board for the bot**: `Board board_clone(this->board.get_fen(), false)`. The bot may
   search on the clone freely; the real game state stays untouched.
3. **Clock hook** — when `initial_time_ms > 0`, call
   `mover->set_time_control(mover_remaining_ms, increment_ms)` before `get_move`.
   **History hook** — always call `mover->set_game_history(position_history, halfmove_clock)`
   before `get_move` with the ordered FEN of every position in the game so far (ending with the
   current one). The default `Bot::set_game_history` is a no-op, so bots that ignore it are
   unaffected; the ladder bots from `DrawAwareV3` on use it for repetition and fifty-move awareness.
4. **Ask the bot for a move** (`bot1` for `WHITE`, `bot2` for `BLACK`) and measure the wall-clock
   duration of `get_move` with `std::chrono::high_resolution_clock`.
5. **Validate the move** — an empty or illegal move ends the game with `NoLegalMove` and no winner.
6. **Make the move** (`board.move_piece`) and increment `plies`.
7. **Checkmate** — tested first, before the clock and the draw rules. A move that delivers
   checkmate stands even if it used the last of the mover's time.
8. **Clock test** — subtract the elapsed milliseconds from the mover's clock (only the mover's).
   If the mover's remaining time is `<= 0`, end with `Timeout` and the opponent as winner.
   Otherwise add `increment_ms` to the mover's clock.
9. **Fifty-move rule** — any pawn move, promotion or capture resets `halfmove_clock` to `0`;
   otherwise it is incremented. Reaching `100` ends the game with `FiftyMove` (draw).
10. **Threefold repetition** — `++positions[current_fen] >= 3` ends the game with `Threefold`
    (draw).
11. **Render** — when rendering is active: `update`, `poll_events`, sleep `move_delay_ms` (if > 0),
    `poll_events` again. If the window was closed (`!renderer->is_open()`), rendering stops for
    the rest of the game (`window_closed = true`); the game continues headless and returns the
    same result.

With `initial_time_ms == 0` the clock hook is not called, no time is accounted and `Timeout` can
never occur. The display delays (`move_delay_ms`, `start_delay_ms`, `end_delay_ms`) are applied
outside the measured region, so watching never costs a bot time.

### 3. Shut-down

- When rendering: print `board.is_checkmate()` and `winner` to `std::cout` (the legacy two lines),
  redraw the final position, sleep `end_delay_ms` and pump events once more.
- When headless: no output, no sleeps and no renderer calls.
- Returns the `MatchResult` (winner, reason, plies).

---

## Result values

`MatchResult::winner` is `WHITE` (8), `BLACK` (16) or `0` (draw / no winner). The reason is one of:

| `MatchResultReason` | Meaning | Winner |
| --- | --- | --- |
| `Checkmate` | The side to move is checkmated | The other colour |
| `Stalemate` | No legal move and not in check | `0` |
| `FiftyMove` | 100 half-moves without a pawn move or capture | `0` |
| `Threefold` | The same position occurred three times | `0` |
| `NoLegalMove` | A bot returned an empty or illegal move | `0` |
| `Timeout` | The mover's clock dropped to `<= 0` | The opponent |
| `PlyCap` | `max_plies` was reached | `0` |

Precedence after a returned move: empty/illegal move -> `NoLegalMove`; apply the move; checkmate;
clock (`Timeout`); fifty-move rule; threefold repetition; then the ply cap at the top of the next
iteration. Checkmate therefore always wins over a flag that falls on the same move.

---

## Behaviour and limitations

- **No insufficient-material or dead-position detection.**
- **Repetition is tracked by full FEN**, including castling rights and the en passant square, so
  positions that only differ in castling rights are counted separately (as they should be).
- **The halfmove clock is only in `Match`**, not in `Board`; a position rebuilt from `get_fen()`
  does not carry it.
- **Rendering is lazy and optional**: `Match` owns a `std::unique_ptr<Renderer>` created only when
  `MatchOptions::render` is true; a headless match constructs no SFML object, prints nothing and
  never sleeps.
- **Only one board is rendered**, and `Renderer::update()` is blocking; `--watch` pacing is applied
  outside the clock accounting.
- **The clock measures only `get_move`**: display delays are not charged, and the flag is checked
  before the increment is added (a move that uses the last of the time loses unless it delivers
  checkmate).
- **`play_game()` can only be called once** per `Match` object: the board, `positions` and
  `halfmove_clock` are not reset at the start of a game.
- **The arena and CLI** are documented in [`match-manager.md`](match-manager.md).
