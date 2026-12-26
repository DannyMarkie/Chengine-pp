# Match manager implementation plan

This is the task-level plan for the specification in [`match-manager-spec.md`](match-manager-spec.md).
It is ordered so that every phase leaves the engine buildable and `main.exe` working, and so that
the arena is usable (Phase 3) before the bot ladder
([`bot-ladder-plan.md`](bot-ladder-plan.md)) starts depending on it.

Estimated effort is in developer-days and assumes familiarity with the code base; treat it as a
rough guide, not a commitment.

---

## Phase overview

| Phase | Scope | Est. effort | Risk | Touches |
| --- | --- | --- | --- | --- |
| 0 | Decisions and baseline | 0.25 d | none | docs |
| 1 | `Match` headless mode, `MatchOptions`, result details, ply cap, lazy `Renderer`, per-player clock + `Bot` clock hook | 1.25 d | medium | `core/Match.*`, `bots/Bot.h`, `bots/IterativeDeepeningV2.*`, `docs/match.md`, `docs/bots.md` |
| 2 | `BotRegistry` and `--list-bots` | 0.5 d | low | `bots/BotRegistry.*`, `main.cpp`, `docs/bots.md` |
| 3 | `MatchManager`, per-player time control (default 1 min) in CLI/CSV, `--arena` / `--show-records` CLI | 2 d | medium | `core/MatchManager.*`, `main.cpp`, `docs/` |
| 4 | Spectator mode: `--watch`, move/game pacing, window-close handling | 1 d | medium | `core/Match.*`, `core/MatchManager.*`, `main.cpp`, docs |
| 5 | Parallel games: `--threads`, worker loop, thread-safe `RandomBot`, determinism check | 1–1.5 d | medium/high | `core/MatchManager.*`, `bots/RandomBot.*`, `main.cpp`, docs |
| 6 | Polish (stretch flags), documentation, verification pass | 0.5 d | low | `main.cpp`, `docs/`, `README.md` |

Phase 1 + 2 + 3 deliver the baseline arena: `main.exe --arena BotA BotB --games 20` plays headless
games, prints a summary, appends a CSV row, and `--show-records` displays history. Phase 4 adds
`--watch` (watch the bots play) and Phase 5 adds `--threads` (play several games at once).

---

## Phase 0 — Decisions and baseline

**Goal:** freeze the decisions the other phases depend on.

- **T0.1** Record the baseline behaviour of the legacy test: run `main.exe` once (RandomBot vs
  IterativeDeepeningV2) and note the two trailing console lines and the wall-clock duration in the
  commit message, so CR-2 can be checked later.
- **T0.2** Write down the default results path (`results/arena_results.csv`), the CSV header
  (spec §4.4) and the CLI table (spec §4.5) in the commit message / PR description; do not deviate
  from the spec later without updating it.
- **T0.3** Pick the built-in opening list: at least 6 short openings as FENs after 4 plies (for
  example `1. e4 e5 2. Nf3 Nc6`, `1. e4 c5 2. Nf3 d6`, `1. d4 d5 2. c4 e6`, `1. d4 Nf6 2. c4 g6`,
  `1. c4 e5 2. Nc3 Nf6`, `1. Nf3 d5 2. g3 Nf6`), each verified by loading it into a `Board` and
  printing `get_fen()` / `has_legal_moves()`.

**Verification:** none needed (documentation only).

---

## Phase 1 — Headless `Match` and structured results

**Goal:** make `Match` playable without a window and able to report *why* and *how long* a game
ended, while keeping `main.exe` unchanged.

### Tasks

- **T1.1** Add the result types to `core/Match.h` (inside or next to `Match`, following the file's
  Doxygen style):

  ```cpp
  enum class MatchResultReason { Checkmate, Stalemate, FiftyMove, Threefold, NoLegalMove, PlyCap };

  struct MatchResult {
      int winner;                    // WHITE, BLACK or 0
      MatchResultReason reason;
      int plies;
  };
  ```

- **T1.2** Add `struct MatchOptions { bool render = true; string start_fen = START_FEN;
  int max_plies = 0; int move_delay_ms = 0; int start_delay_ms = 2000; int end_delay_ms = 10000;
  int initial_time_ms = 0; int increment_ms = 0; };`
  and change the constructor to
  `Match(Bot* bot1, Bot* bot2, const MatchOptions& options = MatchOptions())`. Replace the member
  initialiser `Board board = Board(START_FEN, true);` with a default-constructed `Board` assigned in
  the constructor body: `this->board = Board(options.start_fen, options.render);` (Board is a value
  type; copy assignment works). Store the options in a member.

- **T1.2b** Make the renderer lazy (EC-6): replace the `Renderer renderer;` member with
  `std::unique_ptr<Renderer> renderer;` created in the constructor only when `options.render` is
  true. Every render call (`update`, `poll_events`, `is_open`) goes through `this->renderer` and only
  when it exists; a headless `Match` must construct no `sf::RenderWindow`, `sf::Texture` or other
  SFML object so parallel workers (Phase 5) never touch SFML.

- **T1.3** Add `MatchResult play_game()` holding the existing loop and make `int play()` a one-line
  wrapper: `return this->play_game().winner;`. Keep the two trailing `cout` lines and the
  sleep/render calls behind `if (this->renderer)`. Use `options.start_delay_ms` /
  `options.end_delay_ms` in place of the hard-coded `2s` / `10s`.

- **T1.4** Track `plies` (increment once per executed move) and set `reason` at every exit:
  checkmate → `Checkmate`; loop exits with `!has_legal_moves()` and not in check → `Stalemate`;
  `halfmove_clock >= 100` → `FiftyMove`; repetition `>= 3` → `Threefold`; empty/illegal bot move →
  `NoLegalMove`; plies reaching a positive `max_plies` → `PlyCap` (winner stays `0`). Initialise
  `reason` to a safe default and set it explicitly in every branch — no fall-through.

- **T1.4b** Implement the per-player clock in `Match::play_game()` (FR-19): add
  `Timeout` to `MatchResultReason`. When `options.initial_time_ms > 0`, keep
  `int white_time_ms = options.initial_time_ms, black_time_ms = options.initial_time_ms;`.
  Before calling `get_move`, call `bot->set_time_control(mover_time_ms, options.increment_ms)` and
  start a `high_resolution_clock` measurement; after `get_move` returns, stop the timer and
  subtract the elapsed milliseconds from the mover's clock. Apply the move and test checkmate
  **first**; then, if the mover's remaining time is `<= 0`, end the game with
  `reason = Timeout` and `winner = the opponent`; otherwise add `options.increment_ms` to the
  mover's clock and continue with fifty-move/repetition/ply-cap. When `initial_time_ms == 0` skip
  the hook and the accounting entirely (legacy behaviour unchanged). Keep display delays
  (`move_delay_ms`, `end_delay_ms`) **outside** the measured region.

- **T1.4c** Add the clock hook to `Bot` (FR-20): in `bots/Bot.h`, add
  `virtual void set_time_control(int remaining_ms, int increment_ms) {}` with a Doxygen comment
  (one additive virtual, default no-op so `RandomBot` and `NegamaxV1` need no change). Then make
  `IterativeDeepeningV2` override it: store `clock_remaining_ms`/`clock_increment_ms` (initially
  `-1`/unset); in `get_move`, if a clock was set, compute the per-move budget as
  `explicit_think_ms > 0 ? min(explicit_think_ms, remaining_ms) : min(remaining_ms / 25,
  remaining_ms)` (never more than the remaining clock) and do not rely on the internal cumulative
  `total_time_ms` budget; when no clock was set keep the existing `total_time_ms / 30` behaviour
  exactly. Document the hook in `docs/bots.md` (new "Time control" section) — existing bots without
  the override behave identically.

- **T1.5** Verify the reason precedence when two conditions coincide (a checkmate move also resets
  the halfmove clock): checkmate must be checked first, exactly as today's loop order does.

- **T1.6** Update [`match.md`](match.md): `MatchOptions` fields and defaults (including
  `initial_time_ms` / `increment_ms` and the `Timeout` reason), `play_game()`, the reason enum, the
  ply cap (off by default), the lazy `Renderer` (EC-6) and the headless behaviour (silent, no
  sleeps, no renderer calls). Note that the pacing fields are wired in Phase 4. The clock's
  end-to-end behaviour is verified with the arena in Phase 3 (above the Phase 1 verification just
  confirms the legacy path is unchanged because `initial_time_ms = 0`).

### Verification

```powershell
make
.\main.exe            # legacy rendered game, same two trailing lines, 2s + 10s pauses
cd tests
make
.\test_board.exe      # unaffected, exits 0
```

Expected: nothing changes for the rendered path; `core/` still has no bot-specific code.

### Rollback

Single-file change to `core/Match.*`; `git revert` restores today's loop.

---

## Phase 2 — Bot registry

**Goal:** bots are created by name so the arena (and `--list-bots`) does not hard-code concrete
classes.

### Tasks

- **T2.1** Create `bots/BotRegistry.h` / `bots/BotRegistry.cpp` with the class from spec §4.2
  (`BotCreator`, `register_bot`, `create`, `contains`, `names`, `make_default`). Follow the
  conventions in [`contributing.md`](contributing.md): include guard `BOTREGISTRY_H`, Doxygen on
  every public member, `#include "Bot.h"` plus the concrete bot headers only in the `.cpp`
  (`make_default`), so the header stays light.
- **T2.2** Register the three shipped bots in `make_default()`:

  ```cpp
  BotRegistry BotRegistry::make_default() {
      BotRegistry registry;
      registry.register_bot("RandomBot", [](int) { return new RandomBot(); });
      registry.register_bot("NegamaxV1", [](int) { return new NegamaxV1(); });
      registry.register_bot("IterativeDeepeningV2", [](int think_time_ms) {
          return new IterativeDeepeningV2(think_time_ms > 0 ? think_time_ms * 30 : 60000);
      });
      return registry;
  }
  ```

- **T2.3** Give `IterativeDeepeningV2` an optional constructor parameter
  `explicit IterativeDeepeningV2(int total_time_ms = 60000)` and initialise the `total_time_ms`
  member from it (right now it is hard-coded to 60000 in the constructor's initialiser list).
  Document the parameter in the header. Existing callers (`new IterativeDeepeningV2()`) keep the
  default, so behaviour is unchanged.
- **T2.4** Add `--list-bots` (and `--help` scaffolding for argument parsing) to `main.cpp`. Keep the
  no-argument path byte-for-byte identical: construct the legacy `Match` and call `play()`.
  `--list-bots` prints the sorted names from `BotRegistry::make_default()`.
- **T2.5** Error handling: `create` returns `nullptr` for unknown names; the caller (`main.cpp`)
  prints `unknown bot '<name>'; valid bots: ...` and exits non-zero.
- **T2.6** Update [`bots.md`](bots.md) ("Adding a new bot"): step 6 becomes "register the bot in
  `BotRegistry::make_default()` so `--list-bots` and the arena can find it", and add a short
  "Bot registry" section. Note that the registry is the documented exception to "bots never depend
  on each other".

### Verification

```powershell
make
.\main.exe --list-bots        # prints IterativeDeepeningV2, NegamaxV1, RandomBot
.\main.exe                    # legacy game still works
```

---

## Phase 3 — `MatchManager`, results file and arena CLI

**Goal:** the actual feature: N headless games, aggregates, CSV append, scoreboard display.

### Tasks

- **T3.1** Create `core/MatchManager.h` / `core/MatchManager.cpp` with `ArenaOptions`, `MatchReport`
  and `MatchManager` as in spec §4.3. `MatchManager` stores the two bot names and the two
  `BotCreator`s by value; it holds no `Bot*` between games.

- **T3.2** Implement `MatchManager::run`:

  ```cpp
  for (int g = 0; g < options.games; g++) {
      string fen = opening_for_game(g, options);        // spec §4.3 pairing rule
      bool a_is_white = (g % 2 == 0);
      Bot* white = (a_is_white ? a_creator : b_creator)(options.think_time_ms);
      Bot* black = (a_is_white ? b_creator : a_creator)(options.think_time_ms);
      MatchOptions match_options;                        // headless baseline
      match_options.render = false;
      match_options.start_fen = fen;
      match_options.max_plies = options.ply_cap;
      match_options.initial_time_ms = options.time_ms;   // default 60000 = 1 min per player
      match_options.increment_ms = options.increment_ms;
      Match match(white, black, match_options);          // Match takes ownership
      MatchResult r = match.play_game();
      // credit the result to A or B and update the counters
  }
  ```

  This sequential loop is replaced in Phase 4 (watch mode changes the `MatchOptions` and calls
  `opening_for_game` the same way) and Phase 5 (workers call the same per-game helper).

  - Credit rules: `r.winner == 0` → draw. Otherwise find the winning colour; the bot that played
    that colour wins and the other loses. Update the matching `a_white_*` / `a_black_*` counter and
    `a_wins` / `b_wins` / `draws`.
  - Must never leak: `Match` deletes both bots even on early return, so no raw `delete` here.
  - `verbose`: print one line per game, e.g.
    `game 3/20  opening 1  White=NegamaxV1 Black=RandomBot  result=WHITE (Checkmate)  plies=37`.
  - Time the whole run with `high_resolution_clock` into `elapsed_ms`.

- **T3.3** Opening loading: built-in `const char*[]` list (T0.3); `--openings FILE` reads one FEN per
  line, skipping empty lines and lines starting with `#`; `--fen FEN` overrides both with a
  single-entry list. Validate every FEN by constructing `Board(fen, false)` and checking
  `board.has_legal_moves()` for the side to move; on failure print the offending FEN/line and exit
  non-zero (spec §6 risk table).

- **T3.4** Implement `append_result`:
  - add `int time_ms = 60000, increment_ms = 0` to `MatchReport` (set from `ArenaOptions` in
    `run`) and write the header/row from spec §4.4 including those two columns;
  - `std::filesystem::create_directories` for the parent of the results path (skip when the path has
    no parent directory);
  - if the file does not exist or is empty, write the header row from spec §4.4;
  - append the row (`std::ofstream` with `std::ios::app`), timestamp `YYYY-MM-DDTHH:MM:SS` via
    `std::localtime` + `std::put_time`;
  - flush and close; if the file cannot be opened, print the row to stdout as a fallback instead of
    crashing after a long run.

- **T3.5** Implement `print_records`:
  - read the file line by line; parse each row into a `MatchReport`-like struct with
    `std::stringstream` + `std::getline(ss, field, ',')`; count fields first and skip malformed rows
    with one warning each; rows without the `time_ms`/`increment_ms` columns are treated as `0`;
  - apply `--bot NAME` filter (keep rows where `bot_a == name || bot_b == name`);
  - print (a) the per-run table (with the time control, e.g. `1m+0s`),
    (b) head-to-head totals per unordered pair (canonical order by name; aggregate A/B wins
    consistently regardless of which side of the pair a row used),
    (c) per-bot totals (games, wins, draws, losses, score %). A missing file prints
    `no records yet` and returns 0.

- **T3.6** Wire the CLI in `main.cpp`: `--arena BotA BotB`, `--games N`, `--time-ms N` (default
  60000 = 1 minute per player; `0` = no clock), `--increment-ms N` (default 0), `--think-ms N`,
  `--ply-cap N`, `--openings FILE`, `--fen FEN`, `--results-file PATH`, `--no-record`, `--verbose`,
  `--show-records`, `--bot NAME`, `--list-bots`, `--help`. Validate counts (`games >= 1`,
  `time_ms >= 0`, `increment_ms >= 0`, `think_ms >= 0`, `ply_cap >= 0`); unknown flags print usage
  and exit non-zero. Print the console summary from FR-12 after every arena run (including the
  time control, e.g. `@ 1m+0s`; `--no-record` still prints it, just skips the CSV).
  The `--watch` / pacing flags and `--threads` are added to the same parser in Phases 4 and 5.

- **T3.7** Documentation:
  - new `docs/match-manager.md` usage page (or extend `docs/match.md` with a "Headless play and the
    match manager" section — one place, linked from the README), including the per-player clock
    (default 1 minute per player, `--time-ms` / `--increment-ms`, loss on time);
  - `docs/architecture.md`: add `core/MatchManager.*` and `bots/BotRegistry.*` to the module map and
    dependency graph, and note the registry exception in the design decisions;
  - `README.md`: "Running" section gains the `--arena`, `--show-records` and `--list-bots` examples,
    the default 1-minute-per-player clock and the results-file path; Project structure gains the
    new files.

### Verification

```powershell
make
.\main.exe --list-bots
.\main.exe --arena NegamaxV1 RandomBot --games 10        # headless, prints summary (@ 1m+0s)
.\main.exe --arena NegamaxV1 RandomBot --games 10        # second run appends a 2nd row
Get-Content results\arena_results.csv                    # header once, two data rows with time_ms/increment_ms
.\main.exe --show-records                                # tables equal to the CSV sums
.\main.exe --arena NegamaxV1 RandomBot --games 2 --no-record   # file unchanged
.\main.exe --arena UnknownBot RandomBot                  # error + valid names, exit != 0
.\main.exe --arena NegamaxV1 RandomBot --games 2 --fen "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
.\main.exe --arena NegamaxV1 RandomBot --games 1 --verbose          # default clock, no Timeout
.\main.exe --arena NegamaxV1 RandomBot --games 1 --time-ms 50 --think-ms 1000 --verbose   # Timeout, opponent wins
.\main.exe --arena NegamaxV1 RandomBot --games 1 --time-ms 0 --no-record                  # no clock: no Timeout
.\main.exe --arena NegamaxV1 RandomBot --games 1 --time-ms 10 --increment-ms 1000 --no-record  # increment keeps game alive
```

Expected: no window, no 12 s pauses, `a_wins + b_wins + draws == games` on every run; the default
run reports `60000` ms per player in the summary and CSV; a player that overruns its clock loses
with reason `Timeout` and its opponent is credited the win; `--time-ms 0` never produces `Timeout`.

Expected: no window, no 12 s pauses, `a_wins + b_wins + draws == games` on every run.

---

## Phase 4 — Spectator mode (`--watch`)

**Goal:** watch the bots play in the renderer window while still recording the results.

### Tasks

- **T4.1** Wire the `MatchOptions` pacing into `Match::play_game()` (fields added in T1.2):
  - start-up delay uses `options.start_delay_ms` (arena watch passes `0`);
  - after each rendered move: draw, `poll_events()`, sleep `options.move_delay_ms` (if > 0),
    `poll_events()` again;
  - end-of-game pause uses `options.end_delay_ms`;
  - after each `poll_events()`, if `!renderer->is_open()` (the user closed the window) stop
    rendering for the rest of this game and set a `render_closed` flag (FR-15) — the game continues
    headless and still returns the same `MatchResult`;
  - add `bool render_closed() const` (or similar) so the manager can skip rendering for the
    remaining games after the window was closed.

- **T4.2** Add `watch`, `move_delay_ms`, `end_delay_ms` to `ArenaOptions` (spec §4.3) and in
  `MatchManager::run`:
  - when `watch` is true, force sequential execution and build each game's `MatchOptions` with
    `render = true`, `start_delay_ms = 0`, `move_delay_ms = options.move_delay_ms`,
    `end_delay_ms = options.end_delay_ms`;
  - print a per-game header before each rendered game (`game 3/20  White=... Black=... opening 1`)
    and a result line after it;
  - if a previous game's window was closed, set `watch = false` for the rest of the run (headless,
    FR-15) — the aggregate and CSV row must be unchanged (CR-9).

- **T4.3** CLI in `main.cpp`: `--watch`, `--move-delay-ms N` (default 100, validate >= 0),
  `--end-delay-ms N` (default 1500, validate >= 0). `--watch` changes nothing about the recorded
  result fields; `--no-record` still works with it.

- **T4.4** Update `docs/match.md` (pacing options, close-window behaviour), the usage section (watch
  examples) and `README.md` (a `--watch` example).

### Verification

```powershell
make
.\main.exe --arena NegamaxV1 RandomBot --games 3 --watch --no-record   # watch 3 games, no CSV change
.\main.exe --arena NegamaxV1 RandomBot --games 1 --watch --move-delay-ms 0 --end-delay-ms 0  # instant redraw
.\main.exe --arena NegamaxV1 RandomBot --games 3 --watch                # CSV row recorded like headless
```

Expected: the window opens without the 2 s start pause, every move is drawn with the configured
delay, the final position is held for `end_delay_ms`, closing the window mid-run lets the remaining
games finish headless, and the summary/CSV numbers equal a headless run of the same games.

---

## Phase 5 — Parallel games (`--threads`)

**Goal:** play several games at once with results identical to the sequential run.

### Tasks

- **T5.1** Make `RandomBot` thread-safe (FR-17): replace `rand()`/`srand()` with a per-instance
  `std::mt19937` member seeded in the constructor (from `std::random_device` or a seed plus an
  atomic instance counter); pick `moves[engine() % n_moves]`. Keep an optional explicit seed
  constructor for the Phase 6 `--seed` stretch flag. Update the header docs.

- **T5.2** Extract the per-game body into a helper in `MatchManager.cpp`:
  `GameOutcome play_one_game(int g, const ArenaOptions&, ...)` that computes the opening/colours
  for `g`, creates both bots via the creators (factory call inside the thread), builds the
  `MatchOptions` (headless, or watched when `watch` is set) and returns the outcome. Both the
  sequential loop and the worker loop call it.

- **T5.3** Implement the worker loop in `MatchManager::run` (spec §4.6):
  - resolve `threads` (`0` → `std::thread::hardware_concurrency()`, min 1), cap at `games`;
  - preallocate `std::vector<GameOutcome> outcomes(options.games)` and `std::atomic<int> next_game{0}`;
  - spawn `threads - 1` `std::thread` workers (the calling thread also works, or spawn all
    `threads` and join) each doing `g = next_game.fetch_add(1)` until `g >= games`, writing
    `outcomes[g] = play_one_game(g, ...)`;
  - if `verbose`, print each finished game under a `std::mutex` (order is scheduling-dependent);
  - join all workers, then fold `outcomes` in index order into `MatchReport` and proceed with the
    summary / CSV append on the main thread (single writer, CR-8).

- **T5.4** CLI validation (FR-18): `--threads N` (default 1; `0` = auto; reject negative), reject
  `--watch` with `threads > 1` with a clear error and non-zero exit.

- **T5.5** Verify determinism (CR-7): compare `--threads 1` and `--threads 4` on a clock-independent
  pairing (`NegamaxV1 NegamaxV1`, `--no-record`) — the aggregates must be identical. With a clocked
  bot, only CR-1 is required; record the wall-clock speedup.

- **T5.6** Check `BotRegistry::create` is `const` and does not mutate the registry (safe from
  workers); keep factories captureless lambdas that only `new` a bot. Document these obligations in
  `docs/bots.md` (thread-safety notes for bots).

- **T5.7** Update docs: usage page / `README.md` (`--threads` examples and the `--watch` + threads
  restriction), `docs/match.md`, `docs/architecture.md` (game-level parallelism and the lazy
  renderer), and the spec's risks table if anything changed.

### Verification

```powershell
make
.\main.exe --arena NegamaxV1 NegamaxV1 --games 8 --threads 1 --no-record     # reference aggregate
.\main.exe --arena NegamaxV1 NegamaxV1 --games 8 --threads 4 --no-record     # must be identical
Measure-Command { .\main.exe --arena IterativeDeepeningV2 NegamaxV1 --games 4 --think-ms 500 --threads 1 --no-record }
Measure-Command { .\main.exe --arena IterativeDeepeningV2 NegamaxV1 --games 4 --think-ms 500 --threads 4 --no-record }
.\main.exe --arena NegamaxV1 RandomBot --games 2 --watch --threads 4        # error, exit != 0
.\main.exe --arena RandomBot RandomBot --games 8 --threads 4 --no-record    # thread-safe random
```

Expected: identical aggregates for the deterministic pairing, a clear wall-clock speedup with the
clocked bot, no crash/data race with random bots, and the mode error for `--watch --threads 4`.

---

## Phase 6 — Polish, docs and verification pass

**Goal:** make the arena pleasant to use for the bot ladder and close the documentation loop.

### Tasks

- **T6.1** Optional stretch flags if not already done: `--seed N` (seed `RandomBot` deterministically
  through an explicit constructor, T5.1), `--games-file PATH` (per-game CSV rows) and `--watch-moves`
  (print moves in coordinate notation while watching).
- **T6.2** Run the full acceptance checklist from [`match-manager-spec.md`](match-manager-spec.md) §5
  and paste the real console output into the PR/commit message.
- **T6.3** Update the docs index in `README.md` (Documentation table) and cross-link the new usage
  page (or the new section in [`match.md`](match.md)) with [`bots.md`](bots.md).
- **T6.4** Record one real baseline row in `results/arena_results.csv` (for example
  `--arena NegamaxV1 RandomBot --games 20`) so the file exists in the repo from day one and the
  ladder results have a first reference point.

### Verification

Re-run every command in the Phase 1–5 verification blocks plus:

```powershell
.\main.exe --arena NegamaxV1 RandomBot --games 20 --verbose   # one line per game
.\main.exe --show-records --bot NegamaxV1                     # filtered scoreboard
```

---

## Verification matrix

| After phase | Command | Expected |
| --- | --- | --- |
| 1 | `make` + `main.exe` | legacy rendered game, same output, 2s + 10s pauses |
| 1 | `cd tests; make; .\test_board.exe` | quick suite passes, exit 0 |
| 2 | `main.exe --list-bots` | `IterativeDeepeningV2`, `NegamaxV1`, `RandomBot` |
| 2 | `main.exe --arena Bogus RandomBot --games 1` | error with valid names, exit != 0 |
| 3 | `main.exe --arena NegamaxV1 RandomBot --games 10` | summary line, `A+B+D = 10`, no window |
| 3 | run it twice, then `Get-Content results\arena_results.csv` | 1 header + 2 data rows |
| 3 | `main.exe --show-records` | per-run, head-to-head and per-bot tables matching the CSV |
| 3 | `main.exe --arena NegamaxV1 RandomBot --games 2 --no-record` | CSV unchanged |
| 3 | `main.exe --arena NegamaxV1 RandomBot --games 4 --think-ms 200` | noticeably faster games |
| 3 | `main.exe --arena NegamaxV1 RandomBot --games 1 --verbose` | clock shown as `@ 1m+0s` (60000 ms per player), no `Timeout` |
| 3 | `main.exe --arena NegamaxV1 RandomBot --games 1 --time-ms 50 --think-ms 1000 --verbose` | `Timeout`, opponent credited the win |
| 3 | `main.exe --arena NegamaxV1 RandomBot --games 1 --time-ms 0 --no-record` | no clock, no `Timeout` |
| 3 | `Get-Content results\arena_results.csv` | row has `time_ms` and `increment_ms` columns (60000, 0 by default) |
| 4 | `main.exe --arena NegamaxV1 RandomBot --games 2 --watch --no-record` | window draws every move at the configured delay; closing it finishes the run headless |
| 4 | `main.exe --arena NegamaxV1 RandomBot --games 1 --watch --move-delay-ms 0` | redraws without the 2 s start / 10 s end pauses |
| 5 | `main.exe --arena NegamaxV1 NegamaxV1 --games 8 --threads 1/4 --no-record` | identical aggregates (CR-7) |
| 5 | `Measure-Command` on a clocked bot, `--threads 1` vs `--threads 4` | clear wall-clock speedup, `A+B+D = games` |
| 5 | `main.exe --arena NegamaxV1 RandomBot --games 2 --watch --threads 4` | mode error, exit != 0 |
| 5 | `main.exe --arena RandomBot RandomBot --games 8 --threads 4 --no-record` | completes, no crash/data race |
| 6 | full acceptance checklist in spec §5 | all items pass |

---

## Effort summary

| Phase | Estimate | Cumulative | Result |
| --- | --- | --- | --- |
| 0 | 0.25 d | 0.25 d | Decisions and baseline recorded |
| 1 | 1.25 d | 1.5 d | Headless `Match` with `MatchOptions`, reasons, plies, ply cap, lazy `Renderer`, per-player clock (default 1 min) + `Bot` clock hook |
| 2 | 0.5 d | 2 d | Bots selectable by name |
| 3 | 2 d | 4 d | `--arena`, CSV record (including `time_ms`/`increment_ms`), `--show-records` |
| 4 | 1 d | 5 d | `--watch` spectator mode with pacing and window-close handling |
| 5 | 1–1.5 d | 6–6.5 d | `--threads` parallel games, thread-safe `RandomBot` |
| 6 | 0.5 d | 6.5–7 d | Stretch flags, docs, first baseline record |

---

## Exit criteria for the match manager

The feature is finished when the acceptance criteria in
[`match-manager-spec.md`](match-manager-spec.md) §5 all hold, specifically:

1. `main.exe --arena BotA BotB --games N` plays N headless games (alternating colours, varied
   openings), prints the W/L/D summary and appends one row to `results/arena_results.csv`.
2. `main.exe --show-records` displays per-run history, head-to-head totals and per-bot totals.
3. `main.exe --arena BotA BotB --games N --watch` lets you **watch** the games live in the renderer
   window with configurable pacing, without changing the recorded results.
4. `main.exe --arena BotA BotB --games N --threads T` plays games **in parallel** with the same
   aggregate as a sequential run for deterministic bots, and is measurably faster for clocked bots.
5. `main.exe` with no arguments still plays the rendered legacy game, and `tests/test_board.exe`
   still passes.
6. Every new bot registered in `BotRegistry` is listed by `--list-bots` and usable with `--arena`
   (this is the contract the [bot ladder](bot-ladder-plan.md) relies on).
7. Every arena game is played with a **per-player clock defaulting to 1 minute** (`--time-ms 60000`,
   `--increment-ms 0`): overrunning the clock is a loss on time, the time control is shown in the
   summary and recorded in the CSV row, `--time-ms 0` disables the clock, and clock-aware bots
   (`IterativeDeepeningV2`, ladder bots) never forfeit by accident under the default clock.

---

## Related documents

- [`match-manager-spec.md`](match-manager-spec.md) — goals, requirements, design, acceptance criteria, risks.
- [`bot-ladder-spec.md`](bot-ladder-spec.md) / [`bot-ladder-plan.md`](bot-ladder-plan.md) — the bots the arena measures.
- [`match.md`](match.md) — the game loop and draw rules the manager wraps.
- [`bots.md`](bots.md) — the `Bot` contract and bot registry.
- [`architecture.md`](architecture.md) — modules and dependencies.
- [`contributing.md`](contributing.md) — conventions and the pre-commit checklist.



