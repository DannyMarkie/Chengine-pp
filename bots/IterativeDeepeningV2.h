/**
 * @file IterativeDeepeningV2.h
 * @brief Negamax bot with iterative deepening, previous-best-move ordering and a time budget.
 *
 * Same search and evaluation as @ref NegamaxV1, but instead of a fixed depth it searches
 * 1, 2, 3, ... plies until the per-move time budget runs out. See docs/bots.md.
 */
#ifndef ITERATIVEDEEPENINGV2_H
#define ITERATIVEDEEPENINGV2_H
#include <chrono>
#include "Bot.h"
#include "../core/Pieces.h"

/**
 * @brief Iterative deepening negamax with a clock.
 *
 * The bot keeps a budget for the whole game (@ref total_time_ms) and spends roughly a
 * thirtieth of it per move (@ref get_think_time). Each iteration searches one ply deeper than
 * the last; only fully completed iterations are kept.
 */
class IterativeDeepeningV2 : public Bot {
    private:
        /** @brief Time at which the current get_move() call started its search. */
        std::chrono::high_resolution_clock::time_point search_start_time;

        /** @brief Time budget for the current move, `total_time_ms / 30`. */
        int think_time_ms;

        /** @brief Set by search() when the budget for this move is exhausted. */
        bool think_timeout;

        /** @brief Remaining budget for the game in milliseconds; starts at 60000. */
        int total_time_ms;

        /** @brief Best move of the last completed iteration (searched first at the root). */
        Move best_move_last_iteration;

        /** @brief Index of @ref best_move_last_iteration in the root move list. */
        int best_move_index;

        /** @brief Remaining time reported by the clock hook, or `-1` when no clock was set. */
        int clock_remaining_ms;

        /** @brief Increment reported by the clock hook (informational; the match already adds it). */
        int clock_increment_ms;

        /** @brief Explicit per-move budget from `--think-ms`; `0` = derive from the clock. */
        int explicit_think_ms;

        /** @brief Depth of the last completed iterative-deepening iteration (for the display). */
        int last_search_depth;

    public:
        /**
         * @brief Constructs the bot with a configurable total game budget.
         *
         * @param total_time_ms Budget for the whole game in milliseconds (default 60000); a
         *        thirtieth of it is spent per move when no clock is active.
         * @param explicit_think_ms Explicit per-move budget in milliseconds (`0` = derive the
         *        per-move budget from the clock when a clock was set).
        */
        explicit IterativeDeepeningV2(int total_time_ms = 60000, int explicit_think_ms = 0);

        /**
         * @brief Stores the clock the move is played under.
         *
         * While a clock is set, @ref get_move clamps its per-move budget to the remaining time
         * instead of using the cumulative @ref total_time_ms budget.
         *
         * @param remaining_ms Time left on the mover's clock in milliseconds.
         * @param increment_ms Increment added after each completed move.
        */
        void set_time_control(int remaining_ms, int increment_ms) override;

        /**
         * @brief Reports the depth of the last completed iterative-deepening iteration.
         *
         * @return Search depth in plies and `-1` for the TT hit rate (this bot has no TT).
         */
        SearchInfo search_info() const override { return { this->last_search_depth, -1 }; }

        /**
         * @brief Searches with iterative deepening until the move's time budget is spent.
         *
         * Runs `search(board, depth, depth, Move(), isWhite)` for depth = 1, 2, 3, ...; an
         * iteration that runs into @ref think_timeout is discarded. The deepest completed
         * iteration is returned. If no iteration completes (for example when the budget is
         * exhausted), the first legal move is returned so the caller always gets a legal move.
         *
         * This version uses no alpha-beta pruning.
         *
         * @param board Position to move in; left unchanged.
         * @return The best legal move found, or `Move()` when there is none.
        */
        Move get_move(Board &board);

        /**
         * @brief Negamax search with a timeout check and previous-best-move ordering.
         *
         * At the root (`depth == start_depth`) the best move of the previous iteration is
         * searched before the generated move list. The remaining moves are searched in
         * generation order while the clock allows; when the budget is exceeded the loop stops and
         * @ref think_timeout is set.
         *
         * @param board Position to search; every move made is undone before returning.
         * @param start_depth Depth of the current iteration (identifies the root call).
         * @param depth Remaining depth; `0` evaluates the position.
         * @param last_move Move that led to this position (unused).
         * @param isWhite `1` when the side to move is White, `-1` when it is Black.
         * @return Pair of (index of the best move in this node's legal move list, score).
         *         An aborted node keeps its partial best; a node with no legal move returns
         *         `{0, -MATE_SCORE}` when in check and `{0, 0}` for stalemate.
        */
        std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move, int isWhite);

        /**
         * @brief Evaluates a position: material, mobility and king safety.
         *
         * Identical to @ref NegamaxV1::evaluate: material from `get_piece_value`, mobility split
         * by 10, king mobility split by 6, and `±MATE_SCORE` / `0` when the side to move has no
         * legal move.
         *
         * @param board Position to score.
         * @return Integer evaluation in centipawn-like units; positive is good for White.
        */
        int evaluate(Board& board);

        /**
         * @brief Returns the time budget for the next move.
         *
         * @return `total_time_ms / 30`, or `0` when the game budget is used up.
        */
        int get_think_time();
};

#endif