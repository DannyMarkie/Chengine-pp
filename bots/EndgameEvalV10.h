/**
 * @file EndgameEvalV10.h
 * @brief Fail-soft alpha-beta with MVV-LVA ordering, draw awareness and a clock (ladder V10).
 *
 * Snapshot of @ref NullMoveV9 plus a tapered evaluation (middlegame/endgame PSTs, pawn structure,
 * bishop pair, king shield, tempo). See docs/bots.md.
 */
#ifndef ENDGAMEEVALV10_H
#define ENDGAMEEVALV10_H
#include <array>
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>
#include "Bot.h"
#include "../core/Pieces.h"

/**
 * @brief Iterative-deepening alpha-beta bot with a tapered endgame evaluation (V10 of the ladder).
 */
class EndgameEvalV10 : public Bot {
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
        std::unordered_map<uint64_t, int> repetition;
        /** @brief Occurrence count of positions inside the current search path only. */
        std::unordered_map<uint64_t, int> search_counts;
        /** @brief Halfmove clock at the root of the current search. */
        int root_halfmove_clock;
        /** @brief Killer-move slots per ply, encoded as `start_square * 64 + end_square`. */
        int killer_moves[MAX_HISTORY][2];
        /** @brief History heuristic score per (from, to) square pair. */
        int history[64][64];

        /** @brief One transposition-table entry (flag 0 means "empty"). */
        struct TTEntry {
            uint64_t key = 0;   ///< Full Zobrist key (collision check)
            int depth = -1;     ///< Depth the score was searched at
            int score = 0;      ///< Score, mate scores ply-adjusted (see search_node)
            Move best_move;     ///< Best move found at this position
            int flag = 0;       ///< 0 empty, 1 exact, 2 lower bound, 3 upper bound
        };
        /** @brief Size of @ref table (power of two so the index is a mask). */
        static constexpr size_t TT_SIZE = 1u << 18;
        /** @brief Transposition table allocated once in the constructor. */
        std::vector<TTEntry> table;
        /** @brief Depth of the last completed iterative-deepening iteration (for the display). */
        int last_search_depth;
        /** @brief Transposition-table probes and hits of the last search (for the display). */
        uint64_t tt_probes;
        uint64_t tt_hits;

        /** @brief Resets per-move state and seeds the repetition table from the game history. */
        void begin_search(Board& board);
        /** @brief True when the position @p hash has occurred three times overall or twice in this search. */
        bool is_repetition_draw(uint64_t hash);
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
         * @param hash Zobrist hash of this node (repetition-table and TT key).
         * @param came_from_null True when this node was reached by a null move (skips the
         *        repetition check and forbids a second consecutive null move).
         * @return Score from the side-to-move perspective; mate scores are distance-aware.
        */
        int search_node(Board& board, int depth, int alpha, int beta, int ply, int isWhite,
                        int halfmove_clock, uint64_t hash, bool came_from_null);
        /**
         * @brief True when the side to move has a piece other than pawns or the king.
         *
         * Null-move pruning is only sound with non-pawn material on the board.
         *
         * @param board Position to inspect.
         */
        bool has_non_pawn_material(Board& board);
        /**
         * @brief Quiescence search: stand pat plus captures and promotions only.
         *
         * @param board Position to search; every move is undone before returning.
         * @param alpha Lower bound of the window.
         * @param beta Upper bound of the window.
         * @param ply Distance from the root of the current iteration.
         * @param isWhite 1 when the side to move is White, -1 when it is Black.
         * @param halfmove_clock Halfmove clock at this node.
         * @param hash Zobrist hash of this node (repetition-table key).
         * @param qdepth Quiescence depth reached (capped at 8 plies).
         * @return Score from the side-to-move perspective.
        */
        int quiesce(Board& board, int alpha, int beta, int ply, int isWhite, int halfmove_clock,
                    uint64_t hash, int qdepth);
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
        explicit EndgameEvalV10(int move_time_ms = 2000);
        void set_time_control(int remaining_ms, int increment_ms) override;
        void set_game_history(const std::vector<std::string>& fens, int halfmove_clock) override;
        /**
         * @brief Reports the last search depth and transposition-table hit rate.
         *
         * @return Depth in plies and TT hits as a percentage (or `-1` when no probe was made).
         */
        SearchInfo search_info() const override;
        Move get_move(Board& board) override;
        /** @brief Interface wrapper: searches @p depth plies and maps the move to its index. */
        std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move,
                                   int isWhite) override;
        int evaluate(Board& board) override;
        /** @brief Returns the budget for the current move in milliseconds. */
        int get_think_time();
};

#endif