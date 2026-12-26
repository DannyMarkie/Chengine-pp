/**
 * @file Move.cpp
 * @brief Out-of-line part of the @ref Move value type.
 *
 * Both constructors live in Move.h so that building a move is inlined everywhere; only the
 * comparison stays here.
 */

#include "Move.h"

// Two moves are the same when they move the same piece between the same squares with the same
// flag and capture the same piece. moved_piece is intentionally not compared (see Move.h).
bool Move::operator== (const Move &m) {
    bool has_same_starting_position = (this->start_square == m.start_square);
    bool has_same_end_position = (this->end_square == m.end_square);
    bool captured_same_piece = (this->captured_piece == m.captured_piece);
    bool has_same_flag = (this->flag == m.flag);
    return (has_same_starting_position && has_same_end_position && captured_same_piece && has_same_flag);
}