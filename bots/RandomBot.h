/**
 * @file RandomBot.h
 * @brief Bot that plays a uniformly random legal move.
 */
#ifndef RANDOMBOT_H
#define RANDOMBOT_H
#include "Bot.h"
#include <random>

/**
 * @brief Plays a random legal move.
 *
 * Useful as a sparring partner, for smoke testing the engine and as the simplest possible
 * implementation of @ref Bot. It does not search; `search` and `evaluate` are stubs.
 *
 * Each instance owns its own @ref std::mt19937 generator, so two bots never share RNG state and
 * parallel games with random bots are race-free (FR-17). The default constructor seeds from
 * `std::random_device` plus a per-instance counter; the explicit-seed constructor produces a
 * reproducible stream for tests.
 */
class RandomBot : public Bot {
    private:
        /** @brief Per-instance random number generator (never shared between bots). */
        std::mt19937 engine;

    public:
        /**
         * @brief Constructs the bot with a non-deterministic per-instance seed.
        */
        RandomBot();

        /**
         * @brief Constructs the bot with an explicit seed for reproducible play.
         *
         * @param seed Seed for the per-instance Mersenne Twister.
        */
        explicit RandomBot(unsigned int seed);

        /**
         * @brief Returns a random legal move.
         *
         * Generates the legal move list and returns one uniformly random entry from it.
         *
         * @param board Position to move in; left unchanged.
         * @return A legal move, or `Move()` when the position has no legal moves.
        */
        Move get_move(Board &board);

        /**
         * @brief Unused stub: RandomBot does not search.
         * @return `{0, 0}`.
        */
        std::pair<int, int> search(Board& board, int start_depth, int depth, Move last_move, int isWhite) {return {0, 0};}

        /**
         * @brief Unused stub: RandomBot does not evaluate.
         * @return `0`.
        */
        int evaluate(Board& board) {return 0;}
};

#endif