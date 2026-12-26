/**
 * @file Bitboards.cpp
 * @brief Builds the shared attack tables and magic bitboard lookup tables.
 *
 * Everything here runs once per process, before `main`, from the file-local
 * @ref bitboard_tables_initializer object. The tables are pure functions of the square geometry,
 * so every `Board` shares them.
 */

#include "Bitboards.h"
#include <cassert>
#include <cstdint>
#include <cstdlib>

namespace Bitboards {
    U64 knight_attacks[64];
    U64 king_attacks[64];
    U64 pawn_attacks[2][64];
    U64 pawn_attackers[2][64];
    U64 ray[8][64];
    U64 between[64][64];
    Magic rook_magics[64];
    Magic bishop_magics[64];
}

namespace {
    using Bitboards::U64;
    using Bitboards::Magic;

    /** @name Direction geometry @{ */
    /**
     * @brief Rank/file deltas of the eight rays, in the `Bitboards::ray` order.
     *
     * Indices `0..3` are orthogonal (`-8, -1, +1, +8`), indices `4..7` are diagonal
     * (`-9, -7, +7, +9`). A rank delta of `-1` moves towards rank 8 (lower square index).
     */
    const int ray_dr[8] = {-1, 0, 0, 1, -1, -1, 1, 1};
    const int ray_df[8] = {0, -1, 1, 0, -1, 1, -1, 1};

    /** @brief Knight deltas, in the same order as `knight_directions` in `core/Board.h`. */
    const int knight_dr[8] = {-2, -2, -1, -1, 1, 1, 2, 2};
    const int knight_df[8] = {-1, 1, -2, 2, -2, 2, -1, 1};

    /** @brief File/rank deltas of the two pawn captures for each colour index. */
    const int pawn_dr[2] = {-1, 1};
    const int pawn_df[2][2] = {{-1, 1}, {-1, 1}};
    /** @} */

    /**
     * @brief Fails the process when a table invariant does not hold.
     *
     * Unlike `assert`, this check stays active in `NDEBUG` builds: a corrupted attack table or a
     * wrong magic multiplier would silently produce illegal moves, which is far worse than a
     * start-up abort.
     */
    inline void verify(bool condition) {
        if (!condition) {
            std::abort();
        }
    }

    /** @brief Square reached from @p square by @p step steps of (@p dr, @p df), or false off board. */
    bool target_in_direction(int square, int dr, int df, int step, int& target) {
        int rank = square / 8 + dr * step;
        int file = square % 8 + df * step;
        if (rank < 0 || rank > 7 || file < 0 || file > 7) {
            return false;
        }
        target = rank * 8 + file;
        return true;
    }

    /** @brief Ray squares in step order (nearest first), plus the number of valid entries. */
    int ray_squares[8][64][8];
    int ray_count[8][64];

    /** @brief Table storage for the two magic lookup tables (sizes are the standard maxima). */
    U64 rook_attack_table[102400];
    U64 bishop_attack_table[5248];

    /**
     * @brief Fixed magic multipliers for the 64 rook squares.
     *
     * These were found once by the collision-checking magic search that used to run at start-up
     * (and produced the same tables that passed the full perft suite). Hard-coding them removes
     * the search from process start-up; @ref build_magic_table still verifies every multiplier
     * against @ref slider_attacks_walk and asserts on a collision, so a wrong constant fails
     * loudly instead of silently corrupting move generation.
     */
    const U64 rook_magic_constants[64] = {
        0x1080004008801020ULL, 0x0840092002c03000ULL, 0x1900200010400900ULL, 0x0880100008000480ULL,
        0x4200100420080200ULL, 0x8100020100080400ULL, 0x0200040110886200ULL, 0x0200008040220411ULL,
        0x0404800084400220ULL, 0x0000401000402000ULL, 0x0086001081220440ULL, 0x0408800800100280ULL,
        0x000a001201040820ULL, 0x8848800200840080ULL, 0x4001000100040200ULL, 0x0442000102105084ULL,
        0x9080010020804100ULL, 0x0040404000201009ULL, 0x0000808010002009ULL, 0x2200090021d00100ULL,
        0x0008008008040080ULL, 0x0004004002010040ULL, 0x0011040008015042ULL, 0x00000a0001768104ULL,
        0x0000800080204009ULL, 0x2010004140002001ULL, 0x9800200280100080ULL, 0x1000100080080080ULL,
        0x0050500500080100ULL, 0x0000020080040080ULL, 0x0c10010400420810ULL, 0x1040008200005104ULL,
        0x01808240088004a0ULL, 0x0882804004802000ULL, 0x0880402001001100ULL, 0x2000210409001000ULL,
        0x2000480131001500ULL, 0x0000800400800200ULL, 0x000002380c001003ULL, 0x4600084882000431ULL,
        0x0080002000504000ULL, 0x0300500020004002ULL, 0x0040408200220011ULL, 0x0010040008004040ULL,
        0x0000080004008080ULL, 0x0010040002008080ULL, 0x2012004881020004ULL, 0x8300842444820011ULL,
        0x0088403882010200ULL, 0x0820400080210100ULL, 0x0110910040a00300ULL, 0x0801100280080480ULL,
        0x0242009008200600ULL, 0x1002000489500200ULL, 0x0040800200010080ULL, 0x0091800041000080ULL,
        0x0000209300488001ULL, 0x04c1002414824001ULL, 0x020020000b001041ULL, 0x7000100004200901ULL,
        0x8002002004100802ULL, 0x30010002084c0007ULL, 0x0888221800813004ULL, 0x4000002840840112ULL
    };

    /** @brief Fixed magic multipliers for the 64 bishop squares (see @ref rook_magic_constants). */
    const U64 bishop_magic_constants[64] = {
        0x20c0090901061081ULL, 0x0024040094030104ULL, 0x8210810200290200ULL, 0x0011040484620000ULL,
        0x0081104002221000ULL, 0x0009012011001350ULL, 0x0081010802400380ULL, 0x0000420210010408ULL,
        0x0008105002280050ULL, 0x0001028484040044ULL, 0x2a00880810408804ULL, 0x7020022282000100ULL,
        0x0084040420100a50ULL, 0x000401010840e000ULL, 0x2020020210420888ULL, 0x0008084202012010ULL,
        0x2010400810018800ULL, 0x0445122008020840ULL, 0x0804100808002008ULL, 0x0008002104110100ULL,
        0x0061005820080800ULL, 0x2001000200820100ULL, 0x480c210084010800ULL, 0x3004442500480420ULL,
        0x1010102240048100ULL, 0x00182009084220a3ULL, 0x8803090a10004205ULL, 0x0208080040202020ULL,
        0x000c044084010040ULL, 0x00a1010002004106ULL, 0x6008210020640202ULL, 0x1600902112860801ULL,
        0x00042008c1220200ULL, 0x010c042002440140ULL, 0x5022080200040820ULL, 0x0402004042940100ULL,
        0x0860108400008020ULL, 0x000c080022021000ULL, 0x0264080652822100ULL, 0x4005031221010401ULL,
        0x0004502410008400ULL, 0x000500b010a20400ULL, 0x0415094050080800ULL, 0x080000201800a104ULL,
        0x4022a80304000110ULL, 0x4012140802028020ULL, 0x40200104010100a0ULL, 0x12810806008b0c41ULL,
        0x0020441008080000ULL, 0x2002120084045420ULL, 0x0704020062080002ULL, 0x0000001084040001ULL,
        0x0322200891240200ULL, 0xf040200210024800ULL, 0x0140824832008042ULL, 0x000210020a004602ULL,
        0x0083042805141020ULL, 0x002c12009a011000ULL, 0x0041a00044140400ULL, 0x00004004020a0202ULL,
        0x0000140010020210ULL, 0x2864160811012200ULL, 0x2060080841082a17ULL, 0xa010041108003100ULL
    };

    /**
     * @brief Computes the slider attack set by walking the rays from @p square.
     *
     * @param square Slider square.
     * @param occupied Occupancy bitboard used as blockers.
     * @param first_direction `0` for rook rays, `4` for bishop rays.
     * @return Squares on the attacked rays, including the first blocker of each ray.
     */
    U64 slider_attacks_walk(int square, U64 occupied, int first_direction) {
        U64 attacks = 0;
        for (int d = first_direction; d < first_direction + 4; d++) {
            for (int k = 0; k < ray_count[d][square]; k++) {
                int target = ray_squares[d][square][k];
                U64 bit = U64(1) << target;
                attacks |= bit;
                if (occupied & bit) {
                    break;
                }
            }
        }
        return attacks;
    }

    /**
     * @brief Relevant occupancy mask of the slider rays used for the magic tables.
     *
     * The farthest square on each ray is excluded (nothing can block beyond it), which is what
     * keeps the lookup tables small.
     *
     * @param square Slider square.
     * @param first_direction `0` for rook rays, `4` for bishop rays.
     * @return Relevant occupancy mask.
     */
    U64 slider_relevant_mask(int square, int first_direction) {
        U64 mask = 0;
        for (int d = first_direction; d < first_direction + 4; d++) {
            for (int k = 0; k + 1 < ray_count[d][square]; k++) {
                mask |= U64(1) << ray_squares[d][square][k];
            }
        }
        return mask;
    }

    /**
     * @brief Fills the attack table of one square for a fixed magic multiplier.
     *
     * Enumerates every subset of @p mask, computes the expected attacks with
     * @ref slider_attacks_walk, stores them at `((occupied * magic) >> shift)` and asserts that no
     * two subsets with different attack sets land on the same index. Writes `mask`, `magic`,
     * `shift` and the attack table entry for @p square.
     *
     * @param square Slider square.
     * @param bishop True for the bishop table, false for the rook table.
     * @param mask Relevant occupancy mask of @p square.
     * @param magic Fixed magic multiplier for @p square.
     * @param table Attack table storage for @p square.
     */
    void build_magic_table(int square, bool bishop, U64 mask, U64 magic, U64* table) {
        int bits = Bitboards::popcount(mask);
        int shift = 64 - bits;
        int size = 1 << bits;
        int bit_positions[13];
        int n_bits = 0;
        for (int b = 0; b < 64; b++) {
            if (mask & (U64(1) << b)) {
                bit_positions[n_bits++] = b;
            }
        }
        assert(n_bits == bits);
        assert(size <= 4096);
        (void)n_bits;

        static U64 slot_values[4096];
        static int slot_epoch[4096];
        static int epoch_counter = 0;
        epoch_counter++;

        for (int dense = 0; dense < size; dense++) {
            U64 occupied = 0;
            for (int i = 0; i < bits; i++) {
                if (dense & (1 << i)) {
                    occupied |= U64(1) << bit_positions[i];
                }
            }
            U64 attacks = slider_attacks_walk(square, occupied, bishop ? 4 : 0);
            int index = (int)((occupied * magic) >> shift);
            if (slot_epoch[index] != epoch_counter) {
                slot_epoch[index] = epoch_counter;
                slot_values[index] = attacks;
            } else {
                // Two different relevant occupancies with different attack sets collided: the
                // magic constant is wrong for this square.
                verify(slot_values[index] == attacks);
            }
            table[index] = attacks;
        }

        Magic& m = bishop ? Bitboards::bishop_magics[square] : Bitboards::rook_magics[square];
        m.mask = mask;
        m.magic = magic;
        m.shift = shift;
        m.attacks = table;
    }

    /**
     * @brief Builds every table in @ref Bitboards.
     *
     * Order matters: rays first, then the leaper tables and the between table, then the magic
     * tables (which need the ray lists to enumerate blockers and build expected attacks). The
     * assertions cross-check the tables against independent geometry on the first build.
     */
    void build_tables() {
        // --- Rays ---
        for (int d = 0; d < 8; d++) {
            for (int square = 0; square < 64; square++) {
                U64 mask = 0;
                int count = 0;
                for (int step = 1; step <= 7; step++) {
                    int target;
                    if (!target_in_direction(square, ray_dr[d], ray_df[d], step, target)) {
                        break;
                    }
                    assert(target == square + (ray_dr[d] * 8 + ray_df[d]) * step);
                    mask |= U64(1) << target;
                    ray_squares[d][square][count++] = target;
                }
                Bitboards::ray[d][square] = mask;
                ray_count[d][square] = count;
            }
        }

        // --- Knights ---
        for (int square = 0; square < 64; square++) {
            U64 mask = 0;
            for (int i = 0; i < 8; i++) {
                int target;
                if (!target_in_direction(square, knight_dr[i], knight_df[i], 1, target)) {
                    continue;
                }
                assert(target == square + (knight_dr[i] * 8 + knight_df[i]));
                mask |= U64(1) << target;
            }
            Bitboards::knight_attacks[square] = mask;
        }

        // --- Kings (one step along each of the eight rays) ---
        for (int square = 0; square < 64; square++) {
            U64 mask = 0;
            for (int d = 0; d < 8; d++) {
                int target;
                if (target_in_direction(square, ray_dr[d], ray_df[d], 1, target)) {
                    mask |= U64(1) << target;
                }
            }
            Bitboards::king_attacks[square] = mask;
        }

        // --- Pawns ---
        for (int square = 0; square < 64; square++) {
            for (int colour = 0; colour < 2; colour++) {
                U64 mask = 0;
                for (int i = 0; i < 2; i++) {
                    int target;
                    if (target_in_direction(square, pawn_dr[colour], pawn_df[colour][i], 1, target)) {
                        mask |= U64(1) << target;
                    }
                }
                Bitboards::pawn_attacks[colour][square] = mask;
            }
        }
        for (int colour = 0; colour < 2; colour++) {
            for (int square = 0; square < 64; square++) {
                Bitboards::pawn_attackers[colour][square] = 0;
            }
            for (int square = 0; square < 64; square++) {
                U64 targets = Bitboards::pawn_attacks[colour][square];
                while (targets) {
                    int target = Bitboards::lsb(targets);
                    targets &= targets - 1;
                    Bitboards::pawn_attackers[colour][target] |= U64(1) << square;
                }
            }
        }

        // --- Between ---
        for (int from = 0; from < 64; from++) {
            for (int d = 0; d < 8; d++) {
                U64 seen = 0;
                for (int k = 0; k < ray_count[d][from]; k++) {
                    int target = ray_squares[d][from][k];
                    Bitboards::between[from][target] = seen;
                    seen |= U64(1) << target;
                }
            }
        }
        for (int a = 0; a < 64; a++) {
            for (int b = 0; b < 64; b++) {
                verify(Bitboards::between[a][b] == Bitboards::between[b][a]);
            }
        }

        // --- Offsets for the magic attack tables ---
        int rook_offset[64];
        int bishop_offset[64];
        int rook_total = 0;
        int bishop_total = 0;
        for (int square = 0; square < 64; square++) {
            rook_offset[square] = rook_total;
            rook_total += 1 << Bitboards::popcount(slider_relevant_mask(square, 0));
            bishop_offset[square] = bishop_total;
            bishop_total += 1 << Bitboards::popcount(slider_relevant_mask(square, 4));
        }
        assert(rook_total == 102400);
        assert(bishop_total == 5248);

        // --- Magic multipliers and attack tables ---
        for (int square = 0; square < 64; square++) {
            build_magic_table(square, false, slider_relevant_mask(square, 0),
                              rook_magic_constants[square], rook_attack_table + rook_offset[square]);
            build_magic_table(square, true, slider_relevant_mask(square, 4),
                              bishop_magic_constants[square], bishop_attack_table + bishop_offset[square]);
        }

        // --- Validation of the finished tables ---
        for (int square = 0; square < 64; square++) {
            U64 empty_rook = Bitboards::ray[0][square] | Bitboards::ray[1][square] |
                             Bitboards::ray[2][square] | Bitboards::ray[3][square];
            U64 empty_bishop = Bitboards::ray[4][square] | Bitboards::ray[5][square] |
                               Bitboards::ray[6][square] | Bitboards::ray[7][square];
            verify(Bitboards::rook_attacks(square, 0) == empty_rook);
            verify(Bitboards::bishop_attacks(square, 0) == empty_bishop);
            U64 patterns[4] = {~U64(0), 0x0123456789ABCDEFULL, 0xFEDCBA9876543210ULL, U64(1) << square};
            for (U64 occupied : patterns) {
                verify(Bitboards::rook_attacks(square, occupied) ==
                       slider_attacks_walk(square, occupied, 0));
                verify(Bitboards::bishop_attacks(square, occupied) ==
                       slider_attacks_walk(square, occupied, 4));
            }
        }
    }

    /** @brief Runs @ref build_tables once, before `main`. */
    struct BitboardTablesInitializer {
        BitboardTablesInitializer() {
            build_tables();
        }
    };

    const BitboardTablesInitializer bitboard_tables_initializer;
}
