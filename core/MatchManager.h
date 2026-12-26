/**
 * @file MatchManager.h
 * @brief Headless batch runner: plays N games between two named bots and records the result.
 *
 * See docs/match-manager.md and docs/match-manager-spec.md for the full design.
 */
#ifndef MATCHMANAGER_H
#define MATCHMANAGER_H
#include <string>
#include "../bots/BotRegistry.h"

using namespace std;

/**
 * @brief Options for one arena run.
 */
struct ArenaOptions {
    int games = 10;                 ///< Number of games to play (>= 1)
    int time_ms = 60000;            ///< Per-player clock in ms (default 1 minute); 0 = no clock
    int increment_ms = 0;           ///< Per-move increment added after each completed move
    int think_time_ms = 0;          ///< Optional per-move cap; 0 = each bot's default / the clock
    int ply_cap = 512;              ///< Maximum plies per game; 0 = no cap
    string openings_file;           ///< Empty -> built-in opening list
    string start_fen;               ///< Non-empty -> every game from this FEN
    string book_file;               ///< Polyglot .bin file or directory of books; empty -> auto books/
    int book_plies = 20;            ///< Max plies played from the opening book; 0 = until out of book
    bool verbose = false;           ///< Print one line per game
    bool watch = false;             ///< Render each game live (forces threads = 1)
    int move_delay_ms = 100;        ///< Watch pacing after each rendered move
    int end_delay_ms = 1500;        ///< Watch pause on the final position between games
    int threads = 1;                ///< Parallel games; 0 = std::thread::hardware_concurrency()
};

/**
 * @brief Aggregated result of one arena run (also the shape of a results-file row).
 */
struct MatchReport {
    string bot_a;                   ///< Name of the first bot (A)
    string bot_b;                   ///< Name of the second bot (B)
    int games = 0;                  ///< Games played
    int a_wins = 0;                 ///< Games won by bot A
    int b_wins = 0;                 ///< Games won by bot B
    int draws = 0;                  ///< Drawn games
    int a_white_wins = 0;           ///< Bot A wins playing White
    int a_white_losses = 0;         ///< Bot A losses playing White
    int a_black_wins = 0;           ///< Bot A wins playing Black
    int a_black_losses = 0;         ///< Bot A losses playing Black
    int time_ms = 60000;            ///< Per-player clock used for the run
    int increment_ms = 0;           ///< Per-move increment used for the run
    long long elapsed_ms = 0;       ///< Wall-clock duration of the run
};

/**
 * @brief Plays batches of headless games between two bots and aggregates the results.
 *
 * The manager stores the two bot names and their factories by value and never keeps a `Bot*`
 * across games: every game constructs a fresh `Match` (which owns and deletes two fresh bots),
 * so no mutable state leaks between games.
 */
class MatchManager {
    private:
        /** @brief Name of the first bot (A). */
        string bot_a_name;

        /** @brief Name of the second bot (B). */
        string bot_b_name;

        /** @brief Factory for bot A. */
        BotCreator a_creator;

        /** @brief Factory for bot B. */
        BotCreator b_creator;

    public:
        /**
         * @brief Creates a manager for one bot pairing.
         *
         * @param bot_a_name Name of the first bot (A), used in reports and the results file.
         * @param a_creator Factory that creates a fresh bot A instance.
         * @param bot_b_name Name of the second bot (B).
         * @param b_creator Factory that creates a fresh bot B instance.
        */
        MatchManager(string bot_a_name, BotCreator a_creator,
                     string bot_b_name, BotCreator b_creator);

        /**
         * @brief Plays all games described by @p options and returns the aggregate.
         *
         * Games alternate colours and cycle through the opening list (each opening is played
         * twice, once with each colour assignment). With `options.watch` the games run
         * sequentially in the renderer window; with `options.threads > 1` they run on worker
         * threads headlessly and the outcomes are folded in game-index order.
         *
         * @param options Run configuration.
         * @return Aggregate report (games, wins, draws, colour split, elapsed time).
         * @throws std::runtime_error when an opening FEN is invalid.
        */
        MatchReport run(const ArenaOptions& options);
};

/**
 * @brief Formats a time control as `XmYs+Zs`, e.g. 60000 ms and 0 increment -> `1m+0s`.
 *
 * @param time_ms Per-player initial time in milliseconds.
 * @param increment_ms Per-move increment in milliseconds.
 * @return Short human-readable time control.
*/
string format_time_control(int time_ms, int increment_ms);

/**
 * @brief Prints the console summary of an arena run (FR-12).
 *
 * @param report Aggregate report to print.
*/
void print_summary(const MatchReport& report);

/**
 * @brief Appends one CSV row for @p report to the results file.
 *
 * Creates the parent directory and the file (with a header row) when missing, writes the row
 * and flushes/closes the file before returning. If the file cannot be opened the row is printed
 * to stdout as a fallback instead of throwing.
 *
 * @param results_file Path to the results CSV file.
 * @param report Aggregate report to record.
*/
void append_result(const string& results_file, const MatchReport& report);

/**
 * @brief Reads the results file and prints per-run, head-to-head and per-bot tables.
 *
 * A missing file prints `no records yet`. Malformed rows are skipped with one warning each;
 * rows without the `time_ms` / `increment_ms` columns are treated as `0`.
 *
 * @param results_file Path to the results CSV file.
 * @param bot_filter When non-empty, only rows involving this bot are included.
*/
void print_records(const string& results_file, const string& bot_filter);

#endif
