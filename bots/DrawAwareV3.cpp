/**
 * @file DrawAwareV3.cpp
 * @brief Implementation of @ref DrawAwareV3.
 *
 * The negamax core and the evaluation are copied from @ref IterativeDeepeningV2 (snapshot rule).
 * The additions are the draw state fed by @ref Bot::set_game_history and the repetition /
 * fifty-move scoring inside the search.
 */

#include "DrawAwareV3.h"
#include <algorithm>

namespace {
    /** @brief Score used for checkmate, large enough to dominate any material/eval term. */
    constexpr int MATE_SCORE = 2000000000;
    /** @brief Initial "worst possible" score for the negamax loop; one below -MATE_SCORE. */
    constexpr int NEG_INF = -2000000001;

    /** @brief True when two moves are identical (all five fields, promotions included). */
    bool same_move(const Move& a, const Move& b) {
        return a.start_square == b.start_square && a.end_square == b.end_square &&
               a.moved_piece == b.moved_piece && a.captured_piece == b.captured_piece &&
               a.flag == b.flag;
    }
}

DrawAwareV3::DrawAwareV3(int move_time_ms)
    : think_time_ms(0), think_timeout(false), explicit_move_time_ms(move_time_ms),
      clock_remaining_ms(-1), clock_increment_ms(0),
      best_move_last_iteration(), best_move_index(0),
      game_halfmove_clock(0), root_halfmove_clock(0), last_search_depth(0) {
}

void DrawAwareV3::set_time_control(int remaining_ms, int increment_ms) {
    this->clock_remaining_ms = remaining_ms;
    this->clock_increment_ms = increment_ms;
}

void DrawAwareV3::set_game_history(const std::vector<std::string>& fens, int halfmove_clock) {
    this->game_history = fens;
    this->game_halfmove_clock = halfmove_clock;
}

// Computes the per-move budget: never more than the remaining clock, an explicit cap is honoured
// when one was given, otherwise a twenty-fifth of the clock; 2000 ms default with no clock.
int DrawAwareV3::get_think_time() {
    int budget = 0;
    if (this->clock_remaining_ms >= 0) {
        int remaining = this->clock_remaining_ms;
        if (this->explicit_move_time_ms > 0) budget = std::min(this->explicit_move_time_ms, remaining);
        else budget = std::min(remaining / 25, remaining);
    } else {
        budget = (this->explicit_move_time_ms > 0) ? this->explicit_move_time_ms : 2000;
    }
    if (budget < 0) budget = 0;
    return budget;
}

// Clears the per-move state and seeds the repetition table with the game history (one count per
// position), so a search move that returns to a position already seen in the game is recognised.
void DrawAwareV3::begin_search(Board& board) {
    this->think_time_ms = this->get_think_time();
    this->think_timeout = false;
    this->search_start_time = std::chrono::high_resolution_clock::now();
    this->best_move_index = 0;
    this->best_move_last_iteration = Move();
    this->repetition.clear();
    this->search_counts.clear();
    for (const std::string& fen : this->game_history) {
        this->repetition[fen]++;
    }
    if (this->game_history.empty()) {
        // No history hook (the bot was used directly): the root position is the only one seen.
        this->repetition[board.get_fen()]++;
        this->root_halfmove_clock = 0;
    } else {
        this->root_halfmove_clock = this->game_halfmove_clock;
    }
    this->search_counts[board.get_fen()] = 1;
}

// A draw by repetition is: three occurrences including the game history (the rule Match uses), or
// a position that has occurred twice inside the current search path (the search chasing its tail).
bool DrawAwareV3::is_repetition_draw(const std::string& fen) {
    auto total = this->repetition.find(fen);
    if (total != this->repetition.end() && total->second >= 3) return true;
    auto in_search = this->search_counts.find(fen);
    if (in_search != this->search_counts.end() && in_search->second >= 2) return true;
    return false;
}

// Iterative deepening as in IterativeDeepeningV2, with the draw state reset once per move.
Move DrawAwareV3::get_move(Board& board) {
    int isWhite = (board.turn == WHITE) ? 1 : -1;
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    this->begin_search(board);
    const std::string root_fen = board.get_fen();

    std::pair<int, int> best_move_and_eval = {0, 0};
    bool found_any = false;
    int depth = 1;
    this->last_search_depth = 0;
    while (!this->think_timeout) {
        std::pair<int, int> current = this->negamax(board, depth, depth, 0, isWhite,
                                                    this->root_halfmove_clock, root_fen);
        depth++;
        if (this->think_timeout) break;
        if (current.first < 0 || current.first >= 255 || moves[current.first].moved_piece == EMPTY) break;
        best_move_and_eval = current;
        this->best_move_index = current.first;
        this->best_move_last_iteration = moves[current.first];
        found_any = true;
        this->last_search_depth = depth - 1;
    }
    this->think_timeout = false;
    if (!found_any) {
        if (moves[0].moved_piece != EMPTY) return moves[0];
        return Move();
    }
    return moves[best_move_and_eval.first];
}

// Interface wrapper: one search of `depth` plies from a freshly seeded draw state.
std::pair<int, int> DrawAwareV3::search(Board& board, int start_depth, int depth, Move last_move,
                                         int isWhite) {
    (void)last_move;
    this->begin_search(board);
    const std::string root_fen = board.get_fen();
    return this->negamax(board, start_depth, depth, 0, isWhite, this->root_halfmove_clock, root_fen);
}

// Negamax as in IterativeDeepeningV2, plus:
//  1. a per-node clock check that sets think_timeout (the iteration is then discarded),
//  2. terminal detection first (checkmate/stalemate), then the fifty-move rule and repetition as
//     draws scoring 0,
//  3. the halfmove clock tracked through the search: reset by a pawn move, promotion or capture.
std::pair<int, int> DrawAwareV3::negamax(Board& board, int start_depth, int depth, int ply,
                                          int isWhite, int halfmove_clock, const std::string& fen) {
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::high_resolution_clock::now() - this->search_start_time).count();
    if (elapsed > this->think_time_ms) {
        this->think_timeout = true;
        return {0, 0};
    }

    if (depth == 0) {
        int eval = this->evaluate(board);
        int score_for_mover = (isWhite == 1) ? eval : -eval;
        if (score_for_mover <= -MATE_SCORE) return {0, -MATE_SCORE};
        if (score_for_mover >= MATE_SCORE) return {0, MATE_SCORE};
        if (halfmove_clock >= 100) return {0, 0};
        if (this->is_repetition_draw(fen)) return {0, 0};
        return {0, score_for_mover};
    }

    // Terminal positions first so checkmate beats the fifty-move draw, exactly as in Match.
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    if (moves[0].moved_piece == EMPTY) {
        return {0, board.is_in_check(board.turn) ? -MATE_SCORE : 0};
    }
    if (halfmove_clock >= 100) return {0, 0};
    if (this->is_repetition_draw(fen)) return {0, 0};

    int best_index = 0;
    int best_score = NEG_INF;
    const bool is_root = (depth == start_depth);

    // Makes a move, updates the draw tables, recurses and restores everything.
    auto search_move = [&](Move move, int index) {
        bool pawn_move = ((move.moved_piece & PIECE_MASK) == PAWN) ||
                         ((move.flag & Move::Flag::promote) == Move::Flag::promote);
        bool capture = (move.captured_piece != EMPTY);
        int child_clock = (pawn_move || capture) ? 0 : halfmove_clock + 1;
        board.move_piece(move);
        const std::string child_fen = board.get_fen();
        this->repetition[child_fen]++;
        this->search_counts[child_fen]++;
        std::pair<int, int> next = this->negamax(board, start_depth, depth - 1, ply + 1, -isWhite,
                                                 child_clock, child_fen);
        this->repetition[child_fen]--;
        this->search_counts[child_fen]--;
        board.undo_move(move);
        int candidate = -next.second;
        if (candidate > best_score) {
            best_score = candidate;
            best_index = index;
        }
    };

    // Search the best move from the previous iteration first (root only), like V2.
    bool have_previous = false;
    Move previous;
    if (this->best_move_last_iteration.moved_piece != EMPTY && is_root) {
        previous = this->best_move_last_iteration;
        if (board.move_is_legal(previous)) {
            have_previous = true;
            search_move(previous, this->best_move_index);
        }
    }

    for (int i = 0; i < 255; i++) {
        Move move = moves[i];
        if (move.moved_piece == EMPTY) break;
        if (have_previous && same_move(move, previous)) continue;
        search_move(move, i);
        if (this->think_timeout) break;
    }
    if (this->think_timeout) return {0, 0};
    return {best_index, best_score};
}

// Same evaluation as NegamaxV1 / IterativeDeepeningV2 (kept duplicated on purpose, see
// docs/bots.md): material + mobility + king-mobility penalty + terminal detection.
int DrawAwareV3::evaluate(Board& board) {
    int evaluation = 0;
    array<Move, 255> white_moves = board.get_legal_moves(WHITE);
    array<Move, 255> black_moves = board.get_legal_moves(BLACK);

    int n_white_moves = 0;
    for (int i = 0; i < 255; i++) {
        if (white_moves[i].moved_piece == EMPTY) break;
        n_white_moves++;
    }
    int n_black_moves = 0;
    for (int i = 0; i < 255; i++) {
        if (black_moves[i].moved_piece == EMPTY) break;
        n_black_moves++;
    }

    if (board.turn == WHITE && n_white_moves == 0) {
        return board.is_in_check(WHITE) ? -MATE_SCORE : 0;
    }
    if (board.turn == BLACK && n_black_moves == 0) {
        return board.is_in_check(BLACK) ? MATE_SCORE : 0;
    }

    int mobility = (int)((n_white_moves - n_black_moves) / 10);
    for (int i = 0; i < 64; i++) {
        int piece = board.mailbox[i];
        int offset = ((piece & COLOR_MASK) == WHITE) ? 1 : -1;
        evaluation += (offset * get_piece_value(piece));
    }

    int white_king_square = board.get_king_square(WHITE);
    int black_king_square = board.get_king_square(BLACK);
    int black_king_mobility = board.square_mobility(black_king_square, BLACK);
    int white_king_mobility = board.square_mobility(white_king_square, WHITE);
    mobility -= (int)((white_king_mobility - black_king_mobility) / 6);
    evaluation += mobility;
    return evaluation;
}
