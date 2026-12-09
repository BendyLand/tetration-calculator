#pragma once

#include <gmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    /* Closed-form exact: a in {0,1}, b in {0,1}, or a = 10^m (1 followed by zeros).
     * Supports O(1) exact digit slicing at ANY position in the number. */
    TET_MODE_ANALYTIC = 0,

    /* Full exact decimal string materialized in memory.
     * Supports O(1) exact digit slicing, search, and stats across the whole number. */
    TET_MODE_EXACT_FULL = 1,

    /* Exponent E = a^^(b-1) is an exact mpz_t integer, while a^E is too huge to store.
     * Provides exact mpz_t total digit count, arbitrary on-demand leading digits,
     * and arbitrary on-demand trailing digits. */
    TET_MODE_DUAL_HORIZON = 2,

    /* Tower height b exceeds exact exponent materialization.
     * Provides power-tower scale metadata and arbitrary on-demand exact trailing digits. */
    TET_MODE_TOWER_ASYMPTOTIC = 3,
} TetMode;

typedef struct {
    uint64_t base;
    uint64_t height;
    TetMode mode;
    double compute_ms;

    /* True if exact total digit count is available in total_digits. */
    bool has_exact_digit_count;
    mpz_t total_digits;

    /* True if total_digits fits in uint64_t, cached in total_digits_u64. */
    bool total_digits_fits_u64;
    uint64_t total_digits_u64;

    /* Exact exponent E = a^^(b-1) when available (ANALYTIC/EXACT_FULL/DUAL_HORIZON). */
    bool has_exact_exponent;
    mpz_t exponent;

    /* Stripped power-of-10 decomposition for base: base = stripped_base * 10^pow10_shift.
     * When stripped_base == 1 and base >= 10, a^E = 10^(pow10_shift * E). */
    uint64_t stripped_base;
    uint32_t pow10_shift;

    /* For TET_MODE_ANALYTIC small constant values (e.g. 0, 1, or small base). */
    bool is_small_const;
    char small_const_str[32];

    /* For TET_MODE_EXACT_FULL: full null-terminated decimal digits (length = total_digits_u64). */
    char *full_digits;
    size_t full_len;

    /* Cached leading digits buffer (1-indexed from left: head_digits[0] is 1st digit). */
    char *head_digits;
    size_t head_len;

    /* Cached trailing digits buffer (right-aligned: tail_digits[tail_len - 1] is ones digit). */
    char *tail_digits;
    size_t tail_len;

    /* Number of trailing digits matching the infinite 10-adic limit (^^inf base),
     * up to tail_len (or SIZE_MAX if completely converged for all requested digits). */
    size_t converged_tail_digits;
    bool fully_converged_tail;

    /* Scientific / power-tower human-readable approximations. */
    char sci_approx[160];
    char digit_count_summary[160];
    char tower_expr[160];
} TetrationResult;

typedef enum {
    SLICE_OK = 0,
    SLICE_OUT_OF_BOUNDS = 1,
    SLICE_UNREACHABLE_INTERIOR = 2,
    SLICE_INVALID_RANGE = 3,
} SliceStatus;

typedef struct {
    SliceStatus status;
    char *digits;          /* Heap-allocated null-terminated slice string (caller frees) */
    size_t len;            /* Number of digits in slice */

    /* Anchor metadata for display rulers:
     * If from_end is false, start_index_1based is exact 1-based offset from start [1..N].
     * If from_end is true, start_offset_from_end is positive distance from end
     * (e.g. 100 means -100, and 1 means -1 / ones place). */
    bool from_end;
    uint64_t start_index_1based;
    uint64_t end_index_1based;
    uint64_t start_offset_from_end;
    uint64_t end_offset_from_end;

    char error_msg[384];
} DigitSlice;

typedef struct {
    size_t max_full_digits;   /* Max digits to materialize in EXACT_FULL (default: 2,000,000) */
    size_t initial_head;      /* Initial leading digits to precompute (default: 200) */
    size_t initial_tail;      /* Initial trailing digits to precompute (default: 200) */
} TetConfig;

TetConfig tet_default_config(void);

/* Compute tetration base^^height and populate `res`. */
void tet_compute(TetrationResult *res, uint64_t base, uint64_t height, const TetConfig *cfg);

/* Ensure at least `need_head` leading digits are cached (when supported). */
bool tet_ensure_head(TetrationResult *res, size_t need_head);

/* Ensure at least `need_tail` trailing digits are cached (always supported). */
bool tet_ensure_tail(TetrationResult *res, size_t need_tail);

/* Extract a range of digits.
 * Coordinates use 1-based inclusive indexing from the most significant digit (1, 2, ...),
 * OR negative indexing from the least significant digit (-1 = ones digit, -100 = 100th from end).
 * Example:
 *   start_idx = 1,    end_idx = 100  -> first 100 digits
 *   start_idx = -100, end_idx = -1   -> last 100 digits
 *   start_idx = -500, end_idx = -401 -> 100 digits ending 401 places from the right
 */
DigitSlice tet_get_slice(TetrationResult *res, int64_t start_idx, int64_t end_idx);

void tet_free_slice(DigitSlice *slice);
void tet_free(TetrationResult *res);

/* Direct low-level modular tetration: computes (base ^^ height) mod 10^k as a zero-padded
 * k-character decimal string (caller frees). */
char *tet_mod_pow10_str(uint64_t base, uint64_t height, size_t k);

/* Format an integer / mpz string with comma thousands separators (caller frees). */
char *tet_format_commas_str(const char *raw_digits);
char *tet_format_commas_u64(uint64_t val);
