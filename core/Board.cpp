/**
 * @file Board.cpp
 * @brief Implementation of @ref Board: FEN, bitboard move generation, make/unmake and rules.
 *
 * Rendering lives in `core/Renderer.cpp`; see docs/board.md for a walkthrough of the algorithms
 * used here. Attack tables and magic bitboard multipliers come from `core/Bitboards.h/.cpp`.
 */

#include "Board.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <sstream>
#include "Bitboards.h"
#include "Zobrist.h"

namespace {
    /**
     * @brief Maps `WHITE` (8) to bitboard colour index `0` and `BLACK` (16) to `1`.
     */
    inline int colour_index(int color) {
        return (color == WHITE) ? 0 : 1;
    }

    /**
     * @brief FEN piece letter (lower case) to piece type map used by @ref Board::load_fen.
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
     * @brief Builds the shared @ref Board::steps_in_direction table straight from the geometry.
     *
     * For every square the orthogonal and diagonal entries hold the number of squares reachable
     * before leaving the board (`0..7`) and the knight entries hold `1` when the jump stays on the
     * board (`0` otherwise). The ray layout matches the direction order of @ref Bitboards:
     * orthogonal `-8, -1, +1, +8`, diagonal `-9, -7, +7, +9`.
     *
     * The table is a pure function of the square, so it is built once per process (see the
     * @ref Board::steps_in_direction definition below) instead of once per @ref Board.
     *
     * @return The 64x16 table.
     */
    array<array<int, 16>, 64> build_steps_in_direction() {
        array<array<int, 16>, 64> steps = {};
        for (int square = 0; square < 64; square++) {
            int rank = square / 8;
            int file = square % 8;
            // Orthogonal rays, in direction order -8, -1, +1, +8 (north, west, east, south).
            steps[square][0] = rank;
            steps[square][1] = file;
            steps[square][2] = 7 - file;
            steps[square][3] = 7 - rank;
            // Diagonal rays, in direction order -9, -7, +7, +9.
            steps[square][4] = std::min(rank, file);
            steps[square][5] = std::min(rank, 7 - file);
            steps[square][6] = std::min(7 - rank, file);
            steps[square][7] = std::min(7 - rank, 7 - file);
            // Knight jumps: a jump stays on the board when the destination keeps the file/rank
            // delta of the jump itself. CENTRAL_SQUARE only supplies those deltas (it is not the
            // square the knight stands on).
            for (int i = 0; i < 8; i++) {
                int direction = knight_directions[i];
                int target = square + direction;
                int rank_difference = (CENTRAL_SQUARE + direction) / 8 - CENTRAL_SQUARE / 8;
                int file_difference = (CENTRAL_SQUARE + direction) % 8 - CENTRAL_SQUARE % 8;
                bool on_board = (target >= 0 && target < 64) &&
                                ((target % 8) - file == file_difference) &&
                                ((target / 8) - rank == rank_difference);
                steps[square][i + KNIGHT_OFFSET] = on_board ? 1 : 0;
            }
        }
        return steps;
    }

    /**
     * @brief Adds @p piece on @p square to both the bitboards and the mailbox.
     *
     * The square must be empty; @ref Board::load_fen and @ref Board::move_piece/undo_move are the
     * only callers and always clear a square first.
     */
    inline void add_piece_bits(Board::BitPosition& position, array<int, 64>& mailbox, int square, int piece) {
        uint64_t bit = uint64_t(1) << square;
        int colour = colour_index(piece & COLOR_MASK);
        int type = piece & PIECE_MASK;
        mailbox[square] = piece;
        position.colour[colour] |= bit;
        position.pieces[colour][type] |= bit;
        position.occupied |= bit;
    }

    /** @brief Removes @p piece on @p square from both the bitboards and the mailbox. */
    inline void remove_piece_bits(Board::BitPosition& position, array<int, 64>& mailbox, int square, int piece) {
        uint64_t bit = uint64_t(1) << square;
        int colour = colour_index(piece & COLOR_MASK);
        int type = piece & PIECE_MASK;
        mailbox[square] = EMPTY;
        position.colour[colour] ^= bit;
        position.pieces[colour][type] ^= bit;
        position.occupied ^= bit;
    }

    /**
     * @brief Moves @p piece from @p from to the empty square @p to in both representations.
     */
    inline void relocate_piece_bits(Board::BitPosition& position, array<int, 64>& mailbox, int from, int to, int piece) {
        uint64_t from_bit = uint64_t(1) << from;
        uint64_t to_bit = uint64_t(1) << to;
        int colour = colour_index(piece & COLOR_MASK);
        int type = piece & PIECE_MASK;
        mailbox[from] = EMPTY;
        mailbox[to] = piece;
        position.colour[colour] ^= from_bit | to_bit;
        position.pieces[colour][type] ^= from_bit | to_bit;
        position.occupied ^= from_bit | to_bit;
    }

    /**
     * @brief Returns whether @p target is attacked by the pieces of @p attacker_index.
     *
     * Pawns, knights and kings look up the attack masks of @p target; bishops, rooks and queens
     * use the magic attack tables with @p occupied as the board occupancy. The occupancy is a
     * parameter - rather than always `position.occupied` - so that callers can pass a modified
     * occupancy: a king stepping away from its origin square, or the position after an en passant
     * capture.
     *
     * @param position BitPosition supplying the attacker's piece masks.
     * @param target Square to test (`0..63`).
     * @param attacker_index Bitboard colour index of the attacking side (`0` = White, `1` = Black).
     * @param occupied Occupancy bitboard to use for the slider rays.
     * @return True when a piece of the attacking side attacks @p target.
     */
    inline bool square_is_attacked(const Board::BitPosition& position, int target, int attacker_index, uint64_t occupied) {
        if (Bitboards::pawn_attackers[attacker_index][target] & position.pieces[attacker_index][PAWN]) {
            return true;
        }
        if (Bitboards::knight_attacks[target] & position.pieces[attacker_index][KNIGHT]) {
            return true;
        }
        if (Bitboards::king_attacks[target] & position.pieces[attacker_index][KING]) {
            return true;
        }
        uint64_t diagonal_attackers = position.pieces[attacker_index][BISHOP] | position.pieces[attacker_index][QUEEN];
        if (Bitboards::bishop_attacks(target, occupied) & diagonal_attackers) {
            return true;
        }
        uint64_t orthogonal_attackers = position.pieces[attacker_index][ROOK] | position.pieces[attacker_index][QUEEN];
        return (Bitboards::rook_attacks(target, occupied) & orthogonal_attackers) != 0;
    }

    /**
     * @brief Tests an en passant capture by simulating it on a copy of the bitboards.
     *
     * En passant removes two pawns from the same rank (the capturing pawn leaves its square and
     * the captured pawn is removed from beside it), which can uncover a rook or queen check along
     * that rank even when the capturing pawn is not pinned on a diagonal. Simulating the capture
     * on a bitboard copy and asking whether the king is attacked afterwards handles that case
     * together with ordinary pins and checks; en passant candidates are rare, so the copy costs
     * nothing.
     *
     * @param position BitPosition before the capture.
     * @param start Square of the capturing pawn.
     * @param end En passant target square (where the capturing pawn lands).
     * @param king_square Square of the capturing side's king, or `-1` when it has no king.
     * @param turn Colour making the capture, `WHITE` or `BLACK`.
     * @param enemy_index Bitboard colour index of the opponent.
     * @return True when the capturing side's king is safe after the capture.
     */
    inline bool en_passant_is_legal(const Board::BitPosition& position, int start, int end,
                                    int king_square, int turn, int enemy_index) {
        if (king_square < 0) {
            return true;
        }
        int own_index = colour_index(turn);
        // Same captured-square derivation as Board::move_piece: the captured pawn sits on the
        // capturing pawn's rank, one file over (the file the pawn would have landed on).
        int captured_square = start + (end % 8) - (start % 8);
        uint64_t start_bit = uint64_t(1) << start;
        uint64_t end_bit = uint64_t(1) << end;
        uint64_t captured_bit = uint64_t(1) << captured_square;
        Board::BitPosition after = position;
        after.colour[own_index] = (position.colour[own_index] ^ start_bit) | end_bit;
        after.pieces[own_index][PAWN] = (position.pieces[own_index][PAWN] ^ start_bit) | end_bit;
        after.colour[enemy_index] = position.colour[enemy_index] ^ captured_bit;
        after.pieces[enemy_index][PAWN] = position.pieces[enemy_index][PAWN] ^ captured_bit;
        after.occupied = (position.occupied ^ start_bit ^ captured_bit) | end_bit;
        return !square_is_attacked(after, king_square, enemy_index, after.occupied);
    }

    /**
     * @brief Builds a bitboard placement from a 64-square piece array.
     *
     * Used by the array overload of @ref Board::get_legal_moves; the production generator reads
     * `Board::bitboards` directly.
     */
    Board::BitPosition bitboards_from_mailbox(const array<int, 64>& pieces) {
        Board::BitPosition position;
        for (int square = 0; square < 64; square++) {
            int piece = pieces[square];
            if (piece == EMPTY) {
                continue;
            }
            uint64_t bit = uint64_t(1) << square;
            int colour = colour_index(piece & COLOR_MASK);
            int type = piece & PIECE_MASK;
            position.colour[colour] |= bit;
            position.pieces[colour][type] |= bit;
            position.occupied |= bit;
        }
        return position;
    }
}

// The one shared movement table (declared `static const` in Board.h). It is initialised once per
// process, the first time anything touches it, so no Board constructor has to rebuild it. The
// bitboard generator uses Bitboards::ray instead; this table feeds the array pseudolegal
// reference generator and the `--reference` perft driver.
const array<array<int, 16>, 64> Board::steps_in_direction = [] {
    return build_steps_in_direction();
}();

// Standard starting position, no window.
Board::Board()
    : render(false), fen_string(START_FEN)
{
    load_fen(this->fen_string);
}

// Arbitrary position; the render flag only records that the caller wants it drawn (see Renderer).
Board::Board(string fen_string, bool render)
    : render(render), fen_string(fen_string)
{
    load_fen(this->fen_string);
}

// WHITE (8) -> 0, BLACK (16) -> 1: the row of the colour inside attacked_squares.
int Board::turn_to_attacked_map(int color) {
    return ((color / 8) - 1);
}

// Returns a copy of the mailbox shadow array.
array<int, 64> Board::get_board() {
    return this->mailbox;
}

// Serialises the position into four FEN fields:
//   <placement> <side to move> <castling rights> <en passant square>
// The halfmove clock and fullmove number are intentionally not emitted; load_fen accepts the
// result unchanged, which is what makes Board(board.get_fen(), false) a usable clone.
string Board::get_fen() {
    string fen = "";
    // Indexed by (piece & PIECE_MASK) - 1, i.e. PAWN..KING. Upper-cased for White below.
    string symbols_from_piece[6] = {"p", "b", "n", "r", "q", "k"};
    int empty_squares_rank = 0;
    for (int rank=0; rank<8; rank++) {
        empty_squares_rank = 0;
        for (int file=0; file<8; file++) {
            int piece = this->mailbox[(rank * 8) + file];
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

// Zobrist hash of the current position: placement + side to move + castling rights + en passant
// file. Computed from scratch so the board's make/unmake semantics stay untouched.
uint64_t Board::get_hash() {
    uint64_t key = 0;
    for (int square = 0; square < 64; square++) {
        int piece = this->mailbox[square];
        if ((piece & COLOR_MASK) != 0) {
            key ^= Zobrist::piece(piece, square);
        }
    }
    if ((this->turn & COLOR_MASK) == BLACK) key ^= Zobrist::side();
    if (this->white_castle_kingside) key ^= Zobrist::castling(0);
    if (this->white_castle_queenside) key ^= Zobrist::castling(1);
    if (this->black_castle_kingside) key ^= Zobrist::castling(2);
    if (this->black_castle_queenside) key ^= Zobrist::castling(3);
    if (this->en_passant_square >= 0) key ^= Zobrist::en_passant(this->en_passant_square % 8);
    return key;
}

// Loads a position from a FEN string. The halfmove clock and fullmove number are parsed but
// not stored; Match tracks the fifty-move counter itself. Both the bitboards and the mailbox
// are cleared first and then filled together for every piece, so they always agree.
void Board::load_fen(string fen_string) {
    this->mailbox.fill(EMPTY);
    this->bitboards = BitPosition();
    this->history_size = 0;
    this->en_passant_square = -1;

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
                add_piece_bits(this->bitboards, this->mailbox, square, piece_color | piece_type);
                file++;
            }
        }
    }
    return;
}

// Counts the squares a "superpiece" on `square` could move to (knight + rook + bishop + king).
// Used by the bots' evaluation for the king-safety term. The union of the four attack sets is
// masked with the squares not occupied by `color` (so enemy blockers are counted and nothing
// beyond them is) and the bits are counted.
int Board::square_mobility(int square, int color) {
    if (square < 0 || square >= 64) {
        return 0;
    }
    const BitPosition& position = this->bitboards;
    uint64_t attacks = Bitboards::knight_attacks[square] | Bitboards::king_attacks[square] |
                       Bitboards::rook_attacks(square, position.occupied) |
                       Bitboards::bishop_attacks(square, position.occupied);
    return Bitboards::popcount(attacks & ~position.colour[colour_index(color)]);
}

// Answers "is `target` attacked by the opponent of `color`?" with the bitboard attack tables.
bool Board::target_is_attacked(int target, int color) {
    if (target < 0 || target >= 64) {
        return false;
    }
    int attacker_index = colour_index(~color & COLOR_MASK);
    return square_is_attacked(this->bitboards, target, attacker_index, this->bitboards.occupied);
}

// Returns the king square of a colour (-1 when the position has no king of that colour). The
// square is derived from the king bitboard (at most one bit), so no tracked state is needed.
int Board::get_king_square(int color) {
    uint64_t kings = this->bitboards.pieces[colour_index(color)][KING];
    return kings ? Bitboards::lsb(kings) : -1;
}

// A colour without a king (which some tests use) is reported as "not in check", matching the
// old behaviour. The attack test reads the bitboard attack tables directly.
bool Board::is_in_check(int color) {
    int king_square = this->get_king_square(color);
    if (king_square < 0) {
        return false;
    }
    int attacker_index = colour_index(~color & COLOR_MASK);
    return square_is_attacked(this->bitboards, king_square, attacker_index, this->bitboards.occupied);
}

// Checkmate = the side to move is in check and has no legal move. Stalemate is the same test
// with is_in_check() == false.
bool Board::is_checkmate() {
    array<Move, 255> moves = this->get_legal_moves(this->turn);
    return this->is_in_check(this->turn) && moves[0].moved_piece == EMPTY;
}

// The legal generator already filters pinned pieces, checks and king safety, so the presence of
// a first real move is the whole answer.
bool Board::has_legal_moves() {
    array<Move, 255> moves = this->get_legal_moves(this->turn);
    return moves[0].moved_piece != EMPTY;
}

// Generates every pseudolegal move for `turn` on `board`: moves follow the movement pattern of
// the piece, but may leave the mover's own king in check (callers filter with move_is_legal).
// Castling is the exception: it is pre-filtered for attacks on the king's start, passing and
// destination squares, because "through check" cannot be detected by a legality test.
//
// This is the original array/ray-walk implementation, kept verbatim as the reference generator
// and oracle for get_legal_moves (`--reference` and `--selftest`). The returned array is
// terminated by a default Move (moved_piece == EMPTY).
array<Move, 255> Board::get_pseudolegal_moves(const array<int, 64>& board, int turn) {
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


// Applies a move. Must be the exact inverse of undo_move: besides the bitboards and the mailbox
// it changes `turn`, the four castling rights and `en_passant_square`. The rights and the en
// passant square are snapshotted on the undo stack, so nested make/unmake (recursive search,
// perft) restores them correctly.
void Board::move_piece(Move move) {
    // Snapshot the en passant square and the castling rights into the fixed-size undo stack.
    // Search depth never approaches MAX_HISTORY, so the guard only protects against a runaway
    // make sequence writing out of bounds.
    if (this->history_size < MAX_HISTORY) {
        unsigned char castling_state = 0;
        if (this->white_castle_kingside) castling_state |= 1;
        if (this->white_castle_queenside) castling_state |= 2;
        if (this->black_castle_kingside) castling_state |= 4;
        if (this->black_castle_queenside) castling_state |= 8;
        this->undo_stack[this->history_size].castling_rights = castling_state;
        this->undo_stack[this->history_size].en_passant_square = (signed char)this->en_passant_square;
        this->history_size++;
    }
    int moving_colour = this->turn & COLOR_MASK;
    // A double pawn push replaces the old en passant square with the crossed square.
    this->en_passant_square = -1;
    if ((move.moved_piece & PIECE_MASK) == PAWN && abs(move.end_square - move.start_square) == 16) {
        this->en_passant_square = (move.start_square + move.end_square) / 2;
    }
    // Flip the side to move. (~WHITE & COLOR_MASK) == BLACK and vice versa.
    this->turn = (~turn & COLOR_MASK);

    // Remove castling rights if a rook gets taken. `captured_piece` carries colour and type, so
    // comparing it with WHITE_ROOK / BLACK_ROOK ignores every other capture.
    if (move.captured_piece == WHITE_ROOK) {
        if (move.end_square == 56) this->white_castle_queenside = false;
        else if (move.end_square == 63) this->white_castle_kingside = false;
    } else if (move.captured_piece == BLACK_ROOK) {
        if (move.end_square == 0) this->black_castle_queenside = false;
        else if (move.end_square == 7) this->black_castle_kingside = false;
    }

    // Remove castling rights if a rook moves. Promotions store only the promoted type in
    // `moved_piece`, so they never compare equal to a coloured rook.
    if (move.moved_piece == WHITE_ROOK) {
        if (move.start_square == 56) this->white_castle_queenside = false;
        else if (move.start_square == 63) this->white_castle_kingside = false;
    } else if (move.moved_piece == BLACK_ROOK) {
        if (move.start_square == 0) this->black_castle_queenside = false;
        else if (move.start_square == 7) this->black_castle_kingside = false;
    }

    // Remove castling rights if the king moves (castling included).
    if (move.moved_piece == WHITE_KING) {
        this->white_castle_kingside = false;
        this->white_castle_queenside = false;
    } else if (move.moved_piece == BLACK_KING) {
        this->black_castle_kingside = false;
        this->black_castle_queenside = false;
    }

    // Castle: end_square is the rook's square (king side: start + 3, queen side: start - 3), so
    // the king lands on start ± 2 and the rook on start ± 1.
    if ((move.flag & Move::Flag::castle) == Move::Flag::castle) {
        int king_piece = moving_colour | KING;
        int rook_piece = moving_colour | ROOK;
        int king_to = (move.start_square > move.end_square) ? (move.start_square - 2) : (move.start_square + 2);
        int rook_to = (move.start_square > move.end_square) ? (move.start_square - 1) : (move.start_square + 1);
        relocate_piece_bits(this->bitboards, this->mailbox, move.start_square, king_to, king_piece);
        relocate_piece_bits(this->bitboards, this->mailbox, move.end_square, rook_to, rook_piece);
        return;
    }

    // Promote: moved_piece holds the promoted type without colour bits, so the colour comes
    // from the side that is moving.
    if ((move.flag & Move::Flag::promote) == Move::Flag::promote) {
        if (this->mailbox[move.end_square] != EMPTY) {
            remove_piece_bits(this->bitboards, this->mailbox, move.end_square, this->mailbox[move.end_square]);
        }
        remove_piece_bits(this->bitboards, this->mailbox, move.start_square, moving_colour | PAWN);
        add_piece_bits(this->bitboards, this->mailbox, move.end_square, moving_colour | move.moved_piece);
        return;
    }

    // En passant: the captured pawn is not on end_square but on the square the capturing pawn
    // would have reached with the same file change: start + (end_file - start_file).
    if ((move.flag & Move::Flag::en_passant) == Move::Flag::en_passant) {
        int captured_square = move.start_square + (move.end_square % 8) - (move.start_square % 8);
        remove_piece_bits(this->bitboards, this->mailbox, captured_square, this->mailbox[captured_square]);
        relocate_piece_bits(this->bitboards, this->mailbox, move.start_square, move.end_square, moving_colour | PAWN);
        return;
    }

    // Normal move, possibly a capture.
    int moved_piece = this->mailbox[move.start_square];
    if (this->mailbox[move.end_square] != EMPTY) {
        remove_piece_bits(this->bitboards, this->mailbox, move.end_square, this->mailbox[move.end_square]);
    }
    relocate_piece_bits(this->bitboards, this->mailbox, move.start_square, move.end_square, moved_piece);
}

// Undoes a move: restores turn, the castling rights from the undo stack, the pieces themselves
// (bitboards and mailbox) and finally the en passant square. Must mirror move_piece exactly.
void Board::undo_move(Move move) {
    this->turn = (~this->turn & COLOR_MASK);
    // The snapshot of the position before the move sits at history_size - 1; the counter itself
    // is decremented at the end, once the en passant square has been read back.
    int history_index = this->history_size - 1;
    if (history_index >= 0) {
        unsigned char castling_state = this->undo_stack[history_index].castling_rights;
        this->white_castle_kingside = (castling_state & 1) != 0;
        this->white_castle_queenside = (castling_state & 2) != 0;
        this->black_castle_kingside = (castling_state & 4) != 0;
        this->black_castle_queenside = (castling_state & 8) != 0;
    }
    // After flipping turn back, `turn` is the colour that made the move.
    int moving_colour = this->turn & COLOR_MASK;

    if ((move.flag & Move::Flag::castle) == Move::Flag::castle) {
        int king_to = (move.start_square > move.end_square) ? (move.start_square - 2) : (move.start_square + 2);
        int rook_to = (move.start_square > move.end_square) ? (move.start_square - 1) : (move.start_square + 1);
        relocate_piece_bits(this->bitboards, this->mailbox, king_to, move.start_square, moving_colour | KING);
        relocate_piece_bits(this->bitboards, this->mailbox, rook_to, move.end_square, moving_colour | ROOK);
    } else if ((move.flag & Move::Flag::promote) == Move::Flag::promote) {
        // The promoted piece stands on end_square; restore the pawn on start_square and the
        // captured piece (if any) on end_square.
        remove_piece_bits(this->bitboards, this->mailbox, move.end_square, this->mailbox[move.end_square]);
        add_piece_bits(this->bitboards, this->mailbox, move.start_square, moving_colour | PAWN);
        if (move.captured_piece != EMPTY) {
            add_piece_bits(this->bitboards, this->mailbox, move.end_square, move.captured_piece);
        }
    } else if ((move.flag & Move::Flag::en_passant) == Move::Flag::en_passant) {
        // The captured pawn sits beside the capturing pawn on the capturing pawn's rank.
        relocate_piece_bits(this->bitboards, this->mailbox, move.end_square, move.start_square, moving_colour | PAWN);
        int captured_square = move.start_square + (move.end_square % 8) - (move.start_square % 8);
        add_piece_bits(this->bitboards, this->mailbox, captured_square, (~moving_colour & COLOR_MASK) | PAWN);
    } else {
        int moved_piece = this->mailbox[move.end_square];
        relocate_piece_bits(this->bitboards, this->mailbox, move.end_square, move.start_square, moved_piece);
        if (move.captured_piece != EMPTY) {
            add_piece_bits(this->bitboards, this->mailbox, move.end_square, move.captured_piece);
        }
    }

    if (history_index >= 0) {
        this->en_passant_square = this->undo_stack[history_index].en_passant_square;
        this->history_size = history_index;
    } else {
        // No snapshot (undo without a matching move): behave as an empty history did before.
        this->en_passant_square = -1;
    }
}

// A move is legal when the mover's king is not attacked after it is played. The move is made and
// undone, so the board is unchanged on return; this relies on move_piece/undo_move symmetry.
bool Board::move_is_legal(Move move) {
    int color = (this->mailbox[move.start_square] & COLOR_MASK);
    this->move_piece(move);
    bool is_legal = (!this->is_in_check(color));
    this->undo_move(move);
    return is_legal;
}

// Fills attacked_squares[0] (attacked by White) and [1] (attacked by Black) by unioning the
// attack sets of every piece. Not used by move generation or search at the moment; is_in_check()
// calls square_is_attacked() directly.
void Board::update_attacked_tables() {
    for (int colour = 0; colour < 2; colour++) {
        const BitPosition& position = this->bitboards;
        uint64_t attacked = 0;

        uint64_t pawns = position.pieces[colour][PAWN];
        while (pawns) {
            int square = Bitboards::lsb(pawns);
            pawns &= pawns - 1;
            attacked |= Bitboards::pawn_attacks[colour][square];
        }
        uint64_t knights = position.pieces[colour][KNIGHT];
        while (knights) {
            int square = Bitboards::lsb(knights);
            knights &= knights - 1;
            attacked |= Bitboards::knight_attacks[square];
        }
        uint64_t kings = position.pieces[colour][KING];
        while (kings) {
            int square = Bitboards::lsb(kings);
            kings &= kings - 1;
            attacked |= Bitboards::king_attacks[square];
        }
        uint64_t bishops = position.pieces[colour][BISHOP] | position.pieces[colour][QUEEN];
        while (bishops) {
            int square = Bitboards::lsb(bishops);
            bishops &= bishops - 1;
            attacked |= Bitboards::bishop_attacks(square, position.occupied);
        }
        uint64_t rooks = position.pieces[colour][ROOK] | position.pieces[colour][QUEEN];
        while (rooks) {
            int square = Bitboards::lsb(rooks);
            rooks &= rooks - 1;
            attacked |= Bitboards::rook_attacks(square, position.occupied);
        }
        for (int square = 0; square < 64; square++) {
            this->attacked_squares[colour][square] = ((attacked >> square) & 1) != 0;
        }
    }
}

// Convenience overload for the common case: generate pseudolegal moves for this board's own
// mailbox. The bitboard legal generator below is the production path; this stays as the array
// reference implementation.
array<Move, 255> Board::get_pseudolegal_moves(int turn) {
    return this->get_pseudolegal_moves(this->mailbox, turn);
}

namespace {
    /** @brief Appends a move to a 255-entry move list and advances the move counter. */
    inline void push_move(array<Move, 255>& moves, int& n_moves, int from, int to,
                          int moved_piece, int captured_piece, int flag) {
        moves[n_moves++] = Move(from, to, moved_piece, captured_piece, flag);
    }
}

// Generates every legal move for `turn` from the given bitboard placement. Checkers and pins are
// computed once for the position, every non-king move is filtered with the resulting destination
// mask, king moves are tested individually against enemy attacks (with the king removed from its
// origin) and en passant is verified by simulating the capture. Emission order matches the array
// pseudolegal generator so --divide/--verbose output stays identical.
array<Move, 255> Board::generate_legal_moves(const BitPosition& position, const array<int, 64>& pieces, int turn) {
    array<Move, 255> moves;
    int n_moves = 0;

    const int own_index = colour_index(turn);
    const int enemy_index = own_index ^ 1;
    const int enemy = (~turn & COLOR_MASK);
    const uint64_t own = position.colour[own_index];
    const uint64_t occupied = position.occupied;

    const uint64_t enemy_pawns = position.pieces[enemy_index][PAWN];
    const uint64_t enemy_knights = position.pieces[enemy_index][KNIGHT];
    const uint64_t enemy_bishops = position.pieces[enemy_index][BISHOP] | position.pieces[enemy_index][QUEEN];
    const uint64_t enemy_rooks = position.pieces[enemy_index][ROOK] | position.pieces[enemy_index][QUEEN];
    const uint64_t enemy_king = position.pieces[enemy_index][KING];

    // --- Castling (emitted before every other move, exactly like the pseudolegal generator) ---
    if (turn == WHITE) {
        if (this->white_castle_kingside &&
            (position.pieces[own_index][KING] & (uint64_t(1) << 60)) &&
            (position.pieces[own_index][ROOK] & (uint64_t(1) << 63)) &&
            (occupied & ((uint64_t(1) << 61) | (uint64_t(1) << 62))) == 0 &&
            !square_is_attacked(position, 60, enemy_index, occupied) &&
            !square_is_attacked(position, 61, enemy_index, occupied) &&
            !square_is_attacked(position, 62, enemy_index, occupied)) {
            push_move(moves, n_moves, 60, 63, WHITE_KING, EMPTY, Move::Flag::castle);
        }
        if (this->white_castle_queenside &&
            (position.pieces[own_index][KING] & (uint64_t(1) << 60)) &&
            (position.pieces[own_index][ROOK] & (uint64_t(1) << 56)) &&
            (occupied & ((uint64_t(1) << 57) | (uint64_t(1) << 58) | (uint64_t(1) << 59))) == 0 &&
            !square_is_attacked(position, 60, enemy_index, occupied) &&
            !square_is_attacked(position, 59, enemy_index, occupied) &&
            !square_is_attacked(position, 58, enemy_index, occupied)) {
            push_move(moves, n_moves, 60, 56, WHITE_KING, EMPTY, Move::Flag::castle);
        }
    } else {
        if (this->black_castle_kingside &&
            (position.pieces[own_index][KING] & (uint64_t(1) << 4)) &&
            (position.pieces[own_index][ROOK] & (uint64_t(1) << 7)) &&
            (occupied & ((uint64_t(1) << 5) | (uint64_t(1) << 6))) == 0 &&
            !square_is_attacked(position, 4, enemy_index, occupied) &&
            !square_is_attacked(position, 5, enemy_index, occupied) &&
            !square_is_attacked(position, 6, enemy_index, occupied)) {
            push_move(moves, n_moves, 4, 7, BLACK_KING, EMPTY, Move::Flag::castle);
        }
        if (this->black_castle_queenside &&
            (position.pieces[own_index][KING] & (uint64_t(1) << 4)) &&
            (position.pieces[own_index][ROOK] & (uint64_t(1) << 0)) &&
            (occupied & ((uint64_t(1) << 1) | (uint64_t(1) << 2) | (uint64_t(1) << 3))) == 0 &&
            !square_is_attacked(position, 4, enemy_index, occupied) &&
            !square_is_attacked(position, 3, enemy_index, occupied) &&
            !square_is_attacked(position, 2, enemy_index, occupied)) {
            push_move(moves, n_moves, 4, 0, BLACK_KING, EMPTY, Move::Flag::castle);
        }
    }

    // --- Checkers and pins of the moving side's king ---
    int king_square = position.pieces[own_index][KING] ? Bitboards::lsb(position.pieces[own_index][KING]) : -1;
    uint64_t check_filter = ~uint64_t(0);
    int n_pinned = 0;
    int pinned_square[8];
    uint64_t pinned_line[8];
    uint64_t pinned_any = 0;

    if (king_square >= 0) {
        uint64_t checkers = 0;
        checkers |= Bitboards::pawn_attackers[enemy_index][king_square] & enemy_pawns;
        checkers |= Bitboards::knight_attacks[king_square] & enemy_knights;
        checkers |= Bitboards::bishop_attacks(king_square, occupied) & enemy_bishops;
        checkers |= Bitboards::rook_attacks(king_square, occupied) & enemy_rooks;
        checkers |= Bitboards::king_attacks[king_square] & enemy_king;
        int n_checkers = Bitboards::popcount(checkers);
        if (n_checkers == 1) {
            int checker_square = Bitboards::lsb(checkers);
            check_filter = (uint64_t(1) << checker_square) | Bitboards::between[king_square][checker_square];
        } else if (n_checkers >= 2) {
            // Two checkers cannot be captured or blocked by a single non-king move.
            check_filter = 0;
        }

        // Snipers: enemy sliders that would attack the king if our own pieces were removed.
        // One own piece strictly between such a sniper and the king is pinned to that line.
        uint64_t occupancy_without_own = occupied ^ own;
        uint64_t snipers = (Bitboards::rook_attacks(king_square, occupancy_without_own) & enemy_rooks) |
                           (Bitboards::bishop_attacks(king_square, occupancy_without_own) & enemy_bishops);
        while (snipers) {
            int sniper = Bitboards::lsb(snipers);
            snipers &= snipers - 1;
            uint64_t between = Bitboards::between[king_square][sniper] & own;
            if (between != 0 && (between & (between - 1)) == 0) {
                pinned_square[n_pinned] = Bitboards::lsb(between);
                pinned_line[n_pinned] = Bitboards::between[king_square][sniper] | (uint64_t(1) << sniper);
                pinned_any |= between;
                n_pinned++;
            }
        }
    }

    // --- Scan the occupied squares of the side to move in ascending order ---
    uint64_t remaining = own;
    while (remaining) {
        int square = Bitboards::lsb(remaining);
        remaining &= remaining - 1;
        int piece = pieces[square];
        int type = piece & PIECE_MASK;
        uint64_t square_bit = uint64_t(1) << square;

        uint64_t allowed = check_filter;
        if (n_pinned != 0 && (pinned_any & square_bit)) {
            for (int p = 0; p < n_pinned; p++) {
                if (pinned_square[p] == square) {
                    allowed &= pinned_line[p];
                    break;
                }
            }
        }

        // King moves: generated regardless of check_filter; each destination is tested against
        // the enemy attacks with the king removed from its origin square.
        if (type == KING) {
            uint64_t targets = Bitboards::king_attacks[square] & ~own;
            uint64_t occupancy_without_king = occupied ^ square_bit;
            for (int d = 4; d < 8; d++) {
                uint64_t ray_targets = targets & Bitboards::ray[d][square];
                while (ray_targets) {
                    int to = Bitboards::lsb(ray_targets);
                    ray_targets &= ray_targets - 1;
                    uint64_t occupied_after = occupancy_without_king | (uint64_t(1) << to);
                    if (!square_is_attacked(position, to, enemy_index, occupied_after)) {
                        push_move(moves, n_moves, square, to, piece, pieces[to], 0);
                    }
                }
            }
            for (int d = 0; d < 4; d++) {
                uint64_t ray_targets = targets & Bitboards::ray[d][square];
                while (ray_targets) {
                    int to = Bitboards::lsb(ray_targets);
                    ray_targets &= ray_targets - 1;
                    uint64_t occupied_after = occupancy_without_king | (uint64_t(1) << to);
                    if (!square_is_attacked(position, to, enemy_index, occupied_after)) {
                        push_move(moves, n_moves, square, to, piece, pieces[to], 0);
                    }
                }
            }
            continue;
        }

        if (type == PAWN) {
            int direction = (turn == WHITE) ? -8 : 8;
            int forward = square + direction;
            bool forward_on_board = (forward >= 0 && forward < 64);
            if (forward_on_board && pieces[forward] == EMPTY) {
                int forward_rank = forward / 8;
                uint64_t forward_bit = uint64_t(1) << forward;
                if (forward_rank == 0 || forward_rank == 7) {
                    if (allowed & forward_bit) {
                        for (int promoted_piece : promotion_pieces) {
                            push_move(moves, n_moves, square, forward, promoted_piece, EMPTY, Move::Flag::promote);
                        }
                    }
                } else if (allowed & forward_bit) {
                    push_move(moves, n_moves, square, forward, piece, EMPTY, 0);
                }
                // Double push from the pawn's starting rank (48..55 for White, 8..15 for Black).
                if (((turn == WHITE) && square > 47 && square < 56) ||
                    ((turn == BLACK) && square > 7 && square < 16)) {
                    int double_square = square + 2 * direction;
                    if (pieces[double_square] == EMPTY && (allowed & (uint64_t(1) << double_square))) {
                        push_move(moves, n_moves, square, double_square, piece, EMPTY, 0);
                    }
                }
            }
            // Captures: file + 1 first, then file - 1, matching {direction + 1, direction - 1}.
            const int capture_offsets[2] = {direction + 1, direction - 1};
            int forward_rank = forward_on_board ? (forward / 8) : -1;
            for (int offset : capture_offsets) {
                int capture_square = square + offset;
                if (capture_square < 0 || capture_square >= 64) {
                    continue;
                }
                if ((capture_square / 8) != forward_rank) {
                    continue;
                }
                int captured = pieces[capture_square];
                if (captured == EMPTY || (captured & COLOR_MASK) == turn) {
                    continue;
                }
                if ((allowed & (uint64_t(1) << capture_square)) == 0) {
                    continue;
                }
                int capture_rank = capture_square / 8;
                if (capture_rank == 0 || capture_rank == 7) {
                    for (int promoted_piece : promotion_pieces) {
                        push_move(moves, n_moves, square, capture_square, promoted_piece, captured, Move::Flag::promote);
                    }
                } else {
                    push_move(moves, n_moves, square, capture_square, piece, captured, 0);
                }
            }
            // En passant: verified by simulating the capture on a bitboard copy (the pin/check
            // filters above do not see a check uncovered along the rank of the two pawns).
            if (this->en_passant_square >= 0) {
                int ep_square = this->en_passant_square;
                bool can_capture = (turn == WHITE) ? (square == ep_square + 7 || square == ep_square + 9)
                                                   : (square == ep_square - 7 || square == ep_square - 9);
                if (can_capture) {
                    int file_difference = abs((square % 8) - (ep_square % 8));
                    int rank_difference = abs((square / 8) - (ep_square / 8));
                    if (file_difference == 1 && rank_difference == 1) {
                        int captured_square = (turn == WHITE) ? (ep_square + 8) : (ep_square - 8);
                        if (captured_square >= 0 && captured_square < 64 &&
                            pieces[ep_square] == EMPTY &&
                            (pieces[captured_square] & PIECE_MASK) == PAWN &&
                            (pieces[captured_square] & COLOR_MASK) == enemy &&
                            en_passant_is_legal(position, square, ep_square, king_square, turn, enemy_index)) {
                            push_move(moves, n_moves, square, ep_square, pieces[square],
                                      pieces[captured_square], Move::Flag::en_passant);
                        }
                    }
                }
            }
            continue;
        }

        if (type == KNIGHT) {
            // knight_attacks bits are visited in ascending square order, which equals the
            // generation order of knight_directions (its deltas are sorted ascending).
            uint64_t targets = Bitboards::knight_attacks[square] & ~own & allowed;
            while (targets) {
                int to = Bitboards::lsb(targets);
                targets &= targets - 1;
                push_move(moves, n_moves, square, to, piece, pieces[to], 0);
            }
            continue;
        }

        if (type == BISHOP || type == QUEEN) {
            uint64_t targets = Bitboards::bishop_attacks(square, occupied) & ~own & allowed;
            // Diagonal rays in order -9, -7, +7, +9 (ray indices 4..7); the two negative
            // directions are walked from the highest square down so the nearest square comes first.
            for (int d = 4; d < 8; d++) {
                uint64_t ray_targets = targets & Bitboards::ray[d][square];
                while (ray_targets) {
                    int to = (d < 6) ? Bitboards::msb(ray_targets) : Bitboards::lsb(ray_targets);
                    ray_targets ^= uint64_t(1) << to;
                    push_move(moves, n_moves, square, to, piece, pieces[to], 0);
                }
            }
        }
        if (type == ROOK || type == QUEEN) {
            uint64_t targets = Bitboards::rook_attacks(square, occupied) & ~own & allowed;
            // Orthogonal rays in order -8, -1, +1, +8 (ray indices 0..3); same nearest-first walk.
            for (int d = 0; d < 4; d++) {
                uint64_t ray_targets = targets & Bitboards::ray[d][square];
                while (ray_targets) {
                    int to = (d < 2) ? Bitboards::msb(ray_targets) : Bitboards::lsb(ray_targets);
                    ray_targets ^= uint64_t(1) << to;
                    push_move(moves, n_moves, square, to, piece, pieces[to], 0);
                }
            }
        }
    }
    // Terminator: the first EMPTY entry after the last generated move ends the list.
    moves[n_moves] = Move();
    return moves;
}

// Generates legal moves for a piece array that is passed in separately. Used by callers that do
// not have the bitboards of that placement at hand; the production one-argument overload reads
// this->bitboards directly.
array<Move, 255> Board::get_legal_moves(const array<int, 64>& board, int turn) {
    BitPosition position = bitboards_from_mailbox(board);
    return this->generate_legal_moves(position, board, turn);
}

// Convenience overload for the common case: legal moves for this board's own placement.
array<Move, 255> Board::get_legal_moves(int turn) {
    return this->generate_legal_moves(this->bitboards, this->mailbox, turn);
}

