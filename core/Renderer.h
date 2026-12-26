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
