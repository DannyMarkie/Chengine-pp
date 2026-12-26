/**
 * @file OpeningBook.h
 * @brief Polyglot (.bin) opening book reader, position hash and weighted move picker.
 *
 * Reads the standard Polyglot binary book format (16-byte records, big-endian: 8-byte Zobrist
 * key, 2-byte move, 2-byte weight, 4-byte learn) so any book from that ecosystem works directly
 * (for example `gm2001.bin` or `performance.bin`). The position hash uses the fixed 781-entry
 * Polyglot random table (NOT the engine's own `Zobrist::` keys), which is what makes external
 * books compatible.
 *
 * The book is read-only after loading, so it is safe to probe from parallel arena workers.
 * See docs/match-manager.md for how the arena uses the book.
 */
#ifndef OPENINGBOOK_H
#define OPENINGBOOK_H
#include <cstdint>
#include <random>
#include <string>
#include <vector>
#include "Board.h"
#include "Move.h"

using namespace std;

/**
 * @brief One raw record of a Polyglot opening book.
 */
struct BookEntry {
    uint64_t key = 0;    ///< Polyglot Zobrist key of the position
    uint16_t move = 0;   ///< Polyglot-encoded move (from/to/promotion)
    uint16_t weight = 0; ///< Relative weight of the move (0 = disabled entry)
    uint32_t learn = 0;  ///< Free 32-bit learning field (unused)
};

/**
 * @brief Polyglot `.bin` opening book: loads one file or a directory of books and picks moves.
 *
 * `load_path` accepts either a single `.bin` file or a directory, in which case every `.bin`
 * file in that directory is merged (this is how `books/` works: drop any Polyglot book in it and
 * the arena picks it up). `pick_move` looks up the position by its Polyglot key and chooses one
 * of the legal book moves, distributed by the entry weights, using the caller's RNG so the
 * choice can be made deterministic per game.
 */
class OpeningBook {
    private:
        /** @brief All loaded records, sorted ascending by key for binary search. */
        vector<BookEntry> entries;

        /** @brief Human-readable description of what was loaded (file or directory names). */
        string source_name;

        /**
         * @brief Reads every 16-byte record of one Polyglot `.bin` file into @ref entries.
         *
         * @param path File to read.
         * @param error Receives a message when the file cannot be read or is not a valid book.
         * @return True on success; false when @p error was filled in.
         */
        bool add_file(const string& path, string& error);

    public:
        /**
         * @brief Constructs an empty book (no entries, `pick_move` always returns false).
         */
        OpeningBook();

        /**
         * @brief Loads a `.bin` file or every `.bin` file in a directory.
         *
         * Entries are merged and sorted by key. A directory is scanned non-recursively for
         * files ending in `.bin` (case-sensitive). Reading validates that the file size is a
         * multiple of 16 bytes.
         *
         * @param path Path to a Polyglot `.bin` file or a directory containing such files.
         * @throws std::runtime_error when the path does not exist, is not a valid book, a
         *         directory contains no `.bin` files, or no entries were loaded.
         */
        void load_path(const string& path);

        /**
         * @brief Returns whether the book has no entries.
         *
         * @return True when no entries were loaded.
         */
        bool empty() const;

        /**
         * @brief Returns the number of loaded records (across all loaded files).
         *
         * @return Record count.
         */
        size_t entry_count() const;

        /**
         * @brief Returns a description of the loaded book source (file/directory names).
         *
         * @return Source description filled by @ref load_path.
         */
        const string& source() const;

        /**
         * @brief Computes the Polyglot Zobrist key of a position.
         *
         * XORs the fixed Polyglot random values for every piece on the board (piece type and
         * colour, with squares converted to the `a1 = 0 .. h8 = 63` Polyglot layout), the
         * castling rights, the en passant file (only when a pawn of the side to move could
         * actually capture) and the side to move (White to move XORs `RANDOM64[780]`).
         *
         * @param board Position to hash; only read, never modified.
         * @return Polyglot 64-bit key of @p board.
         */
        static uint64_t position_key(Board& board);

        /**
         * @brief Returns every book record stored under a key (in file order).
         *
         * @param key Polyglot key, normally from @ref position_key.
         * @return All matching records (empty when the position is not in the book).
         */
        vector<BookEntry> find(uint64_t key) const;

        /**
         * @brief Picks a legal book move for the side to move, weighted by entry weights.
         *
         * Entries with weight 0 (Polyglot's way of deleting a move without rewriting the file)
         * and entries whose move is not legal in @p board are ignored. Weights of duplicate
         * legal moves are summed. The choice uses @p rng so callers can make it deterministic.
         *
         * @param board Position to move in; only read, never modified.
         * @param rng Random generator used for the weighted choice.
         * @param move_out Receives the chosen legal move on success.
         * @return True when a legal book move was chosen; false when the position is not in the
         *         book or no book move is legal.
         */
        bool pick_move(Board& board, std::mt19937& rng, Move& move_out) const;

        /**
         * @brief Converts a raw Polyglot move into a legal @ref Move on @p board.
         *
         * Handles castling (Polyglot encodes the king's destination, the engine stores the
         * rook's square in `end_square`) and promotions (Polyglot piece codes 1..4 = knight,
         * bishop, rook, queen).
         *
         * @param raw_move 16-bit Polyglot move (bits 0-2 to file, 3-5 to rank, 6-8 from file,
         *        9-11 from rank, 12-14 promotion piece).
         * @param board Position the move is played in; only read, never modified.
         * @param move_out Receives the matching legal move on success.
         * @return True when @p raw_move is legal in @p board; false otherwise.
         */
        static bool decode_move(uint16_t raw_move, Board& board, Move& move_out);
};

#endif
