#define _POSIX_C_SOURCE 200809L

#include "view.h"

#include <inttypes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ANSI color helpers */
#define C_RESET   "\033[0m"
#define C_BOLD    "\033[1m"
#define C_DIM     "\033[2m"
#define C_CYAN    "\033[36m"
#define C_BCYAN   "\033[1;36m"
#define C_GREEN   "\033[32m"
#define C_BGREEN  "\033[1;32m"
#define C_YELLOW  "\033[33m"
#define C_BYELLOW "\033[1;33m"
#define C_MAGENTA "\033[35m"
#define C_RED     "\033[1;31m"
#define C_MATCH   "\033[1;30;43m" /* Black text on bright yellow background */

static const char *col(const ViewStyle *st, const char *code)
{
    return (st && st->use_color) ? code : "";
}

ViewStyle view_default_style(bool use_color)
{
    ViewStyle st;
    st.use_color = use_color;
    st.cols_per_row = 50;
    st.group_size = 5;
    st.highlight_pattern = NULL;
    return st;
}

const char *view_mode_name(TetMode mode)
{
    switch (mode) {
    case TET_MODE_ANALYTIC:
        return "Analytic Exact (Closed-Form Power of 10)";
    case TET_MODE_EXACT_FULL:
        return "Exact Full Integer (All Digits in Memory)";
    case TET_MODE_DUAL_HORIZON:
        return "Dual-Horizon Exact (Fixed-Point Log10 + CRT Modular Tower)";
    case TET_MODE_TOWER_ASYMPTOTIC:
        return "Asymptotic Power Tower + Exact 10-adic CRT Tail";
    default:
        return "Unknown";
    }
}

void view_print_summary(FILE *out, const TetrationResult *res, const ViewStyle *st)
{
    fprintf(out, "%s╭─ Tetration Calculator ──────────────────────────────────────────────────────╮%s\n",
            col(st, C_CYAN), col(st, C_RESET));

    fprintf(out, "%s│%s  %sOperation   :%s %s%" PRIu64 " ↑↑ %" PRIu64 "%s  %s(%s)%s\n",
            col(st, C_CYAN), col(st, C_RESET),
            col(st, C_DIM), col(st, C_RESET),
            col(st, C_BCYAN), res->base, res->height, col(st, C_RESET),
            col(st, C_DIM), res->tower_expr, col(st, C_RESET));

    fprintf(out, "%s│%s  %sEngine Mode :%s %s\n",
            col(st, C_CYAN), col(st, C_RESET),
            col(st, C_DIM), col(st, C_RESET),
            view_mode_name(res->mode));

    fprintf(out, "%s│%s  %sValue/Scale :%s %s%s%s\n",
            col(st, C_CYAN), col(st, C_RESET),
            col(st, C_DIM), col(st, C_RESET),
            col(st, C_BGREEN), res->sci_approx, col(st, C_RESET));

    fprintf(out, "%s│%s  %sTotal Digits:%s %s%s%s\n",
            col(st, C_CYAN), col(st, C_RESET),
            col(st, C_DIM), col(st, C_RESET),
            col(st, C_BOLD), res->digit_count_summary, col(st, C_RESET));

    if (res->base >= 2 && res->tail_len > 0) {
        if (res->fully_converged_tail) {
            fprintf(out, "%s│%s  %s10-adic Tail:%s %sAll %zu+ cached trailing digits converged to ^∞%" PRIu64 "%s\n",
                    col(st, C_CYAN), col(st, C_RESET),
                    col(st, C_DIM), col(st, C_RESET),
                    col(st, C_MAGENTA), res->tail_len, res->base, col(st, C_RESET));
        } else {
            fprintf(out, "%s│%s  %s10-adic Tail:%s %zu rightmost digit%s permanently frozen (match ^∞%" PRIu64 ")\n",
                    col(st, C_CYAN), col(st, C_RESET),
                    col(st, C_DIM), col(st, C_RESET),
                    res->converged_tail_digits,
                    res->converged_tail_digits == 1 ? "" : "s",
                    res->base);
        }
    }

    fprintf(out, "%s│%s  %sCompute Time:%s %.2f ms\n",
            col(st, C_CYAN), col(st, C_RESET),
            col(st, C_DIM), col(st, C_RESET),
            res->compute_ms);

    fprintf(out, "%s╰─────────────────────────────────────────────────────────────────────────────╯%s\n",
            col(st, C_CYAN), col(st, C_RESET));
}

static void print_minimap(FILE *out, const TetrationResult *res, const DigitSlice *slice, const ViewStyle *st)
{
    const int BAR_W = 44;
    fprintf(out, "  %sPosition:%s [", col(st, C_DIM), col(st, C_RESET));

    if (res->has_exact_digit_count && res->total_digits_fits_u64 && res->total_digits_u64 > 0 && !slice->from_end) {
        double N = (double)res->total_digits_u64;
        double f0 = ((double)(slice->start_index_1based - 1)) / N;
        double f1 = ((double)slice->end_index_1based) / N;
        int c0 = (int)floor(f0 * BAR_W);
        int c1 = (int)ceil(f1 * BAR_W);
        if (c0 < 0) c0 = 0;
        if (c0 >= BAR_W) c0 = BAR_W - 1;
        if (c1 <= c0) c1 = c0 + 1;
        if (c1 > BAR_W) c1 = BAR_W;

        for (int i = 0; i < BAR_W; i++) {
            if (i >= c0 && i < c1) {
                fprintf(out, "%s█%s", col(st, C_BCYAN), col(st, C_RESET));
            } else if (res->mode == TET_MODE_DUAL_HORIZON && i > 1 && i < BAR_W - 2) {
                fprintf(out, "%s░%s", col(st, C_DIM), col(st, C_RESET));
            } else {
                fprintf(out, "%s·%s", col(st, C_DIM), col(st, C_RESET));
            }
        }
        fprintf(out, "] %s%.2f%% – %.2f%%%s (%zu digit%s)\n",
                col(st, C_DIM), f0 * 100.0, f1 * 100.0, col(st, C_RESET),
                slice->len, slice->len == 1 ? "" : "s");
    } else if (!slice->from_end) {
        /* Head slice of hyper-large number */
        fprintf(out, "%s█%s", col(st, C_BCYAN), col(st, C_RESET));
        for (int i = 1; i < BAR_W; i++) {
            fprintf(out, "%s░%s", col(st, C_DIM), col(st, C_RESET));
        }
        fprintf(out, "] %sLeading horizon%s (%zu digit%s)\n",
                col(st, C_DIM), col(st, C_RESET),
                slice->len, slice->len == 1 ? "" : "s");
    } else {
        /* Tail slice of hyper-large number */
        for (int i = 0; i < BAR_W - 1; i++) {
            fprintf(out, "%s░%s", col(st, C_DIM), col(st, C_RESET));
        }
        fprintf(out, "%s█%s] %sTrailing horizon%s (%zu digit%s)\n",
                col(st, C_BCYAN), col(st, C_RESET),
                col(st, C_DIM), col(st, C_RESET),
                slice->len, slice->len == 1 ? "" : "s");
    }
}

static bool *build_match_mask(const char *digits, size_t len, const char *pat)
{
    if (!pat || !*pat || len == 0) return NULL;
    size_t plen = strlen(pat);
    if (plen > len) return NULL;

    bool *mask = (bool *)calloc(len, sizeof(bool));
    if (!mask) return NULL;

    for (size_t i = 0; i + plen <= len; i++) {
        if (memcmp(digits + i, pat, plen) == 0) {
            for (size_t j = 0; j < plen; j++) {
                mask[i + j] = true;
            }
        }
    }
    return mask;
}

void view_print_slice(
    FILE *out,
    const TetrationResult *res,
    const DigitSlice *slice,
    const char *label,
    const ViewStyle *st_in)
{
    ViewStyle def = view_default_style(false);
    const ViewStyle *st = st_in ? st_in : &def;

    if (slice->status != SLICE_OK || !slice->digits) {
        view_print_slice_error(out, slice, label ? label : "range", st);
        return;
    }

    /* Section title */
    fprintf(out, "\n%s── %s: ", col(st, C_YELLOW), label ? label : "Digit Range View");
    if (!slice->from_end) {
        char *s_c = tet_format_commas_u64(slice->start_index_1based);
        char *e_c = tet_format_commas_u64(slice->end_index_1based);
        fprintf(out, "digits %s .. %s", s_c, e_c);
        if (slice->start_offset_from_end > 0 && res->mode != TET_MODE_EXACT_FULL) {
            fprintf(out, " (-%" PRIu64 " .. -%" PRIu64 ")",
                    slice->start_offset_from_end, slice->end_offset_from_end);
        }
        free(s_c);
        free(e_c);
    } else {
        fprintf(out, "digits -%" PRIu64 " .. -%" PRIu64 " from end",
                slice->start_offset_from_end, slice->end_offset_from_end);
        if (slice->start_index_1based > 0) {
            char *s_c = tet_format_commas_u64(slice->start_index_1based);
            char *e_c = tet_format_commas_u64(slice->end_index_1based);
            fprintf(out, " (%s .. %s)", s_c, e_c);
            free(s_c);
            free(e_c);
        }
    }
    fprintf(out, " ──%s\n", col(st, C_RESET));

    print_minimap(out, res, slice, st);

    /* Compute gutter width for row labels */
    char sample_first[40], sample_last[40];
    if (!slice->from_end) {
        snprintf(sample_first, sizeof(sample_first), "%" PRIu64, slice->start_index_1based);
        snprintf(sample_last, sizeof(sample_last), "%" PRIu64, slice->end_index_1based);
    } else {
        snprintf(sample_first, sizeof(sample_first), "-%" PRIu64, slice->start_offset_from_end);
        snprintf(sample_last, sizeof(sample_last), "-%" PRIu64, slice->end_offset_from_end);
    }
    size_t w1 = strlen(sample_first);
    size_t w2 = strlen(sample_last);
    int gutter_w = (int)(w1 > w2 ? w1 : w2);
    if (gutter_w < 6) gutter_w = 6;

    size_t cols = st->cols_per_row > 0 ? st->cols_per_row : 50;
    size_t grp = st->group_size > 0 ? st->group_size : 5;

    /* Column offset ruler */
    fprintf(out, "%s%*s   ", col(st, C_DIM), gutter_w, "offset");
    for (size_t c = 0; c < cols && c < slice->len; c += grp) {
        char hdr[32];
        snprintf(hdr, sizeof(hdr), "+%zu", c);
        fprintf(out, "%-*s ", (int)grp, hdr);
    }
    fprintf(out, "%s\n", col(st, C_RESET));

    bool *match_mask = build_match_mask(slice->digits, slice->len, st->highlight_pattern);

    for (size_t row_off = 0; row_off < slice->len; row_off += cols) {
        char idx_buf[40];
        if (!slice->from_end) {
            snprintf(idx_buf, sizeof(idx_buf), "%" PRIu64, slice->start_index_1based + row_off);
        } else {
            snprintf(idx_buf, sizeof(idx_buf), "-%" PRIu64, slice->start_offset_from_end - row_off);
        }

        fprintf(out, "%s%*s │%s ", col(st, C_DIM), gutter_w, idx_buf, col(st, C_RESET));

        size_t row_end = row_off + cols;
        if (row_end > slice->len) row_end = slice->len;

        for (size_t i = row_off; i < row_end; i++) {
            if (i > row_off && ((i - row_off) % grp == 0)) {
                fputc(' ', out);
            }

            /* Determine if this digit is part of the converged 10-adic tail */
            bool is_frozen_tail = false;
            if (res->converged_tail_digits > 0 && res->base >= 2) {
                uint64_t dist_from_ones = 0;
                if (slice->from_end) {
                    dist_from_ones = slice->start_offset_from_end - i;
                } else if (slice->start_offset_from_end > 0) {
                    dist_from_ones = slice->start_offset_from_end - i;
                }
                if (dist_from_ones >= 1 && dist_from_ones <= res->converged_tail_digits) {
                    is_frozen_tail = true;
                }
            }

            bool is_match = (match_mask && match_mask[i]);
            if (is_match) {
                fprintf(out, "%s%c%s", col(st, C_MATCH), slice->digits[i], col(st, C_RESET));
            } else if (is_frozen_tail) {
                fprintf(out, "%s%c%s", col(st, C_MAGENTA), slice->digits[i], col(st, C_RESET));
            } else {
                fputc(slice->digits[i], out);
            }
        }
        fputc('\n', out);
    }

    free(match_mask);
}

void view_print_slice_error(
    FILE *out,
    const DigitSlice *slice,
    const char *raw_spec,
    const ViewStyle *st)
{
    fprintf(out, "\n%s[Range %s unavailable]%s %s\n",
            col(st, C_RED), raw_spec ? raw_spec : "?", col(st, C_RESET),
            slice->error_msg);
}

void view_print_default_overview(FILE *out, TetrationResult *res, const ViewStyle *st)
{
    view_print_summary(out, res, st);

    if (res->has_exact_digit_count && res->total_digits_fits_u64 &&
        res->total_digits_u64 <= 250 && res->mode == TET_MODE_EXACT_FULL) {
        DigitSlice all = tet_get_slice(res, 1, (int64_t)res->total_digits_u64);
        view_print_slice(out, res, &all, "Complete Result", st);
        tet_free_slice(&all);
        return;
    }

    if (res->mode == TET_MODE_EXACT_FULL) {
        DigitSlice head = tet_get_slice(res, 1, 100);
        view_print_slice(out, res, &head, "Leading Digits (Head)", st);
        tet_free_slice(&head);

        if (res->total_digits_u64 >= 350) {
            int64_t mid = (int64_t)(res->total_digits_u64 / 2);
            DigitSlice middle = tet_get_slice(res, mid - 49, mid + 50);
            view_print_slice(out, res, &middle, "Interior Midpoint Sample", st);
            tet_free_slice(&middle);
        }

        DigitSlice tail = tet_get_slice(res, -100, -1);
        view_print_slice(out, res, &tail, "Trailing Digits (Tail)", st);
        tet_free_slice(&tail);
    } else if (res->mode == TET_MODE_DUAL_HORIZON || res->mode == TET_MODE_ANALYTIC) {
        DigitSlice head = tet_get_slice(res, 1, 100);
        view_print_slice(out, res, &head, "Leading Horizon (First 100 Digits)", st);
        tet_free_slice(&head);

        DigitSlice tail = tet_get_slice(res, -100, -1);
        view_print_slice(out, res, &tail, "Trailing Horizon (Last 100 Digits)", st);
        tet_free_slice(&tail);
    } else {
        /* TET_MODE_TOWER_ASYMPTOTIC */
        fprintf(out,
                "\n%sNote:%s Leading digits of %" PRIu64 " ↑↑ %" PRIu64 " require log10(%" PRIu64 ") to %s%" PRIu64 " ↑↑ %" PRIu64 "%s digits of precision.\n"
                "      Exact trailing digits (mod 10^k) remain computable at arbitrary tower heights:\n",
                col(st, C_BYELLOW), col(st, C_RESET),
                res->base, res->height, res->base,
                col(st, C_BOLD), res->base, res->height - 1, col(st, C_RESET));

        DigitSlice tail = tet_get_slice(res, -100, -1);
        view_print_slice(out, res, &tail, "Exact Trailing Horizon (Last 100 Digits)", st);
        tet_free_slice(&tail);
    }

    if (res->converged_tail_digits > 0 && st && st->use_color) {
        fprintf(out, "\n%sTip:%s Magenta trailing digits match the infinite 10-adic limit (^∞%" PRIu64 "). "
                     "Use %s-r START:END%s or %s-i%s to explore ranges.\n",
                col(st, C_DIM), col(st, C_RESET), res->base,
                col(st, C_BCYAN), col(st, C_RESET),
                col(st, C_BCYAN), col(st, C_RESET));
    }
}

void view_print_stats(
    FILE *out,
    const char *digits,
    size_t len,
    const char *scope_label,
    const ViewStyle *st)
{
    if (!digits || len == 0) return;

    size_t counts[10] = {0};
    size_t max_c = 0;
    for (size_t i = 0; i < len; i++) {
        char ch = digits[i];
        if (ch >= '0' && ch <= '9') {
            size_t idx = (size_t)(ch - '0');
            counts[idx]++;
            if (counts[idx] > max_c) max_c = counts[idx];
        }
    }

    char *len_c = tet_format_commas_u64((uint64_t)len);
    fprintf(out, "\n%s── Digit Frequency Distribution (%s: %s digits) ──%s\n",
            col(st, C_YELLOW), scope_label ? scope_label : "sample", len_c, col(st, C_RESET));
    free(len_c);

    const int BAR_MAX = 32;
    double chi_sq = 0.0;
    double expected = (double)len / 10.0;

    for (int d = 0; d < 10; d++) {
        double pct = 100.0 * (double)counts[d] / (double)len;
        int fill = (max_c > 0) ? (int)round((double)counts[d] * BAR_MAX / (double)max_c) : 0;
        double diff = (double)counts[d] - expected;
        if (expected > 0.0) chi_sq += (diff * diff) / expected;

        fprintf(out, "  %s%d%s │ ", col(st, C_BOLD), d, col(st, C_RESET));
        for (int b = 0; b < BAR_MAX; b++) {
            if (b < fill) fprintf(out, "%s█%s", col(st, C_CYAN), col(st, C_RESET));
            else fprintf(out, "%s·%s", col(st, C_DIM), col(st, C_RESET));
        }
        fprintf(out, "  %8zu  (%5.2f%%)\n", counts[d], pct);
    }

    fprintf(out, "  %sChi-square uniformity (df=9): %.2f%s\n",
            col(st, C_DIM), chi_sq, col(st, C_RESET));
}

static size_t search_buffer_and_print(
    FILE *out,
    TetrationResult *res,
    const char *buf,
    size_t buf_len,
    bool buf_is_tail,
    const char *pattern,
    size_t context_radius,
    size_t max_to_show,
    size_t *shown_so_far,
    const ViewStyle *st)
{
    size_t plen = strlen(pattern);
    if (!buf || plen == 0 || plen > buf_len) return 0;

    size_t found = 0;
    ViewStyle match_style = *st;
    match_style.highlight_pattern = pattern;

    for (size_t i = 0; i + plen <= buf_len; i++) {
        if (memcmp(buf + i, pattern, plen) == 0) {
            found++;
            if (*shown_so_far < max_to_show) {
                (*shown_so_far)++;
                size_t ctx_s = (i > context_radius) ? (i - context_radius) : 0;
                size_t ctx_e = i + plen - 1 + context_radius;
                if (ctx_e >= buf_len) ctx_e = buf_len - 1;

                char label[128];
                DigitSlice sl;
                if (!buf_is_tail) {
                    int64_t s1 = (int64_t)ctx_s + 1;
                    int64_t e1 = (int64_t)ctx_e + 1;
                    snprintf(label, sizeof(label), "Match #%zu at digit %zu", *shown_so_far, i + 1);
                    sl = tet_get_slice(res, s1, e1);
                } else {
                    int64_t s_neg = -((int64_t)(buf_len - ctx_s));
                    int64_t e_neg = -((int64_t)(buf_len - ctx_e));
                    snprintf(label, sizeof(label), "Match #%zu at offset -%zu from end",
                             *shown_so_far, buf_len - i);
                    sl = tet_get_slice(res, s_neg, e_neg);
                }
                view_print_slice(out, res, &sl, label, &match_style);
                tet_free_slice(&sl);
            }
        }
    }
    return found;
}

void view_search_and_print(
    FILE *out,
    TetrationResult *res,
    const char *pattern,
    size_t context_radius,
    size_t max_matches,
    const ViewStyle *st)
{
    if (!pattern || !*pattern) return;
    size_t shown = 0;
    size_t total_found = 0;

    if (res->mode == TET_MODE_EXACT_FULL) {
        total_found = search_buffer_and_print(
            out, res, res->full_digits, res->full_len, false,
            pattern, context_radius, max_matches, &shown, st);
        fprintf(out, "\n%sSearch \"%s\":%s %zu total match%s across all %zu digits",
                col(st, C_BCYAN), pattern, col(st, C_RESET),
                total_found, total_found == 1 ? "" : "es", res->full_len);
        if (total_found > shown) {
            fprintf(out, " (showing first %zu)", shown);
        }
        fputc('\n', out);
        return;
    }

    /* For huge numbers, ensure a generous 2,000-digit head & tail search window if smaller */
    if (res->mode == TET_MODE_DUAL_HORIZON || res->mode == TET_MODE_ANALYTIC) {
        if (res->head_len < 2000) tet_ensure_head(res, 2000);
    }
    if (res->tail_len < 2000) tet_ensure_tail(res, 2000);

    size_t head_hits = 0, tail_hits = 0;
    if (res->head_digits && res->head_len > 0) {
        head_hits = search_buffer_and_print(
            out, res, res->head_digits, res->head_len, false,
            pattern, context_radius, max_matches, &shown, st);
    }
    if (res->tail_digits && res->tail_len > 0) {
        tail_hits = search_buffer_and_print(
            out, res, res->tail_digits, res->tail_len, true,
            pattern, context_radius, max_matches, &shown, st);
    }
    total_found = head_hits + tail_hits;

    fprintf(out, "\n%sSearch \"%s\":%s %zu match%s in active horizons (head %zu digits: %zu, tail %zu digits: %zu)",
            col(st, C_BCYAN), pattern, col(st, C_RESET),
            total_found, total_found == 1 ? "" : "es",
            res->head_len, head_hits, res->tail_len, tail_hits);
    if (total_found > shown) {
        fprintf(out, " (showing first %zu)", shown);
    }
    fputc('\n', out);
}
