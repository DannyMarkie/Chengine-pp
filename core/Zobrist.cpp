/**
 * @file Zobrist.cpp
 * @brief Implementation of the deterministic Zobrist key table.
 */

#include "Zobrist.h"

namespace {
    /**
     * @brief splitmix64 step: mixes @p state and returns the next pseudo-random 64-bit value.
     */
    uint64_t splitmix64(uint64_t& state) {
        uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    /** @brief Every key of the process, filled once from a fixed seed. */
    struct KeyTable {
        uint64_t piece[32][64] = {};   ///< Indexed by packed piece value (colour bits included)
        uint64_t side = 0;
        uint64_t castling[4] = {};
        uint64_t en_passant[8] = {};
    };

    // Built once (thread-safe static initialisation) from the fixed seed "Chengine".
    const KeyTable& keys() {
        static const KeyTable table = [] {
            KeyTable k;
            uint64_t state = 0x4368656e67696e65ULL;
            for (int p = 0; p < 32; p++) {
                for (int s = 0; s < 64; s++) {
                    k.piece[p][s] = splitmix64(state);
                }
            }
            k.side = splitmix64(state);
            for (int i = 0; i < 4; i++) k.castling[i] = splitmix64(state);
            for (int f = 0; f < 8; f++) k.en_passant[f] = splitmix64(state);
            return k;
        }();
        return table;
    }
} // namespace

uint64_t Zobrist::piece(int piece, int square) {
    return keys().piece[piece & 31][square & 63];
}

uint64_t Zobrist::side() {
    return keys().side;
}

uint64_t Zobrist::castling(int index) {
    return keys().castling[index & 3];
}

uint64_t Zobrist::en_passant(int file) {
    return keys().en_passant[file & 7];
}