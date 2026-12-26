#include <iostream>
#include <unordered_map>

#ifndef PIECES_H
#define PIECES_H

/**
 * @file Pieces.h
 * @brief Piece encoding, bit masks and material values.
 *
 * A piece is a single integer built from a colour and a type:
 *
 * @code
 *   bit  4 3 | 2 1 0
 *       colour | type
 * @endcode
 *
 * - `piece & PIECE_MASK` yields the piece type (`0` for an empty square).
 * - `piece & COLOR_MASK` yields the colour (`0` for an empty square, which is why
 *   equality tests against `WHITE`/`BLACK` reject empty squares for free).
 * - The opposite colour is `~color & COLOR_MASK`.
 *
 * Squares are integers in `[0, 63]` with `0 = a8` and `63 = h1`; see @ref Board.
 *
 * @note `<unordered_map>` is included here because `Board` declares an
 * `std::unordered_map` member and relies on this include.
*/

/**
 * @name Material values
 * Values in centipawns, used by the bots' evaluation function.
 * @{
*/
#define PAWN_VALUE 100
#define BISHOP_VALUE 330
#define KNIGHT_VALUE 320
#define ROOK_VALUE 500
#define QUEEN_VALUE 900
#define KING_VALUE 20000
/** @} */

/**
 * @name Bit masks
 * Used to extract the type and the colour out of a packed piece value.
 * @{
*/
#define PIECE_MASK 0b00111
#define COLOR_MASK 0b11000
/** @} */

/**
 * @name Colours
 * Stored in the two colour bits of a piece value. `EMPTY` squares have colour `0`.
 * @{
*/
#define WHITE 8
#define BLACK 16
/** @} */

/**
 * @name Piece types
 * Stored in the three type bits of a piece value. `EMPTY` is `0`, so an empty square
 * never matches a piece type test.
 * @{
*/
#define EMPTY 0
#define PAWN 1
#define BISHOP 2
#define KNIGHT 3
#define ROOK 4
#define QUEEN 5
#define KING 6
/** @} */

/**
 * @name Packed pieces
 * Pre-built `colour | type` constants for convenience and readability.
 * @{
*/
#define WHITE_PAWN (WHITE | PAWN)
#define WHITE_BISHOP (WHITE | BISHOP)
#define WHITE_KNIGHT (WHITE | KNIGHT)
#define WHITE_ROOK (WHITE | ROOK)
#define WHITE_QUEEN (WHITE | QUEEN)
#define WHITE_KING (WHITE | KING)

#define BLACK_PAWN (BLACK | PAWN)
#define BLACK_BISHOP (BLACK | BISHOP)
#define BLACK_KNIGHT (BLACK | KNIGHT)
#define BLACK_ROOK (BLACK | ROOK)
#define BLACK_QUEEN (BLACK | QUEEN)
#define BLACK_KING (BLACK | KING)
/** @} */

/**
 * @brief Returns the material value of a piece.
 *
 * The piece does not need to be masked by the caller: only the type bits are used, so
 * the colour is ignored and both `WHITE_QUEEN` and `BLACK_QUEEN` return `QUEEN_VALUE`.
 *
 * Implemented as a flat lookup table indexed by the piece type, which is faster than
 * the hash-map lookup an earlier version used.
 *
 * @param piece A packed piece value (may be `EMPTY`, which returns `0`).
 * @return Material value in centipawns, or `0` for `EMPTY` / an out-of-range value.
*/
int get_piece_value(int piece);

#endif