# Board

`core/Board.h` and `core/Board.cpp` implement the entire rules engine. Since Phase 5 of
[`perft-plan.md`](perft-plan.md) the piece placement is stored as **bitboards** (`uint64_t` masks
per colour and piece type) with a **mailbox** shadow array for square lookups, and sliding attacks
come from precomputed **magic bitboard** tables in `core/Bitboards.h` / `core/Bitboards.cpp`. This
document explains the data layout, the tables, move generation, make/unmake and the invariants
they must preserve.

`Board` is pure rules code with no SFML dependency: drawing a position is the job of
[`Renderer`](#rendering) (`core/Renderer.h` / `core/Renderer.cpp`).

The frozen array/ray-walk implementation of the previous phases lives in
[`tests/BoardReference.h`](../tests/BoardReference.h) / [`tests/BoardReference.cpp`](../tests/BoardReference.cpp)
as `BoardReference`. It is the independent oracle for the bitboard engine (`--compare`,
`--selftest`) and is not part of `main`.

---

## State

| Member | Type | Meaning |
| --- | --- | --- |
| `mailbox` | `std::array<int, 64>` | Mailbox shadow: piece on each square, `EMPTY` (`0`) for an empty square |
| `bitboards` | nested `BitPosition` struct | Bitboard placement; the source of truth for move generation (see below) |
| `steps_in_direction` | `static const std::array<std::array<int, 16>, 64>` | Precomputed ray lengths per square, shared by every `Board`; kept for the array pseudolegal reference generator |
| `turn` | `int` | `WHITE` or `BLACK` — the side to move |
| `render` | `bool` | Whether the owner wants this position drawn (recorded from the constructor; a `Board` itself draws nothing) |
| `attacked_squares` | `std::array<std::array<bool, 64>, 2>` | Scratch space filled by `update_attacked_tables()` (currently unused by the search) |

`Board::BitPosition` holds the piece placement as 64-bit masks:

| Field | Meaning |
| --- | --- |
| `colour[2]` | Occupancy per colour: `colour[0]` = White, `colour[1]` = Black |
| `pieces[2][8]` | `pieces[colour][type]` for `PAWN`..`KING` (index `0` is unused; `EMPTY` is not a bitboard) |
| `occupied` | Union of both colours |

Bit `square` of a mask corresponds to square index `square` (`0 = a8`, `63 = h1`), the same
numbering as the mailbox. `mailbox` is kept in sync with the bitboards by `load_fen`,
`move_piece` and `undo_move`; it is used for square lookups (captured pieces, the bots'
evaluation and rendering) while move generation reads the bitboards.

Private state:

| Member | Meaning |
| --- | --- |
| `white_castle_kingside`, `white_castle_queenside`, `black_castle_kingside`, `black_castle_queenside` | Castling rights, parsed from / written to the FEN castling field |
| `undo_stack` | `std::array<UndoState, MAX_HISTORY>` — one snapshot per made move: the packed castling rights (1/2 = White K/Q, 4/8 = Black k/q) and the previous `en_passant_square` (`signed char`, `-1..63`) |
| `en_passant_square` | Target square of a double pawn push, or `-1` when there is none |
| `history_size` | `int` — number of valid entries in `undo_stack`; reset to `0` by `load_fen` |
| `fen_string` | FEN this board was constructed from (kept for reference) |

There are no tracked king-square members any more: the king square is the lowest set bit of the
king bitboard (`get_king_square()`), which is one `ctz` instruction and can never get out of sync
with the placement. `MAX_HISTORY` is `1024` (defined in `core/Board.h`); the whole `Board` is
roughly 2.6 KB (mailbox, bitboards, attack scratch and the 2 KB undo stack) and remains a plain
copyable value type.

### Square numbering

```text
    a  b  c  d  e  f  g  h
 8  0  1  2  3  4  5  6  7
 7  8  9 10 11 12 13 14 15
 6 16 17 18 19 20 21 22 23
 5 24 25 26 27 28 29 30 31
 4 32 33 34 35 36 37 38 39
 3 40 41 42 43 44 45 46 47
 2 48 49 50 51 52 53 54 55
 1 56 57 58 59 60 61 62 63
```

Helpers used throughout:

- `rank = square / 8` (`0` is rank 8, `7` is rank 1)
- `file = square % 8` (`0` is file a, `7` is file h)
- White moves toward rank 8, i.e. `square - 8`; Black moves toward rank 1, i.e. `square + 8`.

### Piece encoding

Pieces are packed integers (`core/Pieces.h`):

```text
 bit  4 3 | 2 1 0
     colour | type
```

- `COLOR_MASK = 0b11000`, `WHITE = 8`, `BLACK = 16`
- `PIECE_MASK = 0b00111`, `PAWN = 1`, `BISHOP = 2`, `KNIGHT = 3`, `ROOK = 4`, `QUEEN = 5`,
  `KING = 6`
- `EMPTY = 0`

Consequences worth remembering:

- `piece & PIECE_MASK` is the piece type (0 for an empty square).
- `piece & COLOR_MASK` is the colour, and it is **0 for an empty square**, which is never equal to
  `WHITE` or `BLACK`. That is why comparisons such as `(piece & COLOR_MASK) == turn` reject empty
  squares for free.
- The opposite colour is `~turn & COLOR_MASK`.
- `~color & COLOR_MASK` also yields the opposite colour for `WHITE` / `BLACK`.

---

## Attack tables (`core/Bitboards`)

`core/Bitboards.h` / `core/Bitboards.cpp` own every shared bitboard table. Everything is built once
per process, before `main`, by a file-local initialiser in `Bitboards.cpp`; no `Board` constructor
touches it. The tables are pure functions of the square geometry and the board occupancy.

| Table | Shape | Meaning |
| --- | --- | --- |
| `knight_attacks` | `[64]` | Squares a knight on the square attacks |
| `king_attacks` | `[64]` | Squares a king on the square attacks |
| `pawn_attacks` | `[2][64]` | Squares a pawn of colour `0` (White) / `1` (Black) attacks from the square |
| `pawn_attackers` | `[2][64]` | The inverse: squares from which a pawn of that colour attacks the target |
| `ray` | `[8][64]` | All squares on ray `d` from the square (used to split slider attacks into direction masks) |
| `between` | `[64][64]` | Squares strictly between two aligned squares, `0` when not aligned |
| `rook_magics` / `bishop_magics` | `[64]` | Magic multiplier, relevant-occupancy mask, shift and attack-table pointer per square |

Ray directions use the same layout as `Board::steps_in_direction`:

| Index | Direction | Delta |
| --- | --- | --- |
| `0..3` | Orthogonal | `-8, -1, +1, +8` |
| `4..7` | Diagonal | `-9, -7, +7, +9` |

**Magic bitboards.** For rook and bishop attacks the relevant occupancy mask of a square is every
square on its rays except the farthest one (nothing can block beyond it), which keeps the attack
tables at 102,400 rook entries and 5,248 bishop entries. A lookup is

```cpp
attacks = magic.attacks[((occupied & magic.mask) * magic.magic) >> magic.shift];
```

The 128 magic multipliers are fixed constants in `Bitboards.cpp` (found once by a collision-
checking search and hard-coded so process start-up does not pay for the search). At start-up
`build_magic_table` enumerates every relevant occupancy subset, computes the expected attack set
with a ray walk (`slider_attacks_walk`) and stores it at the magic index, aborting at start-up if two
subsets with different attack sets collide (this `verify` check stays active in `NDEBUG` builds).
The finished tables are also validated against the ray walk on empty, full and patterned
occupancies before `main`. A wrong constant therefore stops the process at start-up instead of
silently corrupting move generation.

**Leaper and helper tables** are built straight from the rank/file geometry:
`target_in_direction(square, dr, df, step)` computes each ray/leap target from its coordinate
deltas and the builders assert that the result equals `square + delta * step`; `between` is filled
by walking the ray lists and checked for symmetry.

**`steps_in_direction`** (the pre-Phase-5 ray-length table) is still a `static const` member of
`Board`, built once per process directly from the geometry (`min(rank, file)` etc. for the
diagonals and the knight-jump delta for the leapers). The bitboard generator does not need it; it
remains for the array pseudolegal reference generator (`get_pseudolegal_moves(const array&, int)`)
and the `--reference` perft driver.

> Castling uses hard-coded squares (`60`/`63`, `60`/`56`, `4`/`7`, `4`/`0`) and the attack lookup
> above; no ray table is involved.

---

## FEN

### `void load_fen(std::string fen_string)` (private)

1. Clears the mailbox to `EMPTY`, zeroes the `BitPosition` (both colours, every piece mask and
   `occupied`), resets the undo stack (`history_size = 0`) and sets `en_passant_square = -1`.
2. Splits the FEN with a `std::stringstream` into placement, side to move, castling rights, en
   passant square, halfmove clock and fullmove number. The last two are read but not stored — the
   engine tracks half-moves in `Match` instead.
3. `turn` is `WHITE` when the side field contains `w`, otherwise `BLACK`.
4. Castling rights are derived from the presence of `K`, `Q`, `k`, `q`.
5. An en passant square of the form `<file><rank>` (for example `e3`) is converted to an index.
   `-` or anything malformed leaves `en_passant_square == -1`.
6. The placement field is scanned: digits skip empty squares on the rank, `/` starts a new rank, and
   letters create `colour | type` using the case of the letter. Each piece is added to the mailbox
   and to the bitboards together (`add_piece_bits` sets the colour mask, the `[colour][type]` mask
   and `occupied`), so the two representations are always consistent.

The letter -> piece type map (`piece_type_from_symbol`) is a file-local static in `Board.cpp`, not a
member, so it is built once instead of once per board. There is no king-square tracking in
`load_fen`: `get_king_square()` reads the king bitboard.

### `std::string get_fen()`

Serialises the position back to a FEN string: placement (with empty-square run lengths) read from
`mailbox`, side to move, castling rights (or `-`) and the en passant square (or `-`). The halfmove
clock and fullmove number are **not** emitted, so the resulting string has four fields. `load_fen`
accepts it, which is what makes the `Board(get_fen(), false)` clone in `Match` work.

```text
rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -
^ placement                                     ^ turn ^ castling ^ en passant
```

---

## Moves and flags

A `Move` (`core/Move.h`) stores:

| Field | Meaning |
| --- | --- |
| `start_square` | Square the piece leaves |
| `end_square` | Square the piece arrives on. For castling this is the **rook's** square (king side `start ± 3`) |
| `moved_piece` | The piece being moved. For a promotion this is the **promoted piece type only** (no colour bits) |
| `captured_piece` | The piece removed from the board, `EMPTY` for a quiet move, the captured pawn for en passant |
| `flag` | Bitmask of `Move::Flag` values |

`Move::Flag` values (defined in `core/Move.h`):

| Flag | Value | Used for |
| --- | --- | --- |
| `Move::Flag::en_passant` | 1 | En passant capture |
| `Move::Flag::castle` | 2 | Castling (king and rook move together) |
| `Move::Flag::promote` | 4 | Pawn promotion |

Flags are tested with `(move.flag & Move::Flag::x) == Move::Flag::x`. A default-constructed `Move`
has `moved_piece == EMPTY` and terminates the move array (`NULL_MOVE`).

`operator==` compares start square, end square, captured piece and flag (it deliberately ignores
`moved_piece`, which differs between a quiet move and a promotion candidate).

---

## Move generation

Two generators live side by side. The **bitboard legal generator** is the production path used by
perft and every bot; the **array pseudolegal generator** is the original reference implementation
and the oracle the legal generator is tested against.

```cpp
array<Move, 255> Board::get_legal_moves(int turn);                       // bitboard, this position
array<Move, 255> Board::get_legal_moves(const array<int, 64>&, int);     // same, piece array given
array<Move, 255> Board::get_pseudolegal_moves(const array<int, 64>&, int); // array reference
array<Move, 255> Board::get_pseudolegal_moves(int turn);                 // uses this->mailbox
```

Both generators fill a `std::array<Move, 255>` from index `0` and close it with **one** terminator
write, `moves[n_moves] = Move()`; every caller stops at the first `EMPTY` entry.

### `get_pseudolegal_moves` (array reference)

The two-argument form takes the piece array **by reference** and the side to move as a parameter so
it can generate for the side that is *not* to move (the evaluation does this for both colours at
once); it reads castling rights, the en passant square and the castling attack tests from `this`.
It walks rays using `steps_in_direction` exactly as it did before Phase 5. The one-argument overload
passes `this->mailbox` to it. Generation order:

1. **Castling** — right set, king and rook on their original squares, squares between empty, and the
   king's start / passing / destination squares unattacked. Emitted with `moved_piece = WHITE_KING`
   / `BLACK_KING` and `Move::Flag::castle`.
2. **Squares `0..63` in ascending order**, and for each piece of the side to move:
   - **Pawns** — single push (promotions in the order `promotion_pieces = {BISHOP, KNIGHT, ROOK,
     QUEEN}` when the push reaches rank 0 or 7), then double push from the start rank when both
     squares are empty, then captures towards file `+1` and file `-1` (with the rank-wrap check),
     then **en passant** when `en_passant_square >= 0`, the pawn is diagonally adjacent to it, the
     target square is empty and the square beyond holds an enemy pawn.
   - **Knights** — the eight deltas in `knight_directions` order when on board and not friendly.
   - **Bishops / queens (and kings)** — diagonal rays in direction order `-9, -7, +7, +9`, stopping
     after a capture and never entering a friendly piece.
   - **Rooks / queens (and kings)** — orthogonal rays in direction order `-8, -1, +1, +8`; a king
     stops after one step.

Pseudolegal moves may leave the mover's own king in check; callers must filter with
`move_is_legal` or use `get_legal_moves`. `get_pseudolegal_moves` stays the reference
implementation and the oracle the legal generator is tested against.

### `get_legal_moves` (bitboard generator)

The legal generator works **directly from the bitboards** — it does not generate pseudolegal moves
and filter them — but it emits moves in exactly the same order as the pseudolegal generator, so
`--divide`/`--verbose` output and the bots' move-index contract are unchanged. `generate_legal_moves`
is the shared private implementation: the one-argument overload passes `this->bitboards` and
`this->mailbox`; the array overload builds a temporary `BitPosition` from its array argument
(`bitboards_from_mailbox`) and passes that array as the mailbox. Castling rights and the en passant
square are always read from `this`.

1. **Castling first.** The right must be set, the king and rook must be on their original squares,
   the squares between must be empty, and squares `e1/f1/g1` or `e1/d1/c1` (Black: `e8/f8/g8` or
   `e8/d8/c8`) must be unattacked according to `square_is_attacked` with the current occupancy. The
   rook's destination may be attacked. Castling moves are emitted before every other move.
2. **Checkers.** With the king on `king_square = lsb(king bitboard)`:
   - enemy pawns that attack the king: `pawn_attackers[enemy][king_square] & enemy_pawns`;
   - enemy knights: `knight_attacks[king_square] & enemy_knights`;
   - enemy bishops/queens: `bishop_attacks(king_square, occupied) & (enemy_bishops | queens)`;
   - enemy rooks/queens: `rook_attacks(king_square, occupied) & (enemy_rooks | queens)`;
   - an adjacent enemy king as well.
   One checker gives a `check_filter` mask containing the checker square and the squares between it
   and the king (`between[king][checker] | bit(checker)`); two or more checkers give an empty
   filter, so only king moves remain.
3. **Pins.** Taking the occupancy with all own pieces removed (`occupied ^ own`), every enemy slider
   seen from the king is a *sniper*. If exactly one own piece lies strictly between the king and a
   sniper (`between[king][sniper] & own` has one bit), that piece is pinned and its allowed
   destinations are the pin line up to and including the sniper (`between | bit(sniper)`), stored in
   a fixed eight-entry list. Capturing the pinner and promotion moves are naturally included.
4. **Scan the occupied squares of the side to move in ascending order.** This preserves the
   pseudolegal generator's per-square order:
   - **King** — every adjacent square not occupied by an own piece; each candidate is legal when
     `square_is_attacked(position, to, enemy_index, occupied_without_king | bit(to))` is false, so a
     slider revealed by the king stepping away is still seen. King moves ignore `check_filter` and
     pins; captures are handled because the captured piece cannot attack its own square.
   - **Pawn** — single push / promotions, double push, captures to file `+1` then file `-1`, and en
     passant, each destination additionally required to be inside
     `allowed = check_filter` intersected with the pin line when the pawn is pinned. Promotion order
     is `{BISHOP, KNIGHT, ROOK, QUEEN}`.
   - **Knight** — `knight_attacks[square] & ~own & allowed`, visited in ascending square order,
     which equals `knight_directions` order because those deltas are sorted ascending.
   - **Bishop / queen** — `bishop_attacks(square, occupied) & ~own & allowed`, split by
     `ray[4..7][square]` and visited nearest-first per direction (`-9, -7, +7, +9`).
   - **Rook / queen** — the same with `rook_attacks` and `ray[0..3][square]` (`-8, -1, +1, +8`).
   - **En passant** is verified separately by `en_passant_is_legal`, which copies the `BitPosition`,
     removes the capturing pawn from its square and the captured pawn from beside it, puts the pawn
     on the en passant square and asks whether the king is attacked with the modified occupancy and
     enemy pawn mask. This catches the rank-discovered check even when the capturing pawn is not
     pinned on a diagonal; the simulation runs regardless of the pin/check filters, exactly like
     the array legal generator's en passant branch.
   - **Kingless positions** (used by some tests): with no king bit there are no checkers and no
     pins, `check_filter` is all ones and en passant is accepted, so the generator degenerates to
     the pseudolegal move set, matching `is_in_check() == false`.

The returned contract is `std::array<Move, 255>`, filled from index 0 and terminated by a default
`Move` with `moved_piece == EMPTY`. The generator is validated on every node to depth 4 for all six
positions by `test_board.exe --selftest` (generation order and FENs are compared against
`BoardReference::get_legal_moves`; move sets against `get_pseudolegal_moves` + `move_is_legal`) and
at depths 1..5 by `test_board.exe --compare` (root `--divide` splits).

---

## Legality

```cpp
bool Board::move_is_legal(Move move);
```

Makes the move, checks whether the mover's king is attacked, and undoes the move. It relies
completely on `move_piece` / `undo_move` being exact inverses. It is the original legality oracle
and is still used by the FEN-per-node `--reference` driver, the `--selftest` cross-check, the bots'
root ordering guard and `Match`'s move validation; bulk move generation uses `get_legal_moves`
instead, and `is_checkmate` / `has_legal_moves` now use the legal list as well.


---

## Making and undoing moves

### `void Board::move_piece(Move move)`

1. **Snapshot the side state.** If `history_size < MAX_HISTORY`, the four castling rights are packed
   into one `unsigned char` (bits 1, 2, 4, 8 for White kingside, White queenside, Black kingside,
   Black queenside) and stored with the current `en_passant_square` (as a `signed char`) in
   `undo_stack[history_size]`, and `history_size` is incremented. One entry per move keeps both
   snapshots together.
2. **Reset en passant.** `en_passant_square = -1`; if the move is a pawn double push, the crossed
   square (`(start + end) / 2`) becomes the new en passant target.
3. **Flip `turn`.**
4. **Update castling rights.** A captured rook on a1/h1/a8/h8 clears the matching right; a rook
   moving off a1/h1/a8/h8 clears it too; a king move clears both rights for that colour. The tests
   compare `move.captured_piece` / `move.moved_piece` with the coloured constants (`WHITE_ROOK`,
   ...), so promotion moves (which store only the promoted type) never match a rook or king.
5. **Move the pieces**, updating the bitboards and the mailbox together through the file-local
   helpers `add_piece_bits` / `remove_piece_bits` / `relocate_piece_bits`, depending on the flag:
   - `castle`: the king goes to `start ± 2` and a rook of the king's colour goes to `start ± 1`
     (`end_square` is the rook's original square).
   - `promote`: the captured piece (if any) is removed from `end_square`, the pawn is removed from
     `start_square` and `moving_colour | move.moved_piece` is added on `end_square`. Note that
     `move.moved_piece` holds the promoted piece *type*, not the moving piece.
   - `en_passant`: the captured pawn on `start + (end_file - start_file)` is removed and the pawn is
     relocated from `start_square` to `end_square`.
   - otherwise: the captured piece (if any) is removed from `end_square` and the moved piece is
     relocated from `start_square` to `end_square`.
   The king square is not tracked separately: it is always `lsb` of the king bitboard, which the
   bitboard updates keep correct for plain king moves and castling alike.

### `void Board::undo_move(Move move)`

1. Flip `turn` back; the resulting `turn` is the colour that made the move.
2. `history_index = history_size - 1`. When that is `>= 0`, read
   `undo_stack[history_index].castling_rights` and restore the four rights.
3. Undo the piece movement in both the bitboards and the mailbox:
   - `castle`: relocate the king from `start ± 2` back to `start_square` and the rook from
     `start ± 1` back to `end_square`.
   - `promote`: remove the promoted piece from `end_square`, add a pawn of the moving colour on
     `start_square` and restore `move.captured_piece` on `end_square` when it is not `EMPTY`.
   - `en_passant`: relocate the pawn from `end_square` back to `start_square` and add the enemy pawn
     back on `start + (end_file - start_file)`.
   - otherwise: relocate the moved piece from `end_square` back to `start_square` and restore
     `move.captured_piece` on `end_square` when it is not `EMPTY`.
4. Restore `en_passant_square` from `undo_stack[history_index]` and set `history_size =
   history_index`. Without a snapshot (an undo without a matching move) `en_passant_square` is set
   to `-1`.

Because the undo stack is per board, nested make/unmake sequences (recursive search, perft) stay
consistent without any extra bookkeeping. `MAX_HISTORY` (1024) is far beyond any real search depth;
the guard in `move_piece` only stops a runaway make sequence from writing out of bounds.

**Invariant:** after `move_piece(m)` followed by `undo_move(m)` the bitboards, the mailbox, `turn`,
the four castling rights and `en_passant_square` must be identical to their values before the pair.
The perft suite and `--compare` are the regression tests for this invariant (CR-6 in
`perft-spec.md`).

---

## Checks, mate and stalemate

### `bool Board::target_is_attacked(int target, int color)`

Answers "is `target` attacked by the opponent of `color`?" in one bitboard query
(`square_is_attacked`): the attacker's colour index is `~color & COLOR_MASK`, and

- enemy pawns: `pawn_attackers[attacker][target] & pieces[attacker][PAWN]`;
- enemy knights: `knight_attacks[target] & pieces[attacker][KNIGHT]`;
- an adjacent enemy king: `king_attacks[target] & pieces[attacker][KING]`;
- enemy bishops/queens: `bishop_attacks(target, occupied) & (BISHOP | QUEEN masks)`;
- enemy rooks/queens: `rook_attacks(target, occupied) & (ROOK | QUEEN masks)`.

The pawn and knight tables are indexed from the target square, the slider lookups use the magic
attack tables with the current occupancy, and the king case only covers adjacent squares. Returns
`false` for a square outside `0..63`.

### `bool Board::is_in_check(int color)`

Looks up the king square from the king bitboard (`get_king_square(color)`, `-1` when there is no
king of that colour, which returns `false`) and calls `square_is_attacked` with the opponent as
attacker. No scan of the board and no tracked king-square member are needed.

`int get_king_square(int color)` exposes the same square to callers such as the bots'
`evaluate()`, which used to scan the board for both kings on every leaf.

### `bool Board::is_checkmate()`

Generates the legal move list for `turn`; returns `is_in_check(turn) && moves[0].moved_piece ==
EMPTY`. Stalemate is therefore `!is_in_check(turn)` with an empty legal list, i.e.
`!has_legal_moves() && !is_in_check(turn)`.

### `bool Board::has_legal_moves()`

Generates the legal move list and returns whether its first entry is a real move. Because
`get_legal_moves` already removes pinned, illegal-check and king-safety moves, the first entry is
enough; the old pseudolegal scan with a make/unmake test per candidate is no longer used.

---

## Mobility and attack tables

### `int Board::square_mobility(int square, int color)`

Counts how many squares a "superpiece" standing on `square` could move to, as if it were a knight,
rook, bishop and king at once:

```cpp
attacks = knight_attacks[square] | king_attacks[square]
        | rook_attacks(square, occupied) | bishop_attacks(square, occupied);
return popcount(attacks & ~colour[colour_index(color)]);
```

The union of the four attack sets counted for the squares not occupied by the friendly colour is
exactly the old "count every knight/king step and every ray square up to and including the first
enemy piece" count. Used by the bots' evaluation for the king-safety term. Returns `0` for a square
outside `[0, 64)`.

### `int Board::turn_to_attacked_map(int color)`

Maps `WHITE` (8) to `0` and `BLACK` (16) to `1`, i.e. the first index of `attacked_squares`.

### `void Board::update_attacked_tables()`

Unions the attack sets of every piece of each colour using the bitboard tables — pawn diagonals
(`pawn_attacks`), knight jumps, king steps and rook/bishop/queen magic attacks up to and including
the first blocker — and copies the bits into `attacked_squares[0]` (White) and `[1]` (Black).

> This method is a helper for future optimisations (an O(1) "is this king attacked" test). It is
> currently **not** used by move generation or the search; `is_in_check` calls
> `square_is_attacked` directly.

---

## Rendering

Rendering is **not** part of `Board`. It lives in `core/Renderer.h` / `core/Renderer.cpp`:

```cpp
class Renderer {
    public:
        Renderer();                       // no window yet
        void update(const Board& board);  // creates the window on first use, then draws
        void poll_events();               // pumps events; a close request closes the window
        bool is_open();
        void close();
};
```

| Method | Behaviour |
| --- | --- |
| `update(const Board&)` | Creates the SFML window (`SCREEN_WIDTH` x `SCREEN_HEIGHT`, title `WINDOW_NAME`) on the first call, then clears it, draws 64 squares and the piece sprites and displays the frame |
| `poll_events()` | Pumps the pending events; `sf::Event::Closed` closes the window |
| `get_piece_texture(int piece)` (private) | Loads `assets/<colour><Piece>.png` once and caches it in `piece_textures` |

These methods were `Board::setup_render`, `Board::update_render` and `Board::get_piece_texture`
before the refactor; the drawing code itself did not change.

Details:

- Textures are loaded from **relative** paths (`assets/whitePawn.png`, ...) so the executable can be
  run from the repository root; a missing file makes `get_piece_texture` return `nullptr` and the
  square is drawn without a piece.
- Sprite offsets (`12.5` for pawn/knight/rook, `10` for bishop/king, `7.5` for queen) centre the
  artwork inside the 100x100 square.
- Square colours are `sf::Color(181, 151, 98)` (light) and `sf::Color(128, 105, 66)` (dark).
- The window is created lazily by the first `update()` call and never re-created afterwards, so
  closing it stops the drawing without re-opening it.
- `update()` is synchronous and blocking; callers (`Match`, `test_board`) call `poll_events()` after
  each frame.
- `Board::render` only records whether the caller wants the position drawn (`Match` uses it to
  decide whether to call the renderer at all); the board owns no window, no textures and no SFML
  headers.

---

## Quirks worth knowing

- **The bitboards and the mailbox must stay in step.** `load_fen`, `move_piece` and `undo_move`
  update both representations together through the file-local `add_piece_bits` /
  `remove_piece_bits` / `relocate_piece_bits` helpers. `--selftest` compares `get_fen()` against
  `BoardReference` at every node, so a desynchronised mailbox shows up immediately.
- **`get_fen` omits the halfmove clock and fullmove number.** Anything that needs them must track
  them separately (see `Match::halfmove_clock`).
- **Promotion stores the promoted type only.** `move.moved_piece` is `QUEEN`/`ROOK`/`BISHOP`/
  `KNIGHT` without colour bits (and no colour bits means it never compares equal to a coloured
  rook/king when castling rights are updated); `move_piece` re-attaches the moving colour.
- **Castling `end_square` is the rook square.** Some debug output (for example `tests/test_board.cpp`
  in verbose mode) therefore prints the rook's square for castling moves.
- **En passant and castling state come from `this`.** The array overloads of
  `get_pseudolegal_moves` and `get_legal_moves` read the piece placement from their argument but
  the en passant square, castling rights and castling attack tests from `this`; the bitboard overload
  of `get_legal_moves` builds a temporary `BitPosition` from the array. Every real caller passes its
  own array (usually through the one-argument overload). The king square used for checks and pins is
  derived from the placement that was passed in.
- **Move order is preserved, not shared.** `get_legal_moves` does not call `get_pseudolegal_moves`;
  it emits from bitboard masks directly but deliberately keeps the pseudolegal generator's order
  (castling first, then squares ascending with the same per-piece/per-direction order). Both
  `--selftest` (ordered comparison against `BoardReference`) and `--compare` (ordered `--divide`
  splits) enforce this, so the bots' move-index contract and `--divide` output are unchanged.
- **`attacked_squares` is stale** unless `update_attacked_tables()` has been called after the last
  `move_piece`/`undo_move`.
- **`Board` is a plain value type** (roughly 2.6 KB: the mailbox, the `BitPosition`, the attack
  scratch tables and the 2 KB undo stack). `Match` still clones by FEN
  (`Board clone(board.get_fen(), false)`), but a copy works and is much cheaper — see T6.7 in
  `perft-plan.md`.
- **`Renderer` reads `board.mailbox`.** The bots' evaluation reads `board.mailbox` too; neither
  touches the bitboards directly.
- **`get_hash()` is computed from scratch.** `Board::get_hash()` (with `core/Zobrist`) XORs the
  keys of the placement, side to move, castling rights and en passant file; no incremental hash is
  kept in `move_piece`/`undo_move`, so perft semantics and `get_fen()`'s four-field output are
  untouched. `Match` still uses FEN strings for its repetition table. `tests/test_board.exe
  --hashtest` checks the hash invariants.

