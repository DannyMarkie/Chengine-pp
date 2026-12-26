/**
 * @file Move.h
 * @brief Move value type used by @ref Board and every bot.
 */
#ifndef MOVE_H
#define MOVE_H

/**
 * @brief A default-constructed "no move" value.
 *
 * Its `moved_piece` is `EMPTY`, which is also what terminates the
 * `std::array<Move, 255>` move lists returned by `Board::get_pseudolegal_moves`.
 */
#define NULL_MOVE Move()

/**
 * @brief A single chess move.
 *
 * Special move kinds are stored in @ref flag as a bitmask of @ref Move::Flag values:
 * `(move.flag & Move::Flag::en_passant) == Move::Flag::en_passant`, and so on.
 *
 * Encoding details that callers must know:
 * - For **castling** moves `end_square` is the rook's square (king side: `start_square ± 3`),
 *   not the king's destination.
 * - For **promotions** `moved_piece` holds only the promoted piece *type* (no colour bits);
 *   `Board::move_piece` re-attaches the colour of the start square.
 * - For **en passant** `captured_piece` is the captured pawn, which is not on `end_square`.
*/
class Move {
    public:
        /**
         * @brief Bit flags describing special move kinds.
         *
         * The values are powers of two so they can be combined with bitwise OR.
        */
        class Flag{
            public:
                const static int en_passant = 1;  ///< En passant pawn capture
                const static int castle = 2;      ///< Castling: king and rook move together
                const static int promote = 4;     ///< Pawn promotion
        };

        /**
         * @brief Constructs a move.
         *
         * Defined inline (and `constexpr`) so that filling a move list with 255 default-constructed
         * moves, and building every generated move, costs no out-of-line call.
         *
         * @param start_square Square the piece leaves.
         * @param end_square Square the piece moves to (the rook square for castling).
         * @param moved_piece Piece being moved (promoted type only for promotions).
         * @param captured_piece Piece removed by the move, `EMPTY` if none.
         * @param flag Bitmask of @ref Move::Flag values.
        */
        constexpr Move(int start_square, int end_square, int moved_piece, int captured_piece, int flag)
        : start_square(start_square), end_square(end_square), moved_piece(moved_piece),
          captured_piece(captured_piece), flag(flag) {}

        /**
         * @brief Constructs a null move (all fields zero, `moved_piece == EMPTY`).
         *
         * Used both as "no move available" and as the terminator of move lists.
        */
        constexpr Move() : start_square(0), end_square(0), moved_piece(0), captured_piece(0), flag(0) {}

        int start_square;     ///< Origin square of the moving piece
        int end_square;       ///< Destination square (rook's square for castling)
        int moved_piece;      ///< Moving piece, or promoted type for promotions
        int captured_piece;   ///< Captured piece, `EMPTY` for a quiet move
        int flag;             ///< Bitmask of @ref Move::Flag values

    public:
        /**
         * @brief Compares two moves for equality.
         *
         * Start square, end square, captured piece and flag must match. `moved_piece` is
         * deliberately ignored, because a promotion move stores the promoted type while the
         * corresponding "plain" move stores the pawn.
         *
         * @param m Move to compare against.
         * @return True when both moves describe the same move.
        */
        bool operator == (const Move &m);
};

#endif