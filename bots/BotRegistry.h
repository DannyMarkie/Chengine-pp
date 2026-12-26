/**
 * @file BotRegistry.h
 * @brief Catalog that maps bot names to factory functions.
 *
 * The registry is the composition root for bots: it is the single place that knows every
 * concrete bot class, so `main.cpp` and the arena can select a bot by name without hard-coding
 * it. It is the documented exception to the rule that bots never depend on each other: the
 * registry includes the bot headers, but no bot includes the registry.
 *
 * See docs/bots.md for the contract and how to register a new bot.
 */
#ifndef BOTREGISTRY_H
#define BOTREGISTRY_H
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include "Bot.h"

using namespace std;

/**
 * @brief Factory callable that creates a fresh bot instance.
 *
 * The argument is the optional per-move think-time cap (`--think-ms`); `0` means the bot uses
 * its own default. Bots that ignore the cap simply ignore the argument.
 */
using BotCreator = std::function<Bot*(int think_time_ms)>;

/**
 * @brief Maps bot names to factories that create fresh @ref Bot instances.
 *
 * The registry is a read-only catalog once construction is finished: @ref create is `const`
 * and the factories are captureless lambdas, so it is safe to call from worker threads while
 * games run in parallel. A created bot is owned by the caller (the arena hands it to a
 * @ref Match, which deletes it).
 */
class BotRegistry {
    private:
        /** @brief Registered factories keyed by bot name. */
        std::unordered_map<string, BotCreator> creators;

    public:
        /**
         * @brief Registers a factory under a name, replacing any previous factory.
         *
         * @param name Bot name used on the command line and in the results file.
         * @param creator Callable that creates a fresh bot for a think-time cap.
        */
        void register_bot(const string& name, BotCreator creator);

        /**
         * @brief Creates a fresh instance of a registered bot.
         *
         * @param name Bot name to look up.
         * @param think_time_ms Optional per-move think-time cap passed to the factory.
         * @return A new bot owned by the caller, or `nullptr` when @p name is unknown.
        */
        Bot* create(const string& name, int think_time_ms = 0) const;

        /**
         * @brief Returns whether a bot name is registered.
         *
         * @param name Bot name to look up.
         * @return True when @p name has a registered factory.
        */
        bool contains(const string& name) const;

        /**
         * @brief Returns the registered bot names in sorted order.
         *
         * @return Sorted copy of the registered names.
        */
        vector<string> names() const;

        /**
         * @brief Builds a registry containing every bot shipped with the engine.
         *
         * This is the single place that includes the concrete bot headers and registers them.
         *
         * @return Registry with `RandomBot`, `NegamaxV1` and `IterativeDeepeningV2`.
        */
        static BotRegistry make_default();
};

#endif
