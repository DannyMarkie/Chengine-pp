/**
 * @file test_board.cpp
 * @brief Perft test driver: counts leaf nodes from the reference positions and compares them
 *        with the published values.
 *
 * Build with `mingw32-make` inside this directory and run `test_board.exe`. With no arguments the
 * driver runs the quick perft suite and exits with code 1 when any node count differs from the
 * expected value. `--position N --depth D`, `--all`, `--verbose`, `--divide`, `--reference`,
 * `--array`, `--render`, `--bench`, `--selftest` and `--compare` select a position, a driver, the
 * fixed benchmark, the generator cross-check or the bitboard-vs-array comparison; see
 * docs/testing.md for the positions, the expected counts and the command line reference.
 */

#include "../core/Board.h"
#include "../core/Renderer.h"
#include "BoardReference.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

// Reference positions. Position 1 (the start position) comes from START_FEN in core/Board.h.
#define POS2_FEN "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq -"
#define POS3_FEN "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - -"
#define POS4_FEN "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1"
#define POS5_FEN "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8"
#define POS6_FEN "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10"

using namespace std::chrono_literals;
using namespace std::chrono;
using namespace std::this_thread;

/** @brief Depth used by `--position N` and `--all` when `--depth` is not given, in plies. */
const int DEFAULT_DEPTH = 5;

/** @brief File index (0 = a) to file letter, used for the coordinate output. */
unordered_map<int, string> file_chars = {
    {0, "a"},
    {1, "b"},
    {2, "c"},
    {3, "d"},
    {4, "e"},
    {5, "f"},
    {6, "g"},
    {7, "h"}
};

/** @brief Set to true by any failing test; main() turns it into a non-zero exit code. */
bool any_perft_failed = false;

/**
 * @brief Runtime settings shared by the per-position drivers.
 */
struct PerftOptions {
    bool use_reference = false; ///< Rebuild the board from FEN at every node (oracle driver)
    bool use_array = false;     ///< Use the frozen array engine (BoardReference) instead of Board
    bool verbose = false;       ///< Print the per-root-move counts at the requested depth
    bool divide = false;        ///< Print the per-root-move counts at the requested depth only
    bool render = false;        ///< Draw every position (reference driver only; very slow)
};

/**
 * @brief Formats a move in coordinate notation for the verbose and divide output.
 *
 * Coordinate notation is `<start file><start rank><end file><end rank>[promotion]`, for example
 * `e2e4` or `e7e8q`. Because `Move::end_square` is the rook's square for castling, castling prints
 * as `e1h1` / `e1a1` rather than `e1g1` / `e1c1`.
 *
 * @param move Move to format.
 * @return Coordinate string for @p move.
 */
string move_to_string(Move move) {
    int start_file = move.start_square % 8;
    int start_rank = (int)(move.start_square / 8);
    int end_file = move.end_square % 8;
    int end_rank = (int)(move.end_square / 8);
    string move_string = file_chars.at(start_file) + to_string(8 - start_rank)
        + file_chars.at(end_file) + to_string(8 - end_rank);
    if ((move.flag & Move::Flag::promote) == Move::Flag::promote) {
        switch (move.moved_piece) {
            case (QUEEN):
                move_string += "q";
                break;
            case (ROOK):
                move_string += "r";
                break;
            case (BISHOP):
                move_string += "b";
                break;
            case (KNIGHT):
                move_string += "n";
                break;
            default:
                break;
        }
    }
    return move_string;
}

/**
 * @brief Counts the leaf nodes reachable from @p board by making and unmaking moves.
 *
 * Generates the legal moves with @ref Board::get_legal_moves, so every candidate is already legal
 * and is made at most once. At depth 1 the number of legal moves is the number of leaf nodes, so
 * the list is only counted (bulk counting) and nothing is made. Deeper plies make each legal move,
 * recurse with @ref perft and unmake the move again.
 *
 * @param board Position to search; restored to its original state on return.
 * @param depth Number of plies to search.
 * @return Number of leaf nodes found.
 */
template <typename BoardType>
long long perft(BoardType& board, int depth) {
    if (depth == 0) {
        return 1;
    }
    // The one-argument overload generates moves for this board's own position; generation reads
    // en_passant_square, the castling attack tests and the tracked king squares from the same
    // board object.
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    // Every legal move at the last ply is one leaf node, so count the list instead of making
    // and unmaking each move.
    if (depth == 1) {
        long long legal_moves = 0;
        for (int i = 0; i < 255; i++) {
            // A default Move (moved_piece == EMPTY) terminates the generated list.
            if (moves[i].moved_piece == EMPTY) break;
            legal_moves++;
        }
        return legal_moves;
    }
    long long total = 0;
    for (int i = 0; i < 255; i++) {
        Move move = moves[i];
        if (move.moved_piece == EMPTY) break;
        board.move_piece(move);
        total += perft(board, depth - 1);
        board.undo_move(move);
    }
    return total;
}

/**
 * @brief Counts the leaf nodes reachable from @p board and prints the root move split.
 *
 * Runs the same loop as @ref perft at the root over @ref Board::get_legal_moves: every legal root
 * move is made, its sub-tree is counted with @ref perft and the move is unmade again (at depth 1
 * nothing is made). When @p print_moves is true one line per legal root move (`e2e4: 20`) and the
 * total are printed, which is what `--divide` and `--verbose` are built on.
 *
 * @param board Position to search; restored to its original state on return.
 * @param depth Number of plies to search (at least 1).
 * @param print_moves Print one line per legal root move plus the total.
 * @return Number of leaf nodes found.
 */
template <typename BoardType>
long long perft_root(BoardType& board, int depth, bool print_moves) {
    long long total = 0;
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    for (int i = 0; i < 255; i++) {
        Move move = moves[i];
        if (move.moved_piece == EMPTY) break;
        long long n_continuations = 1;
        if (depth > 1) {
            board.move_piece(move);
            n_continuations = perft(board, depth - 1);
            board.undo_move(move);
        }
        if (print_moves) {
            cout << move_to_string(move) << ": " << n_continuations << endl;
        }
        total += n_continuations;
    }
    if (print_moves) {
        printf("\nNodes searched: %lli\n\n", total);
    }
    return total;
}

/**
 * @brief Counts the leaf nodes reachable from a position, rebuilding the board from FEN at every node.
 *
 * This is the original driver, kept unchanged as the oracle for @ref perft (`--reference`): it
 * builds a @ref Board from @p fen_string at every node and passes `board.get_fen()` down to the
 * recursive calls, so get_fen() and load_fen() are exercised on every node as well. It is by far
 * the slower of the two drivers and is the only one that can render.
 *
 * Decrements @p depth on entry and sums, over every legal move, either 1 (at depth 0) or the
 * recursive perft of the resulting position.
 *
 * @param depth Number of plies to search.
 * @param fen_string Position to search.
 * @param renderer Draws every position and sleeps 500ms per move when not `nullptr` (very slow;
 *        for visual debugging). The renderer is owned by the caller.
 * @param verbose Print one line per root move plus the total.
 * @param last_move Unused; kept for symmetry with a visited-move list.
 * @return Number of leaf nodes found.
 */
long long perft_reference(int depth, string fen_string, Renderer* renderer, bool verbose, Move last_move) {
    depth--;
    long long total = 0;
    Board board(fen_string, false);
    array<Move, 255> moves = board.get_pseudolegal_moves(board.turn);
    for (int i=0; i<(int)moves.size(); i++) {
        Move move = moves[i];
        // A default Move (moved_piece == EMPTY) terminates the generated list.
        if (move.moved_piece == EMPTY) break;
        if (!board.move_is_legal(move)) {
            continue;
        }
        board.move_piece(move);
        if (renderer != nullptr) {
            renderer->update(board);
            sleep_for(500ms);
            renderer->poll_events();
        }
        // At the last ply every legal move counts as one leaf node.
        long long n_continuations = 1;
        if (depth > 0) {
            n_continuations = perft_reference(depth, board.get_fen(), renderer, false, move);
        }
        if (verbose) {
            cout << move_to_string(move) << ": " << n_continuations << endl;
        }
        total += n_continuations;
        board.undo_move(move);
    }
    if (verbose) {
        printf("\nNodes searched: %lli\n\n", total);
    }
    return total;
}

/**
 * @brief Formats a node rate as a readable string.
 *
 * @param nodes_per_second Measured rate in nodes per second.
 * @return Rate as `Mnps`, `knps` or `nps`, whichever keeps the number readable.
 */
string format_rate(double nodes_per_second) {
    char buffer[32];
    if (nodes_per_second >= 1e6) {
        snprintf(buffer, sizeof(buffer), "%.2f Mnps", nodes_per_second / 1e6);
    } else if (nodes_per_second >= 1e3) {
        snprintf(buffer, sizeof(buffer), "%.2f knps", nodes_per_second / 1e3);
    } else {
        snprintf(buffer, sizeof(buffer), "%.0f nps", nodes_per_second);
    }
    return string(buffer);
}

/**
 * @brief Compares a node count with the expected value and prints the result line.
 *
 * Mirrors the original suite: the line is printed only for the last tested ply or for a failing
 * ply. A mismatch sets @p failed and @ref any_perft_failed.
 *
 * @param number Reference position number (1..6).
 * @param depth Last ply that will be tested for this position.
 * @param ply Ply that was just searched.
 * @param n_moves Node count produced by the driver.
 * @param expected Published node count for @p ply.
 * @param elapsed_seconds Time spent searching @p ply.
 * @param failed Set to true when the counts differ.
 */
void report_result(int number, int depth, int ply, long long n_moves, long long expected, double elapsed_seconds, bool& failed) {
    string status = "Passed";
    if (n_moves != expected) {
        failed = true;
        any_perft_failed = true;
        status = "Failed";
    }
    if (!failed && ply != depth) {
        return;
    }
    long long elapsed_ms = (long long)(elapsed_seconds * 1000.0);
    double nodes_per_second = (elapsed_seconds > 0.0) ? ((double)n_moves / elapsed_seconds) : 0.0;
    printf("Position: %i\t Depth: %i ply\tNodes: %lli\t\tExpected: %lli\t\tTime: %llims\t\t%s\t",
        number, ply, n_moves, expected, elapsed_ms, format_rate(nodes_per_second).c_str());
    cout << status << endl;
}

/**
 * @brief Runs the make/unmake driver for one board type over plies 1..@p depth.
 *
 * Constructs the @p BoardType (bitboard `Board` or array `BoardReference`) once before the clock
 * starts and reuses it for every ply. Prints one line per tested ply (the last one and any failing
 * ply) and stops at the first failing ply.
 *
 * @tparam BoardType `Board` or `BoardReference`; both expose `get_legal_moves`, `move_piece`,
 *         `undo_move` and `turn`.
 * @param number Reference position number (1..6), used in the output.
 * @param fen_string FEN of the position.
 * @param expected Published node counts for plies 1..depth.
 * @param depth Deepest ply to test (at least 1).
 * @param options Driver and output settings.
 */
template <typename BoardType>
void run_board_driver(int number, string fen_string, const long long* expected, int depth, const PerftOptions& options) {
    BoardType board(fen_string, false);
    bool failed = false;
    for (int ply = 1; ply <= depth && !failed; ply++) {
        bool verbose_ply = options.verbose && (ply == depth);
        auto start_time = high_resolution_clock::now();
        long long n_moves = verbose_ply ? perft_root(board, ply, true) : perft(board, ply);
        auto stop_time = high_resolution_clock::now();
        auto elapsed = duration_cast<duration<double>>(stop_time - start_time);
        report_result(number, depth, ply, n_moves, expected[ply-1], elapsed.count(), failed);
    }
}

/**
 * @brief Runs one reference position for every ply from 1 up to @p depth.
 *
 * The make/unmake driver constructs its @ref Board once per call, outside the timed region, and
 * reuses it for every ply; the reference driver rebuilds a board from FEN at every node instead.
 * The ply loop stops at the first failing ply. With `options.divide` a single search is run at
 * @p depth and the per-root-move counts are printed instead of the result line.
 *
 * @param number Reference position number (1..6), used in the output.
 * @param fen_string FEN of the position.
 * @param expected Published node counts for plies 1..N; N is deduced from the array size.
 * @param depth Deepest ply to test (at least 1).
 * @param options Driver and output settings.
 */
template <int N>
void run_position(int number, string fen_string, const long long (&expected)[N], int depth, const PerftOptions& options) {
    if (depth < 1) {
        fprintf(stderr, "Position %i: depth must be at least 1, got %i\n", number, depth);
        any_perft_failed = true;
        return;
    }
    // --render draws every position: the window (and its textures) exist only when it was asked
    // for, so the normal test runs never construct an SFML window.
    std::unique_ptr<Renderer> renderer;
    if (options.render) {
        renderer = std::make_unique<Renderer>();
    }
    if (options.divide) {
        // A single search at the requested depth; no published count is needed for --divide.
        if (options.use_reference) {
            perft_reference(depth, fen_string, renderer.get(), true, Move());
        } else if (options.use_array) {
            BoardReference board(fen_string, false);
            perft_root(board, depth, true);
        } else {
            Board board(fen_string, false);
            perft_root(board, depth, true);
        }
        return;
    }
    if (depth > N) {
        fprintf(stderr, "Position %i: only %i published depths are available, got depth %i\n", number, N, depth);
        any_perft_failed = true;
        return;
    }
    if (options.use_reference) {
        bool failed = false;
        // Oracle driver: every node builds its own Board, so there is nothing to construct here.
        for (int ply = 1; ply <= depth && !failed; ply++) {
            bool verbose_ply = options.verbose && (ply == depth);
            auto start_time = high_resolution_clock::now();
            long long n_moves = perft_reference(ply, fen_string, renderer.get(), verbose_ply, Move());
            auto stop_time = high_resolution_clock::now();
            auto elapsed = duration_cast<duration<double>>(stop_time - start_time);
            report_result(number, depth, ply, n_moves, expected[ply-1], elapsed.count(), failed);
        }
        return;
    }
    if (options.use_array) {
        run_board_driver<BoardReference>(number, fen_string, expected, depth, options);
    } else {
        run_board_driver<Board>(number, fen_string, expected, depth, options);
    }
}

// Position 1: the standard starting position. Expected: 20, 400, 8902, 197281, 4865609, ...
void test_move_generation_pos1(int depth, const PerftOptions& options) {
    long long int legal_moves_ply[] = {20, 400, 8'902, 197'281, 4'865'609, 119'060'324, 3'195'901'860, 84'998'978'956};
    run_position(1, START_FEN, legal_moves_ply, depth, options);
}

// Position 2 ("Kiwipete"): castling, pins and en passant in one middlegame position.
// Expected: 48, 2039, 97862, 4085603, 193690690, ...
void test_move_generation_pos2(int depth, const PerftOptions& options) {
    long long int legal_moves_ply[] = {48, 2'039, 97'862, 4'085'603, 193'690'690, 8'031'647'685};
    run_position(2, POS2_FEN, legal_moves_ply, depth, options);
}

// Position 3: a sparse endgame that stresses en passant and promotions.
// Expected: 14, 191, 2812, 43238, 674624, ...
void test_move_generation_pos3(int depth, const PerftOptions& options) {
    long long int legal_moves_ply[] = {14, 191, 2'812, 43'238, 674'624, 11'030'083, 178'633'661, 3'009'794'393};
    run_position(3, POS3_FEN, legal_moves_ply, depth, options);
}

// Position 4: heavy on promotions, checks and castling rights.
// Expected: 6, 264, 9467, 422333, 15833292, ...
void test_move_generation_pos4(int depth, const PerftOptions& options) {
    long long int legal_moves_ply[] = {6, 264, 9'467, 422'333, 15'833'292, 706'045'033};
    run_position(4, POS4_FEN, legal_moves_ply, depth, options);
}

// Position 5: a real-game position with castling and promotion edge cases.
// Expected: 44, 1486, 62379, 2103487, 89941194.
// The array stops at depth 5: the depth-6 count could not be taken from a published source when
// this array was extended, and EC-6 (perft-spec.md §3.4) forbids using this engine's own output.
void test_move_generation_pos5(int depth, const PerftOptions& options) {
    long long int legal_moves_ply[] = {44, 1'486, 62'379, 2'103'487, 89'941'194};
    run_position(5, POS5_FEN, legal_moves_ply, depth, options);
}

// Position 6: a quiet middlegame position with no castling rights.
// Expected: 46, 2079, 89890, 3894594, 164075551, ...
void test_move_generation_pos6(int depth, const PerftOptions& options) {
    long long int legal_moves_ply[] = {46, 2'079, 89'890, 3'894'594, 164'075'551, 6'923'051'137, 287'188'994'746, 11'923'589'843'526};
    run_position(6, POS6_FEN, legal_moves_ply, depth, options);
}

/**
 * @brief Runs reference position @p number (1..6) up to @p depth.
 *
 * @param number Reference position number, 1 = start position .. 6 = quiet middlegame.
 * @param depth Deepest ply to test.
 * @param options Driver and output settings.
 */
void run_test_position(int number, int depth, const PerftOptions& options) {
    switch (number) {
        case 1:
            test_move_generation_pos1(depth, options);
            break;
        case 2:
            test_move_generation_pos2(depth, options);
            break;
        case 3:
            test_move_generation_pos3(depth, options);
            break;
        case 4:
            test_move_generation_pos4(depth, options);
            break;
        case 5:
            test_move_generation_pos5(depth, options);
            break;
        case 6:
            test_move_generation_pos6(depth, options);
            break;
        default:
            break;
    }
}

/**
 * @brief Runs the quick suite that the binary runs when no selector is given.
 *
 * The depths are a shallow subset of the published ones, so the whole suite finishes in a couple
 * of seconds even without optimisation.
 *
 * @param options Driver and output settings.
 */
void run_quick_suite(const PerftOptions& options) {
    test_move_generation_pos1(4, options); // 20, 400, 8902, 197281
    test_move_generation_pos2(3, options); // 48, 2039, 97862
    test_move_generation_pos3(4, options); // 14, 191, 2812, 43238
    test_move_generation_pos4(3, options); // 6, 264, 9467
    test_move_generation_pos5(3, options); // 44, 1486, 62379
    test_move_generation_pos6(3, options); // 46, 2079, 89890
}

/**
 * @brief Runs the fixed benchmark: start position depth 5 and Kiwipete depth 4.
 *
 * These are the two benchmark cases of perft-spec.md §6. Each Board is constructed before its
 * clock starts, the node count is checked against the published value and the line reports nodes,
 * milliseconds and nodes/second. Always uses the make/unmake driver, so `--reference` and
 * `--verbose` do not change it.
 */
void run_bench() {
    struct BenchCase {
        const char* name;
        const char* fen;
        int depth;
        long long expected;
    };
    const BenchCase cases[] = {
        {"start position", START_FEN, 5, 4'865'609},
        {"Kiwipete", POS2_FEN, 4, 4'085'603}
    };
    long long total_nodes = 0;
    double total_seconds = 0.0;
    for (const BenchCase& test : cases) {
        // Constructed outside the timed region: board construction is not part of the measurement.
        Board board(test.fen, false);
        auto start_time = high_resolution_clock::now();
        long long n_moves = perft(board, test.depth);
        auto stop_time = high_resolution_clock::now();
        double seconds = duration_cast<duration<double>>(stop_time - start_time).count();
        total_nodes += n_moves;
        total_seconds += seconds;
        string status = "Passed";
        if (n_moves != test.expected) {
            any_perft_failed = true;
            status = "Failed";
        }
        double nodes_per_second = (seconds > 0.0) ? ((double)n_moves / seconds) : 0.0;
        long long elapsed_ms = (long long)(seconds * 1000.0);
        printf("Benchmark: %-16s Depth: %i ply\tNodes: %lli\t\tTime: %llims\t\t%s\t",
            test.name, test.depth, n_moves, elapsed_ms, format_rate(nodes_per_second).c_str());
        cout << status << endl;
    }
    double total_rate = (total_seconds > 0.0) ? ((double)total_nodes / total_seconds) : 0.0;
    printf("Benchmark total: %lli nodes\t\tTime: %.0fms\t\t%s\n", total_nodes, total_seconds * 1000.0, format_rate(total_rate).c_str());
}

/**
 * @brief Orders moves for the `--selftest` set comparison.
 *
 * Every field is compared, including `moved_piece`, so the four promotion choices stay distinct.
 */
bool selftest_move_less(const Move& a, const Move& b) {
    if (a.start_square != b.start_square) return a.start_square < b.start_square;
    if (a.end_square != b.end_square) return a.end_square < b.end_square;
    if (a.moved_piece != b.moved_piece) return a.moved_piece < b.moved_piece;
    if (a.captured_piece != b.captured_piece) return a.captured_piece < b.captured_piece;
    return a.flag < b.flag;
}

/** @brief Full-field equality of two moves (`Move::operator==` ignores `moved_piece`). */
bool selftest_move_equal(const Move& a, const Move& b) {
    return a.start_square == b.start_square && a.end_square == b.end_square &&
           a.moved_piece == b.moved_piece && a.captured_piece == b.captured_piece &&
           a.flag == b.flag;
}

/** @brief Number of nodes compared by `--selftest` so far. */
long long selftest_nodes = 0;

/**
 * @brief Cross-checks the bitboard legal generator on one node and below.
 *
 * At every node it checks three things:
 * - **Array oracle:** the sorted move sets of @ref Board::get_legal_moves and
 *   `Board::get_pseudolegal_moves` + @ref Board::move_is_legal must be identical.
 * - **Frozen engine:** @ref Board::get_legal_moves and @ref BoardReference::get_legal_moves must
 *   produce the same moves, in the same generation order (the Phase 5 representation cross-check
 *   on every node).
 * - **Position equality:** `Board::get_fen()` and `BoardReference::get_fen()` must agree, which
 *   proves both make/unmake implementations restored the same position.
 *
 * It recurses over the legal moves on both boards while @p remaining > 1, so comparing at plies
 * `0..depth-1` verifies the move sets used for depths `1..depth`. The make/unmake legality test
 * is deliberately kept out of the perft hot path (`--selftest` only).
 *
 * @param board Bitboard board to compare; restored to its original state on return.
 * @param reference Array reference board in the same position; restored on return.
 * @param position Reference position number, for the failure message.
 * @param remaining Number of plies still to walk below this node.
 * @return False on the first difference found.
 */
bool selftest_node(Board& board, BoardReference& reference, int position, int remaining) {
    // Oracle 1: pseudolegal moves filtered with move_is_legal (make/check/unmake per move).
    array<Move, 255> pseudolegal = board.get_pseudolegal_moves(board.turn);
    vector<Move> expected;
    for (int i = 0; i < 255; i++) {
        if (pseudolegal[i].moved_piece == EMPTY) break;
        if (board.move_is_legal(pseudolegal[i])) expected.push_back(pseudolegal[i]);
    }
    // Legal generator under test.
    array<Move, 255> legal = board.get_legal_moves(board.turn);
    vector<Move> actual;
    for (int i = 0; i < 255; i++) {
        if (legal[i].moved_piece == EMPTY) break;
        actual.push_back(legal[i]);
    }
    // Oracle 2: the frozen array engine on the same position.
    array<Move, 255> reference_legal = reference.get_legal_moves(reference.turn);
    vector<Move> reference_moves;
    for (int i = 0; i < 255; i++) {
        if (reference_legal[i].moved_piece == EMPTY) break;
        reference_moves.push_back(reference_legal[i]);
    }
    selftest_nodes++;

    string fen = board.get_fen();
    string reference_fen = reference.get_fen();
    if (fen != reference_fen) {
        cout << "Selftest state mismatch at position " << position << endl;
        cout << "  Board:          " << fen << endl;
        cout << "  BoardReference: " << reference_fen << endl;
        return false;
    }
    if (actual.size() != reference_moves.size()) {
        cout << "Selftest move-count mismatch at position " << position << ": " << fen << endl;
        cout << "  Board::get_legal_moves:          " << actual.size() << " moves" << endl;
        cout << "  BoardReference::get_legal_moves: " << reference_moves.size() << " moves" << endl;
        return false;
    }
    for (size_t i = 0; i < actual.size(); i++) {
        if (!selftest_move_equal(actual[i], reference_moves[i])) {
            cout << "Selftest move mismatch at position " << position << ": " << fen << endl;
            cout << "  first difference at index " << i << ": Board " << move_to_string(actual[i])
                 << ", BoardReference " << move_to_string(reference_moves[i]) << endl;
            return false;
        }
    }

    vector<Move> expected_sorted = expected;
    vector<Move> actual_sorted = actual;
    sort(expected_sorted.begin(), expected_sorted.end(), selftest_move_less);
    sort(actual_sorted.begin(), actual_sorted.end(), selftest_move_less);
    bool identical = expected_sorted.size() == actual_sorted.size();
    if (identical) {
        for (size_t i = 0; i < expected_sorted.size(); i++) {
            if (!selftest_move_equal(expected_sorted[i], actual_sorted[i])) {
                identical = false;
                break;
            }
        }
    }
    if (!identical) {
        cout << "Selftest mismatch at position " << position << ": " << fen << endl;
        cout << "  oracle (pseudolegal + move_is_legal): " << expected_sorted.size() << " moves" << endl;
        cout << "  legal generator: " << actual_sorted.size() << " moves" << endl;
        size_t common = std::min(expected_sorted.size(), actual_sorted.size());
        for (size_t i = 0; i < common; i++) {
            if (!selftest_move_equal(expected_sorted[i], actual_sorted[i])) {
                cout << "  first difference: oracle " << move_to_string(expected_sorted[i])
                     << ", generator " << move_to_string(actual_sorted[i]) << endl;
                break;
            }
        }
        return false;
    }
    if (remaining <= 1) {
        return true;
    }
    for (const Move& move : actual) {
        board.move_piece(move);
        reference.move_piece(move);
        bool ok = selftest_node(board, reference, position, remaining - 1);
        reference.undo_move(move);
        board.undo_move(move);
        if (!ok) return false;
    }
    return true;
}

/**
 * @brief Runs the `--selftest` generator cross-check on positions 1..6 to depth 4.
 *
 * @return True when both generators produced identical legal-move sets at every compared node.
 */
bool run_selftest() {
    struct PositionCase {
        int number;
        const char* fen;
    };
    const PositionCase cases[] = {
        {1, START_FEN},
        {2, POS2_FEN},
        {3, POS3_FEN},
        {4, POS4_FEN},
        {5, POS5_FEN},
        {6, POS6_FEN}
    };
    const int selftest_depth = 4;
    selftest_nodes = 0;
    for (const PositionCase& test : cases) {
        Board board(test.fen, false);
        BoardReference reference(test.fen, false);
        if (!selftest_node(board, reference, test.number, selftest_depth)) {
            any_perft_failed = true;
            cout << "Selftest failed" << endl;
            return false;
        }
    }
    cout << "Selftest passed: Board and BoardReference legal move lists identical (same order, "
         << "same FEN) and pseudolegal+move_is_legal sets identical at " << selftest_nodes
         << " nodes (positions 1..6, depth " << selftest_depth << ")" << endl;
    return true;
}

/**
 * @brief One root-split entry: coordinate string of a root move and its sub-tree node count.
 */
struct RootSplitEntry {
    string move;
    long long nodes;
};

/**
 * @brief Computes the `--divide` root split for one board type, in generation order.
 *
 * @tparam BoardType `Board` or `BoardReference`.
 * @param fen_string Position to search.
 * @param depth Number of plies to search (at least 1).
 * @return One entry per legal root move with its sub-tree count (at depth 1 the count is 1).
 */
template <typename BoardType>
vector<RootSplitEntry> root_split(const char* fen_string, int depth) {
    vector<RootSplitEntry> entries;
    BoardType board(fen_string, false);
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    for (int i = 0; i < 255; i++) {
        Move move = moves[i];
        if (move.moved_piece == EMPTY) break;
        long long nodes = 1;
        if (depth > 1) {
            board.move_piece(move);
            nodes = perft(board, depth - 1);
            board.undo_move(move);
        }
        entries.push_back({move_to_string(move), nodes});
    }
    return entries;
}

/**
 * @brief Runs the bitboard engine and the frozen array engine side by side.
 *
 * For positions 1..6 and every depth 1..@p depth it compares the `--divide` root split of
 * @ref Board and @ref BoardReference: the same root moves in the same order with the same
 * sub-tree counts. This is the Phase 5 (T5.5) acceptance check: both implementations must agree
 * at every depth before the array engine can be retired.
 *
 * @param depth Deepest ply to compare (at least 1).
 * @return True when every root split matched.
 */
bool run_compare(int depth) {
    struct PositionCase {
        int number;
        const char* fen;
    };
    const PositionCase cases[] = {
        {1, START_FEN},
        {2, POS2_FEN},
        {3, POS3_FEN},
        {4, POS4_FEN},
        {5, POS5_FEN},
        {6, POS6_FEN}
    };
    long long compared_moves = 0;
    for (const PositionCase& test : cases) {
        long long position_moves = 0;
        long long deepest_total = 0;
        for (int ply = 1; ply <= depth; ply++) {
            vector<RootSplitEntry> bitboard_split = root_split<Board>(test.fen, ply);
            vector<RootSplitEntry> array_split = root_split<BoardReference>(test.fen, ply);
            long long bitboard_total = 0;
            long long array_total = 0;
            for (const RootSplitEntry& entry : bitboard_split) bitboard_total += entry.nodes;
            for (const RootSplitEntry& entry : array_split) array_total += entry.nodes;
            bool match = bitboard_split.size() == array_split.size();
            size_t common = std::min(bitboard_split.size(), array_split.size());
            size_t first_difference = 0;
            if (match) {
                for (size_t i = 0; i < common; i++) {
                    if (bitboard_split[i].move != array_split[i].move ||
                        bitboard_split[i].nodes != array_split[i].nodes) {
                        match = false;
                        first_difference = i;
                        break;
                    }
                }
            }
            if (!match) {
                cout << "Compare mismatch at position " << test.number << " depth " << ply
                     << ": " << test.fen << endl;
                cout << "  Board:          " << bitboard_split.size() << " root moves, "
                     << bitboard_total << " nodes" << endl;
                cout << "  BoardReference: " << array_split.size() << " root moves, "
                     << array_total << " nodes" << endl;
                if (common > 0) {
                    size_t i = std::min(first_difference, common - 1);
                    cout << "  first difference at index " << i << ": Board "
                         << bitboard_split[i].move << ":" << bitboard_split[i].nodes
                         << ", BoardReference " << array_split[i].move << ":"
                         << array_split[i].nodes << endl;
                }
                any_perft_failed = true;
                return false;
            }
            position_moves += (long long)bitboard_split.size();
            deepest_total = bitboard_total;
        }
        compared_moves += position_moves;
        cout << "Compare: position " << test.number << "  depths 1.." << depth
             << "  root moves compared: " << position_moves
             << "  deepest total: " << deepest_total << "  Passed" << endl;
    }
    cout << "Compare passed: Board (bitboards) and BoardReference (array) produced identical --divide "
         << "splits at " << compared_moves << " root moves (positions 1..6, depths 1.." << depth
         << ")" << endl;
    return true;
}

/**
 * @brief Runs the `--hashtest` Zobrist sanity check (added with ladder V8).
 *
 * Checks that the hash changes with side to move, castling rights and en passant, that a
 * Board cloned through its FEN hashes identically, and that the same position reached by two
 * different move orders hashes identically (which is what makes the transposition table sound).
 *
 * @return True when every check passed.
 */
bool run_hashtest() {
    bool ok = true;
    const string placement = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR";
    Board white_start(placement + " w KQkq -", false);
    Board black_start(placement + " b KQkq -", false);
    Board no_castling(placement + " w - -", false);
    Board one_right(placement + " w Kkq -", false);
    Board en_passant(placement + " w KQkq e3", false);

    struct Check { const char* name; bool passed; };
    Check checks[] = {
        { "side to move changes the hash", white_start.get_hash() != black_start.get_hash() },
        { "castling rights change the hash", white_start.get_hash() != no_castling.get_hash() },
        { "a single castling right changes the hash", white_start.get_hash() != one_right.get_hash() },
        { "the en passant square changes the hash", white_start.get_hash() != en_passant.get_hash() },
    };
    for (const Check& check : checks) {
        cout << (check.passed ? "hashtest ok:   " : "hashtest FAIL: ") << check.name << endl;
        ok = ok && check.passed;
    }

    Board cloned(white_start.get_fen(), false);
    bool clone_ok = cloned.get_hash() == white_start.get_hash();
    cout << (clone_ok ? "hashtest ok:   " : "hashtest FAIL: ") << "a FEN clone hashes identically" << endl;
    ok = ok && clone_ok;

    auto play = [](Board& board, int from, int to) {
        array<Move, 255> moves = board.get_legal_moves(board.turn);
        for (int i = 0; i < 255 && moves[i].moved_piece != EMPTY; i++) {
            if (moves[i].start_square == from && moves[i].end_square == to) {
                board.move_piece(moves[i]);
                return true;
            }
        }
        return false;
    };
    // 1.e4 e5 2.Nf3 Nc6 3.Bb5 a6 versus 1.Nf3 Nc6 2.e4 e5 3.Bb5 a6. Both end with a6 (not a
    // double pawn push), so neither has an en passant square and the final positions are equal.
    // Squares: e2=52, e4=36, e7=12, e5=28, g1=62, f3=45, b8=1, c6=18, f1=61, b5=25, a7=8, a6=16.
    Board first(START_FEN, false);
    Board second(START_FEN, false);
    bool moves_ok = play(first, 52, 36) && play(first, 12, 28) && play(first, 62, 45) &&
                    play(first, 1, 18) && play(first, 61, 25) && play(first, 8, 16) &&
                    play(second, 62, 45) && play(second, 1, 18) && play(second, 52, 36) &&
                    play(second, 12, 28) && play(second, 61, 25) && play(second, 8, 16);
    bool order_ok = moves_ok && first.get_fen() == second.get_fen() &&
                    first.get_hash() == second.get_hash();
    cout << (order_ok ? "hashtest ok:   " : "hashtest FAIL: ")
         << "two move orders reaching the same position hash identically" << endl;
    ok = ok && order_ok;

    cout << (ok ? "Hashtest passed" : "Hashtest failed") << endl;
    return ok;
}

/**
 * @brief Prints the usage line and the list of flags.
 */
void print_usage() {
    cout << "Usage: test_board [--all | --position N | --bench | --selftest | --compare | --hashtest] [--depth D] [--verbose] [--divide] [--reference] [--array] [--render]" << endl;
    cout << "  (no arguments)  run the quick perft suite (positions 1..6, shallow depths)" << endl;
    cout << "  --all           run positions 1..6 at the selected depth" << endl;
    cout << "  --position N    run reference position N (1..6)" << endl;
    cout << "  --depth D       depth in plies for --position, --all and --compare (default " << DEFAULT_DEPTH << ")" << endl;
    cout << "  --verbose       print the per-root-move counts at the requested depth plus the total" << endl;
    cout << "  --divide        print the per-root-move counts at the requested depth only" << endl;
    cout << "  --reference     use the FEN-per-node driver instead of the make/unmake driver" << endl;
    cout << "  --array         use the frozen array engine (BoardReference) instead of the bitboard Board" << endl;
    cout << "  --render        draw every position (implies --reference; very slow)" << endl;
    cout << "  --bench         run the fixed benchmark (start position depth 5, Kiwipete depth 4)" << endl;
    cout << "  --selftest      cross-check Board, the pseudolegal oracle and BoardReference at every node" << endl;
    cout << "  --compare       compare Board and BoardReference --divide splits for positions 1..6, depths 1..D" << endl;
    cout << "  --hashtest      check Board::get_hash(): side to move, castling, en passant, move order" << endl;
}

// Entry point: parses the command line and runs the requested driver.
// Returns 0 when every compared count matched, 1 when a count failed and 2 on a usage error.
int main(int argc, char** argv) {
    bool run_all = false;
    bool bench = false;
    bool selftest = false;
    bool compare = false;
    bool hashtest = false;
    int position = 0;
    int depth = 0;
    PerftOptions options;

    for (int i = 1; i < argc; i++) {
        string arg = argv[i];
        if (arg == "--all") {
            run_all = true;
        } else if (arg == "--bench") {
            bench = true;
        } else if (arg == "--selftest") {
            selftest = true;
        } else if (arg == "--position") {
            if (i + 1 >= argc) {
                cout << "--position needs a value" << endl;
                print_usage();
                return 2;
            }
            position = atoi(argv[++i]);
            if (position < 1 || position > 6) {
                cout << "Position must be between 1 and 6, got " << argv[i] << endl;
                print_usage();
                return 2;
            }
        } else if (arg == "--depth") {
            if (i + 1 >= argc) {
                cout << "--depth needs a value" << endl;
                print_usage();
                return 2;
            }
            depth = atoi(argv[++i]);
            if (depth < 1) {
                cout << "Depth must be at least 1, got " << argv[i] << endl;
                print_usage();
                return 2;
            }
        } else if (arg == "--verbose") {
            options.verbose = true;
        } else if (arg == "--divide") {
            options.divide = true;
        } else if (arg == "--reference") {
            options.use_reference = true;
        } else if (arg == "--array") {
            options.use_array = true;
        } else if (arg == "--compare") {
            compare = true;
        } else if (arg == "--hashtest") {
            hashtest = true;
        } else if (arg == "--render") {
            options.render = true;
            options.use_reference = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        } else {
            cout << "Unknown argument: " << arg << endl;
            print_usage();
            return 2;
        }
    }

    if (hashtest) {
        if (run_all || position != 0 || bench || compare || selftest || depth != 0 || options.verbose ||
            options.divide || options.use_reference || options.use_array) {
            cout << "--hashtest cannot be combined with other selectors or flags" << endl;
            print_usage();
            return 2;
        }
        return run_hashtest() ? 0 : 1;
    }

    if (selftest) {
        if (run_all || position != 0 || bench || compare || depth != 0 || options.verbose || options.divide ||
            options.use_reference || options.use_array) {
            cout << "--selftest cannot be combined with other selectors or flags" << endl;
            print_usage();
            return 2;
        }
        return run_selftest() ? 0 : 1;
    }

    if (bench) {
        if (run_all || position != 0 || compare || options.use_array) {
            cout << "--bench cannot be combined with --all, --position, --compare or --array" << endl;
            print_usage();
            return 2;
        }
        run_bench();
        return any_perft_failed ? 1 : 0;
    }

    if (compare) {
        if (run_all || position != 0 || options.verbose || options.divide ||
            options.use_reference || options.use_array) {
            cout << "--compare cannot be combined with selectors or driver flags (only --depth is allowed)" << endl;
            print_usage();
            return 2;
        }
        int compare_depth = (depth > 0) ? depth : DEFAULT_DEPTH;
        return run_compare(compare_depth) ? 0 : 1;
    }

    if (options.use_array && (options.use_reference || options.render)) {
        cout << "--array cannot be combined with --reference or --render" << endl;
        print_usage();
        return 2;
    }

    if (run_all && position != 0) {
        cout << "Choose either --all or --position N" << endl;
        print_usage();
        return 2;
    }

    int selected_depth = (depth > 0) ? depth : DEFAULT_DEPTH;

    if (run_all) {
        for (int number = 1; number <= 6; number++) {
            run_test_position(number, selected_depth, options);
        }
        return any_perft_failed ? 1 : 0;
    }

    if (position != 0) {
        run_test_position(position, selected_depth, options);
        return any_perft_failed ? 1 : 0;
    }

    // No selector: the quick suite, as before. --depth and --divide need a position.
    if (depth > 0 || options.divide) {
        cout << "--depth and --divide need --position N or --all" << endl;
        print_usage();
        return 2;
    }
    run_quick_suite(options);
    return any_perft_failed ? 1 : 0;
}
