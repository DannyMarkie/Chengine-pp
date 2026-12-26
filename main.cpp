/**
 * @file main.cpp
 * @brief Entry point: legacy rendered game, bot list, arena runner and records display.
 *
 * With no arguments the engine plays the legacy rendered game (RandomBot vs
 * IterativeDeepeningV2). The arena flags play headless batch matches between two named bots and
 * append the result to a CSV file; `--show-records` displays the recorded history.
 */
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <thread>
#include "core/Board.h"
#include "core/Match.h"
#include "core/MatchManager.h"
#include "bots/RandomBot.h"
#include "bots/IterativeDeepeningV2.h"
#include "bots/BotRegistry.h"

using namespace std;

namespace {

// Prints the command-line usage table.
void print_usage() {
    cout << "Usage:" << endl;
    cout << "  main.exe                                 Play the legacy rendered game" << endl;
    cout << "  main.exe --list-bots                     List the registered bots" << endl;
    cout << "  main.exe --arena BotA BotB [options]     Play headless games and record the result" << endl;
    cout << "  main.exe --show-records [--bot NAME]     Show the recorded results" << endl;
    cout << "Arena options:" << endl;
    cout << "  --games N            Number of games (default 10, >= 1)" << endl;
    cout << "  --time-ms N          Per-player clock in ms (default 60000 = 1 minute; 0 = no clock)" << endl;
    cout << "  --increment-ms N     Per-move increment in ms (default 0)" << endl;
    cout << "  --think-ms N         Per-move think cap passed to bots (default 0)" << endl;
    cout << "  --ply-cap N          Max plies per game (default 512; 0 = no cap)" << endl;
    cout << "  --openings FILE      Read opening FENs from FILE (one per line, # comments)" << endl;
    cout << "  --book PATH          Polyglot .bin book file or directory of .bin books" << endl;
    cout << "                       (default: books/ directory if it has any .bin files)" << endl;
    cout << "  --book-plies N       Max plies played from the opening book (default 20; 0 = until out of book)" << endl;
    cout << "  --fen FEN            Play every game from one FEN" << endl;
    cout << "  --results-file PATH  Results CSV path (default results/arena_results.csv)" << endl;
    cout << "  --no-record          Do not append a row to the results file" << endl;
    cout << "  --verbose            Print one line per game" << endl;
    cout << "  --watch              Render each game live (forces --threads 1)" << endl;
    cout << "  --move-delay-ms N    Watch pacing after each rendered move (default 100)" << endl;
    cout << "  --end-delay-ms N     Watch pause on the final position (default 1500)" << endl;
    cout << "  --threads N          Parallel games (default 1; 0 = hardware concurrency)" << endl;
    cout << "  --bot NAME           With --show-records: filter to one bot" << endl;
    cout << "  --help               Show this help" << endl;
}

// Strict integer parsing: the whole string must be a valid int.
bool parse_int(const string& text, int& value) {
    if (text.empty()) return false;
    try {
        size_t position = 0;
        int parsed = stoi(text, &position);
        if (position != text.size()) return false;
        value = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

// Joins names with commas for error messages.
string join_names(const vector<string>& names) {
    ostringstream out;
    for (size_t i = 0; i < names.size(); i++) {
        if (i > 0) out << ", ";
        out << names[i];
    }
    return out.str();
}

} // namespace

int main(int argc, char** argv) {
    // No arguments: the legacy rendered RandomBot vs IterativeDeepeningV2 game, unchanged.
    if (argc <= 1) {
        Match match(new RandomBot(), new IterativeDeepeningV2());
        match.play();
        return 0;
    }

    BotRegistry registry = BotRegistry::make_default();
    ArenaOptions options;
    bool arena = false;
    bool list_bots = false;
    bool show_records = false;
    bool help = false;
    bool no_record = false;
    string bot_a;
    string bot_b;
    string bot_filter;
    string results_file = "results/arena_results.csv";

    auto usage_error = [&](const string& message) {
        cout << "error: " << message << endl;
        print_usage();
        return 1;
    };

    for (int i = 1; i < argc; i++) {
        string arg = argv[i];
        if (arg == "--arena") {
            if (i + 2 >= argc) return usage_error("--arena needs two bot names");
            arena = true;
            bot_a = argv[++i];
            bot_b = argv[++i];
        } else if (arg == "--list-bots") {
            list_bots = true;
        } else if (arg == "--show-records") {
            show_records = true;
        } else if (arg == "--help" || arg == "-h") {
            help = true;
        } else if (arg == "--no-record") {
            no_record = true;
        } else if (arg == "--verbose") {
            options.verbose = true;
        } else if (arg == "--watch") {
            options.watch = true;
        } else if (arg == "--openings" || arg == "--fen" || arg == "--results-file" || arg == "--bot" ||
                   arg == "--book") {
            if (i + 1 >= argc) return usage_error(arg + " needs a value");
            string value = argv[++i];
            if (arg == "--openings") options.openings_file = value;
            else if (arg == "--fen") options.start_fen = value;
            else if (arg == "--results-file") results_file = value;
            else if (arg == "--book") options.book_file = value;
            else bot_filter = value;
        } else if (arg == "--games" || arg == "--time-ms" || arg == "--increment-ms" ||
                   arg == "--think-ms" || arg == "--ply-cap" || arg == "--move-delay-ms" ||
                   arg == "--end-delay-ms" || arg == "--threads" || arg == "--book-plies") {
            if (i + 1 >= argc) return usage_error(arg + " needs a value");
            string value = argv[++i];
            int number = 0;
            if (!parse_int(value, number)) return usage_error("invalid integer for " + arg + ": '" + value + "'");
            if (arg == "--games") options.games = number;
            else if (arg == "--time-ms") options.time_ms = number;
            else if (arg == "--increment-ms") options.increment_ms = number;
            else if (arg == "--think-ms") options.think_time_ms = number;
            else if (arg == "--ply-cap") options.ply_cap = number;
            else if (arg == "--move-delay-ms") options.move_delay_ms = number;
            else if (arg == "--end-delay-ms") options.end_delay_ms = number;
            else if (arg == "--book-plies") options.book_plies = number;
            else options.threads = number;
        } else {
            return usage_error("unknown option '" + arg + "'");
        }
    }

    if (help) {
        print_usage();
        return 0;
    }
    if (list_bots) {
        for (const string& name : registry.names()) {
            cout << name << endl;
        }
        return 0;
    }
    if (show_records) {
        print_records(results_file, bot_filter);
        return 0;
    }
    if (!arena) {
        return usage_error("no mode selected (use --arena BotA BotB or --help)");
    }

    if (options.games < 1) return usage_error("--games must be >= 1");
    if (options.time_ms < 0) return usage_error("--time-ms must be >= 0");
    if (options.increment_ms < 0) return usage_error("--increment-ms must be >= 0");
    if (options.think_time_ms < 0) return usage_error("--think-ms must be >= 0");
    if (options.ply_cap < 0) return usage_error("--ply-cap must be >= 0");
    if (options.move_delay_ms < 0) return usage_error("--move-delay-ms must be >= 0");
    if (options.end_delay_ms < 0) return usage_error("--end-delay-ms must be >= 0");
    if (options.book_plies < 0) return usage_error("--book-plies must be >= 0");
    if (options.threads < 0) return usage_error("--threads must be >= 0");

    int resolved_threads = options.threads;
    if (resolved_threads == 0) {
        resolved_threads = (int)std::thread::hardware_concurrency();
    }
    if (resolved_threads < 1) resolved_threads = 1;
    if (options.watch && resolved_threads > 1) {
        return usage_error("--watch cannot be combined with --threads > 1");
    }

    vector<string> valid_names = registry.names();
    if (!registry.contains(bot_a)) {
        cout << "unknown bot '" << bot_a << "'; valid bots: " << join_names(valid_names) << endl;
        return 1;
    }
    if (!registry.contains(bot_b)) {
        cout << "unknown bot '" << bot_b << "'; valid bots: " << join_names(valid_names) << endl;
        return 1;
    }

    // The factories copy the registry (read-only after construction) so they are safe to call
    // from parallel workers.
    BotCreator a_creator = [registry, bot_a](int think_time_ms) {
        return registry.create(bot_a, think_time_ms);
    };
    BotCreator b_creator = [registry, bot_b](int think_time_ms) {
        return registry.create(bot_b, think_time_ms);
    };

    MatchManager manager(bot_a, a_creator, bot_b, b_creator);
    MatchReport report;
    try {
        report = manager.run(options);
    } catch (const std::exception& error) {
        cout << "error: " << error.what() << endl;
        return 1;
    }

    print_summary(report);
    if (!no_record) {
        append_result(results_file, report);
    }
    return 0;
}
