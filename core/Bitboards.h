/**
 * @file Bitboards.h
 * @brief 64-bit board masks, precomputed attack tables and magic bitboard lookups.
 *
 * A bitboard is a `uint64_t` whose bit `square` is set when that square takes part in the set.
 * Square numbering is the same as everywhere else in the engine: `0 = a8`, `7 = h8`, `56 = a1`,
 * `63 = h1`, so `rank = square / 8` (0 = rank 8) and `file = square % 8` (0 = file a).
 *
 * All tables are built once per process (by the file-local initialiser in `Bitboards.cpp`)
 * before `main` runs. They are pure functions of the square and the board geometry, so every
 * `Board` shares them and no `Board` constructor touches them.
 *
 * Ray directions, matching `Board::steps_in_direction`:
 *
 * | Index | Deltas |
 * | --- | --- |
 * | `0..3` | orthogonal `-8, -1, +1, +8` |
 * | `4..7` | diagonal `-9, -7, +7, +9` |
 */
#ifndef BITBOARDS_H
#define BITBOARDS_H

#include <cstdint>

namespace Bitboards {
    /** @brief Bitboard word type. */
    using U64 = uint64_t;

    /**
     * @brief One entry of a magic bitboard lookup table for a single square.
     *
     * `attacks[((occupied & mask) * magic) >> shift]` is the set of squares attacked by the
     * slider on this square, including the first blocker on each ray.
     */
    struct Magic {
        U64 mask;           ///< Relevant occupancy mask (edges excluded)
        U64 magic;          ///< Magic multiplier for this square
        int shift;          ///< Right shift: `64 - popcount(mask)`
        const U64* attacks; ///< Attack table for this square
    };

    /** @brief Squares a knight on @p square attacks. Indexed `[square]`. */
    extern U64 knight_attacks[64];

    /** @brief Squares a king on @p square attacks. Indexed `[square]`. */
    extern U64 king_attacks[64];

    /**
     * @brief Squares a pawn attacks, indexed `[colour][square]`.
     *
     * `colour` is `0` for White, `1` for Black. White pawns attack towards lower square indices
     * (`-9` / `-7`), Black pawns towards higher indices (`+9` / `+7`).
     */
    extern U64 pawn_attacks[2][64];

    /**
     * @brief Squares from which a pawn of a colour attacks a target, indexed `[colour][target]`.
     *
     * The inverse of @ref pawn_attacks: `pawn_attackers[c][t]` holds every square `p` such that
     * `t` is in `pawn_attacks[c][p]`.
     */
    extern U64 pawn_attackers[2][64];

    /**
     * @brief All squares on ray @p direction from @p square, indexed `[direction][square]`.
     *
     * The source square itself is not included. Used to split a slider's attack set into
     * per-direction masks so that move generation can keep the original ray order.
     */
    extern U64 ray[8][64];

    /**
     * @brief Squares strictly between two aligned squares, indexed `[from][to]`.
     *
     * `between[a][b]` is `0` when `a` and `b` do not share a rank, file or diagonal. Used for
     * check masks and pin detection.
     */
    extern U64 between[64][64];

    /** @brief Magic lookup entries for rooks, indexed by square. */
    extern Magic rook_magics[64];

    /** @brief Magic lookup entries for bishops, indexed by square. */
    extern Magic bishop_magics[64];

    /**
     * @brief Squares attacked by a rook on @p square given @p occupied.
     *
     * @param square Rook square `0..63`.
     * @param occupied Bitboard of every occupied square.
     * @return Attack set, including the first blocker on each of the four orthogonal rays.
     */
    inline U64 rook_attacks(int square, U64 occupied) {
        const Magic& m = rook_magics[square];
        return m.attacks[((occupied & m.mask) * m.magic) >> m.shift];
    }

    /**
     * @brief Squares attacked by a bishop on @p square given @p occupied.
     *
     * @param square Bishop square `0..63`.
     * @param occupied Bitboard of every occupied square.
     * @return Attack set, including the first blocker on each of the four diagonal rays.
     */
    inline U64 bishop_attacks(int square, U64 occupied) {
        const Magic& m = bishop_magics[square];
        return m.attacks[((occupied & m.mask) * m.magic) >> m.shift];
    }

    /**
     * @brief Squares attacked by a queen on @p square given @p occupied.
     *
     * @param square Queen square `0..63`.
     * @param occupied Bitboard of every occupied square.
     * @return Union of the rook and bishop attack sets.
     */
    inline U64 queen_attacks(int square, U64 occupied) {
        return rook_attacks(square, occupied) | bishop_attacks(square, occupied);
    }

    /** @brief Number of set bits in @p bits. */
    inline int popcount(U64 bits) {
        return __builtin_popcountll(bits);
    }

    /** @brief Index of the lowest set bit in @p bits (the caller guarantees @p bits is non-zero). */
    inline int lsb(U64 bits) {
        return __builtin_ctzll(bits);
    }

    /** @brief Index of the highest set bit in @p bits (the caller guarantees @p bits is non-zero). */
    inline int msb(U64 bits) {
        return 63 - __builtin_clzll(bits);
    }
}

#endif
