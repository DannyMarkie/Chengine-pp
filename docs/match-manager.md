# Match manager and arena

`core/MatchManager.h/.cpp` turns `Match` into a headless batch runner: it plays N games between
two bots selected **by name** from `bots/BotRegistry`, alternates colours, cycles openings, keeps a
per-player clock, and appends one row per run to a CSV results file. See
[`match-manager-spec.md`](match-manager-spec.md) for the requirements and
[`match-manager-plan.md`](match-manager-plan.md) for the implementation phases.

---

## Quick start

```powershell
.\main.exe --list-bots
.\main.exe --arena NegamaxV1 RandomBot --games 20
.\main.exe --show-records
.\main.exe --arena NegamaxV1 RandomBot --games 10 --watch
.\main.exe --arena NegamaxV1 NegamaxV1 --games 40 --threads 4 --no-record
.\main.exe --arena IterativeDeepeningV2 AlphaBetaV4 --games 10 --watch --book books\gm2001.bin
```

With no arguments `main.exe` still plays the legacy rendered `RandomBot` vs `IterativeDeepeningV2`
game, exactly as before.

---

## CLI reference

| Invocation | Behaviour |
| --- | --- |
| `main.exe` | Legacy rendered single game (unchanged). |
| `main.exe --list-bots` | Print the sorted registered bot names. |
| `main.exe --arena BotA BotB [options]` | Play N games (default 10), print the summary, append a results row. |
| `main.exe --show-records [--bot NAME]` | Print the recorded per-run, head-to-head and per-bot tables. |
| `main.exe --help` | Print the usage table. |

### Arena options

| Flag | Default | Meaning |
| --- | --- | --- |
| `--games N` | `10` | Number of games (`>= 1`). |
| `--time-ms N` | `60000` | Per-player clock in milliseconds (**1 minute per player**); `0` = no clock. |
| `--increment-ms N` | `0` | Per-move increment added after each completed move (`>= 0`). |
| `--think-ms N` | `0` | Optional per-move think cap passed to the bots; `0` = bot default / clock. |
| `--ply-cap N` | `512` | Maximum plies per game; `0` = no cap. Reaching it is a draw (`PlyCap`). |
| `--openings FILE` | built-in list | Read opening FENs from `FILE` (one per line, `#` comments, blank lines skipped). |
| `--book PATH` | `books/` if it has `.bin` | Polyglot opening book: a `.bin` file or a directory of `.bin` books (see [Opening book](#opening-book-polyglot-bin)). |
| `--book-plies N` | `20` | Maximum plies played from the opening book; `0` = follow the book until out of book. |
| `--fen FEN` | — | Play every game from one FEN (overrides `--openings` and `--book`). |
| `--results-file PATH` | `results/arena_results.csv` | Results CSV path. |
| `--no-record` | off | Do not append a row to the results file. |
| `--verbose` | off | Print one line per game (including the termination reason). |
| `--watch` | off | Render each game live; forces `--threads 1`. |
| `--move-delay-ms N` | `100` | Pause after each rendered move in watch mode. |
| `--end-delay-ms N` | `1500` | Pause on the final position between watched games. |
| `--threads N` | `1` | Play up to N games concurrently; `0` = `std::thread::hardware_concurrency()` (at least 1). |
| `--bot NAME` | — | With `--show-records`: keep only rows involving this bot. |

Invalid values, unknown flags and `--watch` combined with `--threads > 1` print an error/usage and
exit non-zero. An unknown bot name prints `unknown bot '<name>'; valid bots: ...` and exits
non-zero.

---

## Opening book (Polyglot `.bin`)

The arena can play openings from any standard **Polyglot** `.bin` book (16-byte big-endian
records, e.g. `gm2001.bin` from
<https://github.com/ChrisWhittington/polyglot-books>, `performance.bin`, ...). Put the `.bin` file
in `books/` and it is picked up automatically; or pass `--book PATH` for one file or a directory of
books:

```powershell
# Drop gm2001.bin into books\ and run: the book is auto-detected.
.\main.exe --arena IterativeDeepeningV2 AlphaBetaV4 --games 20 --watch

# Or point at a specific book / directory and limit the book to 12 plies:
.\main.exe --arena IterativeDeepeningV2 AlphaBetaV4 --games 20 --book books\gm2001.bin --book-plies 12 --verbose
```

How it works:

- `core/OpeningBook.h/.cpp` computes the **Polyglot** position key (the fixed 781-entry Polyglot
  random table, not the engine's `Zobrist` keys), looks the position up with a binary search over
  the sorted entries and converts the stored move to a legal engine `Move` (castling and promotion
  encoding handled).
- While inside the book depth (`--book-plies`, default 20, `0` = until out of book) the game plays
  a book move instead of asking a bot; the bots take over as soon as the position leaves the book.
  Book moves are free (no clock charged).
- The move is chosen with a weighted random draw (entries with weight 0 are ignored). The RNG is
  seeded from the game index (`g`), so every game gets a different line while `--threads` runs stay
  reproducible for the same game index.
- Opening source priority: `--fen` > `--openings` > `--book` > `books/` auto-detect > built-in FEN
  list. The book directory is scanned non-recursively for `*.bin` files (case-sensitive) and all
  books found are merged.
- Loading validates that the file size is a multiple of 16 bytes and reports
  `opening book: <names> (N entries), first P plies` in `--verbose` / `--watch` mode. Invalid
  paths or books print an error and exit non-zero.

---

## Openings and colour alternation

Without `--book`, game `g` (0-based) uses `opening_index = (g / 2) % n_openings` and bot A plays White when
`g % 2 == 0`, Black when `g % 2 == 1`. Each opening is therefore played twice — once with each
colour assignment — so deterministic bots do not repeat one game. With an odd game count the last
unpaired game gives bot A White. `--fen FEN` replaces the opening list with a single position and is
documented as deterministic (identical games for deterministic bots).

The built-in opening list contains six short openings after four plies:

1. `1. e4 e5 2. Nf3 Nc6`
2. `1. e4 c5 2. Nf3 d6`
3. `1. d4 d5 2. c4 e6`
4. `1. d4 Nf6 2. c4 g6`
5. `1. c4 e5 2. Nc3 Nf6`
6. `1. Nf3 d5 2. g3 Nf6`

Every opening FEN (`--fen`, `--openings` and the built-ins) is validated before play: the FEN shape
is checked, then a `Board` is constructed, both kings must exist and the side to move must have at
least one legal move. An invalid opening prints the offending FEN/line and exits non-zero.

---

## Per-player clock

Every arena game defaults to **1 minute per player** (`--time-ms 60000`, `--increment-ms 0`).
`Match` keeps one clock per player:

- before each `get_move` it calls `Bot::set_time_control(remaining_ms, increment_ms)`;
- it measures the wall-clock duration of `get_move` and subtracts it from the **mover's** clock;
- if the mover's remaining time drops to `<= 0`, the mover loses on time (`Timeout`, opponent
  wins) — after checkmate has been tested, so a mating move stands even if it uses the last of
  the time;
- otherwise `--increment-ms` is added to the mover's clock;
- display delays in `--watch` are applied outside the measured region and are never charged.

`--time-ms 0` disables the clock entirely: the hook is not called and `Timeout` can never occur.
Clock-aware bots (`IterativeDeepeningV2`, future ladder bots) override `set_time_control` and clamp
their search budget to the remaining clock, so they do not forfeit by accident under the default
one-minute clock. `RandomBot` and `NegamaxV1` ignore the hook (they are fast enough). The time
control is shown in the console summary (`@ 1m+0s`) and stored in the CSV row (`time_ms`,
`increment_ms`).

---

## Spectator mode (`--watch`)

`--watch` plays the games sequentially on the main thread and renders each game live in the SFML
window using the dark match-manager layout:

- **Left sidebar** — bot A and bot B name blocks (with cyan/orange accent stripes), the live score
  (`Bot A wins`, `Draws`, `Bot B wins`, updated between games), `Current search depth` and
  `TT matches` from the bot that moved last (search depth is tracked by every iterative-deepening
  bot; TT hit percentage is reported by `TranspositionV8`, `NullMoveV9` and `EndgameEvalV10`, and
  shown as `n/a` for the others), plus a `Game X / Y` footer.
- **Evaluation bars** — a `bot A eval` bar left of the board and a `bot B eval` bar right of it,
  both labelled with the value in pawns from that bot's perspective (or `M`/`-M` for a mate
  evaluation). The bars are complementary share bars (50% = equal, logistic scaling of the
  evaluation in centipawns) filled from the bottom in each bot's accent colour, with a 50% tick.
- **Board** — an 800x800 board in dark slate colours with the last move highlighted.
- Pacing: no start-up delay, `--move-delay-ms` (default 100 ms) after every rendered move, and
  `--end-delay-ms` (default 1500 ms) on the final position between games.
- A per-game header before each game and a result line after it; the opening-book line is printed
  before the games when a book is active.
- Closing the window during a run stops rendering: the current game and the remaining games finish
  headless, the results are still recorded and the run exits 0.
- `--watch` records exactly the same result fields as a headless run.
- The legacy no-argument `main.exe` game still uses the original board-only renderer
  (`Renderer::update`); the dark layout is `Renderer::update_spectator` and is only used by
  `--watch`.

`--watch` is rejected when `--threads > 1` (one SFML window on the main thread shows one game).

---

## Parallel games (`--threads`)

`--threads N` plays up to N games concurrently:

- `--threads 0` resolves to `std::thread::hardware_concurrency()` (at least 1), capped at the
  number of games;
- each worker pulls game indices from an atomic counter, creates its own bots and its own
  headless `Match`, and writes its own slot of a preallocated outcomes array (no shared mutable
  state);
- aggregation, the console summary and the CSV append happen on the main thread in game-index
  order.

For deterministic, clock-independent bots (`NegamaxV1`) the aggregate of `--threads 4` is identical
to `--threads 1`. Clocked bots (`IterativeDeepeningV2`) can differ slightly per game because the
clock is wall time, but still satisfy `a_wins + b_wins + draws == games`. Avoid oversubscribing
the CPU with heavy clocked bots: prefer `--time-ms 0` or a larger clock when running many threads.

---

## Results file

Default path `results/arena_results.csv` (created together with its directory on first write).
One header row and one row per completed run:

```csv
timestamp,bot_a,bot_b,games,a_wins,b_wins,draws,a_white_wins,a_white_losses,a_black_wins,a_black_losses,time_ms,increment_ms,elapsed_ms
2026-12-26T14:05:11,NegamaxV1,RandomBot,20,16,2,2,8,0,8,2,60000,0,41230
```

- `timestamp` is local time `YYYY-MM-DDTHH:MM:SS`.
- The file is append-only: existing rows are never modified or reordered, and a row is written
  only after the run completes. Do not run two arenas against the same file concurrently.
- `--show-records` reads the file and prints the per-run table, head-to-head totals per canonical
  bot pair and per-bot totals with score percentage `(wins + draws / 2) / games * 100`.
- Older rows without `time_ms` / `increment_ms` are treated as `0`; malformed rows are skipped
  with one warning each; a missing file prints `no records yet` and exits 0.

---

## Where the code lives

| File | Responsibility |
| --- | --- |
| `core/Match.h/.cpp` | One game: options, structured `MatchResult`, per-player clock, opening-book moves, lazy `Renderer` |
| `core/MatchManager.h/.cpp` | Batch run, opening/book loading, parallel workers, CSV append, records display |
| `core/OpeningBook.h/.cpp` | Polyglot `.bin` reader, Polyglot position hash, weighted move picker |
| `core/Renderer.h/.cpp` | SFML window: legacy board view and the dark spectator layout (sidebar + eval bars) |
| `bots/BotRegistry.h/.cpp` | Name -> factory catalog (`make_default()` registers the shipped bots) |
| `main.cpp` | Command-line parsing and the no-argument legacy path |

`core/MatchManager` depends only on `core/Match.h` and `bots/Bot.h` (through the `BotCreator`
callable type); concrete bots are referenced only in `bots/BotRegistry.cpp`. See
[`architecture.md`](architecture.md) and [`bots.md`](bots.md).
