/**
 * @file Renderer.h
 * @brief SFML window that draws a @ref Board position.
 *
 * Rendering used to live inside @ref Board, which meant every board owned an `sf::RenderWindow`
 * and thirteen `sf::Texture`s even when nothing was ever drawn. The window, the textures and the
 * drawing code live here instead, so @ref Board is plain rules code and `core/` only needs SFML
 * for this one class.
 *
 * Typical usage (see `Match`):
 * @code
 * Renderer renderer;
 * ...
 * renderer.update(board);     // opens the window on the first call and draws the position
 * renderer.poll_events();     // let the window be closed
 * @endcode
*/
#ifndef RENDERER_H
#define RENDERER_H

#include <array>
#include <string>
#define SFML_STATIC
#include <SFML/Graphics.hpp>
#include "Board.h"

/** @name Rendering constants @{ */
#define SCREEN_WIDTH 800
#define SCREEN_HEIGHT 800
#define SQUARE_WIDTH SCREEN_WIDTH / 8
#define SQUARE_HEIGHT SCREEN_HEIGHT / 8
#define WINDOW_NAME "Chengine++"
/** @} */

/**
 * @brief Live statistics shown in the spectator (match manager) layout.
 *
 * Plain data only (no SFML types) so @ref Match can fill it in without caring about rendering.
 */
struct SpectatorInfo {
    string bot_a_name;         ///< Display name of bot A
    string bot_b_name;         ///< Display name of bot B
    int a_wins = 0;            ///< Games bot A has won so far in the run
    int draws = 0;             ///< Drawn games so far in the run
    int b_wins = 0;            ///< Games bot B has won so far in the run
    bool bot_a_is_white = true;///< True when bot A plays White in the current game
    int game_number = 0;       ///< 1-based index of the current game (0 = hide)
    int total_games = 0;       ///< Total games in the run (0 = hide)
    int search_depth = 0;      ///< Depth of the last completed search (plies)
    int tt_hit_percent = -1;   ///< Transposition-table hit rate in percent (-1 = n/a)
    int eval_cp_white = 0;     ///< Last evaluation in centipawns, positive = good for White
    int last_move_from = -1;   ///< Origin square of the last move (-1 = none)
    int last_move_to = -1;     ///< Destination square of the last move (-1 = none)
};

/**
 * @brief Draws a @ref Board in an SFML window.
 *
 * The window is created lazily by the first @ref update call, so constructing a `Renderer`
 * neither opens a window nor needs the `assets/` directory. After that the window is reused for
 * every frame; closing it (through @ref poll_events or @ref close) stops the rendering without
 * re-opening it.
*/
class Renderer {
    private:
        /** @brief The output window; only valid after the first @ref update call. */
        sf::RenderWindow window;

        /** @brief Whether @ref window has been created already. */
        bool window_created;

        /** @brief Lazily loaded piece textures, indexed by piece value `1..12`. */
        std::array<sf::Texture, 13> piece_textures;

        /** @brief Whether `piece_textures[i]` has been loaded successfully. */
        std::array<bool, 13> piece_textures_loaded = {};

        /** @brief Font used by the spectator layout's sidebar and labels. */
        sf::Font font;

        /** @brief Whether @ref font was loaded successfully (text is skipped otherwise). */
        bool font_loaded = false;

        /** @brief Whether a font-load attempt has been made already. */
        bool font_load_attempted = false;

        /**
         * @brief Loads a system font once for the spectator text (no-op if already tried).
         */
        void load_font();

        /**
         * @brief Draws text with the loaded font, if any.
         *
         * @param text Text to draw.
         * @param x Left edge of the text.
         * @param y Top edge of the text.
         * @param size Character size in pixels.
         * @param color Fill colour.
         */
        void draw_text(const string& text, float x, float y, unsigned int size, sf::Color color);

        /**
         * @brief Measures the pixel width of @p text at @p size (0 when no font is loaded).
         */
        float text_width(const string& text, unsigned int size);

        /**
         * @brief Draws @p text shrinking the font size until it fits @p max_width.
         */
        void draw_text_fit(const string& text, float x, float y, float max_width,
                           unsigned int preferred_size, unsigned int min_size, sf::Color color);

        /**
         * @brief Draws one vertical evaluation bar (track, filled share, centre tick).
         */
        void draw_eval_bar(float x, float y, float width, float height, float fraction,
                           sf::Color fill_color);

        /**
         * @brief Draws the dark spectator layout: sidebar, eval bars and board.
         */
        void draw_spectator(const Board& board, const SpectatorInfo& info);

        /**
         * @brief Loads a piece texture once and returns a pointer to it.
         *
         * The file is `assets/white<Type>.png` or `assets/black<Type>.png`, loaded relative to
         * the current working directory and cached in @ref piece_textures.
         *
         * @param piece Packed piece value (`EMPTY` or out-of-range values yield `nullptr`).
         * @return Pointer to the cached texture, or `nullptr` for an empty square or when the
         *         asset cannot be loaded.
        */
        const sf::Texture* get_piece_texture(int piece);

    public:
        /**
         * @brief Constructs a renderer without opening a window.
        */
        Renderer();

        /**
         * @brief Draws @p board, creating the window on the first call.
         *
         * Clears the window, draws the 64 squares and the piece sprites and displays the frame.
         * Blocking; the caller is responsible for pumping the window's events with
         * @ref poll_events.
         *
         * @param board Position to draw; only read, never modified.
        */
        void update(const Board& board);

        /**
         * @brief Draws the full spectator layout for the match manager (dark mode).
         *
         * Opens the larger window on the first call and draws a left sidebar (bot names, wins,
         * draws, search depth, TT hit rate), two evaluation bars labelled "bot A eval" and
         * "bot B eval" flanking an 800x800 dark board, and highlights the last move.
         *
         * @param board Position to draw; only read, never modified.
         * @param info Live match statistics shown in the sidebar and eval bars.
         */
        void update_spectator(const Board& board, const SpectatorInfo& info);

        /**
         * @brief Pumps the pending window events.
         *
         * A close request (`sf::Event::Closed`) closes the window; further @ref update calls then
         * draw nothing until it is opened again, which this class never does on its own.
        */
        void poll_events();

        /**
         * @brief Returns whether the window is currently open.
         *
         * @return True when the window exists and has not been closed.
        */
        bool is_open();

        /**
         * @brief Closes the window if it is open.
        */
        void close();
};

#endif
