/**
 * @file PieceSquareV7.h
 * @brief Fail-soft alpha-beta with MVV-LVA ordering, draw awareness and a clock (ladder V7).
 *
 * Snapshot of @ref QuiescenceV6 with the evaluation replaced by piece-square tables (no move
 * generation in evaluate). See docs/bots.md.
 */
#ifndef PIECESQUAREV7_H
#define PIECESQUAREV7_H
#include <array>
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>
#include "Bot.h"
#include "../core/Pieces.h"

/**
 * @brief Iterative-deepening alpha-beta bot with piece-square tables (V7 of the ladder).
 */
class PieceSquareV7 : public Bot {
    protected:
        /** @brief A legal move with its legal-list index and ordering score. */
        struct OrderedMove {
            int index;      ///< Index in the legal move list of the node
            Move move;      ///< The move itself
            int order;      ///< Ordering score (higher searched first)
        };

        /** @brief Start time of the current search. */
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
        /** @brief Killer-move slots per ply, encoded as `start_square * 64 + end_square`. */
        int killer_moves[MAX_HISTORY][2];
        /** @brief History heuristic score per (from, to) square pair. */
        int history[64][64];

        /** @brief Resets per-move state and seeds the repetition table from the game history. */
        void begin_search(Board& board);
        /** @brief True when @p fen has occurred three times overall or twice in this search. */
        bool is_repetition_draw(const std::string& fen);
        /** @brief True when two moves are identical in every field. */
        static bool same_move(const Move& a, const Move& b);
        /** @brief Returns the ordering score of a move (promotions/captures, killers, history). */
        int order_score(const Move& move, int ply);
        /** @brief Copies @p moves (EMPTY-terminated) into @p out sorted by descending order. */
        int order_moves(const array<Move, 255>& moves, array<OrderedMove, 255>& out, int ply);
        /**
         * @brief Fail-soft alpha-beta search of one node.
         *
         * @param board Position to search; every move is undone before returning.
         * @param depth Remaining depth; 0 evaluates the position.
         * @param alpha Lower bound of the window.
         * @param beta Upper bound of the window.
         * @param ply Distance from the root of the current iteration.
         * @param isWhite 1 when the side to move is White, -1 when it is Black.
         * @param halfmove_clock Halfmove clock at this node (tracked through the search).
         * @param fen FEN of this node, used as the repetition-table key.
         * @return Score from the side-to-move perspective; mate scores are distance-aware.
        */
        int search_node(Board& board, int depth, int alpha, int beta, int ply, int isWhite,
                        int halfmove_clock, const std::string& fen);
        /**
         * @brief Quiescence search: stand pat plus captures and promotions only.
         *
         * @param board Position to search; every move is undone before returning.
         * @param alpha Lower bound of the window.
         * @param beta Upper bound of the window.
         * @param ply Distance from the root of the current iteration.
         * @param isWhite 1 when the side to move is White, -1 when it is Black.
         * @param halfmove_clock Halfmove clock at this node.
         * @param fen FEN of this node (repetition-table key).
         * @param qdepth Quiescence depth reached (capped at 8 plies).
         * @return Score from the side-to-move perspective.
        */
        int quiesce(Board& board, int alpha, int beta, int ply, int isWhite, int halfmove_clock,
                    const std::string& fen, int qdepth);
        /**
         * @brief Searches the root to @p depth plies, searching the previous best move first.
         *
         * @param best_move Receives the best move; @p best_score and @p best_index its score
         *        and its index in the root legal move list.
         * @return False when aborted by the clock or when the root has no legal move.
        */
        bool search_root(Board& board, int depth, int isWhite, Move& best_move, int& best_score,
                         int& best_index);

    public:
        /** @brief Constructs the bot; @p move_time_ms is the per-move budget (0 = from clock). */
        explicit PieceSquareV7(int move_time_ms = 2000);
        void set_time_control(int remaining_ms, int increment_ms) override;
        void set_game_history(const std::vector<std::string>& fens, int halfmove_clock) override;
        /** @brief Reports the last completed search depth; TT hit rate is `-1` (no table). */
        SearchInfo search_info() const override { return { this->last_search_depth, -1 }; }
        Move get_move(Board& board) override;
        /** @brief Interface wrapper: searches @p depth plies and maps the move to its index. */
        std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move,
                                   int isWhite) override;
        int evaluate(Board& board) override;
        /** @brief Returns the budget for the current move in milliseconds. */
        int get_think_time();
};

#endif