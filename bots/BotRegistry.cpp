/**
 * @file BotRegistry.cpp
 * @brief Implementation of @ref BotRegistry.
 */

#include "BotRegistry.h"
#include "RandomBot.h"
#include "NegamaxV1.h"
#include "IterativeDeepeningV2.h"
#include "DrawAwareV3.h"
#include "AlphaBetaV4.h"
#include "KillerV5.h"
#include "QuiescenceV6.h"
#include "PieceSquareV7.h"
#include "TranspositionV8.h"
#include "NullMoveV9.h"
#include "EndgameEvalV10.h"
#include <algorithm>

// Adds (or replaces) a factory under a name.
void BotRegistry::register_bot(const string& name, BotCreator creator) {
    this->creators[name] = creator;
}

// Creates a fresh bot, or returns nullptr when the name is not registered. The registry is only
// read here, so concurrent calls from worker threads are safe.
Bot* BotRegistry::create(const string& name, int think_time_ms) const {
    auto it = this->creators.find(name);
    if (it == this->creators.end()) {
        return nullptr;
    }
    return it->second(think_time_ms);
}

// True when a factory is registered for the name.
bool BotRegistry::contains(const string& name) const {
    return this->creators.find(name) != this->creators.end();
}

// Sorted list of every registered name.
vector<string> BotRegistry::names() const {
    vector<string> result;
    result.reserve(this->creators.size());
    for (const auto& entry : this->creators) {
        result.push_back(entry.first);
    }
    sort(result.begin(), result.end());
    return result;
}

// Registers every shipped bot. IterativeDeepeningV2 maps --think-ms to its game budget
// (think_time_ms * 30; the default 60000 ms reproduces a ~2 s per-move budget when no clock is
// active) and also receives the explicit per-move cap for clocked play.
BotRegistry BotRegistry::make_default() {
    BotRegistry registry;
    registry.register_bot("RandomBot", [](int) { return new RandomBot(); });
    registry.register_bot("NegamaxV1", [](int) { return new NegamaxV1(); });
    registry.register_bot("IterativeDeepeningV2", [](int think_time_ms) {
        return new IterativeDeepeningV2(think_time_ms > 0 ? think_time_ms * 30 : 60000, think_time_ms);
    });
    // Ladder bots (V3+) take the per-move budget directly: 0 = derive it from the clock.
    registry.register_bot("DrawAwareV3", [](int think_time_ms) { return new DrawAwareV3(think_time_ms); });
    registry.register_bot("AlphaBetaV4", [](int think_time_ms) { return new AlphaBetaV4(think_time_ms); });
    registry.register_bot("KillerV5", [](int think_time_ms) { return new KillerV5(think_time_ms); });
    registry.register_bot("QuiescenceV6", [](int think_time_ms) { return new QuiescenceV6(think_time_ms); });
    registry.register_bot("PieceSquareV7", [](int think_time_ms) { return new PieceSquareV7(think_time_ms); });
    registry.register_bot("TranspositionV8", [](int think_time_ms) { return new TranspositionV8(think_time_ms); });
    registry.register_bot("NullMoveV9", [](int think_time_ms) { return new NullMoveV9(think_time_ms); });
    registry.register_bot("EndgameEvalV10", [](int think_time_ms) { return new EndgameEvalV10(think_time_ms); });
    return registry;
}
