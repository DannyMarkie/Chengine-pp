/**
 * @file Bot.h
 * @brief Abstract interface implemented by every chess bot.
 *
 * See docs/bots.md for the contract of each method and for a guide on adding a new bot.
 */
#ifndef BOT_H
#define BOT_H
#include <utility>
#include "../core/Move.h"
#include "../core/Board.h"

/**
 * @brief Abstract bot class so that any concrete bot can be passed to a @ref Match.
 *
 * A bot receives a `Board&` to search on. Because the board is passed by reference, search
 * implementations must undo every move they make (`move_piece` / `undo_move`) before returning.
 *
 * @warning `get_move` must only return legal moves — use `Board::get_legal_moves` (or filter the
 *          pseudolegal list with `Board::move_is_legal`).
*/
class Bot {
    public:
        /**
         * @brief Virtual destructor.
         *
         * @ref Match deletes bots through a `Bot*`, so this must stay virtual.
        */
        virtual ~Bot() = default;

        /**
         * @brief Returns the move the bot wants to play.
         *
         * @param board Position to move in; the bot may search on it but must leave it unchanged.
         * @return A legal move for `board.turn`, or a default `Move()` (`moved_piece == EMPTY`)
         *         when there is no legal move.
        */
        virtual Move get_move(Board& board) = 0;

        /**
         * @brief Tells the bot the clock for the side it is about to move for.
         *
         * Called by @ref Match before every move when a per-player clock is active
         * (`MatchOptions::initial_time_ms > 0`). The default implementation is a no-op, so
         * existing bots compile and behave identically when no clock is set. Clock-aware bots
         * override it and clamp their search budget to @p remaining_ms.
         *
         * @param remaining_ms Time left on the mover's clock in milliseconds.
         * @param increment_ms Increment added after each completed move (may be 0).
        */
        virtual void set_time_control(int remaining_ms, int increment_ms) {}

        /**
         * @brief Searches the position and reports the best move index and its score.
         *
         * @param board Position to search, modified and restored during recursion.
         * @param start_depth Depth the current iteration started at (used to recognise the root).
         * @param depth Remaining depth; `0` means "evaluate this position".
         * @param last_move Move that led to this position (unused by the reference bots).
         * @param isWhite `1` when the side to move is White, `-1` when it is Black (negamax sign).
         * @return Pair of (index into the root legal move list, score from the perspective of
         *         the side to move).
        */
        virtual std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move, int isWhite) = 0;

        /**
         * @brief Statically evaluates a position.
         *
         * @param board Position to score.
         * @return Evaluation in centipawn-like units; positive is good for White.
        */
        virtual int evaluate(Board& board) = 0;
};

#endif