/*
 * engine.c - qnx-uci-bench target agent.
 *
 * A small, self-contained UCI chess engine written in C99/POSIX. It is the
 * deterministic CPU workload for the qnx-uci-bench determinism study: a
 * fixed search over a fixed position always explores the exact same tree,
 * so any latency variation measured by the host bench tool is scheduling
 * noise from the OS, not from the workload.
 *
 * Design (an original C implementation following the architecture of the
 * author's long-running Python UCI engine):
 *   - 0x88 board representation, signed piece codes (white +, black -)
 *   - legal move generation with castling, en passant, promotions
 *   - negamax search with alpha-beta pruning and quiescence search
 *   - transposition table (Zobrist hashing), MVV-LVA + killer ordering
 *   - material + piece-square-table evaluation, bishop-pair bonus
 *   - per-search timing instrumentation via CLOCK_MONOTONIC, plus
 *     ClockCycles() cycle counts when built for QNX (__QNXNTO__)
 *
 * UCI commands: uci, isready, ucinewgame, setoption, position, go, stop,
 * quit. Extra diagnostic commands: perft <depth>, eval.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>

#include "timing.h"

#ifdef __QNXNTO__
#include <pthread.h>
#include <sched.h>
#endif

/* ------------------------------------------------------------------ */
/* Board                                                               */
/* ------------------------------------------------------------------ */

/* Piece codes: magnitude = type, sign = colour (white +, black -). */
enum { EMPTY = 0, PAWN = 1, KNIGHT = 2, BISHOP = 3, ROOK = 4, QUEEN = 5, KING = 6 };

/* Castling rights bits. */
enum { CASTLE_WK = 1, CASTLE_WQ = 2, CASTLE_BK = 4, CASTLE_BQ = 8 };

/* 0x88 square: index = rank * 16 + file, rank 0 = rank 1 (White home).
 * A square is off-board iff (sq & 0x88) != 0. */
static int board[128];
static int side_to_move;          /* +1 white, -1 black */
static int castling;              /* CASTLE_* bitmask */
static int ep_square;             /* 0x88 index or -1 */
static int halfmove_clock;
static int fullmove_number;

static int king_square(int colour_sign)
{
    int want = KING * colour_sign;
    int sq;
    for (sq = 0; sq < 128; sq++) {
        if (sq & 0x88) continue;
        if (board[sq] == want) return sq;
    }
    return -1;
}

/* Is `sq` attacked by the colour `by_sign` (+1 white / -1 black)? */
static int is_attacked(int sq, int by_sign)
{
    static const int knight_off[8] = { -33, -31, -18, -14, 14, 18, 31, 33 };
    static const int king_off[8]   = { -17, -16, -15, -1, 1, 15, 16, 17 };
    static const int bishop_off[4] = { -17, -15, 15, 17 };
    static const int rook_off[4]   = { -16, -1, 1, 16 };
    int i, t, p;

    /* Pawns: a white pawn on X attacks X+15 and X+17, so `sq` is attacked
     * by a white pawn sitting on sq-15 / sq-17 (mirrored for black). */
    if (by_sign > 0) {
        t = sq - 15; if (!(t & 0x88) && board[t] == PAWN) return 1;
        t = sq - 17; if (!(t & 0x88) && board[t] == PAWN) return 1;
    } else {
        t = sq + 15; if (!(t & 0x88) && board[t] == -PAWN) return 1;
        t = sq + 17; if (!(t & 0x88) && board[t] == -PAWN) return 1;
    }
    for (i = 0; i < 8; i++) {
        t = sq + knight_off[i];
        if (!(t & 0x88) && board[t] == KNIGHT * by_sign) return 1;
        t = sq + king_off[i];
        if (!(t & 0x88) && board[t] == KING * by_sign) return 1;
    }
    for (i = 0; i < 4; i++) {
        t = sq + bishop_off[i];
        while (!(t & 0x88)) {
            p = board[t];
            if (p) {
                if (p == BISHOP * by_sign || p == QUEEN * by_sign) return 1;
                break;
            }
            t += bishop_off[i];
        }
        t = sq + rook_off[i];
        while (!(t & 0x88)) {
            p = board[t];
            if (p) {
                if (p == ROOK * by_sign || p == QUEEN * by_sign) return 1;
                break;
            }
            t += rook_off[i];
        }
    }
    return 0;
}

static int in_check(int colour_sign)
{
    return is_attacked(king_square(colour_sign), -colour_sign);
}

/* ------------------------------------------------------------------ */
/* Moves: from | to<<7 | promo<<14  (promo = piece type, 0 = none)     */
/* ------------------------------------------------------------------ */

#define MOVE_FROM(m)  ((m) & 127)
#define MOVE_TO(m)    (((m) >> 7) & 127)
#define MOVE_PROMO(m) ((m) >> 14)
#define MAKE_MOVE(f, t, pr) ((f) | ((t) << 7) | ((pr) << 14))

typedef struct {
    int move;
    int captured;
    int castling;
    int ep_square;
    int halfmove_clock;
    int ep_cap_sq;                /* square of pawn taken en passant, or -1 */
} Undo;

static int ply_count;             /* halfmoves played from the root */

static void make_move(int m, Undo *u)
{
    int from = MOVE_FROM(m), to = MOVE_TO(m), promo = MOVE_PROMO(m);
    int piece = board[from];

    u->move = m;
    u->captured = board[to];
    u->castling = castling;
    u->ep_square = ep_square;
    u->halfmove_clock = halfmove_clock;
    u->ep_cap_sq = -1;

    /* En passant capture: pawn lands on the empty ep square diagonally. */
    if (abs(piece) == PAWN && to == ep_square && board[to] == EMPTY &&
        (from & 7) != (to & 7)) {
        int cap_sq = (piece > 0) ? to - 16 : to + 16;
        u->captured = board[cap_sq];
        u->ep_cap_sq = cap_sq;
        board[cap_sq] = EMPTY;
    }

    board[to] = promo ? promo * (piece > 0 ? 1 : -1) : piece;
    board[from] = EMPTY;

    /* Castling: king moves two files; drag the rook along. */
    if (abs(piece) == KING && abs(to - from) == 2) {
        if (to > from) { board[from + 1] = board[from + 3]; board[from + 3] = EMPTY; }
        else           { board[from - 1] = board[from - 4]; board[from - 4] = EMPTY; }
    }

    /* Update castling rights. */
    if (abs(piece) == KING) castling &= (piece > 0) ? ~(CASTLE_WK | CASTLE_WQ)
                                                    : ~(CASTLE_BK | CASTLE_BQ);
    if (from == 0   || to == 0)   castling &= ~CASTLE_WQ;   /* a1 */
    if (from == 7   || to == 7)   castling &= ~CASTLE_WK;   /* h1 */
    if (from == 112 || to == 112) castling &= ~CASTLE_BQ;   /* a8 */
    if (from == 119 || to == 119) castling &= ~CASTLE_BK;   /* h8 */

    /* New en-passant square after a double pawn push. */
    ep_square = -1;
    if (abs(piece) == PAWN && abs(to - from) == 32)
        ep_square = (from + to) / 2;

    halfmove_clock = (abs(piece) == PAWN || u->captured) ? 0 : halfmove_clock + 1;
    side_to_move = -side_to_move;
    ply_count++;
}

static void unmake_move(const Undo *u)
{
    int m = u->move;
    int from = MOVE_FROM(m), to = MOVE_TO(m), promo = MOVE_PROMO(m);
    int piece = board[to];

    side_to_move = -side_to_move;
    ply_count--;

    if (promo) piece = PAWN * side_to_move;
    board[from] = piece;
    board[to] = EMPTY;

    if (abs(piece) == KING && abs(to - from) == 2) {
        if (to > from) { board[from + 3] = board[from + 1]; board[from + 1] = EMPTY; }
        else           { board[from - 4] = board[from - 1]; board[from - 1] = EMPTY; }
    }

    if (u->ep_cap_sq >= 0) {
        /* En passant: the taken pawn sat beside the landing square. */
        board[u->ep_cap_sq] = u->captured;
    } else {
        board[to] = u->captured;
    }

    castling = u->castling;
    ep_square = u->ep_square;
    halfmove_clock = u->halfmove_clock;
}

/* ------------------------------------------------------------------ */
/* Move generation (pseudo-legal; legality filtered by caller)         */
/* ------------------------------------------------------------------ */

typedef struct { int moves[256]; int count; } MoveList;

static void gen_pseudo(MoveList *ml)
{
    static const int knight_off[8] = { -33, -31, -18, -14, 14, 18, 31, 33 };
    static const int king_off[8]   = { -17, -16, -15, -1, 1, 15, 16, 17 };
    static const int bishop_off[4] = { -17, -15, 15, 17 };
    static const int rook_off[4]   = { -16, -1, 1, 16 };
    static const int queen_off[8]  = { -17, -16, -15, -1, 1, 15, 16, 17 };
    int us = side_to_move;
    int sq, i;

    ml->count = 0;
    for (sq = 0; sq < 128; sq++) {
        int p, type, fwd, start_rank, promo_rank;
        if (sq & 0x88) continue;
        p = board[sq];
        if (!p || (p > 0) != (us > 0)) continue;
        type = abs(p);
        fwd = (us > 0) ? 16 : -16;
        start_rank = (us > 0) ? 1 : 6;   /* rank index of pawn home row */
        promo_rank = (us > 0) ? 6 : 1;   /* rank index before promotion */

        if (type == PAWN) {
            int rank = sq >> 4;
            int one = sq + fwd;
            if (!(one & 0x88) && board[one] == EMPTY) {
                if (rank == promo_rank) {
                    ml->moves[ml->count++] = MAKE_MOVE(sq, one, QUEEN);
                    ml->moves[ml->count++] = MAKE_MOVE(sq, one, ROOK);
                    ml->moves[ml->count++] = MAKE_MOVE(sq, one, BISHOP);
                    ml->moves[ml->count++] = MAKE_MOVE(sq, one, KNIGHT);
                } else {
                    ml->moves[ml->count++] = MAKE_MOVE(sq, one, 0);
                    if (rank == start_rank && board[sq + 2 * fwd] == EMPTY)
                        ml->moves[ml->count++] = MAKE_MOVE(sq, sq + 2 * fwd, 0);
                }
            }
            for (i = -1; i <= 1; i += 2) {
                int t = sq + fwd + i;
                if (t & 0x88) continue;
                if (board[t] && (board[t] > 0) != (us > 0)) {
                    if (rank == promo_rank) {
                        ml->moves[ml->count++] = MAKE_MOVE(sq, t, QUEEN);
                        ml->moves[ml->count++] = MAKE_MOVE(sq, t, ROOK);
                        ml->moves[ml->count++] = MAKE_MOVE(sq, t, BISHOP);
                        ml->moves[ml->count++] = MAKE_MOVE(sq, t, KNIGHT);
                    } else {
                        ml->moves[ml->count++] = MAKE_MOVE(sq, t, 0);
                    }
                } else if (t == ep_square) {
                    ml->moves[ml->count++] = MAKE_MOVE(sq, t, 0);
                }
            }
        } else if (type == KNIGHT || type == KING) {
            const int *offs = (type == KNIGHT) ? knight_off : king_off;
            for (i = 0; i < 8; i++) {
                int t = sq + offs[i];
                if (t & 0x88) continue;
                if (!board[t] || (board[t] > 0) != (us > 0))
                    ml->moves[ml->count++] = MAKE_MOVE(sq, t, 0);
            }
            if (type == KING) {
                /* Castling, fully checked here (squares empty + unattacked). */
                if (us > 0 && sq == 4) {
                    if ((castling & CASTLE_WK) && board[7] == ROOK &&
                        !board[5] && !board[6] &&
                        !is_attacked(4, -1) && !is_attacked(5, -1) &&
                        !is_attacked(6, -1))
                        ml->moves[ml->count++] = MAKE_MOVE(4, 6, 0);
                    if ((castling & CASTLE_WQ) && board[0] == ROOK &&
                        !board[3] && !board[2] && !board[1] &&
                        !is_attacked(4, -1) && !is_attacked(3, -1) &&
                        !is_attacked(2, -1))
                        ml->moves[ml->count++] = MAKE_MOVE(4, 2, 0);
                } else if (us < 0 && sq == 116) {
                    if ((castling & CASTLE_BK) && board[119] == -ROOK &&
                        !board[117] && !board[118] &&
                        !is_attacked(116, 1) && !is_attacked(117, 1) &&
                        !is_attacked(118, 1))
                        ml->moves[ml->count++] = MAKE_MOVE(116, 118, 0);
                    if ((castling & CASTLE_BQ) && board[112] == -ROOK &&
                        !board[115] && !board[114] && !board[113] &&
                        !is_attacked(116, 1) && !is_attacked(115, 1) &&
                        !is_attacked(114, 1))
                        ml->moves[ml->count++] = MAKE_MOVE(116, 114, 0);
                }
            }
        } else {
            const int *offs; int n_off;
            if (type == BISHOP)      { offs = bishop_off; n_off = 4; }
            else if (type == ROOK)   { offs = rook_off;   n_off = 4; }
            else                     { offs = queen_off;  n_off = 8; }
            for (i = 0; i < n_off; i++) {
                int t = sq + offs[i];
                while (!(t & 0x88)) {
                    if (board[t]) {
                        if ((board[t] > 0) != (us > 0))
                            ml->moves[ml->count++] = MAKE_MOVE(sq, t, 0);
                        break;
                    }
                    ml->moves[ml->count++] = MAKE_MOVE(sq, t, 0);
                    t += offs[i];
                }
            }
        }
    }
}

/* Generate only legal moves: pseudo-legal filtered by own-king safety. */
static void gen_legal(MoveList *ml)
{
    MoveList pseudo;
    int i, n = 0;
    gen_pseudo(&pseudo);
    for (i = 0; i < pseudo.count; i++) {
        Undo u;
        int mover = side_to_move;
        make_move(pseudo.moves[i], &u);
        if (!in_check(mover)) ml->moves[n++] = pseudo.moves[i];
        unmake_move(&u);
    }
    ml->count = n;
}

/* ------------------------------------------------------------------ */
/* Zobrist hashing + transposition table                               */
/* ------------------------------------------------------------------ */

static uint64_t zob_piece[12][128];
static uint64_t zob_side;
static uint64_t zob_castle[16];
static uint64_t zob_ep[8];
static uint64_t rng_state = 0x9E3779B97F4A7C15ull;

static uint64_t rng_next(void)
{
    uint64_t z = (rng_state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static void zobrist_init(void)
{
    int i, j;
    for (i = 0; i < 12; i++)
        for (j = 0; j < 128; j++)
            zob_piece[i][j] = rng_next();
    zob_side = rng_next();
    for (i = 0; i < 16; i++) zob_castle[i] = rng_next();
    for (i = 0; i < 8; i++) zob_ep[i] = rng_next();
}

static uint64_t position_key(void)
{
    uint64_t key = 0;
    int sq;
    for (sq = 0; sq < 128; sq++) {
        int p = board[sq];
        if (p) key ^= zob_piece[p > 0 ? p - 1 : -p + 5][sq];
    }
    if (side_to_move < 0) key ^= zob_side;
    key ^= zob_castle[castling];
    if (ep_square >= 0) key ^= zob_ep[ep_square & 7];
    return key;
}

#define TT_SIZE (1 << 16)
enum { TT_EXACT = 0, TT_LOWER = 1, TT_UPPER = 2 };
typedef struct { uint64_t key; int depth; int score; int flag; int move; } TTEntry;
static TTEntry tt[TT_SIZE];

#define MATE_SCORE 100000
#define INF_SCORE  1000000

/* Mate scores are stored ply-relative in the TT. */
static int score_to_tt(int score, int ply)
{
    if (score > MATE_SCORE - 1000) return score + ply;
    if (score < -MATE_SCORE + 1000) return score - ply;
    return score;
}
static int score_from_tt(int score, int ply)
{
    if (score > MATE_SCORE - 1000) return score - ply;
    if (score < -MATE_SCORE + 1000) return score + ply;
    return score;
}

/* ------------------------------------------------------------------ */
/* Evaluation: material + piece-square tables (White perspective,      */
/* tables written rank 8 first, files a-h). Returned from the side to  */
/* move's perspective.                                                */
/* ------------------------------------------------------------------ */

static const int PIECE_VALUE[7] = { 0, 100, 320, 330, 500, 900, 20000 };

static const int PST_PAWN[64] = {
     0,  0,  0,  0,  0,  0,  0,  0,
    50, 50, 50, 50, 50, 50, 50, 50,
    10, 10, 20, 30, 30, 20, 10, 10,
     5,  5, 10, 25, 25, 10,  5,  5,
     0,  0,  0, 20, 20,  0,  0,  0,
     5, -5,-10,  0,  0,-10, -5,  5,
     5, 10, 10,-20,-20, 10, 10,  5,
     0,  0,  0,  0,  0,  0,  0,  0
};
static const int PST_KNIGHT[64] = {
    -50,-40,-30,-30,-30,-30,-40,-50,
    -40,-20,  0,  0,  0,  0,-20,-40,
    -30,  0, 10, 15, 15, 10,  0,-30,
    -30,  5, 15, 20, 20, 15,  5,-30,
    -30,  0, 15, 20, 20, 15,  0,-30,
    -30,  5, 10, 15, 15, 10,  5,-30,
    -40,-20,  0,  5,  5,  0,-20,-40,
    -50,-40,-30,-30,-30,-30,-40,-50
};
static const int PST_BISHOP[64] = {
    -20,-10,-10,-10,-10,-10,-10,-20,
    -10,  0,  0,  0,  0,  0,  0,-10,
    -10,  0,  5, 10, 10,  5,  0,-10,
    -10,  5,  5, 10, 10,  5,  5,-10,
    -10,  0, 10, 10, 10, 10,  0,-10,
    -10, 10, 10, 10, 10, 10, 10,-10,
    -10,  5,  0,  0,  0,  0,  5,-10,
     0,  0,  0,  0,  0,  0,  0,  0
};
static const int PST_ROOK[64] = {
     0,  0,  0,  0,  0,  0,  0,  0,
     5, 10, 10, 10, 10, 10, 10,  5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
    -5,  0,  0,  0,  0,  0,  0, -5,
     0,  0,  0,  5,  5,  0,  0,  0
};
static const int PST_QUEEN[64] = {
    -20,-10,-10, -5, -5,-10,-10,-20,
    -10,  0,  0,  0,  0,  0,  0,-10,
    -10,  0,  5,  5,  5,  5,  0,-10,
     -5,  0,  5,  5,  5,  5,  0, -5,
      0,  0,  5,  5,  5,  5,  0, -5,
    -10,  5,  5,  5,  5,  5,  0,-10,
    -10,  0,  5,  0,  0,  0,  0,-10,
    -20,-10,-10, -5, -5,-10,-10,-20
};
static const int PST_KING[64] = {
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -20,-30,-30,-40,-40,-30,-30,-20,
    -10,-20,-20,-20,-20,-20,-20,-10,
     20, 20,  0,  0,  0,  0, 20, 20,
     20, 30, 10,  0,  0, 10, 30, 20
};

static const int *PST[7] = {
    NULL, PST_PAWN, PST_KNIGHT, PST_BISHOP, PST_ROOK, PST_QUEEN, PST_KING
};

/* PST index for a 0x88 square: tables are rank-8-first for White.
 * For Black the board is mirrored vertically (sq ^ 0x70 flips rank). */
static int pst_value(int piece_type, int sq, int colour_sign)
{
    int idx_sq = (colour_sign > 0) ? (sq ^ 0x70) : sq;
    int idx = (idx_sq >> 4) * 8 + (idx_sq & 7);
    return PST[piece_type][idx];
}

static int evaluate(void)
{
    int score = 0, bishops_w = 0, bishops_b = 0, sq;
    for (sq = 0; sq < 128; sq++) {
        int p, type, v;
        if (sq & 0x88) continue;
        p = board[sq];
        if (!p) continue;
        type = abs(p);
        v = PIECE_VALUE[type] + pst_value(type, sq, p > 0 ? 1 : -1);
        score += (p > 0) ? v : -v;
        if (type == BISHOP) { if (p > 0) bishops_w++; else bishops_b++; }
    }
    if (bishops_w >= 2) score += 30;   /* bishop-pair bonus, as in the */
    if (bishops_b >= 2) score -= 30;   /* author's Python engine design */
    return score * side_to_move;
}

/* ------------------------------------------------------------------ */
/* Search                                                              */
/* ------------------------------------------------------------------ */

static uint64_t nodes_searched;
static uint64_t node_limit;        /* 0 = no node limit */
static uint64_t deadline_ns;       /* 0 = no time limit */
static int stop_requested;
static int killers[128][2];        /* two killer moves per ply */

static int time_up(void)
{
    if (stop_requested) return 1;
    if (node_limit && nodes_searched >= node_limit) return 1;
    if (deadline_ns && (nodes_searched & 2047) == 0 &&
        qub_now_ns() >= deadline_ns) return 1;
    return 0;
}

/* Order moves in place: TT move first, then captures by MVV-LVA,
 * then killers, then the rest. Simple selection passes are fine at
 * this engine's size. */
static void order_moves(MoveList *ml, int tt_move, int ply)
{
    int scores[256];
    int i, j;
    for (i = 0; i < ml->count; i++) {
        int m = ml->moves[i];
        int victim = board[MOVE_TO(m)];
        int s = 0;
        if (m == tt_move) s = 3000000;
        else if (victim) s = 1000000 + PIECE_VALUE[abs(victim)] * 16
                                 - PIECE_VALUE[abs(board[MOVE_FROM(m)])];
        else if (MOVE_PROMO(m)) s = 900000 + PIECE_VALUE[MOVE_PROMO(m)];
        else if (ply < 128 && m == killers[ply][0]) s = 800000;
        else if (ply < 128 && m == killers[ply][1]) s = 700000;
        scores[i] = s;
    }
    for (i = 0; i < ml->count; i++) {
        int best = i;
        for (j = i + 1; j < ml->count; j++)
            if (scores[j] > scores[best]) best = j;
        if (best != i) {
            int tm = ml->moves[i]; ml->moves[i] = ml->moves[best]; ml->moves[best] = tm;
            int ts = scores[i]; scores[i] = scores[best]; scores[best] = ts;
        }
    }
}

static int quiescence(int alpha, int beta, int ply)
{
    MoveList ml;
    int stand_pat, i;

    nodes_searched++;
    if (time_up()) return evaluate();

    stand_pat = evaluate();
    if (stand_pat >= beta) return beta;
    if (stand_pat > alpha) alpha = stand_pat;
    if (ply >= 64) return alpha;

    gen_legal(&ml);
    if (ml.count == 0)
        return in_check(side_to_move) ? -MATE_SCORE + ply : alpha;

    order_moves(&ml, 0, ply);
    for (i = 0; i < ml.count; i++) {
        int m = ml.moves[i];
        Undo u;
        int score;
        /* Captures and promotions only. */
        if (!board[MOVE_TO(m)] && !MOVE_PROMO(m)) continue;
        make_move(m, &u);
        score = -quiescence(-beta, -alpha, ply + 1);
        unmake_move(&u);
        if (time_up()) return alpha;
        if (score >= beta) return beta;
        if (score > alpha) alpha = score;
    }
    return alpha;
}

static int negamax(int depth, int alpha, int beta, int ply)
{
    MoveList ml;
    TTEntry *tte;
    uint64_t key = 0;
    int tt_move = 0, alpha_orig = alpha, best_move = 0, i;

    if (depth <= 0) return quiescence(alpha, beta, ply);

    nodes_searched++;
    if (time_up()) return evaluate();
    if (ply >= 120) return evaluate();
    if (halfmove_clock >= 100) return 0;

    key = position_key();
    tte = &tt[key & (TT_SIZE - 1)];
    if (tte->key == key && ply > 0) {
        tt_move = tte->move;
        if (tte->depth >= depth) {
            int s = score_from_tt(tte->score, ply);
            if (tte->flag == TT_EXACT) return s;
            if (tte->flag == TT_LOWER && s >= beta) return s;
            if (tte->flag == TT_UPPER && s <= alpha) return s;
        }
    }

    gen_legal(&ml);
    if (ml.count == 0)
        return in_check(side_to_move) ? -MATE_SCORE + ply : 0;

    order_moves(&ml, tt_move, ply);
    for (i = 0; i < ml.count; i++) {
        int m = ml.moves[i];
        Undo u;
        int score;
        make_move(m, &u);
        score = -negamax(depth - 1, -beta, -alpha, ply + 1);
        unmake_move(&u);
        if (time_up()) return alpha;
        if (score >= beta) {
            if (!board[MOVE_TO(m)] && !MOVE_PROMO(m) && ply < 128) {
                if (killers[ply][0] != m) {
                    killers[ply][1] = killers[ply][0];
                    killers[ply][0] = m;
                }
            }
            tte->key = key; tte->depth = depth;
            tte->score = score_to_tt(beta, ply);
            tte->flag = TT_LOWER; tte->move = m;
            return beta;
        }
        if (score > alpha) { alpha = score; best_move = m; }
    }

    tte->key = key; tte->depth = depth;
    tte->score = score_to_tt(alpha, ply);
    tte->flag = (alpha <= alpha_orig) ? TT_UPPER : TT_EXACT;
    tte->move = best_move;
    return alpha;
}

/* ------------------------------------------------------------------ */
/* Perft (move-generation verification)                                */
/* ------------------------------------------------------------------ */

static uint64_t perft(int depth)
{
    MoveList ml;
    uint64_t total = 0;
    int i;
    if (depth == 0) return 1;
    gen_legal(&ml);
    if (depth == 1) return (uint64_t)ml.count;
    for (i = 0; i < ml.count; i++) {
        Undo u;
        make_move(ml.moves[i], &u);
        total += perft(depth - 1);
        unmake_move(&u);
    }
    return total;
}

/* ------------------------------------------------------------------ */
/* FEN + move strings                                                  */
/* ------------------------------------------------------------------ */

static const char *START_FEN =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

static void set_fen(const char *fen)
{
    int rank = 7, file = 0;   /* FEN starts at rank 8 (= index 7), file a */
    const char *p = fen;
    memset(board, 0, sizeof(board));
    castling = 0; ep_square = -1; halfmove_clock = 0; fullmove_number = 1;
    ply_count = 0;

    while (*p && *p != ' ') {
        char c = *p++;
        if (c == '/') { rank--; file = 0; continue; }
        if (isdigit((unsigned char)c)) { file += c - '0'; continue; }
        {
            int type = 0, sign = isupper((unsigned char)c) ? 1 : -1;
            switch (tolower((unsigned char)c)) {
                case 'p': type = PAWN; break;
                case 'n': type = KNIGHT; break;
                case 'b': type = BISHOP; break;
                case 'r': type = ROOK; break;
                case 'q': type = QUEEN; break;
                case 'k': type = KING; break;
            }
            board[rank * 16 + file] = type * sign;
            file++;
        }
    }
    while (*p == ' ') p++;
    side_to_move = (*p == 'b') ? -1 : 1;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    while (*p && *p != ' ') {
        switch (*p++) {
            case 'K': castling |= CASTLE_WK; break;
            case 'Q': castling |= CASTLE_WQ; break;
            case 'k': castling |= CASTLE_BK; break;
            case 'q': castling |= CASTLE_BQ; break;
        }
    }
    while (*p == ' ') p++;
    if (*p && *p != '-') {
        int file = p[0] - 'a';
        int rank = p[1] - '1';
        ep_square = rank * 16 + file;
        p += 2;
    }
    while (*p == ' ') p++;
    if (*p) halfmove_clock = atoi(p);
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    if (*p) fullmove_number = atoi(p);
}

static void move_to_string(int m, char *out)
{
    int from = MOVE_FROM(m), to = MOVE_TO(m), promo = MOVE_PROMO(m);
    out[0] = (char)('a' + (from & 7));
    out[1] = (char)('1' + (from >> 4));
    out[2] = (char)('a' + (to & 7));
    out[3] = (char)('1' + (to >> 4));
    if (promo) {
        out[4] = " pnbrqk"[promo];
        out[5] = 0;
    } else {
        out[4] = 0;
    }
}

/* Find the legal move matching a UCI string like "e2e4" / "e7e8q". */
static int parse_move(const char *s)
{
    MoveList ml;
    char buf[8];
    int i;
    gen_legal(&ml);
    for (i = 0; i < ml.count; i++) {
        move_to_string(ml.moves[i], buf);
        if (strcmp(buf, s) == 0) return ml.moves[i];
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Root search with instrumentation                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    int best_move;
    int score;
    int depth_reached;
    uint64_t nodes;
    uint64_t elapsed_ns;
    uint64_t cycles;          /* QNX only; 0 elsewhere */
} SearchResult;

static void run_search(int max_depth, uint64_t max_nodes, uint64_t movetime_ms,
                       SearchResult *res)
{
    MoveList ml;
    uint64_t t0 = qub_now_ns();
    uint64_t c0 = qub_now_cycles();
    int depth, i;

    memset(res, 0, sizeof(*res));
    gen_legal(&ml);
    if (ml.count == 0) { res->best_move = 0; return; }
    res->best_move = ml.moves[0];

    nodes_searched = 0;
    node_limit = max_nodes;
    deadline_ns = movetime_ms ? t0 + movetime_ms * 1000000ull : 0;
    stop_requested = 0;
    memset(killers, 0, sizeof(killers));
    if (max_depth <= 0 || max_depth > 64) max_depth = 64;

    for (depth = 1; depth <= max_depth; depth++) {
        int alpha = -INF_SCORE, best = -INF_SCORE, best_move = res->best_move;
        order_moves(&ml, res->best_move, 0);
        for (i = 0; i < ml.count; i++) {
            int m = ml.moves[i];
            Undo u;
            int score;
            make_move(m, &u);
            score = -negamax(depth - 1, -INF_SCORE, -alpha, 1);
            unmake_move(&u);
            if (time_up() && depth > 1) break;
            if (score > best) { best = score; best_move = m; }
            if (score > alpha) alpha = score;
        }
        if (time_up() && depth > 1) break;
        res->best_move = best_move;
        res->score = best;
        res->depth_reached = depth;
        if (time_up()) break;
    }

    res->nodes = nodes_searched;
    res->elapsed_ns = qub_now_ns() - t0;
    res->cycles = qub_now_cycles() - c0;
    deadline_ns = 0; node_limit = 0;
}

/* ------------------------------------------------------------------ */
/* Optional real-time scheduling (QNX evidence; no-op elsewhere)       */
/* ------------------------------------------------------------------ */

static void apply_realtime_option(int enable)
{
#ifdef __QNXNTO__
    if (enable) {
        struct sched_param sp;
        sp.sched_priority = 20;
        /* SCHED_FIFO: run-to-completion scheduling class. On QNX this is
         * the classic way to remove pre-emption jitter from a worker. */
        if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0)
            printf("info string realtime: SCHED_FIFO priority 20 applied\n");
        else
            printf("info string realtime: SCHED_FIFO request denied\n");
    } else {
        struct sched_param sp;
        sp.sched_priority = 0;
        pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
        printf("info string realtime: SCHED_OTHER restored\n");
    }
    fflush(stdout);
#else
    (void)enable;
    printf("info string realtime: not supported on this build (QNX only)\n");
    fflush(stdout);
#endif
}

/* ------------------------------------------------------------------ */
/* UCI main loop                                                       */
/* ------------------------------------------------------------------ */

int main(void)
{
    char line[8192];

    zobrist_init();
    set_fen(START_FEN);
    setvbuf(stdout, NULL, _IOLBF, 0);

    while (fgets(line, sizeof(line), stdin)) {
        char *cmd = strtok(line, " \t\r\n");
        if (!cmd) continue;

        if (strcmp(cmd, "uci") == 0) {
            printf("id name qnx-uci-bench 1.0\n");
            printf("id author FITHRIYAH\n");
            printf("option name RealTime type check default false\n");
            printf("uciok\n");
        } else if (strcmp(cmd, "isready") == 0) {
            printf("readyok\n");
        } else if (strcmp(cmd, "ucinewgame") == 0) {
            memset(tt, 0, sizeof(tt));
        } else if (strcmp(cmd, "setoption") == 0) {
            /* setoption name RealTime value true|false */
            char *rest = strtok(NULL, "\r\n");
            if (rest && strstr(rest, "RealTime"))
                apply_realtime_option(strstr(rest, "true") != NULL);
        } else if (strcmp(cmd, "position") == 0) {
            char *tok = strtok(NULL, " \t\r\n");
            if (tok && strcmp(tok, "startpos") == 0) {
                set_fen(START_FEN);
                tok = strtok(NULL, " \t\r\n");
            } else if (tok && strcmp(tok, "fen") == 0) {
                char fen[256] = "";
                int n = 0;
                tok = strtok(NULL, " \t\r\n");
                while (tok && strcmp(tok, "moves") != 0 && n < 6) {
                    strcat(fen, tok);
                    strcat(fen, " ");
                    n++;
                    tok = strtok(NULL, " \t\r\n");
                }
                set_fen(fen);
            }
            if (tok && strcmp(tok, "moves") == 0) {
                while ((tok = strtok(NULL, " \t\r\n")) != NULL) {
                    int m = parse_move(tok);
                    if (m) { Undo u; make_move(m, &u); }
                }
            }
        } else if (strcmp(cmd, "go") == 0) {
            int depth = 64, have_depth = 0;
            uint64_t nodes = 0, movetime = 0;
            uint64_t wtime = 0, btime = 0, winc = 0, binc = 0;
            char *tok;
            SearchResult res;
            char mv[8];
            while ((tok = strtok(NULL, " \t\r\n")) != NULL) {
                if (strcmp(tok, "depth") == 0) {
                    tok = strtok(NULL, " \t\r\n");
                    if (tok) { depth = atoi(tok); have_depth = 1; }
                } else if (strcmp(tok, "nodes") == 0) {
                    tok = strtok(NULL, " \t\r\n");
                    if (tok) nodes = strtoull(tok, NULL, 10);
                } else if (strcmp(tok, "movetime") == 0) {
                    tok = strtok(NULL, " \t\r\n");
                    if (tok) movetime = strtoull(tok, NULL, 10);
                } else if (strcmp(tok, "wtime") == 0) {
                    tok = strtok(NULL, " \t\r\n");
                    if (tok) wtime = strtoull(tok, NULL, 10);
                } else if (strcmp(tok, "btime") == 0) {
                    tok = strtok(NULL, " \t\r\n");
                    if (tok) btime = strtoull(tok, NULL, 10);
                } else if (strcmp(tok, "winc") == 0) {
                    tok = strtok(NULL, " \t\r\n");
                    if (tok) winc = strtoull(tok, NULL, 10);
                } else if (strcmp(tok, "binc") == 0) {
                    tok = strtok(NULL, " \t\r\n");
                    if (tok) binc = strtoull(tok, NULL, 10);
                } else if (strcmp(tok, "infinite") == 0) {
                    /* Treated as a deep, unbounded search; `stop` is not
                     * polled asynchronously in this simple engine, so cap
                     * at depth 64 with no deadline. */
                }
            }
            if (!have_depth && !nodes && !movetime) {
                /* Clock-based go: spend 1/30 of the remaining time + inc. */
                uint64_t remain = (side_to_move > 0) ? wtime : btime;
                uint64_t inc = (side_to_move > 0) ? winc : binc;
                movetime = remain ? remain / 30 + inc / 2 : 1000;
                if (movetime < 1) movetime = 1;
            }
            run_search(depth, nodes, movetime, &res);
            printf("info depth %d score cp %d nodes %llu time %llu",
                   res.depth_reached, res.score,
                   (unsigned long long)res.nodes,
                   (unsigned long long)(res.elapsed_ns / 1000000ull));
            if (res.elapsed_ns > 0)
                printf(" nps %llu",
                       (unsigned long long)(res.nodes * 1000000000ull /
                                            res.elapsed_ns));
#ifdef __QNXNTO__
            printf(" cycles %llu cps %llu",
                   (unsigned long long)res.cycles,
                   (unsigned long long)qub_cycles_per_sec());
#endif
            printf("\n");
            if (res.best_move) {
                move_to_string(res.best_move, mv);
                printf("bestmove %s\n", mv);
            } else {
                printf("bestmove 0000\n");
            }
        } else if (strcmp(cmd, "perft") == 0) {
            char *tok = strtok(NULL, " \t\r\n");
            int depth = tok ? atoi(tok) : 3;
            uint64_t t0 = qub_now_ns();
            uint64_t n = perft(depth);
            uint64_t dt = qub_now_ns() - t0;
            printf("perft %d: %llu nodes in %llu ms\n", depth,
                   (unsigned long long)n,
                   (unsigned long long)(dt / 1000000ull));
        } else if (strcmp(cmd, "eval") == 0) {
            printf("eval: %d (side to move)\n", evaluate());
        } else if (strcmp(cmd, "stop") == 0) {
            stop_requested = 1;
        } else if (strcmp(cmd, "quit") == 0) {
            break;
        }
        fflush(stdout);
    }
    return 0;
}
