/**
 * @file Board.h
 * @brief Board state, FEN handling, bitboard move generation and rules (drawing is @ref Renderer's job).
 *
 * A @ref Board owns everything needed to describe and play a chess position. Since Phase 5 of
 * [`perft-plan.md`](../docs/perft-plan.md) the piece placement is stored as **bitboards**
 * (`uint64_t` masks, one per colour and piece type) with a **mailbox** (`array<int, 64>`) shadow
 * kept in sync for square lookups, rendering and the bots. Move generation, attack detection,
 * legality, pins and checks all work on the bitboard masks, and sliding attacks come from
 * precomputed magic bitboard tables (@ref Bitboards) built once per process.
 *
 * The class knows nothing about SFML: drawing a position is the job of @ref Renderer.
 *
 * Typical usage:
 * @code
 * Board board(START_FEN, false);
 * array<Move, 255> moves = board.get_legal_moves(board.turn);
 * for (int i = 0; i < 255 && moves[i].moved_piece != EMPTY; i++) {
 *     board.move_piece(moves[i]);
 *     // ... use the new position ...
 *     board.undo_move(moves[i]);   // restores bitboards, mailbox, turn, castling rights, en passant
 * }
 * @endcode
 *
 * Squares are indexed `0..63` with `0 = a8`, `7 = h8`, `56 = a1`, `63 = h1`, so
 * `rank = square / 8` (0 = rank 8) and `file = square % 8` (0 = file a).
 */
#include <iostream>
#include <array>
#include <cstdint>
#include "Pieces.h"
#include "Move.h"
using namespace std;
#ifndef BOARD_H
#define BOARD_H

#ifndef BOARD_SHARED_CONSTANTS
#define BOARD_SHARED_CONSTANTS

/**
 * @brief Square used as the "centre" when deriving the file/rank delta of a knight move.
 * @deprecated Only used to derive the knight deltas in the movement table builder
 * (`build_steps_in_direction` in `Board.cpp`).
 */
#define CENTRAL_SQUARE 35

/**
 * @brief Depth of the make/unmake undo stack of a @ref Board.
 *
 * One entry per made move holds the castling rights and the en passant square of the position
 * before that move. Search depth never comes close to 1024 plies, so a fixed array replaces the
 * `std::vector`s that used to grow (and reallocate) during a search.
 */
#define MAX_HISTORY 1024

/** @brief Offset in `Board::steps_in_direction` where the knight entries start. */
#define KNIGHT_OFFSET 8
/** @brief Offset in `Board::steps_in_direction` where the diagonal entries start. */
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
 * re-emitted by @ref Board::get_fen.
 */
#define START_FEN "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"

#endif

/**
 * @brief A chess board implementing all the rules of chess on a bitboard representation.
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
class Board {
    public:
        /**
         * @brief Piece placement as bitboards; the source of truth for move generation.
         *
         * `colour[c]` holds every piece of colour `c` (`0` = White, `1` = Black) and
         * `pieces[c][type]` holds that colour's pieces of one type (`PAWN`..`KING`; index `0`
         * is unused). `occupied` is the union of both colours. Every move keeps the bitboards
         * and the @ref mailbox shadow array in step, and @ref undo_move restores both.
         *
         * Bit `square` of a mask corresponds to square index `square` (`0 = a8`, `63 = h1`).
         */
        struct BitPosition {
            uint64_t colour[2] = {0, 0};   ///< Occupancy per colour: [0] = White, [1] = Black
            uint64_t pieces[2][8] = {};    ///< Piece masks: [colour][piece type]
            uint64_t occupied = 0;         ///< Union of both colours
        };

        /**
         * @brief Mailbox shadow of the piece placement: the piece on each square, `EMPTY` if none.
         *
         * Index `0` is a8 and index `63` is h1. Kept in sync with @ref bitboards by
         * @ref load_fen, @ref move_piece and @ref undo_move; used for square lookups (captured
         * pieces, the bots' evaluation and rendering). Move generation reads the bitboards and
         * only uses the mailbox to look up the piece on a square it already knows is occupied.
         */
        array<int, 64> mailbox;

        /**
         * @brief Precomputed ray lengths for every square, shared by every @ref Board.
         *
         * `steps_in_direction[square][0..3]` — orthogonal rays (number of squares reachable),
         * `steps_in_direction[square][4..7]` — diagonal rays (number of squares reachable),
         * `steps_in_direction[square][8..15]` — knight jumps (`1` when the jump stays on the
         * board, `0` otherwise). The layout matches the ray directions of @ref Bitboards.
         *
         * The table is a pure function of the square, so it is built once per process (see
         * `build_steps_in_direction` in `Board.cpp`) instead of once per board. The bitboard
         * generator does not need it; it is kept for the array-based reference implementation
         * `get_pseudolegal_moves(const array<int, 64>&, int)` and the `--reference` oracle.
         */
        static const array<array<int, 16>, 64> steps_in_direction;

        /** @brief Side to move, `WHITE` or `BLACK`. */
        int turn;

        /**
         * @brief Whether the owner of this board wants it drawn.
         *
         * A @ref Board owns no window and draws nothing itself; the flag records the `render`
         * argument of the constructor so that callers such as @ref Match can decide whether to
         * hand the position to a @ref Renderer.
         */
        bool render;

        /**
         * @brief Scratch tables of attacked squares per colour.
         *
         * `attacked_squares[0]` holds squares attacked by White, `[1]` those attacked by Black
         * (see @ref turn_to_attacked_map). Filled by @ref update_attacked_tables; move
         * generation uses the bitboard attack helpers instead and does not read these tables.
         */
        array<array<bool, 64>, 2> attacked_squares;

    private:
        /** @brief FEN string this board was constructed from (kept for reference). */
        string fen_string;

        /** @brief Bitboard placement used by move generation, attack detection and legality. */
        BitPosition bitboards;

        /** @name Castling rights @{ */
        bool white_castle_queenside;
        bool white_castle_kingside;
        bool black_castle_queenside;
        bool black_castle_kingside;
        /** @} */

        /**
         * @brief Snapshot of the state that cannot be derived from the piece placement.
         *
         * One entry is pushed per made move: the packed castling rights (1/2 = White K/Q,
         * 4/8 = Black k/q) and the previous en passant square (`-1` when there was none).
         */
        struct UndoState {
            unsigned char castling_rights; ///< Packed castling rights before the move
            signed char en_passant_square; ///< En passant square before the move (-1..63)
        };

        /**
         * @brief Stack of @ref UndoState snapshots, one per made move.
         *
         * Written by @ref move_piece and read back by @ref undo_move, so nested make/unmake
         * (recursive search, perft) restores the side state correctly. Only the first
         * @ref history_size entries are in use.
         */
        array<UndoState, MAX_HISTORY> undo_stack;

        /**
         * @brief En passant target square, or `-1` when there is none.
         *
         * Set to the square crossed by a double pawn push; cleared by any other move.
         */
        int en_passant_square;

        /**
         * @brief Number of valid entries in @ref undo_stack.
         *
         * `move_piece` writes a snapshot at @ref history_size and increments it, `undo_move`
         * reads the entry back and decrements. Reset to `0` by @ref load_fen.
         */
        int history_size;

        /**
         * @brief Loads a position from a FEN string.
         *
         * Clears the mailbox and the bitboards, resets the undo stack (@ref history_size) and
         * `en_passant_square`, then parses piece placement, side to move, castling rights and the
         * en passant square. The halfmove clock and fullmove number fields are read but ignored.
         *
         * @param fen_string FEN string, at least the four leading fields.
         */
        void load_fen(string fen_string);

        /**
         * @brief Generates every legal move for @p turn from the given placement.
         *
         * Shared implementation behind both @ref get_legal_moves overloads. @p position supplies
         * the bitboards and @p pieces the matching mailbox for piece lookups; castling rights and
         * the en passant square are read from `this`. The move order matches the pseudolegal
         * generator (castling first, then squares in ascending order with the same per-piece,
         * per-direction order), so `--divide` output is identical to the reference engine's.
         *
         * @param position Bitboard placement to generate moves for.
         * @param pieces Mailbox matching @p position.
         * @param turn Side to generate moves for, `WHITE` or `BLACK`.
         * @return 255-entry array of legal moves terminated by a default `Move()`.
         */
        array<Move, 255> generate_legal_moves(const BitPosition& position, const array<int, 64>& pieces, int turn);

    public:
        /**
         * @brief Constructs a board from @ref START_FEN without rendering.
         *
         * Loads the standard starting position. The attack tables are shared between all boards
         * and built once per process, so no per-board preprocessing is needed.
         */
        Board();

        /**
         * @brief Constructs a board from an arbitrary FEN string.
         *
         * Loads the position and records whether the caller wants it drawn. The board itself
         * creates no window: drawing is done by a @ref Renderer.
         *
         * @param fen_string FEN string describing the position.
         * @param render Whether the caller intends to draw this position (stored in @ref render).
         */
        Board(string fen_string, bool render);

        /**
         * @brief Serialises the current position to a FEN string.
         *
         * Emits the placement (read from the @ref mailbox), the side to move, the castling
         * rights and the en passant square. The halfmove clock and fullmove number are **not**
         * included, so the result has four space-separated fields; @ref load_fen accepts it
         * unchanged.
         *
         * @return FEN string of the current position.
         */
        string get_fen();

        /**
         * @brief Returns the Zobrist hash of the current position.
         *
         * XORs the @ref Zobrist keys of every piece on the @ref mailbox, the side-to-move key
         * (only when Black is to move), the keys of the castling rights that are still set and
         * the key of the en passant file when an en passant square is set. Computed from
         * scratch on every call (no incremental state, so `move_piece`/`undo_move` are
         * untouched); two positions reachable by different move orders hash identically, and
         * positions differing only in side to move, castling rights or en passant hash
         * differently.
         *
         * @return 64-bit Zobrist key of the position.
         */
        uint64_t get_hash();

        /**
         * @brief Calculates the mobility from a square as if a superpiece occupied it.
         *
         * Counts every square reachable by a knight, rook, bishop and king moving from
         * @p square, i.e. the king's own mobility plus sliding mobility, using the bitboard
         * attack tables. The union of those attack sets is masked with the squares not occupied
         * by @p color (so enemy blockers are counted and nothing beyond them is) and the bits
         * are counted.
         *
         * @param square Square index to measure (`0..63`; other values return `0`).
         * @param color Colour of the hypothetical piece, i.e. the friendly colour.
         * @return Number of squares the superpiece could move to.
         */
        int square_mobility(int square, int color);

        /**
         * @brief Returns whether a square is attacked by the opponent of a colour.
         *
         * Uses the bitboard attack tables: enemy pawns and knights look up the square's attack
         * masks, enemy sliders are found with magic bitboard attacks from the square, and an
         * adjacent enemy king attacks as well.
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
         * @brief Returns a copy of the 64-square mailbox.
         *
         * @return Copy of @ref mailbox.
        */
        array<int, 64> get_board();

        /**
         * @brief Returns the square of a colour's king.
         *
         * Derived from the king bitboard of that colour (`lsb` of the mask), so no separate
         * tracked state is needed.
         *
         * @param color `WHITE` or `BLACK`.
         * @return Square index of the king, or `-1` when the position has no king of that colour.
        */
        int get_king_square(int color);

        /**
         * @brief Checks if the given colour's king is in check.
         *
         * Looks up the king square on the king bitboard and asks @ref target_is_attacked, which
         * reads the bitboard attack tables directly. A colour without a king (which some tests
         * use) is never in check.
         *
         * @param color `WHITE` or `BLACK`.
         * @return True when the king of @p color stands on an attacked square; false when it is
         *         not attacked or when no king of that colour is present.
        */
        bool is_in_check(int color);

        /**
         * @brief Checks if the side to move is checkmated.
         *
         * @return True when @ref turn is in check and @ref get_legal_moves produces no move.
        */
        bool is_checkmate();

        /**
         * @brief Returns whether the side to move has at least one legal move.
         *
         * Stalemate is therefore `!has_legal_moves() && !is_in_check(turn)`. Generates the legal
         * move list and checks whether its first entry is a real move.
         *
         * @return True when a legal move exists for @ref turn.
        */
        bool has_legal_moves();

        /**
         * @brief Moves a piece on the board.
         *
         * In order: snapshots the previous castling rights and en passant square onto the undo
         * stack (@ref UndoState), sets the new en passant square for a double pawn push, flips
         * @ref turn, updates castling rights (king moves, rook moves, rook captures) and finally
         * moves the pieces according to the move's flag. Every piece move updates the bitboards
         * and the @ref mailbox shadow together.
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
         * Exact inverse of @ref move_piece: flips @ref turn back, restores the castling rights
         * and en passant square from the undo stack, and moves the pieces back in both the
         * bitboards and the mailbox (including castling, promotion captures and the en passant
         * pawn).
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
         * Unions the attack sets of every piece of each colour using the bitboard attack tables
         * (pawn diagonals, knight jumps, king steps and the rook/bishop/queen attacks up to and
         * including the first blocker).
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
         * legality test.
         *
         * This overload is the **array reference implementation** (ray walks over the piece array
         * passed in); it is kept as the oracle that @ref get_legal_moves is tested against and as
         * the move source of the `--reference` FEN-per-node driver. En passant candidates are
         * generated from @ref en_passant_square and the castling attack tests read `this`
         * position, even when a different @p board is passed in.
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
         * `get_pseudolegal_moves(this->mailbox, turn)`.
         *
         * @param turn Side to generate moves for, `WHITE` or `BLACK`.
         * @return 255-entry array of moves, filled from index 0 and terminated by a default
         *         `Move` whose `moved_piece == EMPTY`.
        */
        array<Move, 255> get_pseudolegal_moves(int turn);

        /**
         * @brief Generates every legal move for a side on @p board.
         *
         * Builds a temporary bitboard placement from the piece array and runs the same bitboard
         * legal generator as `get_legal_moves(int)`. Castling rights, the en passant square and
         * the castling attack tests come from `this`, like the pseudolegal generator, so @p board
         * is expected to belong to this position (or to share those fields with it).
         *
         * Check and pin masks, king safety and the en passant simulation are all computed from
         * the bitboards of @p board; see the one-argument overload for the algorithm.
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
         * The bitboard legal generator. It computes the enemy checkers of @p turn's king and the
         * pieces pinned to it once from the bitboards, then scans the occupied squares of @p turn
         * in ascending order:
         *
         * - **Castling** keeps the generator's attack pre-filter (king start, passing and
         *   destination squares unattacked; the rook's destination may be attacked) and is
         *   emitted before every other move, exactly like the pseudolegal generator.
         * - **King moves** are tested against the enemy attacks with the king removed from its
         *   origin square (`occupied ^ bit(king)`), so a slider revealed by the king stepping away
         *   is still seen.
         * - **One checker**: non-king moves must land on the checker or between it and the king
         *   (`check_mask`). **Two or more checkers**: only king moves remain.
         * - **Pins**: a pinned piece may only move along the ray between its king and the pinner
         *   (capturing the pinner included).
         * - **En passant** is verified by simulating the capture on a copy of the bitboards:
         *   removing two pawns from one rank can uncover a rook or queen check along that rank even
         *   when the capturing pawn is not pinned on a diagonal.
         *
         * Move order is identical to `get_pseudolegal_moves` filtered by legality: castling first,
         * then squares ascending, and for each piece the same push / double push / capture /
         * en passant, knight direction, diagonal-then-orthogonal ray order. The contract is the
         * same too: `std::array<Move, 255>` filled from index 0 and terminated by a default `Move`
         * whose `moved_piece == EMPTY`.
         *
         * Castling rights, the en passant square and the piece placement are read from `this`.
         *
         * @param turn Side to generate moves for, `WHITE` or `BLACK`.
         * @return 255-entry array of legal moves, filled from index 0 and terminated by a default
         *         `Move` whose `moved_piece == EMPTY`.
        */
        array<Move, 255> get_legal_moves(int turn);
};

#endif

