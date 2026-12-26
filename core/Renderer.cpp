/**
 * @file Renderer.cpp
 * @brief Implementation of @ref Renderer: window, piece textures and the drawing loop.
 *
 * The drawing code is the code that used to live in `Board::setup_render`, `Board::update_render`
 * and `Board::get_piece_texture`; it only moved, so the output is unchanged.
 */

#include "Renderer.h"

// No window yet: creating it is deferred to the first update() call so that a Renderer that is
// never used costs nothing.
Renderer::Renderer()
    : window_created(false)
{
}

// Draws the position, creating the window (800x800, titled "Chengine++") on the first call.
// Draws 64 squares and, where present, the piece sprite on top of them, then displays the frame.
// Blocking; the caller is responsible for pumping the window's events.
void Renderer::update(const Board& board) {
    if (!this->window_created) {
        this->window.create(sf::VideoMode(SCREEN_WIDTH, SCREEN_HEIGHT), WINDOW_NAME);
        this->window_created = true;
    }
    this->window.clear();
    // `offset` increases once per rank so that the light/dark pattern alternates per rank and
    // per file: (offset + i) % 2 == 0 selects the light square colour.
    int offset = 1;
    for (int i=0; i<(int)board.mailbox.size(); i++) {
        if (i % 8 == 0) offset++;
        int x = (i % 8) * SQUARE_WIDTH;
        int y = (int)(i/8) * SQUARE_HEIGHT;
        sf::RectangleShape square(sf::Vector2f(SQUARE_WIDTH, SQUARE_HEIGHT));
        sf::Color color = ((offset + i) % 2 == 0) ? sf::Color(181, 151, 98) : sf::Color(128, 105, 66);
        square.setFillColor(color);
        square.setPosition(sf::Vector2f(x, y));
        this->window.draw(square);
        const sf::Texture* texture = this->get_piece_texture(board.mailbox[i]);
        if (texture != nullptr) {
            // The PNGs are smaller than a square, so each piece type gets a per-sprite offset to
            // centre it inside the 100x100 square.
            sf::Vector2f sprite_offset(0.f, 0.f);
            switch (board.mailbox[i] & PIECE_MASK) {
                case PAWN:
                case KNIGHT:
                case ROOK:
                    sprite_offset = sf::Vector2f(12.5f, 12.5f);
                    break;
                case BISHOP:
                case KING:
                    sprite_offset = sf::Vector2f(10.f, 10.f);
                    break;
                case QUEEN:
                    sprite_offset = sf::Vector2f(7.5f, 7.5f);
                    break;
                default:
                    break;
            }
            sf::Sprite sprite;
            sprite.setTexture(*texture);
            sprite.setPosition(sf::Vector2f(x, y) + sprite_offset);
            this->window.draw(sprite);
        }
    }
    this->window.display();
}

// Pumps every pending event; a close request closes the window (rendering continues to be a
// no-op afterwards, as it was when the window lived inside Board).
void Renderer::poll_events() {
    sf::Event event;
    while (this->window.pollEvent(event)) {
        if (event.type == sf::Event::Closed) {
            this->window.close();
        }
    }
}

bool Renderer::is_open() {
    return this->window.isOpen();
}

void Renderer::close() {
    this->window.close();
}

// Returns the texture for a piece, loading it on first use from a path relative to the working
// directory (assets/whitePawn.png, ...). Index 0 is unused; 1..6 are White, 7..12 are Black.
// Returns nullptr for EMPTY, out-of-range pieces and missing asset files.
const sf::Texture* Renderer::get_piece_texture(int piece) {
    static const char* files[13] = {
        nullptr,
        "assets/whitePawn.png",
        "assets/whiteBishop.png",
        "assets/whiteKnight.png",
        "assets/whiteRook.png",
        "assets/whiteQueen.png",
        "assets/whiteKing.png",
        "assets/blackPawn.png",
        "assets/blackBishop.png",
        "assets/blackKnight.png",
        "assets/blackRook.png",
        "assets/blackQueen.png",
        "assets/blackKing.png"
    };

    int piece_type = piece & PIECE_MASK;
    if (piece_type <= 0) {
        return nullptr;
    }
    int index = ((piece & COLOR_MASK) == WHITE) ? piece_type : piece_type + 6;
    if (index <= 0 || index > 12) {
        return nullptr;
    }
    if (!this->piece_textures_loaded[index]) {
        if (!this->piece_textures[index].loadFromFile(files[index])) {
            return nullptr;
        }
        this->piece_textures_loaded[index] = true;
    }
    return &this->piece_textures[index];
}
