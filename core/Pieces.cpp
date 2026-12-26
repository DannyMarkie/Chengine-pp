/**
 * @file Pieces.cpp
 * @brief Implementation of the piece material value lookup.
 */

#include "Pieces.h"

int get_piece_value(int piece) {
    // Indexed by piece type: 0 = EMPTY, 1 = PAWN, 2 = BISHOP, ... 6 = KING.
    static const int piece_values[] = {
        0,
        PAWN_VALUE,
        BISHOP_VALUE,
        KNIGHT_VALUE,
        ROOK_VALUE,
        QUEEN_VALUE,
        KING_VALUE
    };
    int piece_type = piece & PIECE_MASK;
    if (piece_type < 0 || piece_type > 6) {
        return 0;
    }
    return piece_values[piece_type];
}