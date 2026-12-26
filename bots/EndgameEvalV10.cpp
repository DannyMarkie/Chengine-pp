/**
 * @file EndgameEvalV10.cpp
 * @brief Implementation of @ref EndgameEvalV10.
 *
 * Draw state, clock handling and evaluation are copied from @ref DrawAwareV3 (snapshot rule).
 * The additions are fail-soft alpha-beta, the MVV-LVA move ordering and distance-aware mates.
 */

#include "EndgameEvalV10.h"
#include <algorithm>

namespace {
    /** @brief Score used for checkmate, large enough to dominate any material/eval term. */
    constexpr int MATE_SCORE = 2000000000;
    /** @brief Initial "worst possible" score; below any real score including -MATE_SCORE. */
    constexpr int NEG_INF = -2000000001;
    /** @brief Upper bound of the score range. */
    constexpr int POS_INF = 2000000001;

    /** @brief Compact key of a move for the killer table (`start * 64 + end`). */
    int move_key(const Move& move) {
        return move.start_square * 64 + move.end_square;
    }

    /** @brief Scores at or above this magnitude are mate scores (ply-normalised in the TT). */
    constexpr int MATE_THRESHOLD = MATE_SCORE - 1024;
    /** @brief Transposition-table entry flags. */
    constexpr int TT_EMPTY = 0;
    constexpr int TT_EXACT = 1;
    constexpr int TT_LOWER = 2;
    constexpr int TT_UPPER = 3;
}

EndgameEvalV10::EndgameEvalV10(int move_time_ms)
    : think_time_ms(0), think_timeout(false), explicit_move_time_ms(move_time_ms),
      clock_remaining_ms(-1), clock_increment_ms(0),
      best_move_last_iteration(), best_move_index(0),
      game_halfmove_clock(0), root_halfmove_clock(0),
      last_search_depth(0), tt_probes(0), tt_hits(0) {
    // The transposition table is allocated once per bot instance (fresh bots are created per game).
    this->table.resize(TT_SIZE);
}

void EndgameEvalV10::set_time_control(int remaining_ms, int increment_ms) {
    this->clock_remaining_ms = remaining_ms;
    this->clock_increment_ms = increment_ms;
}

void EndgameEvalV10::set_game_history(const std::vector<std::string>& fens, int halfmove_clock) {
    this->game_history = fens;
    this->game_halfmove_clock = halfmove_clock;
}

// Reports the last completed depth and the TT hit percentage of the last search.
SearchInfo EndgameEvalV10::search_info() const {
    SearchInfo info;
    info.depth = this->last_search_depth;
    if (this->tt_probes > 0) {
        info.tt_hit_percent = (int)((this->tt_hits * 100) / this->tt_probes);
    }
    return info;
}

// Per-move budget: clamped to the remaining clock; an explicit cap is honoured when given,
// otherwise a twenty-fifth of the clock; 2000 ms default when no clock is set.
int EndgameEvalV10::get_think_time() {
    int budget = 0;
    if (this->clock_remaining_ms >= 0) {
        int remaining = this->clock_remaining_ms;
        if (this->explicit_move_time_ms > 0) budget = std::min(this->explicit_move_time_ms, remaining);
        else budget = std::min(remaining / 25, remaining);
    } else {
        budget = (this->explicit_move_time_ms > 0) ? this->explicit_move_time_ms : 2000;
    }
    if (budget < 0) budget = 0;
    return budget;
}

// Clears the per-move state and seeds the repetition table with the game history.
void EndgameEvalV10::begin_search(Board& board) {
    this->think_time_ms = this->get_think_time();
    this->think_timeout = false;
    this->search_start_time = std::chrono::high_resolution_clock::now();
    this->best_move_index = 0;
    this->best_move_last_iteration = Move();
    this->repetition.clear();
    this->search_counts.clear();
    this->tt_probes = 0;
    this->tt_hits = 0;
    // Killer moves and the history table are per-move state: cleared at the start of each move.
    for (int pile = 0; pile < MAX_HISTORY; pile++) {
        this->killer_moves[pile][0] = 0;
        this->killer_moves[pile][1] = 0;
    }
    for (int from = 0; from < 64; from++) {
        for (int to = 0; to < 64; to++) {
            this->history[from][to] = 0;
        }
    }
    for (const std::string& fen : this->game_history) {
        // The history arrives as FEN strings; hash each historical position once per move.
        Board historic(fen, false);
        this->repetition[historic.get_hash()]++;
    }
    if (this->game_history.empty()) {
        this->repetition[board.get_hash()]++;
        this->root_halfmove_clock = 0;
    } else {
        this->root_halfmove_clock = this->game_halfmove_clock;
    }
    this->search_counts[board.get_hash()] = 1;
}

// Draw by repetition: three occurrences including the game history, or two inside the search path.
bool EndgameEvalV10::is_repetition_draw(uint64_t hash) {
    auto total = this->repetition.find(hash);
    if (total != this->repetition.end() && total->second >= 3) return true;
    auto in_search = this->search_counts.find(hash);
    if (in_search != this->search_counts.end() && in_search->second >= 2) return true;
    return false;
}

// True when the side to move has a knight, bishop, rook or queen (null-move guard).
bool EndgameEvalV10::has_non_pawn_material(Board& board) {
    for (int square = 0; square < 64; square++) {
        int piece = board.mailbox[square];
        if ((piece & COLOR_MASK) != board.turn) continue;
        int type = piece & PIECE_MASK;
        if (type != PAWN && type != KING && type != EMPTY) return true;
    }
    return false;
}

bool EndgameEvalV10::same_move(const Move& a, const Move& b) {
    return a.start_square == b.start_square && a.end_square == b.end_square &&
           a.moved_piece == b.moved_piece && a.captured_piece == b.captured_piece &&
           a.flag == b.flag;
}

// Ordering: promotions first (by promoted piece value), then captures by MVV-LVA
// (value of the captured piece - value of the mover), then the two killers for this ply, then
// quiet moves by history score, ties by generation order (the last key, so the order is total).
int EndgameEvalV10::order_score(const Move& move, int ply) {
    if ((move.flag & Move::Flag::promote) == Move::Flag::promote) {
        return 100000 + get_piece_value(move.moved_piece);
    }
    if (move.captured_piece != EMPTY) {
        return 10000 + get_piece_value(move.captured_piece) - get_piece_value(move.moved_piece);
    }
    int key = move_key(move);
    if (ply >= 0 && ply < MAX_HISTORY) {
        if (this->killer_moves[ply][0] == key) return 5000;
        if (this->killer_moves[ply][1] == key) return 4000;
    }
    int score = this->history[move.start_square][move.end_square];
    return (score > 3999) ? 3999 : score;
}

// Collects the moves into `out` sorted by descending ordering score (stable: ties keep the
// generation order, so the bot stays deterministic).
int EndgameEvalV10::order_moves(const array<Move, 255>& moves, array<OrderedMove, 255>& out, int ply) {
    int count = 0;
    for (int i = 0; i < 255; i++) {
        if (moves[i].moved_piece == EMPTY) break;
        out[count].index = i;
        out[count].move = moves[i];
        out[count].order = this->order_score(moves[i], ply);
        count++;
    }
    std::stable_sort(out.begin(), out.begin() + count,
                     [](const OrderedMove& a, const OrderedMove& b) { return a.order > b.order; });
    return count;
}

// Iterative deepening: search depth 1, 2, 3, ... until the move's budget is spent; an iteration
// that runs into the timeout is discarded and the deepest completed iteration is played.
Move EndgameEvalV10::get_move(Board& board) {
    int isWhite = (board.turn == WHITE) ? 1 : -1;
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    this->begin_search(board);

    Move best_move;
    int best_score = 0;
    int best_index = 0;
    bool found_any = false;
    int depth = 1;
    this->last_search_depth = 0;
    while (!this->think_timeout && depth < 64) {
        Move iteration_move;
        int iteration_score = 0;
        int iteration_index = 0;
        bool completed = this->search_root(board, depth, isWhite, iteration_move, iteration_score,
                                           iteration_index);
        if (this->think_timeout) break;
        if (!completed) break;
        best_move = iteration_move;
        best_score = iteration_score;
        best_index = iteration_index;
        this->best_move_last_iteration = iteration_move;
        this->best_move_index = iteration_index;
        found_any = true;
        this->last_search_depth = depth;
        depth++;
    }
    (void)best_score;
    (void)best_index;
    this->think_timeout = false;
    if (!found_any) {
        if (moves[0].moved_piece != EMPTY) return moves[0];
        return Move();
    }
    return best_move;
}

// Root search: orders the moves, searches the previous iteration's best move first, then the
// rest; a full window is used at the root and the best move's root-list index is returned.
bool EndgameEvalV10::search_root(Board& board, int depth, int isWhite, Move& best_move,
                               int& best_score, int& best_index) {
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    if (moves[0].moved_piece == EMPTY) return false;

    array<OrderedMove, 255> ordered;
    int count = this->order_moves(moves, ordered, 0);

    // Search the previous best move first when it is still legal.
    int previous_index = -1;
    if (this->best_move_last_iteration.moved_piece != EMPTY) {
        for (int i = 0; i < count; i++) {
            if (same_move(ordered[i].move, this->best_move_last_iteration)) {
                previous_index = i;
                break;
            }
        }
    }
    int order[255];
    int order_count = 0;
    if (previous_index >= 0) order[order_count++] = previous_index;
    for (int i = 0; i < count; i++) {
        if (i != previous_index) order[order_count++] = i;
    }

    int alpha = NEG_INF;
    int beta = POS_INF;
    int best = NEG_INF;
    int best_found_index = -1;
    for (int k = 0; k < order_count; k++) {
        const OrderedMove& current = ordered[order[k]];
        const Move move = current.move;
        bool pawn_move = ((move.moved_piece & PIECE_MASK) == PAWN) ||
                         ((move.flag & Move::Flag::promote) == Move::Flag::promote);
        bool capture = (move.captured_piece != EMPTY);
        int child_clock = (pawn_move || capture) ? 0 : this->root_halfmove_clock + 1;

        board.move_piece(move);
        const uint64_t child_hash = board.get_hash();
        this->repetition[child_hash]++;
        this->search_counts[child_hash]++;
        int score = -this->search_node(board, depth - 1, -beta, -alpha, 1, -isWhite, child_clock,
                                       child_hash, false);
        this->repetition[child_hash]--;
        this->search_counts[child_hash]--;
        board.undo_move(move);
        if (this->think_timeout) return false;

        if (score > best) {
            best = score;
            best_found_index = current.index;
        }
        if (score > alpha) alpha = score;
    }
    if (best_found_index < 0) return false;
    best_move = moves[best_found_index];
    best_score = best;
    best_index = best_found_index;
    return true;
}

// Interface wrapper: one search to `depth` plies; start_depth and last_move are ignored.
std::pair<int, int> EndgameEvalV10::search(Board& board, int start_depth, int depth, Move last_move,
                                         int isWhite) {
    (void)start_depth;
    (void)last_move;
    this->begin_search(board);
    Move move;
    int score = 0;
    int index = 0;
    if (!this->search_root(board, depth, isWhite, move, score, index)) return {0, 0};
    return {index, score};
}

// Fail-soft alpha-beta. At depth 0 the V3 evaluation is used (it also detects mate/stalemate);
// internal nodes detect terminal positions first, then the draw rules, then search the ordered
// moves. A beta cutoff stops the loop; the score returned is the best score found (fail-soft).
int EndgameEvalV10::search_node(Board& board, int depth, int alpha, int beta, int ply, int isWhite,
                              int halfmove_clock, uint64_t hash, bool came_from_null) {
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::high_resolution_clock::now() - this->search_start_time).count();
    if (elapsed > this->think_time_ms) {
        this->think_timeout = true;
        return 0;
    }

    // Generate the legal moves first at every node (the leaf included): an empty list is
    // checkmate or stalemate, and evaluate() no longer generates moves or detects terminals.
    // Terminal positions come first so checkmate beats the fifty-move draw, exactly as in Match.
    array<Move, 255> moves = board.get_legal_moves(board.turn);
    if (moves[0].moved_piece == EMPTY) {
        if (board.is_in_check(board.turn)) return -(MATE_SCORE - ply);
        return 0;
    }
    if (halfmove_clock >= 100) return 0;
    // A node reached by a null move sits on an artificial position: skip the repetition check.
    if (!came_from_null && this->is_repetition_draw(hash)) return 0;
    if (depth == 0) {
        return this->quiesce(board, alpha, beta, ply, isWhite, halfmove_clock, hash, 0);
    }

    // Transposition-table probe, after the terminal and draw checks so a cached score can never
    // hide a draw or a mate. Mate scores are un-adjusted for the current ply. A node reached by
    // a null move has no hash of its own (its `hash` is the parent's), so it never probes or
    // stores the table.
    TTEntry& entry = this->table[hash & (TT_SIZE - 1)];
    bool tt_hit = !came_from_null && entry.flag != TT_EMPTY && entry.key == hash;
    this->tt_probes++;
    if (tt_hit) this->tt_hits++;
    Move tt_move;
    if (tt_hit) {
        tt_move = entry.best_move;
        if (entry.depth >= depth) {
            int score = entry.score;
            if (score >= MATE_THRESHOLD) score -= ply;
            else if (score <= -MATE_THRESHOLD) score += ply;
            if (entry.flag == TT_EXACT) return score;
            if (entry.flag == TT_LOWER && score >= beta) return score;
            if (entry.flag == TT_UPPER && score <= alpha) return score;
        }
    }

    // Null-move pruning: pretend the side to move passes and let the opponent move; if even
    // that beats beta, the real best move will too. Never in check, never two null moves in a
    // row, only with non-pawn material and never in a mate-scoring window.
    const bool in_check = board.is_in_check(board.turn);
    if (depth >= 3 && !in_check && !came_from_null && beta < MATE_THRESHOLD &&
        this->has_non_pawn_material(board)) {
        board.turn = (~board.turn) & COLOR_MASK;
        int score = -this->search_node(board, depth - 1 - 2, -beta, -beta + 1, ply + 1, -isWhite,
                                       halfmove_clock, hash, true);
        board.turn = (~board.turn) & COLOR_MASK;
        if (this->think_timeout) return 0;
        if (score >= beta) {
            // A null-move cutoff never returns a mate score.
            if (score >= MATE_THRESHOLD) return beta;
            return score;
        }
    }

    array<OrderedMove, 255> ordered;
    int count = this->order_moves(moves, ordered, ply);
    // Search the TT move first when it is in the list.
    if (tt_hit && tt_move.moved_piece != EMPTY) {
        for (int i = 1; i < count; i++) {
            if (same_move(ordered[i].move, tt_move)) {
                OrderedMove temporary = ordered[0];
                ordered[0] = ordered[i];
                ordered[i] = temporary;
                break;
            }
        }
    }
    const int alpha_original = alpha;

    int best = NEG_INF;
    Move best_move;
    for (int i = 0; i < count; i++) {
        const Move move = ordered[i].move;
        bool pawn_move = ((move.moved_piece & PIECE_MASK) == PAWN) ||
                         ((move.flag & Move::Flag::promote) == Move::Flag::promote);
        bool capture = (move.captured_piece != EMPTY);
        int child_clock = (pawn_move || capture) ? 0 : halfmove_clock + 1;

        board.move_piece(move);
        const uint64_t child_hash = board.get_hash();
        this->repetition[child_hash]++;
        this->search_counts[child_hash]++;
        bool quiet = !capture && ((move.flag & Move::Flag::promote) != Move::Flag::promote);
        // Late move reduction: late quiet moves at depth >= 3 start one ply shallower.
        int reduction = (quiet && !in_check && i >= 3 && depth >= 3) ? 1 : 0;
        int score;
        if (i == 0) {
            score = -this->search_node(board, depth - 1, -beta, -alpha, ply + 1, -isWhite,
                                       child_clock, child_hash, false);
        } else {
            // Principal variation search: zero window first, full re-search on a fail-high.
            score = -this->search_node(board, depth - 1 - reduction, -alpha - 1, -alpha, ply + 1,
                                       -isWhite, child_clock, child_hash, false);
            if (score > alpha && (reduction > 0 || score < beta)) {
                score = -this->search_node(board, depth - 1, -beta, -alpha, ply + 1, -isWhite,
                                           child_clock, child_hash, false);
            }
        }
        this->repetition[child_hash]--;
        this->search_counts[child_hash]--;
        board.undo_move(move);
        if (this->think_timeout) return 0;

        if (score > best) {
            best = score;
            best_move = move;
        }
        if (score > alpha) alpha = score;
        if (alpha >= beta) {
            // Beta cutoff: remember a quiet move (not a capture, not a promotion) as a killer for
            // this ply and give it history weight.
            if (quiet && ply < MAX_HISTORY) {
                int key = move_key(move);
                if (this->killer_moves[ply][0] != key) {
                    this->killer_moves[ply][1] = this->killer_moves[ply][0];
                    this->killer_moves[ply][0] = key;
                }
                int& h = this->history[move.start_square][move.end_square];
                h += depth * depth;
                if (h > 1000000) h = 1000000;
            }
            break;
        }
    }

    // Store the result as a fail-soft bound, normalising mate scores by the current ply.
    int stored_score = best;
    if (stored_score >= MATE_THRESHOLD) stored_score += ply;
    else if (stored_score <= -MATE_THRESHOLD) stored_score -= ply;
    int bound = (best <= alpha_original) ? TT_UPPER : (best >= beta ? TT_LOWER : TT_EXACT);
    if (!came_from_null &&
        (entry.flag == TT_EMPTY || entry.key != hash || depth >= entry.depth)) {
        entry.key = hash;
        entry.depth = depth;
        entry.score = stored_score;
        entry.best_move = best_move;
        entry.flag = bound;
    }
    return best;
}

// Tapered piece-square tables: PST_MG is used in the middlegame, PST_EG in the endgame and the two
// are interpolated by the material phase (see evaluate). Indexed like PST in V7: 0 = a8 .. 63 = h1,
// used directly for White and rank-mirrored with `square ^ 56` for Black.
constexpr int PST_MG[7][64] = {
    { 0 },
    {  0,  0,  0,  0,  0,  0,  0,  0,
      50, 50, 50, 50, 50, 50, 50, 50,
      10, 10, 20, 30, 30, 20, 10, 10,
       5,  5, 10, 25, 25, 10,  5,  5,
       0,  0,  0, 20, 20,  0,  0,  0,
       5, -5,-10,  0,  0,-10, -5,  5,
       5, 10, 10,-20,-20, 10, 10,  5,
       0,  0,  0,  0,  0,  0,  0,  0 },
    { -20,-10,-10,-10,-10,-10,-10,-20,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -10,  0,  5, 10, 10,  5,  0,-10,
     -10,  5,  5, 10, 10,  5,  5,-10,
     -10,  0, 10, 10, 10, 10,  0,-10,
     -10, 10, 10, 10, 10, 10, 10,-10,
     -10,  5,  0,  0,  0,  0,  5,-10,
     -20,-10,-10,-10,-10,-10,-10,-20 },
    { -50,-40,-30,-30,-30,-30,-40,-50,
     -40,-20,  0,  0,  0,  0,-20,-40,
     -30,  0, 10, 15, 15, 10,  0,-30,
     -30,  5, 15, 20, 20, 15,  5,-30,
     -30,  0, 15, 20, 20, 15,  0,-30,
     -30,  5, 10, 15, 15, 10,  5,-30,
     -40,-20,  0,  5,  5,  0,-20,-40,
     -50,-40,-30,-30,-30,-30,-40,-50 },
    {   0,  0,  0,  0,  0,  0,  0,  0,
       5, 10, 10, 10, 10, 10, 10,  5,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
      -5,  0,  0,  0,  0,  0,  0, -5,
       0,  0,  0,  5,  5,  0,  0,  0 },
    { -20,-10,-10, -5, -5,-10,-10,-20,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -10,  0,  5,  5,  5,  5,  0,-10,
      -5,  0,  5,  5,  5,  5,  0, -5,
       0,  0,  5,  5,  5,  5,  0, -5,
     -10,  5,  5,  5,  5,  5,  0,-10,
     -10,  0,  5,  0,  0,  0,  0,-10,
     -20,-10,-10, -5, -5,-10,-10,-20 },
    { -30,-40,-40,-50,-50,-40,-40,-30,
     -30,-40,-40,-50,-50,-40,-40,-30,
     -30,-40,-40,-50,-50,-40,-40,-30,
     -30,-40,-40,-50,-50,-40,-40,-30,
     -20,-30,-30,-40,-40,-30,-30,-20,
     -10,-20,-20,-20,-20,-20,-20,-10,
      20, 20,  0,  0,  0,  0, 20, 20,
      20, 30, 10,  0,  0, 10, 30, 20 }
};

constexpr int PST_EG[7][64] = {
    { 0 },
    {  0,  0,  0,  0,  0,  0,  0,  0,
      60, 60, 60, 60, 60, 60, 60, 60,
      30, 30, 30, 30, 30, 30, 30, 30,
      15, 15, 15, 15, 15, 15, 15, 15,
       5,  5,  5,  5,  5,  5,  5,  5,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0 },
    { -20,-10,-10,-10,-10,-10,-10,-20,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -10,  0,  5, 10, 10,  5,  0,-10,
     -10,  5,  5, 10, 10,  5,  5,-10,
     -10,  0, 10, 10, 10, 10,  0,-10,
     -10, 10, 10, 10, 10, 10, 10,-10,
     -10,  5,  0,  0,  0,  0,  5,-10,
     -20,-10,-10,-10,-10,-10,-10,-20 },
    { -50,-40,-30,-30,-30,-30,-40,-50,
     -40,-20,  0,  0,  0,  0,-20,-40,
     -30,  0, 10, 15, 15, 10,  0,-30,
     -30,  5, 15, 20, 20, 15,  5,-30,
     -30,  0, 15, 20, 20, 15,  0,-30,
     -30,  5, 10, 15, 15, 10,  5,-30,
     -40,-20,  0,  5,  5,  0,-20,-40,
     -50,-40,-30,-30,-30,-30,-40,-50 },
    {   0,  0,  0,  0,  0,  0,  0,  0,
      10, 10, 10, 10, 10, 10, 10, 10,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0,
       0,  0,  0,  0,  0,  0,  0,  0 },
    { -20,-10,-10, -5, -5,-10,-10,-20,
     -10,  0,  0,  0,  0,  0,  0,-10,
     -10,  0,  5,  5,  5,  5,  0,-10,
      -5,  0,  5,  5,  5,  5,  0, -5,
       0,  0,  5,  5,  5,  5,  0, -5,
     -10,  5,  5,  5,  5,  5,  0,-10,
     -10,  0,  5,  0,  0,  0,  0,-10,
     -20,-10,-10, -5, -5,-10,-10,-20 },
    { -50,-40,-30,-20,-20,-30,-40,-50,
     -30,-20,-10,  0,  0,-10,-20,-30,
     -30,-10, 20, 30, 30, 20,-10,-30,
     -30,-10, 30, 40, 40, 30,-10,-30,
     -30,-10, 30, 40, 40, 30,-10,-30,
     -30,-10, 20, 30, 30, 20,-10,-30,
     -30,-30,  0,  0,  0,  0,-30,-30,
     -50,-30,-30,-30,-30,-30,-30,-50 }
};

// Tapered evaluation: material + piece-square tables interpolated between the middlegame and the
// endgame by the remaining material (phase = knights + bishops + 2*rooks + 4*queens, clamped to
// 24), plus pawn structure (doubled, isolated, passed pawns), the bishop pair, a pawn shield for a
// king still on its back ranks, and a tempo bonus. Computed from board.mailbox only: no move
// generation and no terminal detection (the search checks `legal_moves == 0` at every node).
int EndgameEvalV10::evaluate(Board& board) {
    int middlegame = 0;
    int endgame = 0;
    int phase = 0;
    int file_pawns[2][8] = {};
    int pawn_squares[2][8];
    int pawn_count[2] = {0, 0};
    int bishop_count[2] = {0, 0};
    int king_square[2] = {-1, -1};

    for (int square = 0; square < 64; square++) {
        int piece = board.mailbox[square];
        if ((piece & COLOR_MASK) == 0) continue;
        int type = piece & PIECE_MASK;
        bool white = (piece & COLOR_MASK) == WHITE;
        int colour = white ? 0 : 1;
        int table_square = white ? square : (square ^ 56);
        int sign = white ? 1 : -1;
        int value = get_piece_value(piece);
        middlegame += sign * (value + PST_MG[type][table_square]);
        endgame += sign * (value + PST_EG[type][table_square]);

        if (type == QUEEN) phase += 4;
        else if (type == ROOK) phase += 2;
        else if (type == BISHOP || type == KNIGHT) phase += 1;

        if (type == PAWN) {
            file_pawns[colour][square % 8]++;
            if (pawn_count[colour] < 8) pawn_squares[colour][pawn_count[colour]++] = square;
        } else if (type == BISHOP) {
            bishop_count[colour]++;
        } else if (type == KING) {
            king_square[colour] = square;
        }
    }
    if (phase > 24) phase = 24;

    // Pawn structure, bishop pair and king shelter, accumulated from White's perspective.
    int structure = 0;
    static const int passed_bonus[8] = { 0, 5, 10, 20, 35, 55, 85, 120 };
    for (int colour = 0; colour < 2; colour++) {
        bool white = (colour == 0);
        int sign = white ? 1 : -1;
        int score = 0;
        for (int file = 0; file < 8; file++) {
            if (file_pawns[colour][file] > 1) score -= 12 * (file_pawns[colour][file] - 1);
        }
        for (int i = 0; i < pawn_count[colour]; i++) {
            int square = pawn_squares[colour][i];
            int file = square % 8;
            int rank = square / 8;
            int left = (file > 0) ? file_pawns[colour][file - 1] : 0;
            int right = (file < 7) ? file_pawns[colour][file + 1] : 0;
            if (left == 0 && right == 0) score -= 15;   // isolated pawn
            bool passed = true;
            for (int j = 0; j < pawn_count[1 - colour]; j++) {
                int enemy = pawn_squares[1 - colour][j];
                int file_difference = (enemy % 8) - file;
                if (file_difference < -1 || file_difference > 1) continue;
                int enemy_rank = enemy / 8;
                bool ahead = white ? (enemy_rank < rank) : (enemy_rank > rank);
                if (ahead) {
                    passed = false;
                    break;
                }
            }
            if (passed) {
                int from_home = white ? (7 - rank) : rank;
                score += passed_bonus[from_home];
            }
        }
        if (bishop_count[colour] >= 2) score += 35;   // bishop pair
        int king = king_square[colour];
        if (king >= 0) {
            int king_file = king % 8;
            int king_rank = king / 8;
            bool near_home = white ? (king_rank >= 6) : (king_rank <= 1);
            if (near_home) {
                int shield = 0;
                for (int i = 0; i < pawn_count[colour]; i++) {
                    int square = pawn_squares[colour][i];
                    int file_difference = (square % 8) - king_file;
                    if (file_difference < -1 || file_difference > 1) continue;
                    int rank = square / 8;
                    int distance = white ? (king_rank - rank) : (rank - king_rank);
                    if (distance == 1 || distance == 2) shield++;
                }
                score += 10 * shield;
            }
        }
        structure += sign * score;
    }

    int total = middlegame * phase + endgame * (24 - phase);
    int evaluation = total / 24 + structure;
    evaluation += (board.turn == WHITE) ? 15 : -15;   // tempo for the side to move
    return evaluation;
}

// Quiescence search: only captures and promotions are searched, with a stand-pat option; quiet
// positions are scored by evaluate. Draws score 0, the depth is capped at 8 plies and the clock is
// checked at every node.
int EndgameEvalV10::quiesce(Board& board, int alpha, int beta, int ply, int isWhite,
                           int halfmove_clock, uint64_t hash, int qdepth) {
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::high_resolution_clock::now() - this->search_start_time).count();
    if (elapsed > this->think_time_ms) {
        this->think_timeout = true;
        return 0;
    }
    int eval = this->evaluate(board);
    int stand_pat = (isWhite == 1) ? eval : -eval;
    if (halfmove_clock >= 100) return 0;
    if (this->is_repetition_draw(hash)) return 0;
    if (stand_pat >= beta) return stand_pat;
    if (stand_pat > alpha) alpha = stand_pat;
    int best = stand_pat;
    if (qdepth >= 8) return best;

    array<Move, 255> moves = board.get_legal_moves(board.turn);
    array<OrderedMove, 255> ordered;
    int count = 0;
    for (int i = 0; i < 255; i++) {
        Move move = moves[i];
        if (move.moved_piece == EMPTY) break;
        bool promotion = (move.flag & Move::Flag::promote) == Move::Flag::promote;
        if (move.captured_piece == EMPTY && !promotion) continue;
        ordered[count].index = i;
        ordered[count].move = move;
        ordered[count].order = this->order_score(move, ply);
        count++;
    }
    std::stable_sort(ordered.begin(), ordered.begin() + count,
                     [](const OrderedMove& a, const OrderedMove& b) { return a.order > b.order; });

    for (int i = 0; i < count; i++) {
        const Move move = ordered[i].move;
        bool pawn_move = ((move.moved_piece & PIECE_MASK) == PAWN) ||
                         ((move.flag & Move::Flag::promote) == Move::Flag::promote);
        bool capture = (move.captured_piece != EMPTY);
        int child_clock = (pawn_move || capture) ? 0 : halfmove_clock + 1;
        board.move_piece(move);
        const uint64_t child_hash = board.get_hash();
        this->repetition[child_hash]++;
        this->search_counts[child_hash]++;
        int score = -this->quiesce(board, -beta, -alpha, ply + 1, -isWhite, child_clock, child_hash,
                                   qdepth + 1);
        this->repetition[child_hash]--;
        this->search_counts[child_hash]--;
        board.undo_move(move);
        if (this->think_timeout) return 0;
        if (score > best) best = score;
        if (score > alpha) alpha = score;
        if (alpha >= beta) break;
    }
    return best;
}
