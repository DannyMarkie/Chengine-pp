/**
 * @file Match.h
 * @brief Plays two bots against each other and applies the draw rules.
 *
 * See docs/match.md for a walkthrough of the game loop.
 */
#ifndef MATCH_H
#define MATCH_H
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include "../bots/Bot.h"
#include "Board.h"

using namespace std;

/** @brief Forward declaration so a headless Match never pulls SFML into its includers. */
class Renderer;

/** @brief Forward declaration; the opening book lives in core/OpeningBook.h. */
class OpeningBook;

/**
 * @brief Why a game ended.
 */
enum class MatchResultReason {
    Checkmate,   ///< The side to move is checkmated
    Stalemate,   ///< The side to move has no legal move and is not in check
    FiftyMove,   ///< 100 half-moves without a pawn move or capture
    Threefold,   ///< The same position occurred three times
    NoLegalMove, ///< A bot returned an empty or illegal move
    Timeout,     ///< A player ran out of time (loss on time)
    PlyCap       ///< The configured maximum number of plies was reached (draw)
};

/**
 * @brief Structured result of one played game.
 */
struct MatchResult {
    int winner = 0;                                             ///< WHITE, BLACK or 0 (draw / no winner)
    MatchResultReason reason = MatchResultReason::NoLegalMove;  ///< Why the game ended
    int plies = 0;                                              ///< Half-moves played
};

/**
 * @brief Per-game options; the defaults reproduce today's rendered single game.
 *
 * With `render == false` the match is silent, creates no SFML object and never sleeps.
 */
struct MatchOptions {
    bool render = true;            ///< Draw the game in a Renderer window
    string start_fen = START_FEN;  ///< Opening position to play from
    int max_plies = 0;             ///< 0 = no cap; otherwise a draw with reason PlyCap
    int move_delay_ms = 0;         ///< Extra pause after each rendered move
    int start_delay_ms = 2000;     ///< Pause before the first move when rendering
    int end_delay_ms = 10000;      ///< Pause on the final position when rendering
    int initial_time_ms = 0;       ///< Per-player clock; 0 = no clock (legacy default)
    int increment_ms = 0;          ///< Per-move increment added after each completed move
    const OpeningBook* opening_book = nullptr; ///< Optional Polyglot book played before the bots
    int book_max_plies = 0;        ///< Max plies taken from the book (<= 0 = until out of book)
    uint64_t book_seed = 0;        ///< Seed for the book's weighted random choice
    bool show_spectator = false;   ///< Render the dark match-manager view with sidebar and bars
    Renderer* shared_renderer = nullptr; ///< Optional caller-owned window reused across watched games
    string bot_a_name;             ///< Spectator sidebar: name of bot A
    string bot_b_name;             ///< Spectator sidebar: name of bot B
    int a_wins = 0;                ///< Spectator sidebar: games won by bot A so far in the run
    int draws = 0;                 ///< Spectator sidebar: drawn games so far in the run
    int b_wins = 0;                ///< Spectator sidebar: games won by bot B so far in the run
    int game_number = 0;           ///< Spectator footer: 1-based index of this game (0 = hide)
    int total_games = 0;           ///< Spectator footer: total games in the run (0 = hide)
    bool bot_a_is_white = true;    ///< Spectator: true when bot A plays White in this game
};

/**
 * @brief A game between two bots.
 *
 * The match owns the two bots (it deletes them in its destructor) and a rendered
 * @ref Board loaded from @ref START_FEN. @ref play runs the whole game and reports the
 * result: `WHITE` or `BLACK` for a checkmate, `0` for a draw or an aborted game
 * (stalemate, fifty-move rule, threefold repetition, or a bot that returned no legal move).
 *
 * A `Match` can only play one game: the board, the repetition table and the halfmove clock
 * are not reset at the start of @ref play.
 */
class Match {
    public:
        /**
         * @brief Creates a match between two bots.
         *
         * Takes ownership of both pointers; do not delete or share them afterwards.
         *
         * @param bot1 Bot playing `WHITE`.
         * @param bot2 Bot playing `BLACK`.
         * @param options Per-game options (rendering, start FEN, ply cap, clock, pacing).
        */
        Match(Bot* bot1, Bot* bot2, const MatchOptions& options = MatchOptions());

        /**
         * @brief Destroys the match and deletes both bots.
        */
        ~Match();

        /**
         * @brief Plays a complete game and returns the winner.
         *
         * Equivalent to `play_game().winner`.
         *
         * @return `WHITE` or `BLACK` when that side won, `0` otherwise.
        */
        int play();

        /**
         * @brief Plays a complete game and returns the structured result.
         *
         * Renders the initial position when rendering is enabled, then loops until checkmate,
         * stalemate, the fifty-move rule (100 half-moves), threefold repetition, a timeout, a
         * bot returning no legal move or the optional ply cap. Each bot receives a clone of the
         * board built from the current FEN, so a bot cannot corrupt the real game state.
         *
         * With a per-player clock (`options.initial_time_ms > 0`) the mover's remaining time is
         * passed through @ref Bot::set_time_control before every move and the duration of
         * `get_move` is subtracted from the mover's clock; a move that delivers checkmate stands
         * even if it used the last of the time.
         *
         * @return Winner, termination reason and number of plies played.
        */
        MatchResult play_game();

        /**
         * @brief Returns whether the user closed the renderer window during this game.
         *
         * Once true, the match stops rendering for the rest of the game; the arena also uses
         * this to play the remaining games headless.
         *
         * @return True when the window was closed while the game was running.
        */
        bool render_closed() const { return this->window_closed; }

    private:
        /** @brief Bot playing White; owned by the match. */
        Bot* bot1;

        /** @brief Bot playing Black; owned by the match. */
        Bot* bot2;

        /** @brief Per-game options (rendering, start FEN, ply cap, clock, pacing). */
        MatchOptions options;

        /** @brief The real game state, loaded from @ref options in the constructor. */
        Board board;

        /**
         * @brief Owns the renderer in single-game mode; null when a shared renderer is used.
         *
         * A headless match keeps this null so no SFML object is ever constructed.
        */
        std::unique_ptr<Renderer> owned_renderer;

        /**
         * @brief Renderer used for this game (the owned one or a caller-provided shared one).
         *
         * Null when @ref options.render is false (headless).
        */
        Renderer* renderer = nullptr;

        /** @brief FEN string of every position seen so far -> occurrence count (threefold repetition). */
        std::unordered_map<string, int> positions;

        /**
         * @brief FEN of every position the game has had so far, oldest first (starts with the
         *        starting position, ends with the current position).
         *
         * Passed to @ref Bot::set_game_history before every move so draw-aware bots can tell
         * whether a move completes a threefold repetition.
         */
        std::vector<string> position_history;

        /** @brief Result of the game: `0` = no winner / draw, or `WHITE` / `BLACK`. */
        int winner = 0;

        /** @brief Half-moves since the last pawn move or capture (fifty-move rule). */
        int halfmove_clock = 0;

        /** @brief Set once the renderer window has been closed by the user. */
        bool window_closed = false;

        /** @brief RNG used to pick weighted moves from @ref MatchOptions::opening_book. */
        std::mt19937 book_rng;

        /** @brief Search depth / TT hit rate of the bot that moved last (spectator sidebar). */
        SearchInfo last_search_info;

        /** @brief Last evaluation in centipawns from White's perspective (eval bars). */
        int last_eval_white = 0;

        /** @brief Origin square of the last move for the spectator highlight (-1 = none). */
        int last_move_from = -1;

        /** @brief Destination square of the last move for the spectator highlight (-1 = none). */
        int last_move_to = -1;

        /**
         * @brief Draws one frame if rendering is active and pumps the window events.
         *
         * @param delay_ms Optional pause between the two event polls (display pacing, never
         *        charged to either player's clock).
        */
        void render_frame(int delay_ms);
};

#endif