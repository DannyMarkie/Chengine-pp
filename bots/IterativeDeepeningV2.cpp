/**
 * @file IterativeDeepeningV2.cpp
 * @brief Implementation of @ref IterativeDeepeningV2.
 *
 * The negamax core and the evaluation are identical to @ref NegamaxV1; the additions are the
 * iterative deepening loop in get_move(), the clock checks in search() and the previous best move
 * being searched first at the root.
 */

#include "IterativeDeepeningV2.h"
#include <algorithm>

namespace {
    /** @brief Score used for checkmate, large enough to dominate any material/eval term. */
    constexpr int MATE_SCORE = 2000000000;
    /** @brief Initial "worst possible" score for the negamax loop; one below -MATE_SCORE. */
    constexpr int NEG_INF = -2000000001;
}

// total_time_ms is the budget for the whole game (60 seconds by default); think_time is derived
// from it when no clock is active. explicit_think_ms (from --think-ms) caps the per-move budget
// when a clock is active.
IterativeDeepeningV2::IterativeDeepeningV2(int total_time_ms, int explicit_think_ms)
    : think_time_ms(0), think_timeout(false), total_time_ms(total_time_ms),
      best_move_last_iteration(), best_move_index(0),
      clock_remaining_ms(-1), clock_increment_ms(0), explicit_think_ms(explicit_think_ms),
      last_search_depth(0) {
}

// Stores the clock for the next move. While a clock is set, get_move() derives its per-move
// budget from the remaining time instead of the cumulative total_time_ms budget.
void IterativeDeepeningV2::set_time_control(int remaining_ms, int increment_ms) {
    this->clock_remaining_ms = remaining_ms;
    this->clock_increment_ms = increment_ms;
}

// Iterative deepening: search depth 1, then 2, then 3, ... until the move's time budget is spent.
// An iteration that runs into the timeout is discarded, so the deepest *completed* iteration is
// always the one played. If even depth 1 does not complete, the first legal move is returned.
Move IterativeDeepeningV2::get_move(Board& board) {
    int isWhite = (board.turn == WHITE) ? 1 : -1;
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    if (this->clock_remaining_ms >= 0) {
        // Clocked play: never spend more than the remaining clock. An explicit --think-ms cap
        // is honoured; without one, spend roughly a twenty-fifth of the remaining time per move
        // so a game under the default one-minute clock never runs out by accident.
        int remaining = this->clock_remaining_ms;
        if (this->explicit_think_ms > 0) {
            this->think_time_ms = std::min(this->explicit_think_ms, remaining);
        } else {
            this->think_time_ms = std::min(remaining / 25, remaining);
        }
    } else {
        this->think_time_ms = this->get_think_time();
    }
    this->think_timeout = false;
    this->search_start_time = std::chrono::high_resolution_clock::now();
    this->best_move_index = 0;
    this->best_move_last_iteration = Move();

    std::pair<int, int> best_move_and_eval = {0, 0};
    bool found_any = false;
    int depth = 1;
    this->last_search_depth = 0;
    // Think 1 depth deeper every iteration until the allowed think time has been reached.
    while (!this->think_timeout) {
        std::pair<int, int> current = this->search(board, depth, depth, Move(), isWhite);
        depth++;
        if (this->think_timeout) {
            break;
        }
        if (current.first < 0 || current.first >= 255 || moves[current.first].moved_piece == EMPTY) {
            break;
        }
        best_move_and_eval = current;
        this->best_move_index = current.first;
        this->best_move_last_iteration = moves[current.first];
        found_any = true;
        this->last_search_depth = depth - 1;
    }
    if (this->clock_remaining_ms < 0) {
        this->total_time_ms -= (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::high_resolution_clock::now() - this->search_start_time).count();
    }
    this->think_timeout = false;

    if (!found_any) {
        // No iteration completed (for example the time budget is exhausted).
        // Fall back to the first legal move so the caller always gets a valid move; every move in
        // the legal list is safe to play.
        if (moves[0].moved_piece != EMPTY) return moves[0];
        return Move();
    }
    return moves[best_move_and_eval.first];
}

// Negamax as in NegamaxV1, plus:
//  1. the previous iteration's best move is searched first at the root (cheap move ordering),
//  2. the clock is checked once per generated move; when the budget is exceeded the loop stops
//     and think_timeout is set so the caller discards this iteration,
//  3. the "no legal move" mate/stalemate detection is skipped when the node was aborted, so a
//     timeout is never reported as a mate score.
std::pair<int, int> IterativeDeepeningV2::search(Board& board, int start_depth, int depth, Move last_move, int isWhite) {
    // If last depth, return the evaluation for the current position.
    // If the player is black, reverse the evaluation score for negamax.
    if (depth == 0) {
        int eval = this->evaluate(board);
        return {0, (isWhite == 1) ? eval : -eval};
    }
    int best_index = 0;
    int best_score = NEG_INF;
    int legal_moves = 0;

    array<Move, 255> moves = board.get_legal_moves(board.turn);
    // Search the best move from the previous iteration first.
    if (this->best_move_last_iteration.moved_piece != EMPTY && depth == start_depth) {
        Move move = this->best_move_last_iteration;
        if (board.move_is_legal(move)) {
            legal_moves++;
            board.move_piece(move);
            std::pair<int, int> next = this->search(board, start_depth, depth - 1, move, -isWhite);
            board.undo_move(move);
            int candidate = -next.second;
            if (candidate > best_score) {
                best_score = candidate;
                best_index = this->best_move_index;
            }
        }
    }

    // Loop over all legal moves in this position.
    for (int i=0; i<255; i++) {
        if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::high_resolution_clock::now() - this->search_start_time).count() > this->think_time_ms) {
            this->think_timeout = true;
            break;
        }
        Move move = moves[i];
        // If end of actual moves are reached, end loop.
        if (move.moved_piece == EMPTY) break;

        legal_moves++;

        // Make the move and continue the search at 1 depth deeper.
        board.move_piece(move);
        std::pair<int, int> next = this->search(board, start_depth, depth - 1, move, -isWhite);
        board.undo_move(move);

        // Compare the evaluation for the current move with the best move found so far.
        // If current move is better, make it the best move.
        int candidate = -next.second;
        if (candidate > best_score) {
            best_score = candidate;
            best_index = i;
        }
    }

    if (legal_moves == 0 && !this->think_timeout) {
        if (board.is_in_check(board.turn)) {
            return {0, -MATE_SCORE};
        }
        return {0, 0};
    }

    return {best_index, best_score};
}

// Same evaluation as NegamaxV1::evaluate (material + mobility + king-safety penalty). Kept
// duplicated on purpose so the two bots stay independent snapshots; see docs/bots.md.
int IterativeDeepeningV2::evaluate(Board& board) {
    int evaluation = 0;
    array<Move, 255> white_moves = board.get_legal_moves(WHITE);
    array<Move, 255> black_moves = board.get_legal_moves(BLACK);

    // Get the amount of legal moves for both white and black to get the mobility score. 
    // More legal moves means a higher mobility score, which means the position is better.
    // Both lists are already legal and terminated by an EMPTY entry.
    int n_white_moves = 0;
    for (int i=0; i<255; i++) {
        if (white_moves[i].moved_piece == EMPTY) break;
        n_white_moves++;
    }
    int n_black_moves = 0;
    for (int i=0; i<255; i++) {
        if (black_moves[i].moved_piece == EMPTY) break;
        n_black_moves++;
    }

    // If it is checkmate, return a decisive score; otherwise stalemate is a draw.
    if (board.turn == WHITE && n_white_moves == 0) {
        return board.is_in_check(WHITE) ? -MATE_SCORE : 0;
    }
    if (board.turn == BLACK && n_black_moves == 0) {
        return board.is_in_check(BLACK) ? MATE_SCORE : 0;
    }

    // Calculate mobility and scale the mobility score down a bit to make it weigh in less to the total score.
    // Mobility sometimes can cause weird moves which are just meant for mobility.
    int mobility = (int)((n_white_moves - n_black_moves) / 10);

    // Get all the values for each piece
    for (int i=0; i<64; i++) {
        int piece = board.mailbox[i];
        int offset = ((piece & COLOR_MASK) == WHITE) ? 1 : -1;
        evaluation += (offset * get_piece_value(piece));
    }

    // Give a penalty for king mobility to give the bot a sense of king safety. The Board tracks
    // both king squares, so no scan is needed; a missing king yields -1 and square_mobility()
    // returns 0 for it.
    int white_king_square = board.get_king_square(WHITE);
    int black_king_square = board.get_king_square(BLACK);
    int black_king_mobility = board.square_mobility(black_king_square, BLACK);
    int white_king_mobility = board.square_mobility(white_king_square, WHITE);
    mobility -= (int)((white_king_mobility - black_king_mobility) / 6);

    evaluation += mobility;

    return evaluation;
}

// Roughly 1/30th of the remaining game budget per move, so a 60s budget gives ~2s per move.
// Returns 0 when the game budget is spent, which makes get_move() fall back to the first legal
// move immediately instead of hanging.
int IterativeDeepeningV2::get_think_time() {
    if (this->total_time_ms <= 0) {
        return 0;
    }
    return (this->total_time_ms / 30);
}