#define _POSIX_C_SOURCE 200809L

#include "tui.h"
#include "view.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static struct termios g_orig_termios;
static bool g_raw_active = false;

static void restore_terminal(void)
{
    if (g_raw_active) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
        /* Show cursor & leave alternate screen */
        const char *seq = "\033[?25h\033[?1049l";
        if (write(STDOUT_FILENO, seq, strlen(seq)) < 0) {
            /* ignore */
        }
        g_raw_active = false;
    }
}

static void handle_sig(int sig)
{
    (void)sig;
    restore_terminal();
    _exit(128 + sig);
}

static bool enable_raw_terminal(void)
{
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &g_orig_termios) == -1) {
        return false;
    }

    struct termios raw = g_orig_termios;
    raw.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_cflag |= (tcflag_t)(CS8);
    raw.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) == -1) {
        return false;
    }

    g_raw_active = true;
    atexit(restore_terminal);
    signal(SIGTERM, handle_sig);
    signal(SIGINT, handle_sig);

    /* Enter alternate screen & hide cursor */
    const char *seq = "\033[?1049h\033[?25l";
    if (write(STDOUT_FILENO, seq, strlen(seq)) < 0) {
        /* ignore */
    }
    return true;
}

static void get_term_size(int *rows, int *cols)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
        *rows = ws.ws_row;
        *cols = ws.ws_col;
    } else {
        *rows = 24;
        *cols = 80;
    }
}

enum KeyCode {
    KEY_NONE = 0,
    KEY_UP = 1000,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_PGUP,
    KEY_PGDN,
    KEY_HOME,
    KEY_END,
};

static int read_key(void)
{
    unsigned char c = 0;
    ssize_t n;
    while ((n = read(STDIN_FILENO, &c, 1)) != 1) {
        if (n == -1 && errno != EAGAIN && errno != EINTR) return 'q';
    }

    if (c == '\033') {
        /* Check if escape sequence follows quickly */
        struct termios poll_t = g_orig_termios;
        tcgetattr(STDIN_FILENO, &poll_t);
        struct termios nonblock = poll_t;
        nonblock.c_cc[VMIN] = 0;
        nonblock.c_cc[VTIME] = 1; /* 100ms */
        tcsetattr(STDIN_FILENO, TCSANOW, &nonblock);

        unsigned char seq[4] = {0};
        ssize_t r1 = read(STDIN_FILENO, &seq[0], 1);
        ssize_t r2 = (r1 == 1) ? read(STDIN_FILENO, &seq[1], 1) : 0;

        if (r1 == 1 && r2 == 1 && (seq[0] == '[' || seq[0] == 'O')) {
            if (seq[1] >= '0' && seq[1] <= '9') {
                ssize_t r3 = read(STDIN_FILENO, &seq[2], 1);
                tcsetattr(STDIN_FILENO, TCSANOW, &poll_t);
                if (r3 == 1 && seq[2] == '~') {
                    switch (seq[1]) {
                    case '1': case '7': return KEY_HOME;
                    case '4': case '8': return KEY_END;
                    case '5': return KEY_PGUP;
                    case '6': return KEY_PGDN;
                    }
                }
                return KEY_NONE;
            }
            tcsetattr(STDIN_FILENO, TCSANOW, &poll_t);
            switch (seq[1]) {
            case 'A': return KEY_UP;
            case 'B': return KEY_DOWN;
            case 'C': return KEY_RIGHT;
            case 'D': return KEY_LEFT;
            case 'H': return KEY_HOME;
            case 'F': return KEY_END;
            }
            return KEY_NONE;
        }
        tcsetattr(STDIN_FILENO, TCSANOW, &poll_t);
        return 27; /* Plain Esc */
    }
    return (int)c;
}

/* Interactive single-line prompt at bottom row of terminal */
static bool prompt_line(int term_rows, const char *prompt, char *out_buf, size_t out_sz)
{
    size_t len = 0;
    out_buf[0] = '\0';

    /* Show cursor while typing */
    printf("\033[?25h");
    for (;;) {
        printf("\033[%d;1H\033[2K\033[1;36m%s\033[0m%s", term_rows, prompt, out_buf);
        fflush(stdout);

        int k = read_key();
        if (k == 27 || k == 3) { /* Esc or Ctrl-C cancels */
            printf("\033[?25l");
            out_buf[0] = '\0';
            return false;
        }
        if (k == '\r' || k == '\n') {
            printf("\033[?25l");
            return len > 0;
        }
        if (k == 127 || k == 8) { /* Backspace */
            if (len > 0) {
                len--;
                out_buf[len] = '\0';
            }
            continue;
        }
        if (k >= 32 && k < 127 && len + 1 < out_sz) {
            out_buf[len++] = (char)k;
            out_buf[len] = '\0';
        }
    }
}

static bool parse_base_height_input(const char *s, uint64_t *out_a, uint64_t *out_b)
{
    while (*s && isspace((unsigned char)*s)) s++;
    if (!isdigit((unsigned char)*s)) return false;
    char *end1 = NULL;
    unsigned long long a = strtoull(s, &end1, 10);
    const char *p = end1;
    while (*p && (isspace((unsigned char)*p) || *p == '^' || *p == ',')) p++;
    if (!isdigit((unsigned char)*p)) return false;
    char *end2 = NULL;
    unsigned long long b = strtoull(p, &end2, 10);
    *out_a = (uint64_t)a;
    *out_b = (uint64_t)b;
    return true;
}

typedef struct {
    bool in_tail_mode;
    uint64_t head_top;       /* 1-based top digit index when !in_tail_mode */
    uint64_t tail_top_dist;  /* Distance from end for top visible digit when in_tail_mode */
    bool show_stats;
    char search_pat[64];
    char status_msg[160];
} TuiState;

static void init_state_for_result(TuiState *st, const TetrationResult *res, size_t page_digits)
{
    if (res->mode == TET_MODE_TOWER_ASYMPTOTIC) {
        st->in_tail_mode = true;
        size_t d = page_digits < res->tail_len ? page_digits : res->tail_len;
        if (d == 0) d = 50;
        st->tail_top_dist = (uint64_t)d;
        st->head_top = 1;
    } else {
        st->in_tail_mode = false;
        st->head_top = 1;
        size_t d = page_digits < res->tail_len ? page_digits : res->tail_len;
        if (d == 0) d = 50;
        st->tail_top_dist = (uint64_t)d;
    }
}

static void jump_to_match(TuiState *st, TetrationResult *res, size_t cols, size_t page_digits, bool forward)
{
    if (!st->search_pat[0]) {
        snprintf(st->status_msg, sizeof(st->status_msg), "No active search pattern (press / to search).");
        return;
    }
    size_t plen = strlen(st->search_pat);

    if (!st->in_tail_mode) {
        const char *buf = (res->mode == TET_MODE_EXACT_FULL) ? res->full_digits : res->head_digits;
        size_t blen = (res->mode == TET_MODE_EXACT_FULL) ? res->full_len : res->head_len;
        if (!buf || blen < plen) {
            snprintf(st->status_msg, sizeof(st->status_msg), "Pattern \"%s\" not found.", st->search_pat);
            return;
        }

        if (forward) {
            size_t start = (size_t)st->head_top; /* 0-based index strictly after head_top-1 */
            for (size_t pass = 0; pass < 2; pass++) {
                size_t s0 = (pass == 0) ? start : 0;
                size_t s1 = (pass == 0) ? (blen - plen + 1) : (start < blen ? start : blen);
                for (size_t i = s0; i < s1 && i + plen <= blen; i++) {
                    if (memcmp(buf + i, st->search_pat, plen) == 0) {
                        st->head_top = ((uint64_t)i / cols) * cols + 1;
                        snprintf(st->status_msg, sizeof(st->status_msg),
                                 "Match \"%s\" at digit %zu%s",
                                 st->search_pat, i + 1, pass == 1 ? " (wrapped)" : "");
                        return;
                    }
                }
            }
        } else {
            size_t cur = (st->head_top > 1) ? (size_t)(st->head_top - 2) : 0;
            for (size_t pass = 0; pass < 2; pass++) {
                size_t hi = (pass == 0) ? cur : (blen - plen);
                if (pass == 0 && st->head_top <= 1) continue;
                for (size_t i = hi + 1; i-- > 0;) {
                    if (i + plen <= blen && memcmp(buf + i, st->search_pat, plen) == 0) {
                        st->head_top = ((uint64_t)i / cols) * cols + 1;
                        snprintf(st->status_msg, sizeof(st->status_msg),
                                 "Match \"%s\" at digit %zu%s",
                                 st->search_pat, i + 1, pass == 1 ? " (wrapped)" : "");
                        return;
                    }
                }
            }
        }
    } else {
        /* Search inside tail_digits */
        const char *buf = res->tail_digits;
        size_t blen = res->tail_len;
        if (!buf || blen < plen) {
            snprintf(st->status_msg, sizeof(st->status_msg), "Pattern \"%s\" not found in tail.", st->search_pat);
            return;
        }
        size_t cur_off = (st->tail_top_dist <= blen) ? (blen - (size_t)st->tail_top_dist) : 0;
        for (size_t step = 1; step <= blen; step++) {
            size_t idx = forward ? ((cur_off + step) % blen) : ((cur_off + blen - (step % blen)) % blen);
            if (idx + plen <= blen && memcmp(buf + idx, st->search_pat, plen) == 0) {
                uint64_t dist = (uint64_t)(blen - idx);
                if (dist < page_digits && blen >= page_digits) dist = page_digits;
                st->tail_top_dist = dist;
                snprintf(st->status_msg, sizeof(st->status_msg),
                         "Match \"%s\" at offset -%zu from end", st->search_pat, blen - idx);
                return;
            }
        }
    }

    snprintf(st->status_msg, sizeof(st->status_msg),
             "Pattern \"%s\" not found in active horizon.", st->search_pat);
}

int tui_run(TetrationResult *res, const TetConfig *cfg_in)
{
    if (!enable_raw_terminal()) {
        fprintf(stderr, "Error: interactive mode requires an interactive TTY.\n");
        return 1;
    }

    TetConfig cfg = cfg_in ? *cfg_in : tet_default_config();
    if (cfg.initial_head < 1000) cfg.initial_head = 1000;
    if (cfg.initial_tail < 1000) cfg.initial_tail = 1000;

    if (res->mode == TET_MODE_DUAL_HORIZON || res->mode == TET_MODE_ANALYTIC) {
        tet_ensure_head(res, 1000);
    }
    if (res->mode != TET_MODE_EXACT_FULL) {
        tet_ensure_tail(res, 1000);
    }

    TuiState st;
    memset(&st, 0, sizeof(st));
    st.show_stats = false;
    init_state_for_result(&st, res, 500);
    snprintf(st.status_msg, sizeof(st.status_msg),
             "Interactive Digit Explorer ready. Use arrows/jk to scroll, Tab to switch horizons, q to quit.");

    for (;;) {
        int term_rows = 24, term_cols = 80;
        get_term_size(&term_rows, &term_cols);

        /* Choose digits per row cleanly based on terminal width */
        size_t cols_per_row = 50;
        if (term_cols >= 136) cols_per_row = 100;
        else if (term_cols < 74) cols_per_row = 25;

        int reserved_rows = 10 + (st.show_stats ? 6 : 0);
        int grid_rows = term_rows - reserved_rows;
        if (grid_rows < 3) grid_rows = 3;
        size_t page_digits = (size_t)grid_rows * cols_per_row;

        /* Ensure horizon buffer covers current viewport */
        DigitSlice slice;
        memset(&slice, 0, sizeof(slice));
        if (!st.in_tail_mode) {
            uint64_t end_req = st.head_top + page_digits - 1;
            if (res->mode == TET_MODE_EXACT_FULL) {
                if (st.head_top > res->total_digits_u64) {
                    st.head_top = (res->total_digits_u64 > page_digits)
                                      ? (res->total_digits_u64 - page_digits + 1)
                                      : 1;
                }
                end_req = st.head_top + page_digits - 1;
                if (end_req > res->total_digits_u64) end_req = res->total_digits_u64;
            } else if (res->mode == TET_MODE_DUAL_HORIZON || res->mode == TET_MODE_ANALYTIC) {
                if (end_req > 20000) {
                    end_req = 20000;
                    if (st.head_top > end_req) st.head_top = end_req - cols_per_row + 1;
                }
                if (end_req > res->head_len) {
                    printf("\033[%d;1H\033[2K\033[1;33mExpanding leading precision to %" PRIu64 " digits...\033[0m",
                           term_rows - 1, end_req + 500);
                    fflush(stdout);
                    tet_ensure_head(res, (size_t)(end_req + 500));
                }
            }
            slice = tet_get_slice(res, (int64_t)st.head_top, (int64_t)end_req);
        } else {
            if (st.tail_top_dist < cols_per_row) st.tail_top_dist = cols_per_row;
            if (st.tail_top_dist > 50000) st.tail_top_dist = 50000;
            if (res->mode != TET_MODE_EXACT_FULL && res->mode != TET_MODE_ANALYTIC &&
                st.tail_top_dist > res->tail_len) {
                printf("\033[%d;1H\033[2K\033[1;33mExpanding modular CRT tail to -%" PRIu64 " digits...\033[0m",
                       term_rows - 1, st.tail_top_dist + 500);
                fflush(stdout);
                tet_ensure_tail(res, (size_t)(st.tail_top_dist + 500));
            }
            int64_t s_neg = -(int64_t)st.tail_top_dist;
            int64_t e_neg = s_neg + (int64_t)page_digits - 1;
            if (e_neg > -1) e_neg = -1;
            slice = tet_get_slice(res, s_neg, e_neg);
        }

        /* Render screen */
        printf("\033[H\033[2J");

        /* Compact top header */
        printf("\033[1;36mTetration Digit Explorer\033[0m │ "
               "\033[1m%" PRIu64 " ↑↑ %" PRIu64 "\033[0m \033[2m(%s)\033[0m │ "
               "Mode: \033[36m%s\033[0m\n",
               res->base, res->height, res->tower_expr,
               res->mode == TET_MODE_EXACT_FULL ? "Exact Full" :
               res->mode == TET_MODE_DUAL_HORIZON ? "Dual-Horizon Exact" :
               res->mode == TET_MODE_ANALYTIC ? "Analytic Power-of-10" : "Asymptotic + Exact Tail");

        printf("Scale: \033[1;32m%s\033[0m │ Digits: \033[1m%s\033[0m",
               res->sci_approx, res->digit_count_summary);
        if (res->base >= 2) {
            printf(" │ Frozen 10-adic tail: \033[35m%zu%s\033[0m",
                   res->converged_tail_digits, res->fully_converged_tail ? "+" : "");
        }
        printf("\n");

        ViewStyle vs = view_default_style(true);
        vs.cols_per_row = cols_per_row;
        vs.group_size = 5;
        vs.highlight_pattern = st.search_pat[0] ? st.search_pat : NULL;

        const char *horizon_label = st.in_tail_mode ? "Trailing Horizon Viewport" : "Leading / Main Viewport";
        view_print_slice(stdout, res, &slice, horizon_label, &vs);

        if (st.show_stats && slice.status == SLICE_OK && slice.len > 0) {
            size_t c[10] = {0};
            for (size_t i = 0; i < slice.len; i++) {
                if (slice.digits[i] >= '0' && slice.digits[i] <= '9') c[slice.digits[i] - '0']++;
            }
            printf("\n\033[33m── Viewport Digit Frequencies (%zu digits) ──\033[0m\n  ", slice.len);
            for (int d = 0; d < 10; d++) {
                printf("\033[1m%d\033[0m:%4.1f%%  ", d, 100.0 * (double)c[d] / (double)slice.len);
                if (d == 4) printf("\n  ");
            }
            printf("\n");
        }

        /* Footer & Status Bar */
        printf("\033[%d;1H\033[2K\033[33m%s\033[0m\n", term_rows - 1, st.status_msg);
        printf("\033[%d;1H\033[2K\033[7m ↑↓/jk \033[0mScroll "
               "\033[7m PgUp/Dn \033[0mPage "
               "\033[7m Tab \033[0mHead/Tail "
               "\033[7m g/G \033[0mTop/End "
               "\033[7m : \033[0mJump "
               "\033[7m / \033[0mFind(n/N) "
               "\033[7m s \033[0mStats "
               "\033[7m t \033[0mNew "
               "\033[7m q \033[0mQuit",
               term_rows);
        fflush(stdout);

        tet_free_slice(&slice);

        int key = read_key();
        if (key == 'q' || key == 'Q' || key == 27 || key == 3) {
            break;
        }

        switch (key) {
        case KEY_DOWN:
        case 'j':
            if (!st.in_tail_mode) {
                if (res->mode == TET_MODE_EXACT_FULL) {
                    if (st.head_top + cols_per_row <= res->total_digits_u64) {
                        st.head_top += cols_per_row;
                    }
                } else {
                    st.head_top += cols_per_row;
                }
            } else {
                uint64_t min_d = page_digits;
                if (res->tail_len < min_d) min_d = res->tail_len;
                if (st.tail_top_dist > cols_per_row + min_d) {
                    st.tail_top_dist -= cols_per_row;
                } else {
                    st.tail_top_dist = min_d > 0 ? min_d : cols_per_row;
                }
            }
            break;

        case KEY_UP:
        case 'k':
            if (!st.in_tail_mode) {
                if (st.head_top > cols_per_row) st.head_top -= cols_per_row;
                else st.head_top = 1;
            } else {
                st.tail_top_dist += cols_per_row;
            }
            break;

        case KEY_PGDN:
        case ' ':
        case 'd':
            if (!st.in_tail_mode) {
                if (res->mode == TET_MODE_EXACT_FULL) {
                    if (st.head_top + page_digits <= res->total_digits_u64) {
                        st.head_top += page_digits;
                    } else if (res->total_digits_u64 > page_digits) {
                        st.head_top = res->total_digits_u64 - page_digits + 1;
                    }
                } else {
                    st.head_top += page_digits;
                }
            } else {
                uint64_t min_d = page_digits < res->tail_len ? page_digits : res->tail_len;
                if (min_d == 0) min_d = cols_per_row;
                if (st.tail_top_dist > page_digits + min_d) st.tail_top_dist -= page_digits;
                else st.tail_top_dist = min_d;
            }
            break;

        case KEY_PGUP:
        case 'u':
            if (!st.in_tail_mode) {
                if (st.head_top > page_digits) st.head_top -= page_digits;
                else st.head_top = 1;
            } else {
                st.tail_top_dist += page_digits;
            }
            break;

        case KEY_HOME:
        case 'g':
            if (res->mode == TET_MODE_TOWER_ASYMPTOTIC) {
                snprintf(st.status_msg, sizeof(st.status_msg),
                         "Leading digits are unreachable for %" PRIu64 "^^%" PRIu64 "; viewing exact tail.",
                         res->base, res->height);
            } else {
                st.in_tail_mode = false;
                st.head_top = 1;
                snprintf(st.status_msg, sizeof(st.status_msg), "Jumped to leading digit 1.");
            }
            break;

        case KEY_END:
        case 'G':
            if (res->mode == TET_MODE_EXACT_FULL) {
                st.in_tail_mode = false;
                st.head_top = (res->total_digits_u64 > page_digits)
                                  ? (res->total_digits_u64 - page_digits + 1)
                                  : 1;
            } else {
                st.in_tail_mode = true;
                st.tail_top_dist = page_digits;
            }
            snprintf(st.status_msg, sizeof(st.status_msg), "Jumped to final trailing digits.");
            break;

        case '\t':
            if (res->mode == TET_MODE_EXACT_FULL) {
                if (st.head_top == 1 && res->total_digits_u64 > page_digits) {
                    st.head_top = res->total_digits_u64 - page_digits + 1;
                    snprintf(st.status_msg, sizeof(st.status_msg), "Toggled to trailing end.");
                } else {
                    st.head_top = 1;
                    snprintf(st.status_msg, sizeof(st.status_msg), "Toggled to leading start.");
                }
            } else if (res->mode == TET_MODE_TOWER_ASYMPTOTIC) {
                snprintf(st.status_msg, sizeof(st.status_msg),
                         "Only trailing horizon is computable in asymptotic tower mode.");
            } else {
                st.in_tail_mode = !st.in_tail_mode;
                snprintf(st.status_msg, sizeof(st.status_msg),
                         "Switched to %s horizon.", st.in_tail_mode ? "Trailing (mod 10^k)" : "Leading (log10)");
            }
            break;

        case 's':
        case 'S':
            st.show_stats = !st.show_stats;
            snprintf(st.status_msg, sizeof(st.status_msg),
                     "Viewport digit statistics %s.", st.show_stats ? "enabled" : "hidden");
            break;

        case ':':
        case 'o': {
            char buf[64];
            if (prompt_line(term_rows, "Jump to digit (e.g. 1000, -500, 50%): ", buf, sizeof(buf))) {
                char *endp = NULL;
                double pct = strtod(buf, &endp);
                if (endp && *endp == '%' && res->mode == TET_MODE_EXACT_FULL) {
                    if (pct < 0.0) pct = 0.0;
                    if (pct > 100.0) pct = 100.0;
                    uint64_t pos = (uint64_t)((pct / 100.0) * (double)res->total_digits_u64);
                    if (pos < 1) pos = 1;
                    st.in_tail_mode = false;
                    st.head_top = pos;
                    snprintf(st.status_msg, sizeof(st.status_msg), "Jumped to %.1f%% (digit %" PRIu64 ").", pct, pos);
                } else {
                    long long idx = strtoll(buf, &endp, 10);
                    if (endp != buf && idx != 0) {
                        if (idx > 0) {
                            if (res->mode == TET_MODE_TOWER_ASYMPTOTIC) {
                                snprintf(st.status_msg, sizeof(st.status_msg),
                                         "Positive offsets unavailable in asymptotic mode; use negative offset like -500.");
                            } else {
                                st.in_tail_mode = false;
                                st.head_top = (uint64_t)idx;
                                snprintf(st.status_msg, sizeof(st.status_msg), "Jumped to digit %lld.", idx);
                            }
                        } else {
                            uint64_t dist = (uint64_t)(-idx);
                            if (res->mode == TET_MODE_EXACT_FULL) {
                                st.in_tail_mode = false;
                                st.head_top = (dist < res->total_digits_u64)
                                                  ? (res->total_digits_u64 - dist + 1)
                                                  : 1;
                            } else {
                                st.in_tail_mode = true;
                                st.tail_top_dist = dist;
                            }
                            snprintf(st.status_msg, sizeof(st.status_msg), "Jumped to trailing offset %lld.", idx);
                        }
                    } else {
                        snprintf(st.status_msg, sizeof(st.status_msg), "Invalid offset \"%s\".", buf);
                    }
                }
            }
            break;
        }

        case '/': {
            char buf[64];
            if (prompt_line(term_rows, "Search digit sequence: ", buf, sizeof(buf))) {
                bool ok = true;
                for (size_t i = 0; buf[i]; i++) {
                    if (!isdigit((unsigned char)buf[i])) ok = false;
                }
                if (!ok) {
                    snprintf(st.status_msg, sizeof(st.status_msg), "Search pattern must contain digits 0-9 only.");
                } else {
                    snprintf(st.search_pat, sizeof(st.search_pat), "%s", buf);
                    /*Jump from current position - 1 so current match is included*/
                    if (!st.in_tail_mode && st.head_top > 0) st.head_top--;
                    jump_to_match(&st, res, cols_per_row, page_digits, true);
                    if (!st.in_tail_mode && st.head_top == 0) st.head_top = 1;
                }
            } else {
                st.search_pat[0] = '\0';
                snprintf(st.status_msg, sizeof(st.status_msg), "Search cleared.");
            }
            break;
        }

        case 'n':
            jump_to_match(&st, res, cols_per_row, page_digits, true);
            break;

        case 'N':
            jump_to_match(&st, res, cols_per_row, page_digits, false);
            break;

        case 't':
        case 'T': {
            char buf[64];
            if (prompt_line(term_rows, "Compute tetration (base height, e.g. 3 4 or 2^^6): ", buf, sizeof(buf))) {
                uint64_t na = 0, nb = 0;
                if (parse_base_height_input(buf, &na, &nb)) {
                    printf("\033[%d;1H\033[2K\033[1;33mComputing %" PRIu64 " ↑↑ %" PRIu64 "...\033[0m",
                           term_rows - 1, na, nb);
                    fflush(stdout);
                    tet_free(res);
                    tet_compute(res, na, nb, &cfg);
                    init_state_for_result(&st, res, page_digits);
                    snprintf(st.status_msg, sizeof(st.status_msg),
                             "Computed %" PRIu64 " ↑↑ %" PRIu64 " in %.2f ms.", na, nb, res->compute_ms);
                } else {
                    snprintf(st.status_msg, sizeof(st.status_msg),
                             "Could not parse \"%s\" (expected e.g. '2 5' or '3^^4').", buf);
                }
            }
            break;
        }

        default:
            break;
        }
    }

    restore_terminal();
    return 0;
}
