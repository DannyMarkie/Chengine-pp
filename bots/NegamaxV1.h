/**
 * @file NegamaxV1.h
 * @brief Fixed-depth negamax bot (depth 3) with a material + mobility evaluation.
 *
 * This is the first working search in the engine and deliberately kept simple: no pruning, no
 * move ordering and no iterative deepening. @ref IterativeDeepeningV2 is the same search with a
 * time budget added. See docs/bots.md.
 */
#ifndef NEGAMAX_V1
#define NEGAMAX_V1
#include "Bot.h"
#include "../core/Pieces.h"

/**
 * @brief Plain negamax search to a fixed depth of 3.
 */
class NegamaxV1 : public Bot {
    public:
        NegamaxV1() {}

        /**
         * @brief Reports the fixed search depth of 3; TT hit rate is `-1` (no table).
         */
        SearchInfo search_info() const override { return { 3, -1 }; }

        /**
         * @brief Searches the position to depth 3 and returns the best move.
         *
         * Calls @ref search with `start_depth = depth = 3`. If the search does not yield a usable
         * move index (for example because the position is already decided), the first move in the
         * legal list is returned instead, or `Move()` when none exists.
         *
         * This version uses no iterative deepening or alpha-beta pruning.
         *
         * @param board Position to move in; left unchanged.
         * @return The best legal move found.
        */
        Move get_move(Board &board);

        /**
         * @brief Negamax search for the best move at a given depth.
         *
         * @param board Position to search; every move made is undone before returning.
         * @param start_depth Depth the search started at (unused here, kept for the interface).
         * @param depth Remaining depth; `0` evaluates the position.
         * @param last_move Move that led to this position (unused here).
         * @param isWhite `1` when the side to move is White, `-1` when it is Black.
         * @return Pair of (index of the best move in this node's legal move list, score).
         *         A node with no legal move returns `{0, -MATE_SCORE}` when in check and `{0, 0}`
         *         for stalemate.
        */
        std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move, int isWhite);

        /**
         * @brief Evaluates a position: material, mobility and king safety.
         *
         * Material is the sum of `get_piece_value` per piece (positive for White). The mobility
         * term is `(white legal moves - black legal moves) / 10`, with a further penalty of
         * `(white king mobility - black king mobility) / 6` to discourage an exposed king.
         * A side to move with no legal moves is scored as checkmate (`±MATE_SCORE`) or stalemate
         * (`0`).
         *
         * @param board Position to score.
         * @return Integer evaluation in centipawn-like units; positive is good for White.
        */
        int evaluate(Board& board);
};

#endif