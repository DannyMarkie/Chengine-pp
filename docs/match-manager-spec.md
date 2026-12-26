# Match manager specification

This document specifies the **match manager**: a headless batch runner that plays two named bots
against each other for a configurable number of games, records wins/losses/draws, and appends the
result to a global results file so bot versions can be compared over time. The task-level
implementation plan lives in [`match-manager-plan.md`](match-manager-plan.md).

The building block already exists: `core/Match` plays one game between two bots, validates their
moves and applies the draw rules (see [`match.md`](match.md)). What is missing is a way to run
many games unattended, identify the bots by name, variate the games, and keep a record.

---

## 1. Problem statement

Today, comparing two bot versions means editing `main.cpp`, watching a window for a single rendered
game (with a 2 s start-up delay and a 10 s end pause), and reading two numbers off the console. That
is unsuitable for measuring skill because:

- **One game proves nothing.** A single result from a single starting position is dominated by the
  opening and by colour.
- **Rendering dominates the run time.** Every move waits for a frame, and the fixed 2 s / 10 s
  pauses add 12 s per game regardless of the bots' speed.
- **Deterministic bots repeat themselves.** `NegamaxV1`, `IterativeDeepeningV2` and every future
  ladder bot ([`bot-ladder-spec.md`](bot-ladder-spec.md)) are deterministic, so replaying them from
  `START_FEN` yields the same game every time. Games must be variated (different openings, both
  colours) for a match to mean anything.
- **Nothing is kept.** Results are not persisted, so "is V4 actually stronger than V3?" cannot be
  answered later.

---

## 2. Goals

### 2.1 Goals (must have)

| # | Goal |
| --- | --- |
| G1 | Play `N` headless games between two bots selected **by name** from a bot registry. |
| G2 | Report and record wins, losses and draws from the perspective of the first-named bot, plus the white/black split. |
| G3 | Alternate colours between games and vary the opening position so deterministic bots do not repeat one game. |
| G4 | Append one result row per run to a global, human-readable CSV file (`results/arena_results.csv`) that survives across runs. |
| G5 | Display the recorded history later from the command line (per-run table, head-to-head totals, per-bot totals). |
| G6 | Keep the existing rendered single-game behaviour of `main.exe` (no arguments) unchanged. |
| G7 | **Spectator mode:** `--watch` shows each game live in the renderer window so the bots can be watched playing, with configurable per-move and between-game pacing. |
| G8 | **Parallel games:** `--threads N` plays games concurrently across worker threads, with results identical to the sequential run for deterministic bots. |
| G9 | **Per-player clock:** every arena game has a time control per player — functionally always a game clock with a fixed initial time (default **1 minute per player**, `60000 ms`) plus an optional increment — and a player who runs out of time loses on time. |

### 2.2 Stretch goals

| # | Goal |
| --- | --- |
| S1 | `--openings FILE` to supply a custom list of opening FENs (one per line, `#` comments). |
| S2 | `--think-ms N` to override each bot's per-move think time for fast batch runs. |
| S3 | `--verbose` to print one line per game while the match runs. |
| S4 | `--seed N` for reproducible `RandomBot` games. |
| S5 | Per-game CSV rows (in addition to the per-run summary) for detailed analysis. |
| S6 | `--watch-moves`: print every move in coordinate notation on the console while watching (`e2e4`, `e1g1`, ...). |
| S7 | `--watch` with a "pause" key or step mode (single-step through moves) for debugging a specific game. |

### 2.3 Non-goals

- No interactive UI beyond watching: no pause/step/replay controls (stretch S7) and only one
  rendered game at a time — no multi-window viewing of parallel games.
- No network or multi-process play.
- No UCI support and no search changes to existing bots in this initiative (see the bot ladder).
- No statistical machinery beyond W/L/D and score percentage (no Elo calculation; that can be
  computed from the CSV later).
- No multi-threaded search inside a single game: parallelism is **at game level only** (different
  games run on different threads; one game's bots and board stay on one thread).

---

## 3. Requirements

### 3.1 Functional requirements

| # | Requirement |
| --- | --- |
| FR-1 | **Headless `Match`.** `Match` must be playable without a window: no `Renderer::update`, no `sleep_for`, no console output when the `render` flag is false. The default (`render = true`) keeps today's behaviour. |
| FR-2 | **Result details.** `Match` must report a structured result: the winner (`WHITE`/`BLACK`/`0`), the termination reason (checkmate, stalemate, fifty-move rule, threefold repetition, bot returned no legal move / illegal move, **timeout / loss on time**, optional ply cap) and the number of plies played. |
| FR-3 | **Start position.** `Match` must accept a start FEN (default `START_FEN`) so the arena can play opening positions. |
| FR-4 | **Ply cap (optional, default off).** `Match` must accept a maximum ply count; when reached the game ends as a draw with its own reason. Off by default so existing rules behaviour is unchanged; the arena passes a cap (default 512). |
| FR-5 | **Bot registry.** A registry maps bot names (`"RandomBot"`, `"NegamaxV1"`, `"IterativeDeepeningV2"`, later every ladder bot) to factory functions that create a **fresh** bot instance. Lookup by unknown name fails with a clear error listing the valid names. |
| FR-6 | **`MatchManager`.** Given two registered bots, a game count and options, `MatchManager` plays the games (one `Match` and two fresh bots per game), aggregates the results and returns a report. |
| FR-7 | **Colour alternation and openings.** Games alternate colours (bot A is White in even-numbered games, Black in odd-numbered games, 0-based). Each opening from the list is played twice — once with each colour assignment — before moving to the next opening. This makes deterministic bot pairs produce varied games. |
| FR-8 | **Built-in opening list.** The manager ships with a small built-in list of opening FENs (at least 6, reached after 4–6 plies from the start position). `--openings FILE` overrides it; `--fen FEN` plays every game from one position (documented as deterministic for deterministic bots). |
| FR-9 | **Results file.** After a run, append exactly one CSV row to the results file (default `results/arena_results.csv`, created together with its directory and a header row when missing). The row holds timestamp, bot names, games, bot-A wins, bot-B wins, draws, bot-A wins/losses as White, bot-A wins/losses as Black, elapsed milliseconds. |
| FR-10 | **Score display.** A `--show-records` mode reads the results file and prints (a) every recorded run as a table line, (b) head-to-head totals per bot pair, (c) per-bot totals with games, wins, draws, losses and score percentage. Missing or malformed rows are skipped with a warning, never a crash. |
| FR-11 | **CLI in `main.cpp`.** No arguments keeps the current rendered `Match` game. New flags: `--arena <botA> <botB>`, `--games N` (default 10), `--time-ms N` (default 60000 = 1 minute per player; `0` = no clock), `--increment-ms N` (default 0), `--think-ms N`, `--ply-cap N` (default 512), `--openings FILE`, `--fen FEN`, `--results-file PATH`, `--no-record`, `--verbose`, `--watch`, `--move-delay-ms N`, `--end-delay-ms N`, `--threads N`, `--list-bots`, `--show-records`, `--bot NAME` (filter for `--show-records`), `--help`. Unknown flags or bad values print usage and exit non-zero. |
| FR-12 | **Console summary.** After a run the manager prints, per pair: the per-player time control, games, bot-A wins, bot-B wins, draws, bot-A score percentage, white/black split and elapsed time, e.g. `AlphaBetaV3 vs IterativeDeepeningV2: 20 games @ 1m+0s  A +14  B +4  =2  (75.0%)  elapsed 42.3s`. |
| FR-13 | **Per-move think cap (`--think-ms`).** Optional per-move budget override (default 0 = bots use their own default or the clock). Bot factories receive the value; `IterativeDeepeningV2` maps it to its game budget (`think_ms * 30`) when non-zero. Bots that honour both the cap and the clock clamp to the remaining clock (FR-20). |
| FR-14 | **Spectator mode (`--watch`).** When `--watch` is set, the arena plays the games **sequentially** and renders each game live in the SFML window (the existing `Renderer`, one window, on the main thread): the initial position is drawn, every move is drawn and the window's events are pumped so it stays responsive, and the final position is drawn before moving on. Without `--watch` the arena stays headless and silent (FR-1). |
| FR-15 | **Watch pacing and window close.** `--watch` uses `--move-delay-ms N` (default 100 ms, `0` = redraw as fast as possible) after every rendered move, no start-up delay, and `--end-delay-ms N` (default 1500 ms) on the final position between games. If the user closes the window during a watched run, the current game continues **headless** and the remaining games are played headless; the run still finishes, records the result and exits 0. |
| FR-16 | **Parallel games (`--threads N`).** `--threads N` (default 1; `--threads 0` = `std::thread::hardware_concurrency()`, at least 1) plays up to N games concurrently: workers take game indices from an atomic counter, each game creates its own bots and its own `Match` inside the worker, and the per-game outcomes are stored in a preallocated results array indexed by game index. Aggregation, progress output and the CSV row are produced on the main thread after all workers join, in game-index order, so the aggregate and the CSV row are identical to a sequential run for deterministic bots. |
| FR-17 | **Thread-safe bot creation.** Registering/looking up bots (`BotRegistry::create`) is safe to call from worker threads (the registry is read-only after construction and factories are captureless lambdas creating a fresh bot); `RandomBot` uses a per-instance `std::mt19937` (seeded from `std::random_device` or a seed + instance counter) instead of the process-global `rand()`, so parallel games with random bots are race-free. Bots must not share mutable state (the ladder bots and the existing bots already keep all mutable state per instance). |
| FR-18 | **Mode validation.** `--watch` with `--threads > 1` is rejected with a clear error (the SFML window lives on the main thread and one window shows one game); `--threads` with `--watch` not set is accepted. `--threads 0` resolves to the hardware concurrency before validation. |
| FR-19 | **Per-player clock (default 1 minute).** Every arena game has a time control per player: an initial time `time_ms` (arena default **60000 ms = 1 minute per player per game**; `0` disables the clock) and an optional increment `increment_ms` per completed move (default 0). `Match` owns the two clocks: before every move it tells the mover its remaining time and the increment through the additive `Bot::set_time_control(remaining_ms, increment_ms)` hook (FR-20); it measures the wall-clock duration of each `get_move` call, subtracts it from the mover's clock, adds the increment after the move is played (`remaining = remaining - elapsed + increment`), and ends the game with a **loss on time** for the mover when that player's remaining time drops to `<= 0`. Order of checks after a returned move: empty/illegal move → `NoLegalMove`; apply the move; checkmate wins; **then** the clock check (so a move that delivers checkmate stands even if it used the last of the time) → `Timeout`, winner is the opponent; then fifty-move rule, repetition and ply cap. `MatchOptions::initial_time_ms = 0` (the legacy `main.exe` default) means no `Match`-level clock, so existing behaviour is unchanged. |
| FR-20 | **Clock-aware bots (compatible interface).** `Bot` gains exactly one additive virtual, `virtual void set_time_control(int remaining_ms, int increment_ms) {}`, with a default no-op body: existing bots compile unmodified and behave identically when no clock is set. `IterativeDeepeningV2` and every ladder bot override it and clamp their per-move search budget to the remaining clock (`min(think_time, remaining_ms)`, and with no explicit `--think-ms` use roughly `remaining_ms / 25` capped at `remaining_ms`); `RandomBot` and `NegamaxV1` ignore the hook (they are fast enough; they forfeit only if a game somehow runs past the initial time). |
| FR-21 | **Time control is recorded.** The results CSV row stores `time_ms` and `increment_ms` next to the game counts, and the console summary prints the time control, so rows played with different clocks are not compared silently. `--verbose` per-game lines include the termination reason (for example `Timeout`). |

### 3.2 Correctness requirements

| # | Requirement |
| --- | --- |
| CR-1 | For every run, `a_wins + b_wins + draws == games`, and `a_white_wins + a_white_losses + a_black_wins + a_black_losses + draws == games`. |
| CR-2 | `main.exe` with no arguments still builds a `Match(new RandomBot(), new IterativeDeepeningV2())`, plays it rendered, and prints the same two lines at the end. |
| CR-3 | Each game constructs fresh bot instances (no cross-game state; `IterativeDeepeningV2::total_time_ms` must start at its default every game) and a fresh `Match` (a `Match` is single-use, see [`match.md`](match.md)). |
| CR-4 | The rules applied by the arena are exactly `Match`'s: checkmate, stalemate, fifty-move rule, threefold repetition, illegal/no-move abort. The arena must not re-implement chess rules. |
| CR-5 | The results file is append-only: existing rows are never modified or reordered; a row is written only after the run completes. |
| CR-6 | `make` and `cd tests; make` build without new `-Wall` warnings; `test_board.exe` still passes (the arena touches no move generation code). |
| CR-7 | **Parallel == sequential (deterministic bots).** For bots that are deterministic and clock-independent (for example `NegamaxV1`, which searches a fixed depth 3), `--threads 4` produces exactly the same per-game results and the same aggregate as `--threads 1` with the default opening list. Clocked bots (`IterativeDeepeningV2`, ladder bots) may differ slightly per game because wall-clock budgets interact with thread scheduling, but must still satisfy CR-1. |
| CR-8 | **No data races.** No two threads touch the same mutable object: bots, `Match`, and `Board` are per-game/per-worker; the registry, the attack tables and the `Zobrist` keys are read-only after construction; console output goes through a mutex; the results CSV is opened and written only on the main thread after joining. |
| CR-9 | **Watch never corrupts results.** A watched run (`--watch`) records exactly the same result fields as a headless run of the same games (including when the window is closed mid-run and the remaining games go headless). |
| CR-10 | **Time accounting.** Every move is charged to the mover's clock only (never the opponent's); a `Timeout` counts as a loss for the flagged player in the aggregate (and a win for the other bot); with `--time-ms 0` the `Timeout` reason can never occur; with a positive clock the total time charged to one player over a game is `<= time_ms + increment_ms * plies_played_by_that_player` unless the game ended in `Timeout`. |
| CR-11 | **Clock-aware bots never forfeit under the default clock by accident.** `IterativeDeepeningV2` and every ladder bot, playing with the arena default `--time-ms 60000`, finish their games without a `Timeout` (they must return each move within their remaining clock; verified by an arena run with `--verbose`). |

### 3.3 Engineering constraints

| # | Constraint |
| --- | --- |
| EC-1 | `core/MatchManager` may depend on `core/Match.h` and `bots/Bot.h` (same precedent as `Match`), but not on any concrete bot class: concrete bots are only referenced in `bots/BotRegistry.*`, which is the composition root. |
| EC-2 | Conventions from [`contributing.md`](contributing.md) apply unchanged (Doxygen on public declarations, `snake_case` methods, one class per header/source pair, dynamic Makefiles need no edits). |
| EC-3 | `Bot`'s interface gains only the additive `set_time_control` virtual with a default no-op body (FR-20); the arena interacts with bots only through `Bot*` and the factory callables; no existing bot's behaviour changes when no clock is set. |
| EC-4 | Openings are stored as FEN strings; no new external dependencies (C++17 standard library only, including `<filesystem>`). |
| EC-5 | Results live in `results/arena_results.csv` and are **kept** (not added to `.gitignore`), because the record is the point of the feature. |
| EC-6 | A headless `Match` must not construct any SFML object: `Match` owns its `Renderer` lazily (for example `std::unique_ptr<Renderer>` created only when `render` is true), so worker threads in parallel mode never touch SFML and the binary stays SFML-free along the arena path. |
| EC-7 | Parallelism uses only the C++17 standard library (`std::thread`, `std::atomic`, `std::mutex`) — no OpenMP, no external thread pool library. The worker count is capped at `games` (no more threads than games to play). |

---

## 4. Module design

```text
main.cpp (CLI parsing)
   |
   +-- no args -------> Match(new RandomBot(), new IterativeDeepeningV2()); match.play();
   +-- --arena -------> BotRegistry::create(name)  x2
   |                      |
   |                      v
   |                    MatchManager::run(options) ---- play N games ----> Match(botA, botB, match_options)
   |                      |      |                                          |  one Match per game, play_game()
   |                      |      |   --watch: sequential, render = true
   |                      |      +   --threads N: N workers, render = false (SFML stays on main thread)
   |                      +--> append_result("results/arena_results.csv", report)
   +-- --show-records -> print_records("results/arena_results.csv", filter)
```

### 4.1 `Match` additions (`core/Match.h/.cpp`)

```cpp
enum class MatchResultReason { Checkmate, Stalemate, FiftyMove, Threefold, NoLegalMove, Timeout, PlyCap };

struct MatchResult {
    int winner;                    // WHITE, BLACK or 0
    MatchResultReason reason;      // why the game ended
    int plies;                     // half-moves played
};

/** Per-game options; the defaults reproduce today's rendered single game. */
struct MatchOptions {
    bool render = true;            // draw the game in a Renderer window
    string start_fen = START_FEN;  // opening position to play from
    int max_plies = 0;             // 0 = no cap; otherwise a draw with reason PlyCap
    int move_delay_ms = 0;         // extra pause after each rendered move
    int start_delay_ms = 2000;     // pause before the first move when rendering
    int end_delay_ms = 10000;      // pause on the final position when rendering
    int initial_time_ms = 0;       // per-player clock; 0 = no clock (legacy default)
    int increment_ms = 0;          // per-move increment added after each completed move
};

// Bot.h: additive clock hook, default no-op so existing bots are unchanged.
class Bot {
    public:
        virtual void set_time_control(int remaining_ms, int increment_ms) {}
        // ... existing get_move / search / evaluate ...
};

class Match {
    public:
        Match(Bot* bot1, Bot* bot2, const MatchOptions& options = MatchOptions());
        ~Match();
        int play();                   // unchanged signature; returns play_game().winner
        MatchResult play_game();      // plays one game, returns winner/reason/plies
};
```

- When `options.render == false`, no `Renderer` is created or called, no `sleep_for`, no
  `std::cout` output (EC-6: the `Renderer` is a lazily created `std::unique_ptr` so headless games
  construct no SFML object, which is what makes parallel worker threads safe).
- When `options.render == true`, the legacy defaults (`start_delay_ms = 2000`,
  `move_delay_ms = 0`, `end_delay_ms = 10000`, the two trailing `cout` lines) reproduce today's
  `main.exe` behaviour exactly. The arena's `--watch` overrides them to `0` / `--move-delay-ms` /
  `--end-delay-ms` (FR-15).
- After each rendered move: draw, `poll_events()`, then sleep `move_delay_ms` and `poll_events()`
  again; if `Renderer::is_open()` becomes false (the user closed the window), rendering stops and
  the game continues headless (FR-15).
- **Clock (when `options.initial_time_ms > 0`, FR-19):** two remaining-time counters start at
  `initial_time_ms`. Before asking the mover for a move, `bot->set_time_control(mover_remaining,
  increment_ms)` is called; the elapsed wall-clock time of `get_move` is subtracted from the
  mover's counter; after the move is applied, checkmate is tested first, then `mover_remaining <=
  0` ends the game with `Timeout` (winner = the opponent), else `increment_ms` is added to the
  mover's counter. With `initial_time_ms == 0` the hook is not called and no timeout can occur.
- Every exit of the loop sets `reason`: checkmate, no legal moves + not in check → `Stalemate`,
  `halfmove_clock >= 100` → `FiftyMove`, repetition count `>= 3` → `Threefold`, bot returned an
  empty/illegal move → `NoLegalMove`, clock reached zero → `Timeout`, `plies >= max_plies` (when
  `max_plies > 0`) → `PlyCap` (winner `0`).

### 4.2 Bot registry (`bots/BotRegistry.h/.cpp`)

```cpp
using BotCreator = std::function<Bot*(int think_time_ms)>;

class BotRegistry {
    public:
        void register_bot(const string& name, BotCreator creator);
        Bot* create(const string& name, int think_time_ms = 0);   // nullptr if unknown
        bool contains(const string& name) const;
        vector<string> names() const;                              // sorted
        static BotRegistry make_default();                         // all shipped bots
};
```

- `make_default()` is the single place that includes every concrete bot header and registered name;
  it grows by one line per new bot (see [`bot-ladder-spec.md`](bot-ladder-spec.md)).
- Creator signature takes `think_time_ms` (`0` = bot default). `RandomBot` and `NegamaxV1` ignore it,
  `IterativeDeepeningV2` passes `think_time_ms * 30` to its game budget when non-zero (2000 ms per
  move reproduces the default 60 s budget).
- The registry is a catalog, not a bot: it is the documented exception to "bots never depend on each
  other" (it includes the bot headers, but no bot includes the registry).

### 4.3 Match manager (`core/MatchManager.h/.cpp`)

```cpp
struct ArenaOptions {
    int games = 10;
    int time_ms = 60000;            // per-player clock in ms (default 1 minute); 0 = no clock
    int increment_ms = 0;           // per-move increment added after each completed move
    int think_time_ms = 0;          // optional per-move cap; 0 = each bot's default / the clock
    int ply_cap = 512;
    string openings_file;           // empty -> built-in opening list
    string start_fen;               // non-empty -> every game from this FEN
    bool verbose = false;           // print one line per game
    bool watch = false;             // render each game live (forces threads = 1)
    int move_delay_ms = 100;        // watch pacing after each rendered move
    int end_delay_ms = 1500;        // watch pause on the final position between games
    int threads = 1;                // parallel games; 0 = std::thread::hardware_concurrency()
};

struct MatchReport {
    string bot_a, bot_b;
    int games = 0, a_wins = 0, b_wins = 0, draws = 0;
    int a_white_wins = 0, a_white_losses = 0, a_black_wins = 0, a_black_losses = 0;
    long long elapsed_ms = 0;
};

class MatchManager {
    public:
        MatchManager(string bot_a_name, BotCreator a_creator,
                     string bot_b_name, BotCreator b_creator);
        MatchReport run(const ArenaOptions& options);
};

// Free functions in the same header (shared with --show-records in main.cpp).
void append_result(const string& results_file, const MatchReport& report);
void print_records(const string& results_file, const string& bot_filter);
```

Opening assignment for game `g` (0-based) with `n` openings:

- `opening_index = (g / 2) % n` (each opening is used for two consecutive games),
- `bot_a` plays White when `g % 2 == 0`, Black when `g % 2 == 1`.
- With an odd game count the last, unpaired game gives bot A White. `--fen FEN` replaces the opening
  list with a single position.

### 4.4 Results file (`results/arena_results.csv`)

One header row, one row per completed run:

```csv
timestamp,bot_a,bot_b,games,a_wins,b_wins,draws,a_white_wins,a_white_losses,a_black_wins,a_black_losses,time_ms,increment_ms,elapsed_ms
2026-12-26T14:05:11,NegamaxV1,RandomBot,20,16,2,2,8,0,8,2,60000,0,41230
```

- `timestamp` is local time `YYYY-MM-DDTHH:MM:SS`; bot names contain no commas.
- `time_ms` / `increment_ms` record the per-player time control the games were played under
  (`60000` = the default 1 minute per player, `0` = no clock).
- The file and its directory are created on the first write; the header is written only when the
  file is new or empty.
- `print_records` computes, from all rows optionally filtered to one bot: the per-run table, the
  head-to-head table (canonical pair ordering, aggregated), and the per-bot totals with score
  percentage `(wins + draws / 2) / games * 100`. The per-run table shows the time control next to
  the bot names; older rows missing the two time columns are treated as `0` (unknown/no clock).
- A malformed line is reported once and skipped; a missing file prints "no records yet" and exits 0.

### 4.5 Command-line interface (`main.cpp`)

| Invocation | Behaviour |
| --- | --- |
| `main.exe` | Legacy: one rendered `RandomBot` vs `IterativeDeepeningV2` game (unchanged). |
| `main.exe --list-bots` | Print each registered bot name (and description). |
| `main.exe --arena BotA BotB --games N` | Play N headless games, print summary, append results row. |
| `main.exe --show-records [--bot NAME]` | Print the recorded history from the results file. |

Options for `--arena`: `--games N` (default 10), `--time-ms N` (per-player clock, default 60000 =
1 minute per player; `0` = no clock), `--increment-ms N` (default 0), `--think-ms N` (optional
per-move cap), `--ply-cap N` (default 512), `--openings FILE`, `--fen FEN`, `--results-file PATH`
(default `results/arena_results.csv`), `--no-record`, `--verbose`, `--watch`, `--move-delay-ms N`
(default 100), `--end-delay-ms N` (default 1500), `--threads N` (default 1, `0` = hardware
concurrency). `--help` prints usage; invalid input exits non-zero, including `--watch` combined
with `--threads > 1` and a negative time or increment.

```powershell
.\main.exe --arena NegamaxV1 AlphaBetaV3 --games 10 --watch          # watch every game live (1 min/player)
.\main.exe --arena NegamaxV1 AlphaBetaV3 --games 10 --watch --think-ms 500 --move-delay-ms 150
.\main.exe --arena NegamaxV1 AlphaBetaV3 --games 10 --time-ms 30000 --increment-ms 1000
.\main.exe --arena NegamaxV1 AlphaBetaV3 --games 40 --think-ms 200 --threads 4
.\main.exe --arena NegamaxV1 AlphaBetaV3 --games 40 --threads 0      # one thread per core
.\main.exe --arena NegamaxV1 AlphaBetaV3 --games 40 --time-ms 0      # no clock (debug)
```

### 4.6 Spectating and parallel games

**Spectator mode (`--watch`).** Games are played sequentially on the main thread with
`MatchOptions::render = true`, `start_delay_ms = 0`, `move_delay_ms = options.move_delay_ms` and
`end_delay_ms = options.end_delay_ms`. `MatchManager` prints a per-game header before each rendered
game (`game 3/20  White=NegamaxV1  Black=AlphaBetaV3  opening 1`) and a result line after it. The
window is created lazily by `Renderer` and reused between games; closing it mid-run does not abort
the match (FR-15). `--watch` is rejected when `--threads > 1` (FR-18): one SFML window on the main
thread shows one game at a time.

**Parallel games (`--threads N`).**

```cpp
struct GameOutcome {
    bool a_is_white;               // colour assignment of this game
    int opening_index;
    MatchResult result;            // winner, reason, plies
};

std::vector<GameOutcome> outcomes(options.games);   // preallocated, one slot per game index
std::atomic<int> next_game{0};                      // workers pull game indices from here
std::mutex out_mutex;                               // guards optional per-game progress lines
```

- Before starting workers: resolve `threads` (`0` → `hardware_concurrency()`, min 1), cap at
  `games`, validate `--watch`/`--threads`.
- Each worker loops: `g = next_game.fetch_add(1)`; if `g >= games` stop. Compute the opening FEN and
  colour assignment for `g` (spec §4.3 pairing rule — purely a function of `g`, so independent of
  scheduling), create both bots with the creators, construct a headless `Match` with
  `MatchOptions{render = false, ...}`, call `play_game()` and write `outcomes[g]` (each index is
  written by exactly one worker, so no lock is needed on the vector).
- Optional progress line (`--verbose` or a short "game g finished" line) is printed under
  `out_mutex`; worker order is not deterministic, and the spec does not require it to be.
- After all workers join, the main thread folds `outcomes` in index order into the `MatchReport`
  (so the aggregate and the CSV row do not depend on thread count or scheduling), prints the
  summary, and appends the CSV row (single writer, no concurrent file access — CR-8).
- Thread-safety obligations of existing code: read-only shared tables (`Board::steps_in_direction`,
  `Bitboards` tables, planned `Zobrist` keys) are safe; `BotRegistry::create` is `const` and the
  factories are captureless lambdas; `RandomBot` uses a per-instance `std::mt19937` (FR-17); the
  headless `Match` constructs no SFML object (EC-6); `std::cout`/`printf` in the search path stays
  silent per FR-1.
- **Clocks and parallelism.** Each game's two clocks belong to that game and are measured inside its
  worker (`high_resolution_clock` around `get_move`); no clock state is shared between games. The
  clock measures wall time, so oversubscribing the CPU (more threads than cores) makes a search take
  longer in wall time and can trip a timeout — `--threads` is capped at the hardware concurrency
  (FR-16), and heavy parallel matches on a loaded machine should use `--time-ms 0` or a larger
  clock.
- **Clocks and watching.** In watch mode only bot think time is charged to the clock; the display
  delay `--move-delay-ms` and the pause between games are applied outside the clock accounting, so
  watching never costs a bot time.

---

## 5. Acceptance criteria

The initiative is done when all of the following hold:

1. `make` builds without new warnings and `main.exe` with no arguments still plays the rendered
   legacy game with the same console output as before.
2. `main.exe --list-bots` lists `RandomBot`, `NegamaxV1` and `IterativeDeepeningV2`.
3. `main.exe --arena NegamaxV1 RandomBot --games 10` plays without any window or sleep, prints
   `NegamaxV1 ... 10 games  A +a  B +b  =d  (..%)`, with `a + b + d == 10`, and exits `0`.
4. A second run appends a **second** row to `results/arena_results.csv` (header appears only once)
   and the timestamps differ.
5. `main.exe --show-records` prints the two runs, the head-to-head totals and the per-bot totals
   whose numbers equal the sums of the CSV rows.
6. `--no-record` runs leave the results file untouched; `--fen FEN` plays from that position.
7. `--arena UnknownBot RandomBot` prints the unknown bot name plus the valid names and exits
   non-zero.
8. `cd tests; make; .\test_board.exe` is unaffected and passes.
9. `docs/match.md`, `docs/bots.md` (registry section), `docs/architecture.md` (module map) and
   `README.md` are updated to describe the headless match, the registry and the arena.
10. `main.exe --arena NegamaxV1 RandomBot --games 3 --watch` opens the renderer window, draws each
    move with the configured delay (no 2 s start pause, no 10 s end pause), prints the per-game
    headers/results and writes the same summary fields as the headless run (`--no-record` avoids
    touching the CSV while testing).
11. Closing the window during a watched run lets the remaining games finish headless, records the
    result and exits `0` (CR-9).
12. `main.exe --arena NegamaxV1 NegamaxV1 --games 8 --threads 4 --no-record` and the same command
    with `--threads 1` give identical aggregates (CR-7); with a clocked bot the run is measurably
    faster wall-clock and still satisfies `a_wins + b_wins + draws == games`.
13. `main.exe --arena NegamaxV1 RandomBot --games 2 --watch --threads 4` prints the mode error and
    exits non-zero; `--threads 0` resolves to the hardware concurrency (>= 1).
14. With no time flags, `main.exe --arena NegamaxV1 RandomBot --games 1 --verbose` reports a
    per-player clock of `60000` ms (`@ 1m+0s`) in the summary and writes `time_ms = 60000`,
    `increment_ms = 0` into the CSV row.
15. A player who exceeds their clock loses on time: `main.exe --arena NegamaxV1 RandomBot --games 1
    --time-ms 50 --think-ms 1000 --verbose` ends with `Timeout` and the opponent is credited the
    win; `--time-ms 0` never produces `Timeout`; `--increment-ms 1000` is added after every
    completed move (visible by the game not timing out with a tiny initial time and large
    increment).
16. `main.exe --arena IterativeDeepeningV2 IterativeDeepeningV2 --games 2 --verbose` under the
    default 1-minute clock finishes without any `Timeout` (CR-11).

---

## 6. Risks and pitfalls

| Risk | Why it matters here | Mitigation |
| --- | --- | --- |
| **Stateful bots reused across games** | `IterativeDeepeningV2::total_time_ms` is cumulative and `Match` deletes its bots; a bot created once would also be deleted after game 1 | Create two fresh bots and a fresh `Match` per game (CR-3); never keep a `Bot*` across games |
| **`Match` member initialisers assume rendering** | `Board board = Board(START_FEN, true)` and the constructor body are hard-wired; `play()` sleeps 12 s and prints when rendering | Route every `render`-dependent action through the flag; move the two trailing `cout` lines under `render` |
| **Deterministic double games** | Same bots + same FEN = identical game; N games would be N copies | Alternate colours and cycle the opening list (FR-7/FR-8); document that `--fen` produces repeat games for deterministic bots |
| **Existing console output changes** | `main.exe` behaviour must stay identical (CR-2) | Keep `play()` as the default rendered path; only headless mode is silent |
| **`IterativeDeepeningV2` is slow** | ~2 s per move and up to 100 plies per game → up to ~3 min per game | Acceptance tests use `RandomBot`/`NegamaxV1`; `--think-ms` (FR-13) makes ladder matches fast; `--ply-cap` bounds any game |
| **CSV corruption** | A crash mid-write or two managers writing at once would interleave rows | Write the row in one `ofstream` append, flushed and closed after the run completes; document "do not run two arenas against the same file concurrently" |
| **Opening FENs with missing kings / illegal positions** | `Board` accepts arbitrary FENs; a bogus opening would break move generation assumptions | Validate each opening FEN by constructing a `Board` and checking `has_legal_moves()` (or at least both kings exist) at load; reject the file with an error |
| **Score percentage rounding / sign** | "wins" must be from bot A's perspective in bot-A/bot-B notation, and from White's in the split columns | Compute all aggregates from `MatchResult` in one place (`MatchManager::run`) and assert the invariants of CR-1 in a smoke test |
| **`core/` depending on concrete bots** | Violates the layering rule behind `Bot` | Registry lives in `bots/`; `MatchManager` takes `BotCreator` callables (EC-1) |
| **SFML in worker threads** | SFML windows must be created and pumped on one thread; a `Renderer` member in every `Match` would construct `sf::RenderWindow`/`sf::Texture` in parallel workers even when headless | Lazy `std::unique_ptr<Renderer>` created only when `render` is true (EC-6); `--watch` forces sequential play (FR-18) |
| **`rand()` is not thread-safe / shared** | `RandomBot` uses the C library `rand()` seeded once per process; two parallel random games would race and interleave the RNG stream | Replace with a per-instance `std::mt19937` seeded from `std::random_device` (FR-17); keep the default behaviour random |
| **Data races on results / output** | Workers writing a growing results vector or printing concurrently corrupts results or scrambles console output | Preallocate `outcomes` by game index (one writer per slot, no reallocation), fold on the main thread in index order, protect console output with a mutex (FR-16, CR-8) |
| **Clocked bots are not reproducible across thread counts** | `IterativeDeepeningV2`/ladder bots stop at wall-clock budgets; parallel scheduling changes the number of iterations that complete, so games can differ from a sequential run | Documented in CR-7: only deterministic clock-independent bots must match exactly; clocked matches use equal `--think-ms` and the ≥ 60 % ladder threshold |
| **Parallel memory use** | Each bot instance may own a large table (e.g. the V7 transposition table ~1M entries), and N threads = 2N bot instances | Size bot tables conservatively in the constructor; cap `--threads` at the hardware concurrency; keep the default 1 |
| **Window closed mid-run** | The legacy `Match` ignores a closed window and keeps drawing/sleeping, which would hang or waste time in an arena run | Check `Renderer::is_open()` after `poll_events()` and drop to headless for the rest of the run (FR-15) |
| **Bots that ignore the clock forfeit** | With the default 1-minute-per-player clock, a bot that thinks longer than its remaining time loses on time, which looks like a strength result but is a clock bug | `IterativeDeepeningV2` and every ladder bot override `set_time_control` and clamp their budget to the remaining clock (FR-20); `RandomBot`/`NegamaxV1` are fast enough; check arena `--verbose` output for `Timeout` (CR-11) |
| **Double-counting the clock in a bot** | `IterativeDeepeningV2` already keeps its own cumulative `total_time_ms` budget; adding the Match clock on top could subtract time twice or ignore the real remaining time | When a clock is provided, drive the per-move budget from `remaining_ms` (`min(remaining_ms / 25, remaining_ms)`) and stop relying on the internal cumulative budget; keep the old behaviour when `set_time_control` was never called |
| **Clock measurement precision and overhead** | Reading `high_resolution_clock` around every `get_move` is negligible, but a coarse clock or sleeping during a move would mis-charge time | Measure only around `get_move` with `high_resolution_clock`; keep display delays outside the measured region (§4.6); a `Timeout` needs `remaining <= 0`, not a borderline millisecond |
| **Flag vs checkmate order** | Standard chess lets a move that delivers mate stand if the flag drops after it; getting the order wrong changes results | Defined order in FR-19/§4.1: apply move → checkmate → clock check → draw rules. Test with a mate-in-1 position and a tiny `--time-ms` |
| **Time pressure breaks parallel determinism** | The clock is wall time; with more threads than cores a bot may search slower and lose on time in a parallel run but not sequentially | Document that `--threads` is capped at hardware concurrency; use `--time-ms 0` or a large clock when running heavy parallel comparisons; CR-7 only requires identical results for clock-independent bots |

---

## 7. Related documents

- [`match-manager-plan.md`](match-manager-plan.md) — phases, tasks, verification and estimates for this spec.
- [`bot-ladder-spec.md`](bot-ladder-spec.md) — the bot versions this manager measures.
- [`match.md`](match.md) — the game loop, draw rules and ownership rules the manager builds on.
- [`bots.md`](bots.md) — the `Bot` interface and how to add a bot.
- [`architecture.md`](architecture.md) — module responsibilities and dependencies.
- [`contributing.md`](contributing.md) — conventions and the pre-commit checklist.




