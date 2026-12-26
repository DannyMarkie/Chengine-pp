/**
 * @file MatchManager.cpp
 * @brief Implementation of @ref MatchManager, the results CSV and the records display.
 *
 * See docs/match-manager.md for usage and docs/match-manager-spec.md for the design.
 */

#include "MatchManager.h"
#include "Match.h"
#include "OpeningBook.h"
#include "Renderer.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {

// Built-in opening list (FR-8): six short openings after four plies, each stored as a FEN with
// Black to move.
const vector<string>& builtin_openings() {
    static const vector<string> openings = {
        "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 0 3", // 1. e4 e5 2. Nf3 Nc6
        "rnbqkbnr/pp2pppp/3p4/2p5/4P3/5N2/PPPP1PPP/RNBQKB1R b KQkq - 0 3", // 1. e4 c5 2. Nf3 d6
        "rnbqkbnr/ppp2ppp/4p3/3p4/2PP4/8/PP2PPPP/RNBQKBNR b KQkq - 0 3",  // 1. d4 d5 2. c4 e6
        "rnbqkb1r/pppppp1p/5np1/8/2PP4/8/PP2PPPP/RNBQKBNR b KQkq - 0 3",  // 1. d4 Nf6 2. c4 g6
        "rnbqkb1r/pppp1ppp/5n2/4p3/2P5/2N5/P2PPPPP/R1BQKBNR b KQkq - 0 3", // 1. c4 e5 2. Nc3 Nf6
        "rnbqkb1r/ppp1pppp/5n2/3p4/8/5NP1/PPPPPP1P/RNBQKB1R b KQkq - 0 3"  // 1. Nf3 d5 2. g3 Nf6
    };
    return openings;
}

// Validates a FEN before it is handed to Board(): basic shape checks first (so garbage cannot
// index out of bounds inside load_fen), then a Board construction, a king check and a legal-move
// check for the side to move.
bool validate_fen(const string& fen, string& error) {
    stringstream ss(fen);
    string placement, turn, castling, ep;
    if (!(ss >> placement >> turn)) {
        error = "FEN needs at least a placement and a side to move";
        return false;
    }
    if (!(ss >> castling)) castling = "-";
    if (!(ss >> ep)) ep = "-";
    if (turn != "w" && turn != "b") {
        error = "side to move must be 'w' or 'b'";
        return false;
    }
    vector<string> ranks;
    string current;
    for (char c : placement) {
        if (c == '/') {
            ranks.push_back(current);
            current.clear();
        } else {
            current += c;
        }
    }
    ranks.push_back(current);
    if (ranks.size() != 8) {
        error = "placement must contain 8 ranks";
        return false;
    }
    const string piece_symbols = "pnbrqkPNBRQK";
    for (const string& rank : ranks) {
        int files = 0;
        for (char c : rank) {
            if (c >= '1' && c <= '8') {
                files += c - '0';
            } else if (piece_symbols.find(c) != string::npos) {
                files++;
            } else {
                error = "invalid piece symbol";
                return false;
            }
        }
        if (files != 8) {
            error = "a rank does not sum to 8 squares";
            return false;
        }
    }
    for (char c : castling) {
        if (string("KQkq-").find(c) == string::npos) {
            error = "invalid castling field";
            return false;
        }
    }
    if (ep != "-" && !(ep.size() == 2 && ep[0] >= 'a' && ep[0] <= 'h' && ep[1] >= '1' && ep[1] <= '8')) {
        error = "invalid en passant square";
        return false;
    }
    Board board(fen, false);
    if (board.get_king_square(WHITE) < 0 || board.get_king_square(BLACK) < 0) {
        error = "both kings must be present";
        return false;
    }
    if (!board.has_legal_moves()) {
        error = "side to move has no legal move";
        return false;
    }
    return true;
}

// Resolved opening source for one run: opening FENs (built-in, --openings or --fen) or a Polyglot
// opening book played from START_FEN (--book, or a books/ directory that contains .bin files).
struct OpeningSource {
    vector<string> openings;   ///< Starting positions (one FEN per entry)
    OpeningBook book;          ///< Polyglot book; empty when FENs are used
    bool use_book = false;     ///< True when @ref book supplies the opening moves
};

// True when @p path is a directory containing at least one .bin file (the books/ auto-detect).
bool directory_has_bin(const string& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(path, ec)) return false;
    for (const fs::directory_entry& entry : fs::directory_iterator(path, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".bin") return true;
    }
    return false;
}

// Resolves the opening source: --fen wins over --openings, which wins over --book. When none of
// them is given, a `books/` directory containing .bin files is used if present, otherwise the
// built-in FEN list.
OpeningSource load_opening_source(const ArenaOptions& options) {
    OpeningSource source;
    if (!options.start_fen.empty()) {
        string error;
        if (!validate_fen(options.start_fen, error)) {
            throw runtime_error("invalid --fen '" + options.start_fen + "': " + error);
        }
        source.openings = { options.start_fen };
        return source;
    }
    if (!options.openings_file.empty()) {
        ifstream input(options.openings_file);
        if (!input.is_open()) {
            throw runtime_error("cannot open openings file '" + options.openings_file + "'");
        }
        string line;
        int line_number = 0;
        while (getline(input, line)) {
            line_number++;
            size_t first = line.find_first_not_of(" \t\r\n");
            if (first == string::npos) continue;
            size_t last = line.find_last_not_of(" \t\r\n");
            string trimmed = line.substr(first, last - first + 1);
            if (trimmed.empty() || trimmed[0] == '#') continue;
            string error;
            if (!validate_fen(trimmed, error)) {
                throw runtime_error("invalid opening in '" + options.openings_file + "' line " +
                                    to_string(line_number) + ": '" + trimmed + "' (" + error + ")");
            }
            source.openings.push_back(trimmed);
        }
        if (source.openings.empty()) {
            throw runtime_error("openings file '" + options.openings_file + "' contains no openings");
        }
        return source;
    }
    string book_path = options.book_file;
    if (book_path.empty() && directory_has_bin("books")) {
        book_path = "books";
    }
    if (!book_path.empty()) {
        source.book.load_path(book_path);   // throws std::runtime_error on a bad book
        source.use_book = true;
        source.openings = { START_FEN };
        return source;
    }
    source.openings = builtin_openings();
    for (const string& fen : source.openings) {
        string error;
        if (!validate_fen(fen, error)) {
            throw runtime_error("built-in opening is invalid: '" + fen + "' (" + error + ")");
        }
    }
    return source;
}

// Human-readable termination reason used in verbose and watch result lines.
string reason_name(MatchResultReason reason) {
    switch (reason) {
        case MatchResultReason::Checkmate: return "Checkmate";
        case MatchResultReason::Stalemate: return "Stalemate";
        case MatchResultReason::FiftyMove: return "FiftyMove";
        case MatchResultReason::Threefold: return "Threefold";
        case MatchResultReason::NoLegalMove: return "NoLegalMove";
        case MatchResultReason::Timeout: return "Timeout";
        case MatchResultReason::PlyCap: return "PlyCap";
    }
    return "Unknown";
}

// Winner colour for a result line (0 = draw).
string result_colour(int winner) {
    if (winner == WHITE) return "WHITE";
    if (winner == BLACK) return "BLACK";
    return "DRAW";
}

// Outcome of one game; indexed by game number in parallel runs.
struct GameOutcome {
    bool a_is_white = true;   ///< Colour assignment of this game
    int opening_index = 0;    ///< Index into the resolved opening list
    MatchResult result;       ///< Winner, reason, plies
    bool window_closed = false; ///< The watched window was closed during this game
};

// Plays game number g (0-based): resolves the opening and colours from g alone (so the result is
// independent of scheduling), creates two fresh bots, runs a fresh Match and returns the outcome.
// @p live_stats (nullptr in headless runs) supplies the spectator sidebar with the bot names and
// the win/draw totals accumulated before this game.
GameOutcome play_one_game(int g, const ArenaOptions& options, const OpeningSource& source,
                          const BotCreator& a_creator, const BotCreator& b_creator, bool watch,
                          const MatchReport* live_stats, Renderer* shared_renderer) {
    GameOutcome outcome;
    outcome.a_is_white = (g % 2 == 0);
    outcome.opening_index = (int)((g / 2) % (int)source.openings.size());

    Bot* white = (outcome.a_is_white ? a_creator : b_creator)(options.think_time_ms);
    Bot* black = (outcome.a_is_white ? b_creator : a_creator)(options.think_time_ms);

    MatchOptions match_options;
    match_options.start_fen = source.openings[outcome.opening_index];
    match_options.max_plies = options.ply_cap;
    match_options.initial_time_ms = options.time_ms;
    match_options.increment_ms = options.increment_ms;
    if (source.use_book) {
        match_options.opening_book = &source.book;
        match_options.book_max_plies = options.book_plies;
        // Deterministic per-game seed: game g always follows the same book line, so parallel
        // runs (--threads) stay reproducible and consecutive games differ.
        match_options.book_seed = 0x9e3779b97f4a7c15ULL * (uint64_t)(g + 1);
    }
    if (watch) {
        match_options.render = true;
        match_options.start_delay_ms = 0;
        match_options.move_delay_ms = options.move_delay_ms;
        match_options.end_delay_ms = options.end_delay_ms;
        match_options.show_spectator = true;
        match_options.shared_renderer = shared_renderer;
        match_options.bot_a_name = live_stats ? live_stats->bot_a : string();
        match_options.bot_b_name = live_stats ? live_stats->bot_b : string();
        match_options.a_wins = live_stats ? live_stats->a_wins : 0;
        match_options.draws = live_stats ? live_stats->draws : 0;
        match_options.b_wins = live_stats ? live_stats->b_wins : 0;
        match_options.bot_a_is_white = outcome.a_is_white;
        match_options.game_number = g + 1;
        match_options.total_games = options.games;
    } else {
        match_options.render = false;
        match_options.start_delay_ms = 0;
        match_options.move_delay_ms = 0;
        match_options.end_delay_ms = 0;
    }

    Match match(white, black, match_options);
    outcome.result = match.play_game();
    outcome.window_closed = match.render_closed();
    return outcome;
}

// Credits one game's result to bot A / bot B and the colour-split counters.
void credit(MatchReport& report, const GameOutcome& outcome) {
    report.games++;
    int winner = outcome.result.winner;
    if (winner == 0) {
        report.draws++;
        return;
    }
    if (outcome.a_is_white) {
        if (winner == WHITE) {
            report.a_wins++;
            report.a_white_wins++;
        } else {
            report.b_wins++;
            report.a_white_losses++;
        }
    } else {
        if (winner == BLACK) {
            report.a_wins++;
            report.a_black_wins++;
        } else {
            report.b_wins++;
            report.a_black_losses++;
        }
    }
}

// One verbose line per game.
string game_line(int g, int total, const GameOutcome& outcome, const string& bot_a, const string& bot_b) {
    string white = outcome.a_is_white ? bot_a : bot_b;
    string black = outcome.a_is_white ? bot_b : bot_a;
    ostringstream line;
    line << "game " << (g + 1) << "/" << total
         << "  opening " << outcome.opening_index
         << "  White=" << white << " Black=" << black
         << "  result=" << result_colour(outcome.result.winner)
         << " (" << reason_name(outcome.result.reason) << ")"
         << "  plies=" << outcome.result.plies;
    return line.str();
}

} // namespace

MatchManager::MatchManager(string bot_a_name, BotCreator a_creator,
                           string bot_b_name, BotCreator b_creator)
    : bot_a_name(bot_a_name), bot_b_name(bot_b_name),
      a_creator(a_creator), b_creator(b_creator) {
}

MatchReport MatchManager::run(const ArenaOptions& options) {
    auto run_start = chrono::high_resolution_clock::now();
    OpeningSource source = load_opening_source(options);

    MatchReport report;
    report.bot_a = this->bot_a_name;
    report.bot_b = this->bot_b_name;
    report.time_ms = options.time_ms;
    report.increment_ms = options.increment_ms;

    if (source.use_book && (options.verbose || options.watch)) {
        cout << "opening book: " << source.book.source() << " (" << source.book.entry_count()
             << " entries)";
        if (options.book_plies > 0) cout << ", first " << options.book_plies << " plies";
        else cout << ", until out of book";
        cout << endl;
    }

    int threads = options.threads;
    if (threads == 0) {
        threads = (int)std::thread::hardware_concurrency();
    }
    if (threads < 1) threads = 1;
    if (threads > options.games) threads = options.games;

    if (options.watch) {
        // Spectator mode: sequential games rendered on the main thread in one reused window.
        // Once the user closes the window, the remaining games run headless (FR-15/CR-9).
        Renderer spectator_renderer;
        bool window_closed = false;
        for (int g = 0; g < options.games; g++) {
            bool watch_game = !window_closed;
            bool a_is_white = (g % 2 == 0);
            int opening_index = (int)((g / 2) % (int)source.openings.size());
            string white = a_is_white ? this->bot_a_name : this->bot_b_name;
            string black = a_is_white ? this->bot_b_name : this->bot_a_name;
            if (watch_game) {
                cout << "game " << (g + 1) << "/" << options.games
                     << "  White=" << white << "  Black=" << black
                     << (source.use_book ? string("  book") : "  opening " + to_string(opening_index))
                     << endl;
            }
            GameOutcome outcome = play_one_game(g, options, source,
                                                this->a_creator, this->b_creator, watch_game,
                                                &report, watch_game ? &spectator_renderer : nullptr);
            credit(report, outcome);
            if (watch_game) {
                cout << "game " << (g + 1) << "/" << options.games
                     << "  result=" << result_colour(outcome.result.winner)
                     << " (" << reason_name(outcome.result.reason) << ")"
                     << "  plies=" << outcome.result.plies << endl;
            } else if (options.verbose) {
                cout << game_line(g, options.games, outcome, this->bot_a_name, this->bot_b_name) << endl;
            }
            if (outcome.window_closed) window_closed = true;
        }
    } else if (threads <= 1) {
        // Sequential headless run.
        for (int g = 0; g < options.games; g++) {
            GameOutcome outcome = play_one_game(g, options, source,
                                                this->a_creator, this->b_creator, false, nullptr,
                                                nullptr);
            credit(report, outcome);
            if (options.verbose) {
                cout << game_line(g, options.games, outcome, this->bot_a_name, this->bot_b_name) << endl;
            }
        }
    } else {
        // Parallel headless run: workers pull game indices from an atomic counter and each one
        // writes its own slot in the preallocated outcomes vector. The fold happens in index
        // order on the main thread, so the aggregate does not depend on scheduling (CR-7/CR-8).
        vector<GameOutcome> outcomes(options.games);
        std::atomic<int> next_game{0};
        std::mutex output_mutex;
        auto worker = [&]() {
            while (true) {
                int g = next_game.fetch_add(1);
                if (g >= options.games) break;
                GameOutcome outcome = play_one_game(g, options, source,
                                                    this->a_creator, this->b_creator, false, nullptr,
                                                    nullptr);
                outcomes[g] = outcome;
                if (options.verbose) {
                    std::lock_guard<std::mutex> lock(output_mutex);
                    cout << game_line(g, options.games, outcome, this->bot_a_name, this->bot_b_name) << endl;
                }
            }
        };
        vector<std::thread> workers;
        workers.reserve(threads);
        for (int t = 0; t < threads; t++) {
            workers.emplace_back(worker);
        }
        for (std::thread& worker_thread : workers) {
            worker_thread.join();
        }
        for (int g = 0; g < options.games; g++) {
            credit(report, outcomes[g]);
        }
    }

    auto run_end = chrono::high_resolution_clock::now();
    report.elapsed_ms = chrono::duration_cast<chrono::milliseconds>(run_end - run_start).count();
    return report;
}

// Formats a time control as e.g. 60000 ms + 0 -> "1m+0s".
string format_time_control(int time_ms, int increment_ms) {
    int minutes = time_ms / 60000;
    int seconds = (time_ms % 60000) / 1000;
    ostringstream oss;
    if (minutes > 0) oss << minutes << "m";
    if (seconds > 0 || minutes == 0) oss << seconds << "s";
    oss << "+" << (increment_ms / 1000) << "s";
    return oss.str();
}

// Prints the FR-12 console summary line for an arena run.
void print_summary(const MatchReport& report) {
    double score = 0.0;
    if (report.games > 0) {
        score = (report.a_wins + report.draws / 2.0) / report.games * 100.0;
    }
    ostringstream line;
    line << report.bot_a << " vs " << report.bot_b << ": " << report.games << " games @ "
         << format_time_control(report.time_ms, report.increment_ms)
         << "  A +" << report.a_wins << "  B +" << report.b_wins << "  =" << report.draws
         << "  (" << fixed << setprecision(1) << score << "%)"
         << "  white(A) " << report.a_white_wins << "W/" << report.a_white_losses << "L"
         << "  black(A) " << report.a_black_wins << "W/" << report.a_black_losses << "L"
         << "  elapsed " << fixed << setprecision(1) << (report.elapsed_ms / 1000.0) << "s";
    cout << line.str() << endl;
}

// Local timestamp in the CSV format YYYY-MM-DDTHH:MM:SS.
static string timestamp_now() {
    std::time_t now = std::time(nullptr);
    std::tm local_time;
#ifdef _WIN32
    localtime_s(&local_time, &now);
#else
    local_time = *std::localtime(&now);
#endif
    ostringstream oss;
    oss << put_time(&local_time, "%Y-%m-%dT%H:%M:%S");
    return oss.str();
}

// Appends one result row to the CSV file, creating the directory and the header when needed.
void append_result(const string& results_file, const MatchReport& report) {
    namespace fs = std::filesystem;
    const string header =
        "timestamp,bot_a,bot_b,games,a_wins,b_wins,draws,a_white_wins,a_white_losses,"
        "a_black_wins,a_black_losses,time_ms,increment_ms,elapsed_ms";
    ostringstream row;
    row << timestamp_now() << ',' << report.bot_a << ',' << report.bot_b << ','
        << report.games << ',' << report.a_wins << ',' << report.b_wins << ',' << report.draws << ','
        << report.a_white_wins << ',' << report.a_white_losses << ','
        << report.a_black_wins << ',' << report.a_black_losses << ','
        << report.time_ms << ',' << report.increment_ms << ',' << report.elapsed_ms;

    fs::path path(results_file);
    if (path.has_parent_path() && !path.parent_path().empty()) {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
    }
    bool need_header = true;
    std::error_code ec;
    if (fs::exists(path, ec) && !ec) {
        auto size = fs::file_size(path, ec);
        if (!ec && size > 0) {
            need_header = false;
        }
    }

    ofstream output(results_file, ios::app);
    if (!output.is_open()) {
        // Never lose a long run's result just because the file cannot be opened.
        cout << "warning: could not open results file '" << results_file << "'" << endl;
        if (need_header) cout << header << endl;
        cout << row.str() << endl;
        return;
    }
    if (need_header) {
        output << header << '\n';
    }
    output << row.str() << '\n';
    output.flush();
    output.close();
}

namespace {

// Splits one CSV line on commas.
vector<string> split_csv_fields(const string& line) {
    vector<string> fields;
    stringstream ss(line);
    string field;
    while (getline(ss, field, ',')) {
        fields.push_back(field);
    }
    return fields;
}

// One parsed results-file row.
struct StoredRecord {
    string timestamp, bot_a, bot_b;
    int games = 0, a_wins = 0, b_wins = 0, draws = 0;
    int a_white_wins = 0, a_white_losses = 0, a_black_wins = 0, a_black_losses = 0;
    int time_ms = 0, increment_ms = 0;
    long long elapsed_ms = 0;
};

// Parses one data row. Rows without the time_ms/increment_ms columns (the older 12-field shape)
// are accepted and treated as 0; anything else malformed returns false.
bool parse_stored_record(const string& line, StoredRecord& rec) {
    vector<string> f = split_csv_fields(line);
    if (f.size() < 12) return false;
    try {
        rec.timestamp = f[0];
        rec.bot_a = f[1];
        rec.bot_b = f[2];
        rec.games = stoi(f[3]);
        rec.a_wins = stoi(f[4]);
        rec.b_wins = stoi(f[5]);
        rec.draws = stoi(f[6]);
        rec.a_white_wins = stoi(f[7]);
        rec.a_white_losses = stoi(f[8]);
        rec.a_black_wins = stoi(f[9]);
        rec.a_black_losses = stoi(f[10]);
        if (f.size() >= 14) {
            rec.time_ms = stoi(f[11]);
            rec.increment_ms = stoi(f[12]);
            rec.elapsed_ms = stoll(f[13]);
        } else {
            rec.time_ms = 0;
            rec.increment_ms = 0;
            rec.elapsed_ms = stoll(f[11]);
        }
    } catch (...) {
        return false;
    }
    return true;
}

struct PairTotals {
    string name_a, name_b;
    int games = 0, a_wins = 0, b_wins = 0, draws = 0;
};

struct BotTotals {
    int games = 0, wins = 0, draws = 0, losses = 0;
};

} // namespace

// Reads the results file and prints the per-run table, head-to-head totals and per-bot totals.
void print_records(const string& results_file, const string& bot_filter) {
    ifstream input(results_file);
    if (!input.is_open()) {
        cout << "no records yet" << endl;
        return;
    }

    vector<StoredRecord> records;
    map<string, PairTotals> head_to_head;
    map<string, BotTotals> per_bot;
    string line;
    while (getline(input, line)) {
        if (line.find_first_not_of(" \t\r") == string::npos) continue;
        vector<string> fields = split_csv_fields(line);
        if (!fields.empty() && fields[0] == "timestamp") continue;
        StoredRecord rec;
        if (!parse_stored_record(line, rec)) {
            cout << "warning: skipping malformed row: " << line << endl;
            continue;
        }
        if (!bot_filter.empty() && rec.bot_a != bot_filter && rec.bot_b != bot_filter) {
            continue;
        }
        records.push_back(rec);

        // Head-to-head: canonical pair order (alphabetical), wins oriented to the pair names.
        string first = rec.bot_a;
        string second = rec.bot_b;
        int first_wins = rec.a_wins;
        int second_wins = rec.b_wins;
        if (second < first) {
            swap(first, second);
            swap(first_wins, second_wins);
        }
        PairTotals& pair = head_to_head[first + " vs " + second];
        if (pair.name_a.empty()) {
            pair.name_a = first;
            pair.name_b = second;
        }
        pair.games += rec.games;
        pair.a_wins += first_wins;
        pair.b_wins += second_wins;
        pair.draws += rec.draws;

        // Per-bot totals: each row contributes to both bots.
        BotTotals& totals_a = per_bot[rec.bot_a];
        totals_a.games += rec.games;
        totals_a.wins += rec.a_wins;
        totals_a.draws += rec.draws;
        totals_a.losses += rec.b_wins;
        BotTotals& totals_b = per_bot[rec.bot_b];
        totals_b.games += rec.games;
        totals_b.wins += rec.b_wins;
        totals_b.draws += rec.draws;
        totals_b.losses += rec.a_wins;
    }

    if (records.empty()) {
        if (bot_filter.empty()) cout << "no records yet" << endl;
        else cout << "no records for bot '" << bot_filter << "'" << endl;
        return;
    }

    cout << "Recorded runs:" << endl;
    for (const StoredRecord& rec : records) {
        ostringstream line_out;
        line_out << rec.timestamp << "  " << rec.bot_a << " vs " << rec.bot_b
                 << "  " << rec.games << " games"
                 << "  A +" << rec.a_wins << " B +" << rec.b_wins << " =" << rec.draws
                 << "  white(A) " << rec.a_white_wins << "W/" << rec.a_white_losses << "L"
                 << "  black(A) " << rec.a_black_wins << "W/" << rec.a_black_losses << "L"
                 << "  " << format_time_control(rec.time_ms, rec.increment_ms)
                 << "  " << rec.elapsed_ms << "ms";
        cout << line_out.str() << endl;
    }

    cout << endl << "Head-to-head totals:" << endl;
    for (const auto& entry : head_to_head) {
        const PairTotals& pair = entry.second;
        double score = pair.games > 0 ? (pair.a_wins + pair.draws / 2.0) / pair.games * 100.0 : 0.0;
        ostringstream line_out;
        line_out << pair.name_a << " vs " << pair.name_b << ": " << pair.games << " games"
                 << "  " << pair.name_a << " +" << pair.a_wins
                 << "  " << pair.name_b << " +" << pair.b_wins
                 << "  =" << pair.draws
                 << "  (" << fixed << setprecision(1) << score << "%)";
        cout << line_out.str() << endl;
    }

    cout << endl << "Per-bot totals:" << endl;
    for (const auto& entry : per_bot) {
        const BotTotals& totals = entry.second;
        double score = totals.games > 0 ? (totals.wins + totals.draws / 2.0) / totals.games * 100.0 : 0.0;
        ostringstream line_out;
        line_out << entry.first << ": " << totals.games << " games"
                 << "  W=" << totals.wins << " D=" << totals.draws << " L=" << totals.losses
                 << "  score " << fixed << setprecision(1) << score << "%";
        cout << line_out.str() << endl;
    }
}


