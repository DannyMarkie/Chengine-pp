/**
 * @file Match.cpp
 * @brief Implementation of the two-bot game loop.
 *
 * See docs/match.md for the full description of the loop and the draw rules.
 */

#include "Match.h"
#include "Renderer.h"
#include <chrono>
#include <thread>
#include <cstdio>

// Takes ownership of both bots; they are deleted in ~Match(). The board is loaded from the
// requested start FEN and a Renderer is only created when rendering was asked for (EC-6: a
// headless Match constructs no SFML object at all).
Match::Match(Bot* bot1, Bot* bot2, const MatchOptions& options)
: bot1(bot1), bot2(bot2), options(options)
{
    this->board = Board(options.start_fen, options.render);
    if (options.render) {
        this->renderer = std::make_unique<Renderer>();
    }
}

// Bot has a virtual destructor, so deleting through Bot* destroys the concrete bot type.
Match::~Match() {
    delete bot1;
    delete bot2;
}

// Draws one frame and pumps the window events. Display pacing happens here, outside the clock
// measurement in play_game(); closing the window disables rendering for the rest of the game.
void Match::render_frame(int delay_ms) {
    if (!this->renderer || this->window_closed) {
        return;
    }
    this->renderer->update(this->board);
    this->renderer->poll_events();
    if (!this->renderer->is_open()) {
        this->window_closed = true;
        return;
    }
    if (delay_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
    }
    this->renderer->poll_events();
    if (!this->renderer->is_open()) {
        this->window_closed = true;
    }
}

// Plays one full game and returns the winner (WHITE / BLACK) or 0 for a draw or an aborted game.
int Match::play() {
    return this->play_game().winner;
}

// Plays one full game and reports winner, reason and ply count. Every exit of the main loop sets
// the reason explicitly; checkmate is tested before the clock and the draw rules.
MatchResult Match::play_game() {
    MatchResult result;
    result.winner = 0;
    result.reason = MatchResultReason::NoLegalMove;
    result.plies = 0;
    int plies = 0;
    bool clock_enabled = this->options.initial_time_ms > 0;
    int white_time_ms = this->options.initial_time_ms;
    int black_time_ms = this->options.initial_time_ms;

    // Render the starting position and wait start_delay_ms before the first move.
    if (this->renderer) {
        if (this->options.start_delay_ms > 0) {
            if (this->options.start_delay_ms == 2000) printf("Game starting in 2 seconds.\n");
            else printf("Game starting in %.1f seconds.\n", this->options.start_delay_ms / 1000.0);
        }
        this->render_frame(this->options.start_delay_ms);
    }
    // Record the starting position for threefold repetition detection.
    const string starting_fen = this->board.get_fen();
    this->positions[starting_fen]++;
    this->position_history.push_back(starting_fen);

    // Classify an already-terminal starting position, then run the loop.
    if (!this->board.has_legal_moves()) {
        if (this->board.is_in_check(this->board.turn)) {
            this->winner = (this->board.turn == WHITE) ? BLACK : WHITE;
            result.reason = MatchResultReason::Checkmate;
        } else {
            result.reason = MatchResultReason::Stalemate;
        }
    } else if (this->halfmove_clock >= 100) {
        result.reason = MatchResultReason::FiftyMove;
    } else {
        while (true) {
            // Stalemate (or a terminal position reached after the last move): no legal move for
            // the side to move and not in check ends the game as a draw with reason Stalemate.
            if (!this->board.has_legal_moves()) {
                if (this->board.is_in_check(this->board.turn)) {
                    this->winner = (this->board.turn == WHITE) ? BLACK : WHITE;
                    result.reason = MatchResultReason::Checkmate;
                } else {
                    result.reason = MatchResultReason::Stalemate;
                }
                break;
            }
            if (this->options.max_plies > 0 && plies >= this->options.max_plies) {
                this->winner = 0;
                result.reason = MatchResultReason::PlyCap;
                break;
            }
            int mover_color = this->board.turn;
            Bot* mover = nullptr;
            if (mover_color == WHITE) mover = this->bot1;
            else if (mover_color == BLACK) mover = this->bot2;
            else {
                result.reason = MatchResultReason::NoLegalMove;
                break;
            }

            // Clone the board for the bot; the real game state stays untouched.
            Board board_clone(this->board.get_fen(), false);
            int mover_remaining = (mover_color == WHITE) ? white_time_ms : black_time_ms;
            if (clock_enabled) {
                mover->set_time_control(mover_remaining, this->options.increment_ms);
            }
            // Hand the mover the game so far (position history and fifty-move counter) so
            // draw-aware bots can see repetitions and the halfmove clock.
            mover->set_game_history(this->position_history, this->halfmove_clock);
            auto move_start = std::chrono::high_resolution_clock::now();
            Move move = mover->get_move(board_clone);
            auto move_end = std::chrono::high_resolution_clock::now();

            // A bot must return a legal move. A null or illegal move ends the game without a
            // winner rather than corrupting the board.
            if (move.moved_piece == EMPTY || !this->board.move_is_legal(move)) {
                result.reason = MatchResultReason::NoLegalMove;
                break;
            }
            this->board.move_piece(move);
            plies++;

            // Checkmate stands even if the move used the last of the mover's time.
            if (this->board.is_checkmate()) {
                this->winner = (this->board.turn == WHITE) ? BLACK : WHITE;
                result.reason = MatchResultReason::Checkmate;
                break;
            }

            // Per-player clock: charge only the mover, then test the flag before the increment.
            if (clock_enabled) {
                long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(move_end - move_start).count();
                mover_remaining -= (int)elapsed;
                if (mover_remaining <= 0) {
                    this->winner = (mover_color == WHITE) ? BLACK : WHITE;
                    result.reason = MatchResultReason::Timeout;
                    break;
                }
                mover_remaining += this->options.increment_ms;
                if (mover_color == WHITE) white_time_ms = mover_remaining;
                else black_time_ms = mover_remaining;
            }

            // Update the fifty-move rule counter. It is reset by any pawn move or capture.
            bool is_pawn_move = ((move.moved_piece & PIECE_MASK) == PAWN) || ((move.flag & Move::Flag::promote) == Move::Flag::promote);
            bool is_capture = (move.captured_piece != EMPTY);
            if (is_pawn_move || is_capture) this->halfmove_clock = 0;
            else this->halfmove_clock++;

            // Record the new position for the repetition table and the game history.
            const string current_fen = this->board.get_fen();
            this->position_history.push_back(current_fen);

            // Fifty-move rule takes precedence over threefold repetition.
            bool fifty_move = this->halfmove_clock >= 100;
            if (fifty_move) {
                result.reason = MatchResultReason::FiftyMove;
            } else if (++this->positions[current_fen] >= 3) {
                result.reason = MatchResultReason::Threefold;
                break;
            }

            this->render_frame(this->options.move_delay_ms);

            if (fifty_move) {
                break;
            }
        }
    }

    // When the game is over, report the final position and keep the window on screen for the
    // configured end delay. The two lines below print the final is_checkmate() flag and winner.
    result.winner = this->winner;
    result.plies = plies;
    if (this->renderer) {
        cout << this->board.is_checkmate() << endl;
        cout << this->winner << endl;
        this->render_frame(this->options.end_delay_ms);
    }
    return result;
}