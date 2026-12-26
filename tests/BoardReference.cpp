/**
 * @file BoardReference.cpp
 * @brief Implementation of @ref BoardReference: FEN, move generation, make/unmake and rules.
 *
 * Rendering lives in `core/Renderer.cpp`; see docs/board.md for a walkthrough of the algorithms
 * used here.
 */

#include "BoardReference.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <sstream>

namespace {
    /**
     * @brief Legacy colour -> pawn direction map.
     *
     * Not used by the current implementation (the direction is computed from `turn` or `color`
     * directly); kept because earlier revisions looked the direction up here. File-local so that
     * linking this file next to `core/Board.cpp` does not clash on the symbol.
     */
    std::unordered_map<int, int> pawn_directions = {
        {8, -8},
        {16, 8}
    };
}

// Standard starting position, no window.
BoardReference::BoardReference()
    : render(false), fen_string(START_FEN)
{
    load_fen(this->fen_string);
}

// Arbitrary position; the render flag only records that the caller wants it drawn (see Renderer).
BoardReference::BoardReference(string fen_string, bool render) 
    : render(render), fen_string(fen_string)
{
    load_fen(this->fen_string);
}

namespace {
    /**
     * @brief FEN piece letter (lower case) to piece type map used by @ref BoardReference::load_fen.
     *
     * Shared by every board: the map never changes, so building one per board only cost time and
     * a heap allocation.
    */
    const unordered_map<char, int> piece_type_from_symbol = {
        {'k', KING},
        {'p', PAWN},
        {'n', KNIGHT},
        {'b', BISHOP},
        {'r', ROOK},
        {'q', QUEEN}
    };

    /**
     * @brief Independent check of the movement table for one square.
     *
     * Computes the same ray lengths straight from the file/rank geometry instead of walking the
     * board the way the table builder does, so a mistake in the walk shows up as a mismatch.
     * Called once per square when the shared table is built (see @ref build_steps_in_direction).
     *
     * @param square Square index `0..63`.
     * @return True when @ref BoardReference::steps_in_direction matches the simple formula for @p square.
    */
    bool steps_in_direction_is_correct(int square) {
        int rank = square / 8;
        int file = square % 8;
        // Orthogonal rays, in direction order -8, -1, +1, +8 (north, west, east, south).
        const int orthogonal_steps[4] = {rank, file, 7 - file, 7 - rank};
        // Diagonal rays, in direction order -9, -7, +7, +9.
        const int diagonal_steps[4] = {
            std::min(rank, file),
            std::min(rank, 7 - file),
            std::min(7 - rank, file),
            std::min(7 - rank, 7 - file)
        };
        for (int i = 0; i < 4; i++) {
            if (BoardReference::steps_in_direction[square][i] != orthogonal_steps[i]) return false;
            if (BoardReference::steps_in_direction[square][i + DIAGONAL_OFFSET] != diagonal_steps[i]) return false;
        }
        // Knight jumps: a jump stays on the board when the destination keeps the file/rank delta
        // of the jump itself. CENTRAL_SQUARE only supplies those deltas (it is not the square the
        // knight stands on).
        for (int i = 0; i < 8; i++) {
            int direction = knight_directions[i];
            int target = square + direction;
            int rank_difference = (CENTRAL_SQUARE + direction) / 8 - CENTRAL_SQUARE / 8;
            int file_difference = (CENTRAL_SQUARE + direction) % 8 - CENTRAL_SQUARE % 8;
            bool on_board = (target >= 0 && target < 64) &&
                            ((target % 8) - file == file_difference) &&
                            ((target / 8) - rank == rank_difference);
            if (BoardReference::steps_in_direction[square][i + KNIGHT_OFFSET] != (on_board ? 1 : 0)) return false;
        }
        return true;
    }

    /**
     * @brief Builds the shared @ref BoardReference::steps_in_direction table.
     *
     * Fills `steps[square][0..15]`:
     *   0..3   orthogonal rays: number of squares that can be walked before leaving the board
     *   4..7   diagonal rays:   number of squares that can be walked before leaving the board
     *   8..15  knight jumps:    1 when the jump stays on the board, 0 otherwise
     * The ray loops advance until the next square leaves the board, so the stored value is
     * (steps - 1). The file/rank checks reject wrapped coordinates (e.g. a1 + (-1) is not h2).
     *
     * The result is a pure function of the square and therefore identical for every board, so it
     * is built once per process (see the @ref BoardReference::steps_in_direction definition below) instead
     * of once per @ref BoardReference construction.
     *
     * @return The 64x16 table.
    */
    array<array<int, 16>, 64> build_steps_in_direction() {
        array<array<int, 16>, 64> steps_in_direction = {};
        for (int square=0; square<64; square++) {
            int rank = (int)(square / 8);
            int file = square % 8;
            // Orthogonal directions
            for (int i=0; i<4; i++) {
                int direction = orthogonal_directions[i];
                int steps = 1;
                int next_square = square + (direction*steps);
                int next_rank = (int)(next_square / 8);
                int next_file = next_square % 8;
                while ((next_rank < 8 && next_rank >= 0 && next_file < 8 && next_file >=0) && ((abs(next_file - file) == steps || abs(next_rank - rank) == steps) && (abs(next_file - file) + abs(next_rank - rank) == steps)) && (next_square >= 0 && next_square < 64)) {
                    steps++;
                    next_square = square + (direction*steps);
                    next_rank = (int)(next_square / 8);
                    next_file = next_square % 8;
                }
                steps_in_direction[square][i] = steps - 1;
            }

            // Diagonal directions
            for (int i=DIAGONAL_OFFSET; i<(DIAGONAL_OFFSET+4); i++) {
                int direction = diagonal_directions[i-4];
                int steps = 1;
                int next_square = square + (direction*steps);
                int next_rank = (int)(next_square / 8);
                int next_file = next_square % 8;
                while ((next_rank < 8 && next_rank >= 0 && next_file < 8 && next_file >=0) && (abs(next_file - file) == steps && abs(next_rank - rank) == steps) && (next_square >= 0 && next_square < 64)) {
                    steps++;
                    next_square = square + (direction*steps);
                    next_rank = (int)(next_square / 8);
                    next_file = next_square % 8;
                }
                steps_in_direction[square][i] = steps - 1;
            }

            // Knight directions
            for (int i=KNIGHT_OFFSET; i<(KNIGHT_OFFSET+8); i++) {
                int direction = knight_directions[i-8];
                int steps = 0;
                int next_square = square + direction;
                int next_file = next_square % 8;
                int next_rank = (int)(next_square / 8);
                int rank_difference = (int)((CENTRAL_SQUARE + direction) / 8) - (int)(CENTRAL_SQUARE / 8);
                int file_difference = ((CENTRAL_SQUARE + direction) % 8) - (CENTRAL_SQUARE % 8);
                if ((next_file - file == file_difference) && (next_rank - rank == rank_difference) && (next_square >= 0 && next_square < 64)) {
                    steps++;
                }
                steps_in_direction[square][i] = steps;
            }
        }
        return steps_in_direction;
    }
}

// The one shared movement table (declared `static const` in BoardReference.h). It is initialised once per
// process, the first time anything touches it, so no BoardReference constructor has to rebuild it. Each
// square is cross-checked against the independent formula in steps_in_direction_is_correct().
const array<array<int, 16>, 64> BoardReference::steps_in_direction = [] {
    array<array<int, 16>, 64> table = build_steps_in_direction();
    for (int square = 0; square < 64; square++) {
        assert(steps_in_direction_is_correct(square));
    }
    return table;
}();

// WHITE (8) -> 0, BLACK (16) -> 1: the row of the colour inside attacked_squares.
int BoardReference::turn_to_attacked_map(int color) {
    return ((color / 8) - 1);
}

array<int, 64> BoardReference::get_board() {
    return this->board;
}

// Serialises the position into four FEN fields:
//   <placement> <side to move> <castling rights> <en passant square>
// The halfmove clock and fullmove number are intentionally not emitted; load_fen accepts the
// result unchanged, which is what makes BoardReference(board.get_fen(), false) a usable clone.
string BoardReference::get_fen() {
    string fen = "";
    // Indexed by (piece & PIECE_MASK) - 1, i.e. PAWN..KING. Upper-cased for White below.
    string symbols_from_piece[6] = {"p", "b", "n", "r", "q", "k"};
    int empty_squares_rank = 0;
    for (int rank=0; rank<8; rank++) {
        empty_squares_rank = 0;
        for (int file=0; file<8; file++) {
            int piece = this->board[(rank * 8) + file];
            // A non-zero colour means the square is occupied (EMPTY has colour 0).
            if ((piece & COLOR_MASK) != 0) {
                // Flush the run of empty squares before writing the piece.
                if (empty_squares_rank > 0) {
                    fen += to_string(empty_squares_rank);
                    empty_squares_rank = 0;
                }
                string str = symbols_from_piece[(piece & PIECE_MASK)-1];
                if ((piece & COLOR_MASK) == WHITE) {
                    for (auto & c: str) c = toupper(c);
                }
                fen += str;
            } else {
                empty_squares_rank++;
            }
        }
        if (empty_squares_rank > 0) {
            fen += to_string(empty_squares_rank);
            empty_squares_rank = 0;
        }
        if (rank != 7) {
            fen += "/";
        }
    }
    fen += ((this->turn & COLOR_MASK) == WHITE) ? " w" : " b";
    fen += " ";
    string castling_rights = "";
    if (this->white_castle_kingside) castling_rights += "K";
    if (this->white_castle_queenside) castling_rights += "Q";
    if (this->black_castle_kingside) castling_rights += "k";
    if (this->black_castle_queenside) castling_rights += "q";
    fen += castling_rights.empty() ? "-" : castling_rights;
    fen += " ";
    // Square index -> algebraic name: file = index % 8 ('a'..'h'), rank = 8 - index / 8.
    if (this->en_passant_square >= 0) {
        fen += (char)('a' + (this->en_passant_square % 8));
        fen += (char)('0' + (8 - (this->en_passant_square / 8)));
    } else {
        fen += "-";
    }
    return fen;
}

// Loads a position from a FEN string. The halfmove clock and fullmove number are parsed but
// not stored; Match tracks the fifty-move counter itself.
void BoardReference::load_fen(string fen_string) {
    for (auto & square : this->board) {
        square = EMPTY;
    }
    this->history_size = 0;
    this->en_passant_square = -1;
    this->white_king_square = -1;
    this->black_king_square = -1;

    std::stringstream fen_stream(fen_string);
    string board_fen;
    string turn_string;
    string castling_rights;
    string ep_string;
    string halfmove_clock;
    string fullmove_number;
    fen_stream >> board_fen >> turn_string >> castling_rights >> ep_string >> halfmove_clock >> fullmove_number;

    this->turn = (turn_string.find('w') != std::string::npos) ? WHITE : BLACK;

    this->white_castle_kingside = (castling_rights.find('K') != string::npos);
    this->white_castle_queenside = (castling_rights.find('Q') != string::npos);
    this->black_castle_kingside = (castling_rights.find('k') != string::npos);
    this->black_castle_queenside = (castling_rights.find('q') != string::npos);

    // En passant square, e.g. "e3" -> file 'e' = 4, rank 3 -> row 8 - 3 = 5 -> 5 * 8 + 4 = 44.
    // "-" (or anything malformed) leaves en_passant_square at -1.
    if (ep_string.size() == 2 &&
        ep_string[0] >= 'a' && ep_string[0] <= 'h' &&
        ep_string[1] >= '1' && ep_string[1] <= '8') {
        int ep_file = ep_string[0] - 'a';
        int ep_rank = 8 - (ep_string[1] - '0');
        this->en_passant_square = ep_rank * 8 + ep_file;
    }

    int file = 0;
    int rank = 0;

    // Placement: digits skip empty squares, '/' starts a new rank, letters place a piece.
    // Upper case is White, lower case is Black.
    for (auto symbol : board_fen) {
        if (symbol == '/') {
            file = 0;
            rank++;
        } else {
            if (isdigit(symbol)) {
                file += symbol - '0'; // Subtract '0' because characters are stored as ASCII values
            } else {
                int piece_color = (isupper(symbol) ? WHITE : BLACK);
                int piece_type = piece_type_from_symbol.at(tolower(symbol));
                int square = (rank * 8) + file;
                this->board[square] = piece_color | piece_type;
                // Keep the tracked king squares in step with the placement (a position may have
                // no king of one colour, in which case the square stays -1).
                if (piece_type == KING) {
                    if (piece_color == WHITE) {
                        this->white_king_square = square;
                    } else {
                        this->black_king_square = square;
                    }
                }
                file++;
            }
        }
    }
    return;
}

// Counts the squares a "superpiece" on `square` could move to (knight + rook + bishop + king).
// Used by the bots' evaluation for the king-safety term. Rays stop at the first blocking piece:
// an enemy piece is counted, a friendly piece is not, and nothing beyond it is counted.
int BoardReference::square_mobility(int square, int color) {
    if (square < 0 || square >= 64) {
        return 0;
    }
    int n_moves = 0;

    // Knight attacked places
    for (int i=0; i<8; i++) {
        int direction = knight_directions[i];
        int next_square = square + direction;
        if (this->steps_in_direction[square][i+KNIGHT_OFFSET] != 1) {
            continue;
        }
        if (next_square < 0 || next_square >= 64) {
            continue;
        }
        if ((this->board[next_square] & COLOR_MASK) == color) {
            continue;
        }
        n_moves++;
    }

    // Orthogonally attacked places
    for (int i=0; i<4; i++) {
        int direction = orthogonal_directions[i];
        int max_steps = this->steps_in_direction[square][i];
        for (int step=1; step<=max_steps; step++) {
            int next_square = square + (direction * step);
            int next_color = this->board[next_square] & COLOR_MASK;
            if (next_color == color) {
                break;
            }
            n_moves++;
            if (next_color != EMPTY) {
                break;
            }
        }
    }

    // Diagonally attacked places
    for (int i=0; i<4; i++) {
        int direction = diagonal_directions[i];
        int max_steps = this->steps_in_direction[square][i+DIAGONAL_OFFSET];
        for (int step=1; step<=max_steps; step++) {
            int next_square = square + (direction * step);
            int next_color = this->board[next_square] & COLOR_MASK;
            if (next_color == color) {
                break;
            }
            n_moves++;
            if (next_color != EMPTY) {
                break;
            }
        }
    }
    return n_moves;
}

// Answers "is `target` attacked by the opponent of `color`?" by looking outward from `target`.
// Every ray is limited by steps_in_direction[target] so wrapped squares (e.g. a1 + (-1) == h2)
// are never read. A ray stops at the first friendly piece; the first enemy piece on a ray
// attacks the target when it is the right slider (or an adjacent king).
bool BoardReference::target_is_attacked(int target, int color) {
    if (target < 0 || target >= 64) {
        return false;
    }
    int target_rank = (int)(target / 8);
    int target_file = target % 8;

    // Pawn attacked places
    int pawn_direction = (color == WHITE) ? -8 : 8;
    int pawn_attacking_directions[] = {pawn_direction+1, pawn_direction-1};
    for (auto direction : pawn_attacking_directions) {
        int next_square = target + direction;
        if (next_square < 0 || next_square >= 64) {
            continue;
        }
        int next_rank = (int)(next_square / 8);
        int next_file = next_square % 8;
        if ((next_rank - target_rank) != (pawn_direction / 8)) {
            continue;
        }
        if (abs(next_file - target_file) != 1) {
            continue;
        }
        if (((this->board[next_square] & PIECE_MASK) == PAWN) && ((this->board[next_square] & COLOR_MASK) == (~color & COLOR_MASK))) {
            return true;
        }
    }

    // Knight attacked places
    for (int i=0; i<8; i++) {
        if (this->steps_in_direction[target][i+KNIGHT_OFFSET] != 1) {
            continue;
        }
        int direction = knight_directions[i];
        int next_square = target + direction;
        if (next_square < 0 || next_square >= 64) {
            continue;
        }
        if ((this->board[next_square] & PIECE_MASK) == KNIGHT && (this->board[next_square] & COLOR_MASK) == (~color & COLOR_MASK)) {
            return true;
        }
    }

    // Orthogonally attacked places
    for (int i=0; i<4; i++) {
        int direction = orthogonal_directions[i];
        int max_steps = this->steps_in_direction[target][i];
        for (int step=1; step<=max_steps; step++) {
            int next_square = target + (direction * step);
            int next_color = this->board[next_square] & COLOR_MASK;
            if (next_color == color) {
                break;
            }
            if (next_color == (~color & COLOR_MASK)) {
                int piece = this->board[next_square] & PIECE_MASK;
                if (piece == QUEEN || piece == ROOK || (piece == KING && step == 1)) {
                    return true;
                }
                break;
            }
        }
    }

    // Diagonally attacked places
    for (int i=0; i<4; i++) {
        int direction = diagonal_directions[i];
        int max_steps = this->steps_in_direction[target][i+DIAGONAL_OFFSET];
        for (int step=1; step<=max_steps; step++) {
            int next_square = target + (direction * step);
            int next_color = this->board[next_square] & COLOR_MASK;
            if (next_color == color) {
                break;
            }
            if (next_color == (~color & COLOR_MASK)) {
                int piece = this->board[next_square] & PIECE_MASK;
                if (piece == QUEEN || piece == BISHOP || (piece == KING && step == 1)) {
                    return true;
                }
                break;
            }
        }
    }
    return false;
}

// Returns the tracked king square of a colour (-1 when the position has no king of that colour).
int BoardReference::get_king_square(int color) {
    return (color == WHITE) ? this->white_king_square : this->black_king_square;
}

// Asks target_is_attacked about the tracked king square instead of scanning the board for the
// king. Positions without a king of that colour (which some tests use) are reported as "not in
// check".
bool BoardReference::is_in_check(int color) {
    int king_square = this->get_king_square(color);
    if (king_square < 0) {
        return false;
    }
    return this->target_is_attacked(king_square, color);
    // return this->attacked_squares[this->turn_to_attacked_map(opposite_color)][king_square];
}

// Checkmate = the side to move is in check and has no legal move. Stalemate is the same test
// with is_in_check() == false.
bool BoardReference::is_checkmate() {
    int n_moves = 0;
    array<Move, 255> moves = this->get_pseudolegal_moves(this->turn);
    for (Move move : moves) {
        if (move.moved_piece == EMPTY) break;
        if (!this->move_is_legal(move)) continue;
        n_moves++;
    }
    return (this->is_in_check(this->turn) && n_moves == 0);
}

// Same scan as is_checkmate but stops at the first legal move, so it is cheaper when only a
// boolean answer is needed.
bool BoardReference::has_legal_moves() {
    array<Move, 255> moves = this->get_pseudolegal_moves(this->turn);
    int n_illegal_moves = 0;
    for (int i=0; i<255; i++) {
        Move move = moves[i];
        if (move.moved_piece == EMPTY) return ((i-n_illegal_moves)>0);
        if (!this->move_is_legal(move)) n_illegal_moves++;
    }
    return false;
}

// Applies a move. Must be the exact inverse of undo_move: besides the board array it changes
// `turn`, the four castling rights, `en_passant_square` and the tracked king squares. The rights
// and the en passant square are snapshotted on the history stacks, so nested make/unmake
// (recursive search, perft) restores them correctly; the king square follows from the move itself.
void BoardReference::move_piece(Move move) {
    // Snapshot the en passant square and the castling rights into the fixed-size history stacks.
    // Both entries live at the same index (`history_size`), which undo_move reads back. Search
    // depth never approaches MAX_HISTORY, so the guard only protects against a runaway make
    // sequence writing out of bounds.
    if (this->history_size < MAX_HISTORY) {
        this->en_passant_history[this->history_size] = this->en_passant_square;
        // Castling rights packed into one byte (1/2 = White K/Q, 4/8 = Black k/q).
        unsigned char castling_state = 0;
        if (this->white_castle_kingside) castling_state |= 1;
        if (this->white_castle_queenside) castling_state |= 2;
        if (this->black_castle_kingside) castling_state |= 4;
        if (this->black_castle_queenside) castling_state |= 8;
        this->castling_history[this->history_size] = castling_state;
        this->history_size++;
    }
    // A double pawn push replaces the old en passant square with the crossed square.
    this->en_passant_square = -1;
    if ((move.moved_piece & PIECE_MASK) == PAWN && abs(move.end_square - move.start_square) == 16) {
        this->en_passant_square = (move.start_square + move.end_square) / 2;
    }
    // Flip the side to move. (~WHITE & COLOR_MASK) == BLACK and vice versa.
    this->turn = (~turn & COLOR_MASK);

    // Remove castling rights if rook gets taken
    if ((move.captured_piece & PIECE_MASK) == ROOK) {
        if ((move.captured_piece & COLOR_MASK) == WHITE) {
            if (move.end_square == 56 && this->white_castle_queenside) {
                this->white_castle_queenside = false;
            } else if (move.end_square == 63 && this->white_castle_kingside) {
                this->white_castle_kingside = false;
            }
        } else {
            if (move.end_square == 0 && this->black_castle_queenside) {
                this->black_castle_queenside = false;
            } else if (move.end_square == 7 && this->black_castle_kingside) {
                this->black_castle_kingside = false;
            }
        }
    }

    // Remove castling rights if rook moves
    if ((move.moved_piece & PIECE_MASK) == ROOK) {
        if ((move.moved_piece & COLOR_MASK) == WHITE) {
            if (move.start_square == 56 && this->white_castle_queenside) {
                this->white_castle_queenside = false;
            } else if (move.start_square == 63 && this->white_castle_kingside) {
                this->white_castle_kingside = false;
            }
        } else {
            if (move.start_square == 0 && this->black_castle_queenside) {
                this->black_castle_queenside = false;
            } else if (move.start_square == 7 && this->black_castle_kingside) {
                this->black_castle_kingside = false;
            }
        }
    }

    // Remove castling rights if king moves
    if ((move.moved_piece & PIECE_MASK) == KING) {
        if ((move.moved_piece & COLOR_MASK) == WHITE) {
            this->white_castle_kingside = false;
            this->white_castle_queenside = false;
        } else {
            this->black_castle_kingside = false;
            this->black_castle_queenside = false;
        }
    }

    // Track the king square for is_in_check(). A plain king move lands on end_square; castling
    // moves the king two squares towards the rook, whose square is stored in end_square.
    // Promotions never promote to a king, so the moved_piece test covers every move kind.
    if ((move.moved_piece & PIECE_MASK) == KING) {
        int king_square = move.end_square;
        if ((move.flag & Move::Flag::castle) == Move::Flag::castle) {
            king_square = (move.start_square > move.end_square) ? (move.start_square - 2) : (move.start_square + 2);
        }
        if ((move.moved_piece & COLOR_MASK) == WHITE) {
            this->white_king_square = king_square;
        } else {
            this->black_king_square = king_square;
        }
    }

    // Castle: end_square is the rook's square (king side: start + 3, queen side: start - 3), so
    // the king lands on start ± 2 and the rook on start ± 1.
    if ((move.flag & Move::Flag::castle) == Move::Flag::castle) {
        this->board[move.start_square] = EMPTY;
        this->board[move.end_square] = EMPTY;
        if (move.start_square > move.end_square) {
            this->board[move.start_square - 2] = move.moved_piece;
            this->board[move.start_square - 1] = (move.moved_piece & COLOR_MASK) | ROOK;
        } else {
            this->board[move.start_square + 2] = move.moved_piece;
            this->board[move.start_square + 1] = (move.moved_piece & COLOR_MASK) | ROOK;
        }
        return;
    }

    // Promote: moved_piece holds the promoted type without colour bits, so the colour is taken
    // from the pawn on the start square.
    if ((move.flag & Move::Flag::promote) == Move::Flag::promote) {
        this->board[move.end_square] = (this->board[move.start_square] & COLOR_MASK) | move.moved_piece;
        this->board[move.start_square] = EMPTY;
        return;
    }

    // En passant: the captured pawn is not on end_square but on the square the capturing pawn
    // would have reached with the same file change: start + (end_file - start_file).
    if ((move.flag & Move::Flag::en_passant) == Move::Flag::en_passant) {
        int end_file = move.end_square % 8;
        int start_file = move.start_square % 8;
        this->board[move.end_square] = this->board[move.start_square];
        this->board[move.start_square] = EMPTY;
        this->board[move.start_square + end_file - start_file] = EMPTY;
        return;
    }

    this->board[move.end_square] = this->board[move.start_square];
    this->board[move.start_square] = EMPTY;
}

// Undoes a move: restores turn, the castling rights from castling_history, the pieces themselves
// and finally the en passant square from en_passant_history. Must mirror move_piece exactly.
void BoardReference::undo_move(Move move) {
    this->turn = (~this->turn & COLOR_MASK);
    // The snapshot of the position before the move sits at history_size - 1 in both stacks; the
    // counter itself is decremented at the end, once the en passant square has been read back.
    int history_index = this->history_size - 1;
    // Restore the castling rights that existed before the move.
    if (history_index >= 0) {
        unsigned char castling_state = this->castling_history[history_index];
        this->white_castle_kingside = (castling_state & 1) != 0;
        this->white_castle_queenside = (castling_state & 2) != 0;
        this->black_castle_kingside = (castling_state & 4) != 0;
        this->black_castle_queenside = (castling_state & 8) != 0;
    }

    // Put the tracked king square back. Every king move - castling included - started on
    // start_square, so that is where the king is again after the undo.
    if ((move.moved_piece & PIECE_MASK) == KING) {
        if ((move.moved_piece & COLOR_MASK) == WHITE) {
            this->white_king_square = move.start_square;
        } else {
            this->black_king_square = move.start_square;
        }
    }

    // Castle
    if ((move.flag & Move::Flag::castle) == Move::Flag::castle) {
        if (move.start_square > move.end_square) {
            this->board[move.start_square - 2] = EMPTY;
            this->board[move.start_square - 1] = EMPTY;
        } else {
            this->board[move.start_square + 2] = EMPTY;
            this->board[move.start_square + 1] = EMPTY;
        }
        this->board[move.start_square] = move.moved_piece;
        this->board[move.end_square] = (move.moved_piece & COLOR_MASK) | ROOK;
    } else if ((move.flag & Move::Flag::promote) == Move::Flag::promote) {
        // Promote
        this->board[move.start_square] = ((this->board[move.end_square] & COLOR_MASK) | PAWN);
        this->board[move.end_square] = move.captured_piece;
    } else if ((move.flag & Move::Flag::en_passant) == Move::Flag::en_passant) {
        // En passant: the captured pawn sits one rank behind the destination square. `turn` has
        // already been flipped back, so WHITE means White made the move and the black pawn is on
        // end_square + 8 (and vice versa for Black).
        this->board[move.start_square] = this->board[move.end_square];
        this->board[move.end_square] = EMPTY;
        int offset = ((this->turn & COLOR_MASK) == WHITE) ? 1 : -1;
        this->board[move.end_square + (offset * 8)] = (~this->turn & COLOR_MASK) | PAWN;
    } else {
        this->board[move.start_square] = this->board[move.end_square];
        this->board[move.end_square] = move.captured_piece;
    }

    if (history_index >= 0) {
        this->en_passant_square = this->en_passant_history[history_index];
        this->history_size = history_index;
    } else {
        // No snapshot (undo without a matching move): behave as an empty history did before.
        this->en_passant_square = -1;
    }
}

// A move is legal when the mover's king is not attacked after it is played. The move is made and
// undone, so the board is unchanged on return; this relies on move_piece/undo_move symmetry.
bool BoardReference::move_is_legal(Move move) {
    int color = (this->board[move.start_square] & COLOR_MASK);
    this->move_piece(move);
    bool is_legal = (!this->is_in_check(color));
    this->undo_move(move);
    return is_legal;
}

// Fills attacked_squares[0] (attacked by White) and [1] (attacked by Black). Not used by move
// generation or search at the moment; is_in_check() calls target_is_attacked() instead.
void BoardReference::update_attacked_tables() {
    this->attacked_squares[0].fill(false);
    this->attacked_squares[1].fill(false);
    for (int index=0; index<(int)this->board.size(); index++) {
        int piece = this->board[index];
        if (piece == EMPTY) continue;
        int color = piece & COLOR_MASK;
        int map_index = this->turn_to_attacked_map(color);
        // Pawn attacked places
        if ((piece & PIECE_MASK) == PAWN) {
            int direction = (color == WHITE) ? -8 : 8;
            int file = index % 8;
            if (file > 0 && index + direction - 1 >= 0 && index + direction - 1 < 64) {
                this->attacked_squares[map_index][index + direction - 1] = true;
            }
            if (file < 7 && index + direction + 1 >= 0 && index + direction + 1 < 64) {
                this->attacked_squares[map_index][index + direction + 1] = true;
            }
        }
        // Knight attacked places
        if ((piece & PIECE_MASK) == KNIGHT) {
            for (int i=0; i<8; i++) {
                if (this->steps_in_direction[index][i+KNIGHT_OFFSET] != 1) continue;
                int direction = knight_directions[i];
                int next_square = index + direction;
                if (next_square < 0 || next_square >= 64) continue;
                this->attacked_squares[map_index][next_square] = true;
            }
            continue;
        }

        bool is_king = ((piece & PIECE_MASK) == KING);

        // Orthogonally attacked places
        if ((piece & PIECE_MASK) == ROOK || (piece & PIECE_MASK) == QUEEN || is_king) {
            for (int i=0; i<4; i++) {
                int direction = orthogonal_directions[i];
                int max_steps = this->steps_in_direction[index][i];
                for (int step=1; step<=max_steps; step++) {
                    int next_square = index + (direction * step);
                    this->attacked_squares[map_index][next_square] = true;
                    if (this->board[next_square] != EMPTY || is_king) {
                        break;
                    }
                }
            }
        }

        // Diagonally attacked places
        if ((piece & PIECE_MASK) == BISHOP || (piece & PIECE_MASK) == QUEEN || is_king) {
            for (int i=0; i<4; i++) {
                int direction = diagonal_directions[i];
                int max_steps = this->steps_in_direction[index][i+DIAGONAL_OFFSET];
                for (int step=1; step<=max_steps; step++) {
                    int next_square = index + (direction * step);
                    this->attacked_squares[map_index][next_square] = true;
                    if (this->board[next_square] != EMPTY || is_king) {
                        break;
                    }
                }
            }
        }
    }
}

// Generates every pseudolegal move for `turn` on `board`: moves follow the movement pattern of
// the piece, but may leave the mover's own king in check (callers filter with move_is_legal).
// Castling is the exception: it is pre-filtered for attacks on the king's start, passing and
// destination squares, because "through check" cannot be detected by a legality test.
// The returned array is terminated by a default Move (moved_piece == EMPTY).
array<Move, 255> BoardReference::get_pseudolegal_moves(const array<int, 64>& board, int turn) {
    // The array is only default-constructed, not filled: every slot already has moved_piece ==
    // EMPTY, and the single terminator written after the loop marks the end of the list. Callers
    // stop at the first EMPTY entry (255 is an upper bound, the most moves a legal position can
    // have is 218, so the terminator always fits).
    array<Move, 255> moves;
    int n_moves = 0;
    // Castling. The move's end_square is the rook's square; move_piece() derives the king's and
    // the rook's destinations from it. The commented-out lines show the attacked_squares based
    // alternative, which would require update_attacked_tables() to have been called first.
    if (turn == WHITE) {
        if ((this->white_castle_kingside == true) && (board[63] == WHITE_ROOK) && (board[60] == WHITE_KING) && (board[62] == EMPTY) && (board[61] == EMPTY)) {
            if (this->target_is_attacked(60, turn) == false && this->target_is_attacked(61, turn) == false && this->target_is_attacked(62, turn) == false) {
            // if (this->attacked_squares[this->turn_to_attacked_map(opposite_color)][60] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][61] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][62] == false) {
                Move move(60, 63, WHITE_KING, EMPTY, Move::Flag::castle);
                moves[n_moves] = move;
                n_moves++;
            }
        }
        if (this->white_castle_queenside == true && board[56] == WHITE_ROOK && board[60] == WHITE_KING && board[59] == EMPTY && board[58] == EMPTY && board[57] == EMPTY) {
            if (this->target_is_attacked(60, turn) == false && this->target_is_attacked(59, turn) == false && this->target_is_attacked(58, turn) == false) {
            // if (this->attacked_squares[this->turn_to_attacked_map(opposite_color)][60] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][59] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][58] == false) {
                Move move(60, 56, WHITE_KING, EMPTY, Move::Flag::castle);
                moves[n_moves] = move;
                n_moves++;
            }
        }
    } else {
        if (this->black_castle_kingside == true && board[7] == BLACK_ROOK && board[4] == BLACK_KING && board[5] == EMPTY && board[6] == EMPTY) {
            if (this->target_is_attacked(4, turn) == false && this->target_is_attacked(5, turn) == false && this->target_is_attacked(6, turn) == false) {
            // if (this->attacked_squares[this->turn_to_attacked_map(opposite_color)][4] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][5] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][6] == false) {
                Move move(4, 7, BLACK_KING, EMPTY, Move::Flag::castle);
                moves[n_moves] = move;
                n_moves++;
            }
        }
        if (this->black_castle_queenside == true && board[0] == BLACK_ROOK && board[4] == BLACK_KING && board[3] == EMPTY && board[2] == EMPTY && board[1] == EMPTY) {
            if (this->target_is_attacked(4, turn) == false && this->target_is_attacked(3, turn) == false && this->target_is_attacked(2, turn) == false) {
            // cout << this->turn_to_attacked_map(opposite_color) << endl;
            // cout << this->attacked_squares[this->turn_to_attacked_map(opposite_color)][3] << endl;
            // if (this->attacked_squares[this->turn_to_attacked_map(opposite_color)][4] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][3] == false && this->attacked_squares[this->turn_to_attacked_map(opposite_color)][2] == false) {
                Move move(4, 0, BLACK_KING, EMPTY, Move::Flag::castle);
                moves[n_moves] = move;
                n_moves++;
            }
        }
    }

    for (int index=0; index<(int)board.size(); index++) {
        int piece = board[index];
        if (piece == EMPTY) continue;
        // Pawn moves
        if ((piece & PIECE_MASK) == PAWN && (piece & COLOR_MASK) == turn) {
            int direction = (turn == WHITE) ? -8 : 8;
            int next_square = index + direction;
            int next_rank = (int)(next_square / 8);
            // Check if square in front is empty
            if (board[next_square] == EMPTY) {
                // Check if moving the pawn would promote
                if (next_rank == 0 || next_rank == 7) {
                    for (auto promoted_piece : promotion_pieces) {
                        Move move(index, next_square, promoted_piece, board[next_square], Move::Flag::promote);
                        moves[n_moves] = move;
                        n_moves++;
                    }
                } else {
                    Move move(index, next_square, piece, board[next_square], 0);
                    moves[n_moves] = move;
                    n_moves++;
                }
                // If pawn hasn't moved yet, check for 2 squares ahead:
                // squares 48..55 are rank 2 (White's start rank), 8..15 are rank 7 (Black's).
                if ((index > 47 && index < 56 && turn == WHITE && board[index + (direction*2)] == EMPTY) || (index > 7 && index < 16 && turn == BLACK && board[index + (direction*2)] == EMPTY)) {
                    Move move(index, index + (direction*2), piece, board[index + (direction*2)], 0);
                    moves[n_moves] = move;
                    n_moves++;
                }
            }
            // Check for captures
            int capture_directions[] = {direction+1, direction-1};
            for (auto capture_direction : capture_directions) {
                int capture_square = index + capture_direction;
                if (capture_square < 0 || capture_square >= 64) {
                    continue;
                }
                int capture_rank = (int)(capture_square / 8);
                if (capture_rank != next_rank) {
                    continue;
                }
                if ((board[capture_square] == EMPTY) || ((board[capture_square] & COLOR_MASK) == turn)) {
                    continue;
                }
                // Check if pawn can promote with capture
                if (capture_rank == 0 || capture_rank == 7){
                    for (auto promoted_piece : promotion_pieces) {
                        Move move(index, capture_square, promoted_piece, board[capture_square], Move::Flag::promote);
                        moves[n_moves] = move;
                        n_moves++;
                    }
                }
                else {
                    Move move(index, capture_square, piece, board[capture_square], 0);
                    moves[n_moves] = move;
                    n_moves++;
                }
            }
            // En passant. The target square is the square the enemy pawn skipped; the capturing
            // pawn must sit next to it (one file and one rank away) and the captured pawn one
            // rank beyond it.
            if (this->en_passant_square >= 0) {
                int ep_square = this->en_passant_square;
                bool can_capture = false;
                if (turn == WHITE) {
                    can_capture = (index == ep_square + 7 || index == ep_square + 9);
                } else {
                    can_capture = (index == ep_square - 7 || index == ep_square - 9);
                }
                if (can_capture) {
                    // The index arithmetic above wraps across files: after ...h7-h5 the en passant
                    // square is h6 (23), and ep_square + 9 == 32 is a4, so a White pawn on a4
                    // would look like a candidate capturer. The geometric relation is verified
                    // explicitly: the pawn must be on an adjacent file and an adjacent rank.
                    int file_difference = abs((index % 8) - (ep_square % 8));
                    int rank_difference = abs((index / 8) - (ep_square / 8));
                    if (file_difference != 1 || rank_difference != 1) {
                        can_capture = false;
                    }
                }
                if (can_capture) {
                    // The captured pawn stands one rank behind the en passant square (from the
                    // capturing side's point of view): +8 when White captures, -8 when Black does.
                    int captured_square = (turn == WHITE) ? (ep_square + 8) : (ep_square - 8);
                    if (captured_square >= 0 && captured_square < 64 &&
                        board[ep_square] == EMPTY &&
                        (board[captured_square] & PIECE_MASK) == PAWN &&
                        (board[captured_square] & COLOR_MASK) == (~turn & COLOR_MASK)) {
                        Move move(index, ep_square, board[index], board[captured_square], Move::Flag::en_passant);
                        moves[n_moves] = move;
                        n_moves++;
                    }
                }
            }
            continue;
        }

        // Knight moves
        if ((piece & PIECE_MASK) == KNIGHT && (piece & COLOR_MASK) == turn) {
            for (int i=0; i<8; i++) {
                int direction = knight_directions[i];
                int next_square = index + direction;
                if ((this->steps_in_direction[index][i+KNIGHT_OFFSET] == 1) && ((board[next_square] & COLOR_MASK) != turn) && (next_square >= 0 && next_square < 64)) {
                    Move move(index, next_square, piece, board[next_square], 0);
                    moves[n_moves] = move;
                    n_moves++;
                }
            }
            continue;
        }
        // Diagonal moves (bishop, queen, king). steps_in_direction[index][i + DIAGONAL_OFFSET]
        // bounds the walk, so next_square stays on the board for every step that passes the test.
        if (((piece & PIECE_MASK) == BISHOP || (piece & PIECE_MASK) == QUEEN || (piece & PIECE_MASK) == KING) && (piece & COLOR_MASK) == turn) {
            for (int i=0; i<4; i++) {
                int direction = diagonal_directions[i];
                int next_square = index + direction;
                int steps = 1;
                while ((this->steps_in_direction[index][i+DIAGONAL_OFFSET] >= steps) && ((board[next_square] & COLOR_MASK) != turn) && (next_square >= 0 && next_square < 64)) {
                    steps++;
                    Move move(index, next_square, piece, board[next_square], 0);
                    moves[n_moves] = move;
                    n_moves++;
                    if ((piece & PIECE_MASK) == KING || (board[next_square] & COLOR_MASK) == (~turn & COLOR_MASK)) break;
                    next_square = index + (direction * steps);
                }
            }
        }

        // Orthogonal moves (rook, queen, king). As with the diagonal walk, the ray length in
        // steps_in_direction[index][i] guarantees the destination is on the board.
        if (((piece & PIECE_MASK) == ROOK || (piece & PIECE_MASK) == QUEEN || (piece & PIECE_MASK) == KING) && (piece & COLOR_MASK) == turn) {
            for (int i=0; i<4; i++) {
                int direction = orthogonal_directions[i];
                int next_square = index + direction;
                int steps = 1;
                while ((this->steps_in_direction[index][i] >= steps) && ((board[next_square] & COLOR_MASK) != turn)) {
                    steps++;
                    Move move(index, next_square, piece, board[next_square], 0);
                    moves[n_moves] = move;
                    n_moves++;
                    if ((piece & PIECE_MASK) == KING || ((board[next_square] & COLOR_MASK) == (~turn & COLOR_MASK))) break;
                    next_square = index + (direction * steps);
                }
            }
        }        
    }
    // Terminator: the first EMPTY entry after the last generated move ends the list.
    moves[n_moves] = Move();
    return moves;
}

// Convenience overload for the common case: generate moves for this board's own piece array.
array<Move, 255> BoardReference::get_pseudolegal_moves(int turn) {
    return this->get_pseudolegal_moves(this->board, turn);
}

namespace {
    /**
     * @brief Direction delta of ray @p direction_index (0..7).
     *
     * Indices 0..3 are the orthogonal rays and 4..7 the diagonal rays, matching the layout of
     * @ref BoardReference::steps_in_direction.
     *
     * @param direction_index Ray index in `0..7`.
     * @return Square delta of the ray.
    */
    int ray_direction(int direction_index) {
        return (direction_index < 4) ? orthogonal_directions[direction_index]
                                     : diagonal_directions[direction_index - 4];
    }

    /**
     * @brief Builds a bitmask of the first @p steps squares along a ray from @p from.
     *
     * The starting square itself is not included, so `ray_squares_mask(king, dir, 3)` marks the
     * three squares between the king and a checker/pinner three steps away (the third step
     * included).
     *
     * @param from Square the ray starts at.
     * @param direction Square delta of the ray.
     * @param steps Number of squares to include.
     * @return Bitmask with one bit per square walked.
    */
    uint64_t ray_squares_mask(int from, int direction, int steps) {
        uint64_t mask = 0;
        int square = from;
        for (int i = 0; i < steps; i++) {
            square += direction;
            mask |= (uint64_t(1) << square);
        }
        return mask;
    }

    /**
     * @brief Answers whether @p target is attacked by @p attacker, optionally ignoring a square.
     *
     * Mirrors @ref BoardReference::target_is_attacked, but reads the piece array passed in and takes the
     * *attacking* colour. @p ignore_square is treated as empty and is used for king moves: the
     * king's origin square must not block the ray of a slider that attacks the destination once
     * the king has stepped away.
     *
     * @param board Piece array to look at.
     * @param target Square to test.
     * @param attacker Colour whose pieces are attacking, `WHITE` or `BLACK`.
     * @param ignore_square Square to treat as empty, or `-1` for none.
     * @return True when a piece of @p attacker attacks @p target.
    */
    bool square_is_attacked_by(const array<int, 64>& board, int target, int attacker, int ignore_square) {
        if (target < 0 || target >= 64) {
            return false;
        }
        int attacked = (~attacker & COLOR_MASK);
        int target_rank = (int)(target / 8);
        int target_file = target % 8;

        // Pawn attackers: the squares from which a pawn of the attacking colour hits target.
        int pawn_direction = (attacked == WHITE) ? -8 : 8;
        const int pawn_offsets[2] = {pawn_direction - 1, pawn_direction + 1};
        for (int offset : pawn_offsets) {
            int square = target + offset;
            if (square < 0 || square >= 64 || square == ignore_square) continue;
            if (((square / 8) - target_rank) != (pawn_direction / 8)) continue;
            if (abs((square % 8) - target_file) != 1) continue;
            int piece = board[square];
            if ((piece & PIECE_MASK) == PAWN && (piece & COLOR_MASK) == attacker) {
                return true;
            }
        }

        // Knight attackers.
        for (int i = 0; i < 8; i++) {
            if (BoardReference::steps_in_direction[target][i + KNIGHT_OFFSET] != 1) continue;
            int square = target + knight_directions[i];
            if (square < 0 || square >= 64 || square == ignore_square) continue;
            int piece = board[square];
            if ((piece & PIECE_MASK) == KNIGHT && (piece & COLOR_MASK) == attacker) {
                return true;
            }
        }

        // Orthogonal rays: the first occupied square is either a friendly blocker or an attacker.
        for (int i = 0; i < 4; i++) {
            int direction = orthogonal_directions[i];
            int max_steps = BoardReference::steps_in_direction[target][i];
            for (int step = 1; step <= max_steps; step++) {
                int square = target + (direction * step);
                if (square == ignore_square) continue;
                int piece = board[square];
                if (piece == EMPTY) continue;
                if ((piece & COLOR_MASK) == attacked) break;
                int type = piece & PIECE_MASK;
                if (type == QUEEN || type == ROOK || (type == KING && step == 1)) {
                    return true;
                }
                break;
            }
        }

        // Diagonal rays.
        for (int i = 0; i < 4; i++) {
            int direction = diagonal_directions[i];
            int max_steps = BoardReference::steps_in_direction[target][i + DIAGONAL_OFFSET];
            for (int step = 1; step <= max_steps; step++) {
                int square = target + (direction * step);
                if (square == ignore_square) continue;
                int piece = board[square];
                if (piece == EMPTY) continue;
                if ((piece & COLOR_MASK) == attacked) break;
                int type = piece & PIECE_MASK;
                if (type == QUEEN || type == BISHOP || (type == KING && step == 1)) {
                    return true;
                }
                break;
            }
        }
        return false;
    }

    /**
     * @brief Tests an en passant capture by simulating it on a copy of the piece array.
     *
     * En passant removes two pawns from the same rank (the capturing pawn leaves its square and the
     * captured pawn is removed from beside it), which can uncover a rook or queen check along that
     * rank even when the capturing pawn is not pinned on a diagonal. Simulating the capture and
     * asking whether the king is attacked handles that case together with ordinary pins and
     * checks; en passant candidates are rare enough that the 256-byte copy costs nothing.
     *
     * @param board Piece array before the capture.
     * @param move En passant candidate from the pseudolegal generator.
     * @param king_square Square of the capturing side's king.
     * @param enemy Colour of the opponent.
     * @return True when the capturing side's king is safe after the capture.
    */
    bool en_passant_is_legal(const array<int, 64>& board, const Move& move, int king_square, int enemy) {
        if (king_square < 0) {
            return true;
        }
        array<int, 64> after = board;
        int end_file = move.end_square % 8;
        int start_file = move.start_square % 8;
        // Same captured-square derivation as BoardReference::move_piece: the captured pawn sits beside the
        // capturing pawn, on the capturing pawn's rank.
        int captured_square = move.start_square + end_file - start_file;
        after[move.end_square] = after[move.start_square];
        after[move.start_square] = EMPTY;
        after[captured_square] = EMPTY;
        return !square_is_attacked_by(after, king_square, enemy, -1);
    }
}

// Generates every legal move for `turn` on `board`: the pseudolegal list filtered with check and
// pin masks computed once for the position. The pin/check walk reads `board`, while castling
// rights, the en passant square and the tracked king squares come from `this` (same convention as
// get_pseudolegal_moves). The filtered list keeps the original generation order.
array<Move, 255> BoardReference::get_legal_moves(const array<int, 64>& board, int turn) {
    array<Move, 255> moves = this->get_pseudolegal_moves(board, turn);
    int king_square = this->get_king_square(turn);
    // A colour without a king (used by some tests) can never be left in check, matching
    // is_in_check(); the pseudolegal list is already fully legal in that case.
    if (king_square < 0) {
        return moves;
    }
    int enemy = (~turn & COLOR_MASK);
    int king_rank = (int)(king_square / 8);
    int king_file = king_square % 8;

    int n_checkers = 0;
    uint64_t check_mask = 0; // squares that capture or block a single check
    int n_pinned = 0;
    int pinned_square[8];    // at most one pinned piece per king ray
    uint64_t pinned_mask[8]; // squares the pinned piece may move to (pin line up to the pinner)

    // Pawn checkers: a pawn of the enemy colour one rank in front of the king and one file aside.
    int pawn_direction = (turn == WHITE) ? -8 : 8;
    const int pawn_offsets[2] = {pawn_direction - 1, pawn_direction + 1};
    for (int offset : pawn_offsets) {
        int square = king_square + offset;
        if (square < 0 || square >= 64) continue;
        if (((square / 8) - king_rank) != (pawn_direction / 8)) continue;
        if (abs((square % 8) - king_file) != 1) continue;
        int piece = board[square];
        if ((piece & PIECE_MASK) == PAWN && (piece & COLOR_MASK) == enemy) {
            n_checkers++;
            check_mask |= (uint64_t(1) << square);
        }
    }

    // Knight checkers.
    for (int i = 0; i < 8; i++) {
        if (this->steps_in_direction[king_square][i + KNIGHT_OFFSET] != 1) continue;
        int square = king_square + knight_directions[i];
        if (square < 0 || square >= 64) continue;
        int piece = board[square];
        if ((piece & PIECE_MASK) == KNIGHT && (piece & COLOR_MASK) == enemy) {
            n_checkers++;
            check_mask |= (uint64_t(1) << square);
        }
    }

    // Slider checks and pins: one walk per king ray finds the first two occupied squares. The
    // first is a checker when it is an enemy slider of the matching type; when it is a friendly
    // piece and the second is a matching enemy slider, the friendly piece is pinned.
    for (int d = 0; d < 8; d++) {
        int direction = ray_direction(d);
        int max_steps = this->steps_in_direction[king_square][d];
        int first_square = -1;
        int first_step = 0;
        int second_square = -1;
        int second_step = 0;
        for (int step = 1; step <= max_steps; step++) {
            int square = king_square + (direction * step);
            if (board[square] == EMPTY) continue;
            if (first_square < 0) {
                first_square = square;
                first_step = step;
            } else {
                second_square = square;
                second_step = step;
                break;
            }
        }
        if (first_square < 0) continue;
        int first_piece = board[first_square];
        int first_color = first_piece & COLOR_MASK;
        int first_type = first_piece & PIECE_MASK;
        if (first_color == enemy) {
            bool matches_ray = (d < 4) ? (first_type == ROOK || first_type == QUEEN)
                                       : (first_type == BISHOP || first_type == QUEEN);
            if (matches_ray || (first_type == KING && first_step == 1)) {
                n_checkers++;
                check_mask |= ray_squares_mask(king_square, direction, first_step);
            }
            // The enemy piece blocks the ray; nothing behind it can check or pin.
            continue;
        }
        if (first_color == turn && second_square >= 0) {
            int second_piece = board[second_square];
            int second_color = second_piece & COLOR_MASK;
            int second_type = second_piece & PIECE_MASK;
            bool pinner_matches_ray = (d < 4) ? (second_type == ROOK || second_type == QUEEN)
                                              : (second_type == BISHOP || second_type == QUEEN);
            if (second_color == enemy && pinner_matches_ray) {
                pinned_square[n_pinned] = first_square;
                // Squares 1..second_step from the king: the pin line including the pinner's
                // square, so capturing the pinner is allowed and stepping off the line is not.
                pinned_mask[n_pinned] = ray_squares_mask(king_square, direction, second_step);
                n_pinned++;
            }
        }
    }

    // Filter the pseudolegal list in place, keeping the generation order.
    int n_moves = 0;
    for (int i = 0; i < 255; i++) {
        Move move = moves[i];
        if (move.moved_piece == EMPTY) break;
        bool legal = true;
        if ((move.flag & Move::Flag::castle) == Move::Flag::castle) {
            // Castling was already filtered for attacks on the king's start, passing and
            // destination squares by the generator.
            legal = true;
        } else if ((board[move.start_square] & PIECE_MASK) == KING) {
            // The king may not step onto an attacked square; its origin square is ignored so a
            // slider behind the king is seen.
            legal = !square_is_attacked_by(board, move.end_square, enemy, move.start_square);
        } else if ((move.flag & Move::Flag::en_passant) == Move::Flag::en_passant) {
            legal = en_passant_is_legal(board, move, king_square, enemy);
        } else if (n_checkers >= 2) {
            // Two checkers cannot be captured or blocked by a single move.
            legal = false;
        } else {
            if (n_checkers == 1 && (check_mask & (uint64_t(1) << move.end_square)) == 0) {
                legal = false;
            }
            if (legal && n_pinned > 0) {
                for (int p = 0; p < n_pinned; p++) {
                    if (pinned_square[p] == move.start_square) {
                        if ((pinned_mask[p] & (uint64_t(1) << move.end_square)) == 0) {
                            legal = false;
                        }
                        break;
                    }
                }
            }
        }
        if (legal) {
            moves[n_moves] = move;
            n_moves++;
        }
    }
    // One terminator closes the filtered list, exactly as in get_pseudolegal_moves.
    moves[n_moves] = Move();
    return moves;
}

// Convenience overload for the common case: legal moves for this board's own piece array.
array<Move, 255> BoardReference::get_legal_moves(int turn) {
    return this->get_legal_moves(this->board, turn);
}

// Drawing the position lives in core/Renderer.cpp: BoardReference is rules code and owns no SFML state.