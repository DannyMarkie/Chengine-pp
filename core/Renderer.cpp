/**
 * @file Renderer.cpp
 * @brief Implementation of @ref Renderer: window, piece textures and the drawing loop.
 *
 * The drawing code is the code that used to live in `Board::setup_render`, `Board::update_render`
 * and `Board::get_piece_texture`; it only moved, so the output is unchanged.
 */

#include "Renderer.h"
#include <cmath>
#include <cstdio>

namespace {
    // Spectator layout geometry (dark "match manager" view). The board stays 8x8 squares of 100
    // px like the legacy view; the extra width holds the sidebar and the two eval bars.
    const unsigned int SPEC_WINDOW_WIDTH = 1240;
    const unsigned int SPEC_WINDOW_HEIGHT = 880;
    const float SPEC_SQUARE = 100.f;
    const float SPEC_SIDEBAR_WIDTH = 300.f;
    const float SPEC_BOARD_X = 368.f;
    const float SPEC_BOARD_Y = 56.f;
    const float SPEC_BAR_WIDTH = 36.f;
    const float SPEC_BAR_LEFT_X = 316.f;
    const float SPEC_BAR_RIGHT_X = 1184.f;
    const float SPEC_BAR_Y = 56.f;
    const float SPEC_BAR_HEIGHT = 800.f;

    // Dark theme palette.
    const sf::Color COLOR_BG(17, 19, 24);
    const sf::Color COLOR_SIDEBAR(24, 27, 34);
    const sf::Color COLOR_LINE(48, 54, 68);
    const sf::Color COLOR_TEXT(236, 240, 247);
    const sf::Color COLOR_TEXT_DIM(134, 144, 162);
    const sf::Color COLOR_ACCENT_A(72, 195, 255);
    const sf::Color COLOR_ACCENT_B(255, 140, 82);
    const sf::Color COLOR_BAR_TRACK(29, 33, 42);
    const sf::Color COLOR_BAR_OUTLINE(68, 76, 92);
    const sf::Color COLOR_SQUARE_LIGHT(156, 170, 188);
    const sf::Color COLOR_SQUARE_DARK(78, 92, 112);
    const sf::Color COLOR_BOARD_FRAME(58, 66, 82);
    const sf::Color COLOR_LAST_MOVE(246, 204, 92, 78);

    // Formats an evaluation in centipawns as a pawn score (e.g. "+0.35") or "M"/"-M" for mates.
    string format_eval(double eval_cp) {
        if (eval_cp > 10000.0) return "M";
        if (eval_cp < -10000.0) return "-M";
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%+.2f", eval_cp / 100.0);
        return string(buffer);
    }
}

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

// Loads a font once for the spectator text. The engine ships no font file, so common system
// fonts are tried; when none can be loaded the layout is drawn without text.
void Renderer::load_font() {
    if (this->font_load_attempted) return;
    this->font_load_attempted = true;
    static const char* candidates[] = {
        "assets/font.ttf",
        "assets/DejaVuSans.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/segoeuib.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/calibri.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf"
    };
    for (const char* path : candidates) {
        if (this->font.loadFromFile(path)) {
            this->font_loaded = true;
            return;
        }
    }
}

void Renderer::draw_text(const string& text, float x, float y, unsigned int size, sf::Color color) {
    if (!this->font_loaded || text.empty()) return;
    sf::Text drawable;
    drawable.setFont(this->font);
    drawable.setString(text);
    drawable.setCharacterSize(size);
    drawable.setFillColor(color);
    drawable.setPosition(x, y);
    this->window.draw(drawable);
}

float Renderer::text_width(const string& text, unsigned int size) {
    if (!this->font_loaded || text.empty()) return 0.f;
    sf::Text drawable;
    drawable.setFont(this->font);
    drawable.setString(text);
    drawable.setCharacterSize(size);
    return drawable.getLocalBounds().width;
}

// Shrinks the character size until the text fits the available width (keeps long bot names
// readable inside the sidebar instead of clipping them).
void Renderer::draw_text_fit(const string& text, float x, float y, float max_width,
                             unsigned int preferred_size, unsigned int min_size, sf::Color color) {
    if (!this->font_loaded) return;
    unsigned int size = preferred_size;
    while (size > min_size && this->text_width(text, size) > max_width) {
        size--;
    }
    this->draw_text(text, x, y, size, color);
}

// One vertical share bar filled from the bottom: the track, the coloured share, a faint 50%
// tick and the outline on top.
void Renderer::draw_eval_bar(float x, float y, float width, float height, float fraction,
                             sf::Color fill_color) {
    if (fraction < 0.f) fraction = 0.f;
    if (fraction > 1.f) fraction = 1.f;
    sf::RectangleShape track(sf::Vector2f(width, height));
    track.setPosition(x, y);
    track.setFillColor(COLOR_BAR_TRACK);
    this->window.draw(track);

    const float inner_x = x + 2.f;
    const float inner_y = y + 2.f;
    const float inner_width = width - 4.f;
    const float inner_height = height - 4.f;
    const float fill_height = inner_height * fraction;
    if (fill_height > 0.f) {
        sf::RectangleShape fill(sf::Vector2f(inner_width, fill_height));
        fill.setPosition(inner_x, inner_y + inner_height - fill_height);
        fill.setFillColor(fill_color);
        this->window.draw(fill);
    }

    sf::RectangleShape tick(sf::Vector2f(inner_width, 1.f));
    tick.setPosition(inner_x, inner_y + inner_height * 0.5f);
    tick.setFillColor(sf::Color(255, 255, 255, 70));
    this->window.draw(tick);

    sf::RectangleShape outline(sf::Vector2f(width, height));
    outline.setPosition(x, y);
    outline.setFillColor(sf::Color::Transparent);
    outline.setOutlineColor(COLOR_BAR_OUTLINE);
    outline.setOutlineThickness(2.f);
    this->window.draw(outline);
}

// Spectator entry point: opens the larger dark window on first use, draws the layout, displays.
void Renderer::update_spectator(const Board& board, const SpectatorInfo& info) {
    if (!this->window_created) {
        this->window.create(sf::VideoMode(SPEC_WINDOW_WIDTH, SPEC_WINDOW_HEIGHT),
                            "Chengine++ - Match");
        this->window_created = true;
    }
    this->load_font();
    this->window.clear(COLOR_BG);
    this->draw_spectator(board, info);
    this->window.display();
}

// Draws the dark match-manager layout: left sidebar (bot names, score, search stats), two eval
// bars labelled "bot A eval" / "bot B eval", and the board in the centre with the last move
// highlighted.
void Renderer::draw_spectator(const Board& board, const SpectatorInfo& info) {
    const float text_x = 30.f;
    const float value_right = 274.f;

    // --- Sidebar panel ---
    sf::RectangleShape sidebar(sf::Vector2f(SPEC_SIDEBAR_WIDTH, (float)SPEC_WINDOW_HEIGHT));
    sidebar.setPosition(0.f, 0.f);
    sidebar.setFillColor(COLOR_SIDEBAR);
    this->window.draw(sidebar);
    sf::RectangleShape side_edge(sf::Vector2f(1.f, (float)SPEC_WINDOW_HEIGHT));
    side_edge.setPosition(SPEC_SIDEBAR_WIDTH - 1.f, 0.f);
    side_edge.setFillColor(COLOR_LINE);
    this->window.draw(side_edge);

    auto draw_divider = [&](float y) {
        sf::RectangleShape line(sf::Vector2f(244.f, 1.f));
        line.setPosition(text_x, y);
        line.setFillColor(COLOR_LINE);
        this->window.draw(line);
    };

    // Bot A / Bot B name blocks with an accent stripe matching the eval bars.
    sf::RectangleShape stripe_a(sf::Vector2f(4.f, 44.f));
    stripe_a.setPosition(16.f, 42.f);
    stripe_a.setFillColor(COLOR_ACCENT_A);
    this->window.draw(stripe_a);
    this->draw_text("Bot A", text_x, 38.f, 15, COLOR_TEXT_DIM);
    this->draw_text_fit(info.bot_a_name, text_x, 58.f, 234.f, 24, 13, COLOR_TEXT);

    sf::RectangleShape stripe_b(sf::Vector2f(4.f, 44.f));
    stripe_b.setPosition(16.f, 110.f);
    stripe_b.setFillColor(COLOR_ACCENT_B);
    this->window.draw(stripe_b);
    this->draw_text("Bot B", text_x, 106.f, 15, COLOR_TEXT_DIM);
    this->draw_text_fit(info.bot_b_name, text_x, 126.f, 234.f, 24, 13, COLOR_TEXT);

    draw_divider(182.f);

    // Score rows: label left, value right-aligned in the bot's accent colour.
    auto draw_stat_row = [&](float y, const string& label, const string& value, sf::Color color) {
        this->draw_text(label, text_x, y, 18, COLOR_TEXT_DIM);
        float width = this->text_width(value, 20);
        this->draw_text(value, value_right - width, y - 1.f, 20, color);
    };
    draw_stat_row(204.f, "Bot A wins", to_string(info.a_wins), COLOR_ACCENT_A);
    draw_stat_row(242.f, "Draws", to_string(info.draws), COLOR_TEXT);
    draw_stat_row(280.f, "Bot B wins", to_string(info.b_wins), COLOR_ACCENT_B);

    draw_divider(324.f);

    // Search statistics.
    this->draw_text("Current search depth", text_x, 344.f, 15, COLOR_TEXT_DIM);
    this->draw_text(to_string(info.search_depth), text_x, 366.f, 28, COLOR_TEXT);

    this->draw_text("TT matches", text_x, 420.f, 15, COLOR_TEXT_DIM);
    if (info.tt_hit_percent >= 0) {
        this->draw_text(to_string(info.tt_hit_percent) + "%", text_x, 442.f, 28, COLOR_TEXT);
    } else {
        this->draw_text("n/a", text_x, 442.f, 28, COLOR_TEXT_DIM);
    }

    // Evaluation, converted to each bot's perspective, as a logistic share so 50% = equal.
    double eval_for_a = (double)info.eval_cp_white * (info.bot_a_is_white ? 1.0 : -1.0);
    if (eval_for_a > 2000.0) eval_for_a = 2000.0;
    if (eval_for_a < -2000.0) eval_for_a = -2000.0;
    const double fraction_a = 1.0 / (1.0 + std::exp(-eval_for_a / 400.0));
    const double fraction_b = 1.0 - fraction_a;

    // Eval bar labels above the bars (value shown from that bot's perspective).
    const string label_a = "bot A eval  " + format_eval(eval_for_a);
    const string label_b = "bot B eval  " + format_eval(-eval_for_a);
    this->draw_text(label_a, SPEC_BAR_LEFT_X - 6.f, 16.f, 15, COLOR_ACCENT_A);
    const float width_b = this->text_width(label_b, 15);
    this->draw_text(label_b, 1232.f - width_b, 16.f, 15, COLOR_ACCENT_B);

    this->draw_eval_bar(SPEC_BAR_LEFT_X, SPEC_BAR_Y, SPEC_BAR_WIDTH, SPEC_BAR_HEIGHT,
                        (float)fraction_a, COLOR_ACCENT_A);
    this->draw_eval_bar(SPEC_BAR_RIGHT_X, SPEC_BAR_Y, SPEC_BAR_WIDTH, SPEC_BAR_HEIGHT,
                        (float)fraction_b, COLOR_ACCENT_B);

    // Footer: game counter (when a run is being spectated).
    if (info.total_games > 0) {
        string footer = "Game " + to_string(info.game_number) + " / " + to_string(info.total_games);
        this->draw_text(footer, text_x, 838.f, 15, COLOR_TEXT_DIM);
    }

    // --- Board ---
    for (int i = 0; i < (int)board.mailbox.size(); i++) {
        int row = i / 8;   // 0 = rank 8 (top)
        int col = i % 8;   // 0 = file a
        bool light = ((row + col) % 2 == 0);
        float x = SPEC_BOARD_X + col * SPEC_SQUARE;
        float y = SPEC_BOARD_Y + row * SPEC_SQUARE;
        sf::RectangleShape square(sf::Vector2f(SPEC_SQUARE, SPEC_SQUARE));
        square.setPosition(x, y);
        square.setFillColor(light ? COLOR_SQUARE_LIGHT : COLOR_SQUARE_DARK);
        this->window.draw(square);
        if (i == info.last_move_from || i == info.last_move_to) {
            sf::RectangleShape highlight(sf::Vector2f(SPEC_SQUARE, SPEC_SQUARE));
            highlight.setPosition(x, y);
            highlight.setFillColor(COLOR_LAST_MOVE);
            this->window.draw(highlight);
        }
        const sf::Texture* texture = this->get_piece_texture(board.mailbox[i]);
        if (texture != nullptr) {
            // Same per-piece centring offsets as the legacy board view.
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

    // Subtle frame around the board.
    sf::RectangleShape border(sf::Vector2f(SPEC_SQUARE * 8.f, SPEC_SQUARE * 8.f));
    border.setPosition(SPEC_BOARD_X, SPEC_BOARD_Y);
    border.setFillColor(sf::Color::Transparent);
    border.setOutlineColor(COLOR_BOARD_FRAME);
    border.setOutlineThickness(2.f);
    this->window.draw(border);
}
