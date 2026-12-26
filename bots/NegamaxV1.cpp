/**
 * @file NegamaxV1.cpp
 * @brief Implementation of @ref NegamaxV1.
 */

#include "NegamaxV1.h"

namespace {
    /** @brief Score used for checkmate, large enough to dominate any material/eval term. */
    constexpr int MATE_SCORE = 2000000000;
    /** @brief Initial "worst possible" score for the negamax loop; one below -MATE_SCORE. */
    constexpr int NEG_INF = -2000000001;
}

// Depth is fixed at 3 plies. The move indices returned by search() refer to the legal move list
// of this root position, so the list is generated once here and indexed at the end.
Move NegamaxV1::get_move(Board& board) {
    int isWhite = (board.turn == WHITE) ? 1 : -1;
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    std::pair<int, int> best_move_and_eval = this->search(board, 3, 3, Move(), isWhite);
    if (best_move_and_eval.first < 0 || best_move_and_eval.first >= 255 || moves[best_move_and_eval.first].moved_piece == EMPTY) {
        // Every move in the list is legal, so the first one is a safe fallback.
        if (moves[0].moved_piece != EMPTY) return moves[0];
        return Move();
    }
    return moves[best_move_and_eval.first];
}

// Negamax: the score of a node is the negative of the best child score, so both sides can use
// the same max loop. isWhite flips the sign of the static evaluation at the leaves.
std::pair<int, int> NegamaxV1::search(Board& board, int start_depth, int depth, Move last_move, int isWhite) {
    // If last depth, return the evaluation for the current position.
    // If the player is black, reverse the evaluation score for negamax.
    if (depth == 0) {
        int eval = this->evaluate(board);
        return {0, (isWhite == 1) ? eval : -eval};
    }
    int value = NEG_INF;
    int best_index = 0;
    int legal_moves = 0;

    // Loop over all legal moves in this position.
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    for (int i=0; i<255; i++) {
        Move move = moves[i];
        // If end of actual moves are reached, end loop.
        if (move.moved_piece == EMPTY) break;

        legal_moves++;

        // Make the move and continue the search at 1 depth deeper.
        board.move_piece(move);
        std::pair<int, int> next = this->search(board, start_depth, depth-1, move, -isWhite);
        board.undo_move(move);

        // Compare the evaluation for the current move with the best move found so far.
        // If current move is better, make it the best move.
        int candidate = -next.second;
        if (candidate > value) {
            value = candidate;
            best_index = i;
        }
    }

    // No legal move: checkmate is a loss for the side to move, stalemate is a draw.
    if (legal_moves == 0) {
        if (board.is_in_check(board.turn)) {
            return {0, -MATE_SCORE};
        }
        return {0, 0};
    }
    return {best_index, value};
}

// Static evaluation: material + mobility, with a penalty for king mobility (king safety).
// Note that this regenerates moves and tests legality for both colours, so it dominates the
// cost of the search; see docs/bots.md for the exact formula.
int NegamaxV1::evaluate(Board& board) {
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