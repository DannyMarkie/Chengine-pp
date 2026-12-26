/**
 * @file DrawAwareV3.h
 * @brief Iterative-deepening negamax with draw awareness (ladder V3, Phase 1).
 *
 * Same search and evaluation as @ref IterativeDeepeningV2, plus correct scoring of the three
 * drawn outcomes: stalemate, threefold repetition and the fifty-move rule all score `0`. The bot
 * receives the game's position history and halfmove clock through @ref Bot::set_game_history and
 * tracks repetitions and the halfmove counter inside its own search. See docs/bots.md.
 */
#ifndef DRAWAWAREV3_H
#define DRAWAWAREV3_H
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>
#include "Bot.h"
#include "../core/Pieces.h"

/**
 * @brief Iterative-deepening negamax that scores repetition and the fifty-move rule as draws.
 */
class DrawAwareV3 : public Bot {
    private:
        /** @brief Start time of the current search, used for the per-move budget. */
        std::chrono::high_resolution_clock::time_point search_start_time;
        /** @brief Budget for the current move in milliseconds. */
        int think_time_ms;
        /** @brief Set when the budget is exhausted; the caller discards the iteration. */
        bool think_timeout;
        /** @brief Explicit per-move cap from the constructor (0 = derive from the clock). */
        int explicit_move_time_ms;
        /** @brief Remaining clock from set_time_control, or -1 when no clock is set. */
        int clock_remaining_ms;
        /** @brief Increment from set_time_control (informational). */
        int clock_increment_ms;
        /** @brief Best move of the last completed iteration (searched first at the root). */
        Move best_move_last_iteration;
        /** @brief Index of @ref best_move_last_iteration in the root legal move list. */
        int best_move_index;
        /** @brief Position history of the game so far (from set_game_history). */
        std::vector<std::string> game_history;
        /** @brief Halfmove clock of the game (from set_game_history). */
        int game_halfmove_clock;
        /** @brief Position occurrence count including the game history and the search path. */
        std::unordered_map<std::string, int> repetition;
        /** @brief Occurrence count of positions inside the current search path only. */
        std::unordered_map<std::string, int> search_counts;
        /** @brief Halfmove clock at the root of the current search. */
        int root_halfmove_clock;
        /** @brief Depth of the last completed iterative-deepening iteration (for the display). */
        int last_search_depth;

        /** @brief Resets per-move state and seeds the repetition table from the game history. */
        void begin_search(Board& board);
        /** @brief True when @p fen has occurred three times overall or twice in this search. */
        bool is_repetition_draw(const std::string& fen);
        /**
         * @brief Negamax search with timeout, draw detection and previous-best ordering.
         *
         * @param board Position to search; every move is undone before returning.
         * @param start_depth Depth the iteration started at (identifies the root call).
         * @param depth Remaining depth; 0 evaluates the position.
         * @param ply Distance from the root of the current iteration.
         * @param isWhite 1 when the side to move is White, -1 when it is Black.
         * @param halfmove_clock Halfmove clock at this node (tracked through the search).
         * @param fen FEN of this node, used as the repetition-table key.
         * @return Pair of (index of the best move in this node's legal move list, score).
        */
        std::pair<int, int> negamax(Board& board, int start_depth, int depth, int ply, int isWhite,
                                    int halfmove_clock, const std::string& fen);

    public:
        /**
         * @brief Constructs the bot.
         *
         * @param move_time_ms Per-move budget in ms; 0 derives it from the clock (or 2000 ms).
        */
        explicit DrawAwareV3(int move_time_ms = 2000);
        /** @brief Stores the clock; the per-move budget is clamped to the remaining time. */
        void set_time_control(int remaining_ms, int increment_ms) override;
        /** @brief Stores the game history and halfmove clock used for draw detection. */
        void set_game_history(const std::vector<std::string>& fens, int halfmove_clock) override;
        /** @brief Reports the last completed search depth; TT hit rate is `-1` (no table). */
        SearchInfo search_info() const override { return { this->last_search_depth, -1 }; }
        /** @brief Iterative deepening until the budget is spent; returns a legal move. */
        Move get_move(Board& board) override;
        /**
         * @brief Interface wrapper: seeds the draw state and searches once to @p depth plies.
         *
         * @return Pair of (index into the root legal move list, score from the side to move).
        */
        std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move,
                                   int isWhite) override;
        /** @brief Evaluates the position: material, mobility and king safety (as in V2). */
        int evaluate(Board& board) override;
        /** @brief Returns the budget for the current move in milliseconds. */
        int get_think_time();
};

#endif