/**
 * @file BoardReference.h
 * @brief Frozen array-based reference implementation of the rules engine (`BoardReference`).
 *
 * This is the pre-bitboard `Board` implementation (flat 64-square piece array, ray walks and
 * make/unmake legality) kept verbatim in `tests/` as the independent oracle for Phase 5 of
 * [`perft-plan.md`](../docs/perft-plan.md): the production @ref Board rewrites the representation
 * around bitboards and magic attack tables, and `test_board.exe --compare` / `--selftest` check
 * the bitboard engine against this class at every node. It shares `Move`, `Pieces` and the
 * shared constants block of `core/Board.h` (guarded by `BOARD_SHARED_CONSTANTS`), so a test
 * translation unit can include both headers.
 *
 * Typical usage:
 * @code
 * BoardReference board(START_FEN, false);
 * array<Move, 255> moves = board.get_legal_moves(board.turn);
 * for (int i = 0; i < 255 && moves[i].moved_piece != EMPTY; i++) {
 *     board.move_piece(moves[i]);
 *     // ... use the new position ...
 *     board.undo_move(moves[i]);   // restores board, turn, castling rights, en passant, king squares
 * }
 * @endcode
 *
 * Squares are indexed `0..63` with `0 = a8`, `7 = h8`, `56 = a1`, `63 = h1`, so
 * `rank = square / 8` (0 = rank 8) and `file = square % 8` (0 = file a).
*/
#include <iostream>
#include <array>
#include "../core/Pieces.h"
#include "../core/Move.h"
using namespace std;
#ifndef BOARD_REFERENCE_H
#define BOARD_REFERENCE_H

#ifndef BOARD_SHARED_CONSTANTS
#define BOARD_SHARED_CONSTANTS

/**
 * @brief Square used as the "centre" when deriving the file/rank delta of a knight move.
 * @deprecated Only used to derive the knight deltas in the movement table builder
 * (`build_steps_in_direction` in `BoardReference.cpp`).
 */
#define CENTRAL_SQUARE 35

/**
 * @brief Depth of the make/unmake history stacks of a @ref BoardReference.
 *
 * One entry per made move holds the castling rights and the en passant square of the position
 * before that move. Search depth never comes close to 1024 plies, so fixed arrays replace the
 * `std::vector`s that used to grow (and reallocate) during a search.
 */
#define MAX_HISTORY 1024

/** @brief Offset in `BoardReference::steps_in_direction` where the knight entries start. */
#define KNIGHT_OFFSET 8
/** @brief Offset in `BoardReference::steps_in_direction` where the diagonal entries start. */
#define DIAGONAL_OFFSET 4

/**
 * @name Movement deltas
 * Each value is the difference between two square indices. `+8` moves one rank down the
 * board (towards rank 1), `-8` one rank up, `+1` towards the h-file, `-1` towards the a-file.
 * @{
*/
const int knight_directions[] = {-17, -15, -10, -6, 6, 10, 15, 17};
const int orthogonal_directions[] = {-8, -1, 1, 8};
const int diagonal_directions[] = {-9, -7, 7, 9};
const int white_pawn_direction = -8;
const int white_pawn_capture_directions[] = {-9, -7};
const int black_pawn_direction = 8;
const int black_pawn_capture_directions[] = {9, 7};
/** @} */

/** @brief Piece types a pawn may promote to, in generation order. */
const int promotion_pieces[] = {BISHOP, KNIGHT, ROOK, QUEEN};

/**
 * @brief FEN of the standard chess starting position.
 *
 * The halfmove and fullmove counters are present here but are neither stored nor
 * re-emitted by @ref BoardReference::get_fen.
 */
#define START_FEN "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

#endif

/**
 * @brief A chess board implementing all the rules of chess.
 *
 * Method groups:
 * - **Setup**: constructors, `load_fen`, `get_fen`.
 * - **Query**: `get_board`, `is_in_check`, `is_checkmate`, `has_legal_moves`,
 *   `target_is_attacked`, `square_mobility`, `turn_to_attacked_map`.
 * - **Play**: `get_pseudolegal_moves`, `get_legal_moves`, `move_is_legal`, `move_piece`,
 *   `undo_move`.
 *
 * Drawing the position is not part of this class: see @ref Renderer.
*/
class BoardReference {
    public: 
        /**
         * @brief Piece on each square, `EMPTY` when the square is empty.
         *
         * Index `0` is a8 and index `63` is h1.
        */
        array<int, 64> board;

        /**
         * @brief Precomputed ray lengths for every square, shared by every @ref BoardReference.
         *
         * `steps_in_direction[square][0..3]` — orthogonal rays (number of squares reachable),
         * `steps_in_direction[square][4..7]` — diagonal rays (number of squares reachable),
         * `steps_in_direction[square][8..15]` — knight jumps (`1` when the jump stays on the
         * board, `0` otherwise).
         *
         * The table is a pure function of the square, so it is built once per process (see
         * `build_steps_in_direction` in `BoardReference.cpp`) instead of once per board. Used by move
         * generation, attack detection and mobility counting to stay off the edges of the board.
        */
        static const array<array<int, 16>, 64> steps_in_direction;

        /** @brief Side to move, `WHITE` or `BLACK`. */
        int turn;

        /**
         * @brief Whether the owner of this board wants it drawn.
         *
         * A @ref BoardReference owns no window and draws nothing itself; the flag records the `render`
         * argument of the constructor so that callers such as @ref Match can decide whether to
         * hand the position to a @ref Renderer.
        */
        bool render;

        /**
         * @brief Scratch tables of attacked squares per colour.
         *
         * `attacked_squares[0]` holds squares attacked by White, `[1]` those attacked by Black
         * (see @ref turn_to_attacked_map). Filled by @ref update_attacked_tables; currently
         * unused by move generation, which calls @ref target_is_attacked instead.
        */
        array<array<bool, 64>, 2> attacked_squares;

    private:
        /** @brief FEN string this board was constructed from (kept for reference). */
        string fen_string;

        /** @name Castling rights @{ */
        bool white_castle_queenside;
        bool white_castle_kingside;
        bool black_castle_queenside;
        bool black_castle_kingside;
        /** @} */

        /**
         * @brief Stack of castling-rights snapshots, one per made move.
         *
         * Each entry packs the four rights into one byte (1 = White kingside, 2 = White
         * queenside, 4 = Black kingside, 8 = Black queenside). Written by @ref move_piece and
         * read back by @ref undo_move, so nested make/unmake (recursive search) restores rights
         * correctly. Only the first @ref history_size entries are in use.
        */
        std::array<unsigned char, MAX_HISTORY> castling_history;

        /**
         * @brief En passant target square, or `-1` when there is none.
         *
         * Set to the square crossed by a double pawn push; cleared by any other move.
        */
        int en_passant_square;

        /**
         * @brief Stack of previous @ref en_passant_square values, one per made move.
         *
         * Written by @ref move_piece and read back by @ref undo_move. Only the first
         * @ref history_size entries are in use.
        */
        std::array<int, MAX_HISTORY> en_passant_history;

        /**
         * @brief Number of valid entries in @ref castling_history and @ref en_passant_history.
         *
         * Both stacks share this depth counter: `move_piece` writes a snapshot at
         * @ref history_size and increments it, `undo_move` reads the entry back and decrements.
         * Reset to `0` by @ref load_fen.
        */
        int history_size;

        /**
         * @brief Square of the white king, or `-1` when the position has no white king.
         *
         * Maintained by @ref load_fen, @ref move_piece (plain king moves and castling) and
         * @ref undo_move, so that @ref is_in_check can test the king's square directly instead of
         * scanning all 64 squares.
        */
        int white_king_square;

        /** @brief Square of the black king, or `-1` when the position has no black king. */
        int black_king_square;

        /**
         * @brief Loads a position from a FEN string.
         *
         * Resets the board to `EMPTY`, resets the make/unmake history (@ref history_size) and
         * `en_passant_square`, then parses piece placement, side to move, castling rights and the
         * en passant square. The halfmove clock and fullmove number fields are read but ignored.
         *
         * @param fen_string FEN string, at least the four leading fields.
        */
        void load_fen(string fen_string);

    public:
        /**
         * @brief Constructs a board from @ref START_FEN without rendering.
         *
         * Loads the standard starting position. The movement table is shared between all boards
         * and is built once per process, so no per-board preprocessing is needed.
        */
        BoardReference();

        /**
         * @brief Constructs a board from an arbitrary FEN string.
         *
         * Loads the position and records whether the caller wants it drawn. The board itself
         * creates no window: drawing is done by a @ref Renderer.
         *
         * @param fen_string FEN string describing the position.
         * @param render Whether the caller intends to draw this position (stored in @ref render).
        */
        BoardReference(string fen_string, bool render);

        /**
         * @brief Serialises the current position to a FEN string.
         *
         * Emits the placement, the side to move, the castling rights and the en passant square.
         * The halfmove clock and fullmove number are **not** included, so the result has four
         * space-separated fields; @ref load_fen accepts it unchanged.
         *
         * @return FEN string of the current position.
        */
        string get_fen();

        /**
         * @brief Calculates the mobility from a square as if a superpiece occupied it.
         *
         * Counts every square reachable by a knight, rook, bishop and king moving from
         * @p square, i.e. the king's own mobility plus sliding mobility. Rays stop at the first
         * blocking piece (which is counted when it is an enemy piece) and never pass through a
         * friendly piece.
         *
         * @param square Square index to measure (`0..63`; other values return `0`).
         * @param color Colour of the hypothetical piece, i.e. the friendly colour.
         * @return Number of squares the superpiece could move to.
        */
        int square_mobility(int square, int color);

        /**
         * @brief Returns whether a square is attacked by the opponent of a colour.
         *
         * Looks outward from @p target for enemy pawns, knights, and sliding attacks along the
         * orthogonal and diagonal rays (with the king attacking only adjacent squares).
         *
         * @param target Square index to test.
         * @param color Colour of the (hypothetically) attacked piece, i.e. the side that is *not*
         *        attacking.
         * @return True when an enemy piece attacks @p target.
         */
        bool target_is_attacked(int target, int color);

        /**
         * @brief Maps a colour to its row in @ref attacked_squares.
         * 
         * @param color `WHITE` or `BLACK`.
         * @return `0` for `WHITE`, `1` for `BLACK`.
         */
        int turn_to_attacked_map(int color);

        /**
         * @brief Returns a copy of the 64-square piece array.
         * 
         * @return The board array.
        */
        array<int, 64> get_board();

        /**
         * @brief Returns the square of a colour's king.
         *
         * @param color `WHITE` or `BLACK`.
         * @return Square index of the king, or `-1` when the position has no king of that colour.
        */
        int get_king_square(int color);

        /**
         * @brief Checks if the given colour's king is in check.
         *
         * Uses the tracked @ref white_king_square / @ref black_king_square, so no scan of the
         * board is needed; a colour without a king (which some tests use) is never in check.
         *
         * @param color `WHITE` or `BLACK`.
         * @return True when the king of @p color stands on an attacked square; false when it is
         *         not attacked or when no king of that colour is present.
        */
        bool is_in_check(int color);

        /**
         * @brief Checks if the side to move is checkmated.
         *
         * @return True when @ref turn is in check and has no legal move.
        */
        bool is_checkmate();

        /**
         * @brief Returns whether the side to move has at least one legal move.
         *
         * Stalemate is therefore `!has_legal_moves() && !is_in_check(turn)`. The scan stops as
         * soon as one legal move is found.
         *
         * @return True when a legal move exists for @ref turn.
        */
        bool has_legal_moves();

        /**
         * @brief Moves a piece on the board.
         * 
         * In order: pushes @ref en_passant_square onto @ref en_passant_history, sets the new en
         * passant square for a double pawn push, pushes the current castling rights onto
         * @ref castling_history, flips @ref turn, updates castling rights (king moves, rook moves,
         * rook captures) and finally moves the pieces according to the move's flag.
         *
         * The move is assumed to be well formed; legality is the caller's responsibility, see
         * @ref get_legal_moves (or @ref move_is_legal for a single candidate).
         *
         * @param move The move to make.
        */
        void move_piece(Move move);

        /**
         * @brief Puts a board back to the position it was in before a move was made.
         * 
         * Exact inverse of @ref move_piece: flips @ref turn back, pops @ref castling_history and
         * restores the rights, moves the pieces back (including castling, promotion captures and
         * the en passant pawn) and pops @ref en_passant_history.
         *
         * @param move The move that was made; must be the most recent one.
        */
        void undo_move(Move move);

        /**
         * @brief Checks if a given move is legal on the board.
         * 
         * Makes the move, tests @ref is_in_check for the moving side and undoes the move again,
         * so the board is unchanged on return.
         *
         * @param move Candidate move, normally taken from @ref get_pseudolegal_moves.
         * @return True when the move leaves the mover's king safe.
        */
        bool move_is_legal(Move move);

        /**
         * @brief Recomputes @ref attacked_squares for both colours.
         *
         * Iterates over every piece and marks the squares it attacks: pawn diagonals, knight jumps
         * and the rook/bishop/queen rays (stopping at blockers, with the king only reaching
         * adjacent squares).
         *
         * @note Currently not used by move generation or search — @ref is_in_check calls
         *       @ref target_is_attacked instead. The tables are stale as soon as the board changes.
        */
        void update_attacked_tables();

        /**
         * @brief Generates every pseudolegal move for a side on @p board.
         *
         * Pseudolegal means "follows the movement pattern of the piece": the result **includes**
         * moves that leave the mover's own king in check. Callers must filter with
         * @ref move_is_legal or use @ref get_legal_moves. Castling is the exception — it is
         * pre-filtered for attacks on the king's path because that cannot be decided by a plain
         * legality test. This generator stays the reference implementation and the oracle that
         * @ref get_legal_moves is tested against.
         *
         * En passant candidates are generated from @ref en_passant_square and attack tests read
         * @ref board, both of which come from `this` even when a different @p board is passed in.
         *
         * @param board Piece array to generate moves for (may belong to a different position).
         *        Taken by reference, so no copy is made.
         * @param turn Side to generate moves for, `WHITE` or `BLACK`.
         * @return 255-entry array of moves, filled from index 0 and terminated by a default
         *         `Move` whose `moved_piece == EMPTY`.
        */
        array<Move, 255> get_pseudolegal_moves(const array<int, 64>& board, int turn);

        /**
         * @brief Generates every pseudolegal move for a side on this board's own position.
         *
         * Convenience overload for the common case, identical to
         * `get_pseudolegal_moves(this->board, turn)`. Use the two-argument form only when moves
         * have to be generated for a piece array that is not @ref board.
         *
         * @param turn Side to generate moves for, `WHITE` or `BLACK`.
         * @return 255-entry array of moves, filled from index 0 and terminated by a default
         *         `Move` whose `moved_piece == EMPTY`.
        */
        array<Move, 255> get_pseudolegal_moves(int turn);

        /**
         * @brief Generates every legal move for a side on @p board.
         *
         * Starts from @ref get_pseudolegal_moves and filters out moves that leave the mover's king
         * attacked, using check and pin information computed once per position instead of a
         * make/unmake legality test per move:
         *
         * - king moves are tested against the enemy attacks with the king removed from its origin
         *   square, so a slider revealed by the king stepping away is still seen;
         * - when the side to move is in check, only king moves, captures of the checker and blocks
         *   on the ray between checker and king are kept; two or more checkers leave king moves
         *   only;
         * - a pinned piece may only move along the line between its king and the pinning slider
         *   (capturing the pinner included);
         * - en passant is verified by simulating the capture on a copy of the piece array, because
         *   removing the captured pawn can uncover a check along the rank even when the capturing
         *   pawn is not pinned;
         * - castling keeps the generator's attack pre-filter and is accepted as generated.
         *
         * The returned list has the same contract and generation order as
         * @ref get_pseudolegal_moves: `std::array<Move, 255>` filled from index 0 and terminated by
         * a default `Move` whose `moved_piece == EMPTY`.
         *
         * Castling rights, the en passant square and the tracked king squares are read from
         * `this`, like the pseudolegal generator, so the two-argument form expects a piece array
         * that belongs to this board (or a hypothetical board that shares those fields).
         *
         * @param board Piece array to generate moves for. Taken by reference, so no copy is made.
         * @param turn Side to generate moves for, `WHITE` or `BLACK`.
         * @return 255-entry array of legal moves, filled from index 0 and terminated by a default
         *         `Move` whose `moved_piece == EMPTY`.
        */
        array<Move, 255> get_legal_moves(const array<int, 64>& board, int turn);

        /**
         * @brief Generates every legal move for a side on this board's own position.
         *
         * Convenience overload for the common case, identical to
         * `get_legal_moves(this->board, turn)`.
         *
         * @param turn Side to generate moves for, `WHITE` or `BLACK`.
         * @return 255-entry array of legal moves, filled from index 0 and terminated by a default
         *         `Move` whose `moved_piece == EMPTY`.
        */
        array<Move, 255> get_legal_moves(int turn);
};

#endif