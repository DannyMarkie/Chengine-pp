/**
 * @file Zobrist.h
 * @brief Deterministic Zobrist keys used for position hashing (added by ladder V8).
 *
 * The keys are generated once per process from a fixed seed (never `time()`), so hash values are
 * stable across runs and machines. `Board::get_hash()` XORs the keys of the placement, the side
 * to move, the castling rights and the en passant file; the transposition table and the
 * repetition tables of the ladder bots key on that value. Read-only after start-up, so safe to
 * use from parallel arena workers.
 */
#ifndef ZOBRIST_H
#define ZOBRIST_H
#include <cstdint>

namespace Zobrist {

/**
 * @brief Key for a piece on a square.
 *
 * @param piece Packed piece value (colour | type); `EMPTY` is allowed and returns a key for
 *        slot 0, but callers never place empty squares.
 * @param square Square index 0..63 (0 = a8, 63 = h1).
 * @return The 64-bit key.
 */
uint64_t piece(int piece, int square);

/**
 * @brief Key XORed in when it is Black's turn to move.
 *
 * @return The 64-bit key.
 */
uint64_t side();

/**
 * @brief Key for one castling right.
 *
 * @param index 0 = White kingside, 1 = White queenside, 2 = Black kingside, 3 = Black queenside.
 * @return The 64-bit key.
 */
uint64_t castling(int index);

/**
 * @brief Key for an en passant target square on a file.
 *
 * @param file File index 0..7 (a..h).
 * @return The 64-bit key.
 */
uint64_t en_passant(int file);

} // namespace Zobrist

#endif