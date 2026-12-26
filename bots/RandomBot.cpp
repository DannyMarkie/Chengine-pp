/**
 * @file RandomBot.cpp
 * @brief Implementation of @ref RandomBot.
 */

#include "RandomBot.h"
#include <atomic>

namespace {
    // Process-wide seed base drawn once from std::random_device (thread-safe static init) and an
    // atomic counter so every default-constructed bot gets a distinct starting state.
    std::atomic<unsigned int> instance_counter{0};
    unsigned int base_seed() {
        static const unsigned int seed = []() {
            std::random_device device;
            return device();
        }();
        return seed;
    }
}

// Non-deterministic per-instance seed: base seed plus a golden-ratio stride per instance.
RandomBot::RandomBot() {
    unsigned int stride = instance_counter.fetch_add(1) * 2654435761u;
    this->engine.seed(base_seed() + stride);
}

// Explicit seed for reproducible play (used by tests).
RandomBot::RandomBot(unsigned int seed) : engine(seed) {
}

// Picks a random legal move from the legal move list. The list is already filtered, so a uniform
// pick is always a legal move; an empty list means the position is checkmate or stalemate.
Move RandomBot::get_move(Board &board) {
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    int n_moves = 0;
    // Count the real moves: the list is terminated by an entry with moved_piece == EMPTY.
    for (Move move : moves) {
        if (move.moved_piece != EMPTY) n_moves++;
        else break;
    }
    if (n_moves == 0) {
        return Move();
    }
    return moves[this->engine() % n_moves];
}