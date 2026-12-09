#define _POSIX_C_SOURCE 200809L

#include "tetration.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Maximum bit length of exact exponent E = a^^(b-1) to materialize in DUAL_HORIZON mode.
 * 262,144 bits (~78,913 decimal digits) comfortably covers 2^^6 (E = 2^65536 = 65,537 bits)
 * and 6^^4 (E = 6^46656 = 120,603 bits) while staying fast (< 0.2s). */
#define MAX_EXACT_EXP_BITS 262144UL

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) {
        fprintf(stderr, "Fatal: out of memory allocating %zu bytes\n", n);
        exit(EXIT_FAILURE);
    }
    return p;
}

static char *xstrdup(const char *s)
{
    size_t len = strlen(s);
    char *copy = (char *)xmalloc(len + 1);
    memcpy(copy, s, len + 1);
    return copy;
}

TetConfig tet_default_config(void)
{
    TetConfig cfg;
    cfg.max_full_digits = 2000000; /* 2 million digits */
    cfg.initial_head = 200;
    cfg.initial_tail = 200;
    return cfg;
}

char *tet_format_commas_str(const char *raw)
{
    if (!raw) return xstrdup("0");
    bool neg = false;
    if (*raw == '-') {
        neg = true;
        raw++;
    }
    size_t len = strlen(raw);
    if (len == 0) return xstrdup("0");

    size_t commas = (len - 1) / 3;
    size_t out_len = (neg ? 1 : 0) + len + commas;
    char *out = (char *)xmalloc(out_len + 1);
    char *dst = out;
    if (neg) *dst++ = '-';

    size_t first_group = len % 3;
    if (first_group == 0) first_group = 3;

    memcpy(dst, raw, first_group);
    dst += first_group;
    raw += first_group;

    while (*raw) {
        *dst++ = ',';
        memcpy(dst, raw, 3);
        dst += 3;
        raw += 3;
    }
    *dst = '\0';
    return out;
}

char *tet_format_commas_u64(uint64_t val)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%" PRIu64, val);
    return tet_format_commas_str(buf);
}

/* =========================================================================
 * Fixed-Point Arbitrary-Precision Logarithm & Base-10 Fractional Power
 * ========================================================================= */

/* Compute round(ln(x) * 2^frac_bits) for integer x >= 2 with >= 50 spare guard bits. */
static void fp_ln_ui(mpz_t out, uint64_t x, size_t frac_bits)
{
    if (x <= 1) {
        mpz_set_ui(out, 0);
        return;
    }

    /* Square-root argument reduction steps k:
     * After k square roots, u = (x^(1/2^k) - 1) / (x^(1/2^k) + 1) < 45 / 2^(k+1). */
    size_t k = (frac_bits < 4096) ? 52 : 136;
    size_t W = frac_bits + k + 64;

    mpz_t y, tmp, one_W, num, den, u, u2, term, tdiv, sum;
    mpz_inits(y, tmp, one_W, num, den, u, u2, term, tdiv, sum, NULL);

    mpz_set_ui(one_W, 1);
    mpz_mul_2exp(one_W, one_W, W);

    mpz_set_ui(y, x);
    mpz_mul_2exp(y, y, W);

    for (size_t i = 0; i < k; i++) {
        mpz_mul_2exp(tmp, y, W);
        mpz_sqrt(y, tmp);
    }

    /* u = ((y - 2^W) << W) / (y + 2^W) */
    mpz_sub(num, y, one_W);
    mpz_mul_2exp(num, num, W);
    mpz_add(den, y, one_W);
    mpz_tdiv_q(u, num, den);

    /* u2 = (u * u) >> W */
    mpz_mul(tmp, u, u);
    mpz_tdiv_q_2exp(u2, tmp, W);

    /* atanh(u) = sum_{n>=0} u^(2n+1) / (2n+1) */
    mpz_set(term, u);
    mpz_set(sum, u);
    for (unsigned long n = 1;; n++) {
        mpz_mul(tmp, term, u2);
        mpz_tdiv_q_2exp(term, tmp, W);
        mpz_tdiv_q_ui(tdiv, term, 2UL * n + 1UL);
        if (mpz_sgn(tdiv) == 0) break;
        mpz_add(sum, sum, tdiv);
    }

    /* ln(x) * 2^W = 2 * 2^k * sum => ln(x) * 2^frac_bits = sum >> 63 */
    mpz_set_ui(tmp, 1);
    mpz_mul_2exp(tmp, tmp, 62);
    mpz_add(sum, sum, tmp);
    mpz_tdiv_q_2exp(out, sum, 63);

    mpz_clears(y, tmp, one_W, num, den, u, u2, term, tdiv, sum, NULL);
}

/* Given exact integer exponent E >= 1 and base c >= 2 with 10 \nmid c:
 * Computes exact floor(E * log10(c)) into `out_int_log10` (if non-NULL),
 * and exact first `k_digits` leading decimal digits of c^E as a heap string
 * (if k_digits > 0 and out_leading_str != NULL).
 * Uses adaptive guard-bit verification to guarantee exact integer boundaries. */
static void compute_log10_and_leading(
    const mpz_t E,
    uint64_t c,
    size_t k_digits,
    mpz_t out_int_log10,
    char **out_leading_str)
{
    size_t ebits = mpz_sizeinbase(E, 2);
    /* ceil(k_digits * log2(10)) + 16 */
    size_t k_bits = (size_t)((double)(k_digits > 0 ? k_digits : 1) * 3.3219281) + 16;
    size_t guard_bits = 128;

    mpz_t ln_c, ln_10, log10_c, prod, I_c, frac, ln10_F, y_F, y_W;
    mpz_t exp_sum, term, tmp, pow10, scaled, check_mask;
    mpz_inits(ln_c, ln_10, log10_c, prod, I_c, frac, ln10_F, y_F, y_W,
              exp_sum, term, tmp, pow10, scaled, check_mask, NULL);

    for (;;) {
        size_t F = k_bits + guard_bits;
        size_t L_bits = ebits + F + 64;

        fp_ln_ui(ln_c, c, L_bits);
        fp_ln_ui(ln_10, 10, L_bits);

        /* log10_c = (ln_c << L_bits) / ln_10 */
        mpz_mul_2exp(tmp, ln_c, L_bits);
        mpz_tdiv_q(log10_c, tmp, ln_10);

        /* prod = E * log10_c (binary point at L_bits) */
        mpz_mul(prod, E, log10_c);
        mpz_tdiv_q_2exp(I_c, prod, L_bits);

        /* Extract fractional part with F bits */
        mpz_fdiv_r_2exp(tmp, prod, L_bits);
        mpz_tdiv_q_2exp(frac, tmp, L_bits - F);

        /* Guard check #1: verify fractional part of E*log10(c) is strictly away from 0 and 1.
         * Check top 64 bits of `frac` (which has F >= 144 bits). */
        mpz_tdiv_q_2exp(check_mask, frac, F - 64);
        uint64_t top64_1 = (uint64_t)mpz_get_ui(check_mask);
        if (top64_1 < 16ULL || top64_1 > UINT64_MAX - 16ULL) {
            guard_bits *= 2;
            continue;
        }

        if (k_digits == 0 || !out_leading_str) {
            if (out_int_log10) mpz_set(out_int_log10, I_c);
            break;
        }

        /* Now compute 10^f = exp(f * ln(10)) at working precision W_e = F + 64. */
        size_t W_e = F + 64;
        const size_t sq_steps = 32;

        mpz_tdiv_q_2exp(ln10_F, ln_10, L_bits - F);
        mpz_mul(tmp, frac, ln10_F);
        mpz_tdiv_q_2exp(y_F, tmp, F); /* y * 2^F */

        /* y_small = (y / 2^sq_steps) * 2^W_e = y_F << (64 - sq_steps) */
        mpz_mul_2exp(y_W, y_F, 64 - sq_steps);

        mpz_set_ui(exp_sum, 1);
        mpz_mul_2exp(exp_sum, exp_sum, W_e);
        mpz_set(term, y_W);
        mpz_add(exp_sum, exp_sum, term);

        for (unsigned long n = 2;; n++) {
            mpz_mul(tmp, term, y_W);
            mpz_tdiv_q_2exp(term, tmp, W_e);
            mpz_tdiv_q_ui(term, term, n);
            if (mpz_sgn(term) == 0) break;
            mpz_add(exp_sum, exp_sum, term);
        }

        for (size_t i = 0; i < sq_steps; i++) {
            mpz_mul(tmp, exp_sum, exp_sum);
            mpz_tdiv_q_2exp(exp_sum, tmp, W_e);
        }

        /* Multiply by 10^(k_digits - 1) */
        mpz_ui_pow_ui(pow10, 10, k_digits - 1);
        mpz_mul(scaled, exp_sum, pow10);

        /* Guard check #2: verify fractional part of 10^f * 10^(k-1) is away from an integer.
         * Error in `scaled` is < 2^(W_e - guard_bits + 4). Inspect top 64 fractional bits. */
        mpz_fdiv_r_2exp(tmp, scaled, W_e);
        mpz_tdiv_q_2exp(check_mask, tmp, W_e - 64);
        uint64_t top64_2 = (uint64_t)mpz_get_ui(check_mask);
        if (top64_2 < 32ULL || top64_2 > UINT64_MAX - 32ULL) {
            guard_bits *= 2;
            continue;
        }

        if (out_int_log10) mpz_set(out_int_log10, I_c);

        mpz_tdiv_q_2exp(tmp, scaled, W_e);
        char *s = mpz_get_str(NULL, 10, tmp);
        *out_leading_str = xstrdup(s);
        void (*gmp_free_fn)(void *, size_t);
        mp_get_memory_functions(NULL, NULL, &gmp_free_fn);
        gmp_free_fn(s, strlen(s) + 1);
        break;
    }

    mpz_clears(ln_c, ln_10, log10_c, prod, I_c, frac, ln10_F, y_F, y_W,
               exp_sum, term, tmp, pow10, scaled, check_mask, NULL);
}

/* =========================================================================
 * Iterative Linear-Chain CRT Modular Tetration: (a ^^ b) mod 10^k
 * ========================================================================= */

/* Check if (a ^^ h) < limit (for a >= 2). If true, writes exact value to *out. */
static bool small_tetration_lt(uint64_t a, uint64_t h, uint64_t limit, uint64_t *out)
{
    if (limit <= 1) return false;
    uint64_t cur = 1;
    for (uint64_t step = 0; step < h; step++) {
        uint64_t next = 1;
        for (uint64_t p = 0; p < cur; p++) {
            if (next > (limit - 1) / a) {
                return false;
            }
            next *= a;
        }
        cur = next;
    }
    *out = cur;
    return true;
}

typedef struct {
    uint64_t h;
    uint32_t u;
    uint32_t v;
    uint32_t next_u;
    uint32_t next_v;
} ModFrame;

static void tet_mod_2_5(uint64_t a, uint64_t b, uint32_t k_u, uint32_t k_v, mpz_t out)
{
    if (k_u == 0 && k_v == 0) {
        mpz_set_ui(out, 0);
        return;
    }
    if (a == 0) {
        mpz_set_ui(out, (b % 2 == 0) ? 1UL : 0UL);
        return;
    }
    if (a == 1 || b == 0) {
        mpz_set_ui(out, 1);
        return;
    }

    size_t max_depth = (size_t)(k_u > k_v ? k_u : k_v) + 8;
    ModFrame *stack = (ModFrame *)xmalloc(max_depth * sizeof(ModFrame));
    size_t depth = 0;

    uint64_t cur_h = b;
    uint32_t cur_u = k_u;
    uint32_t cur_v = k_v;

    mpz_t acc, base_z, M2, M5, phi5, mod_z, r2, r5, e2, e5, inv5, diff, t;
    mpz_inits(acc, base_z, M2, M5, phi5, mod_z, r2, r5, e2, e5, inv5, diff, t, NULL);

    for (;;) {
        if (cur_u == 0 && cur_v == 0) {
            mpz_set_ui(acc, 0);
            break;
        }
        if (cur_h == 0) {
            mpz_set_ui(acc, 1);
            break;
        }

        uint64_t lim = (uint64_t)(cur_u > cur_v ? cur_u : cur_v) + 2ULL;
        uint64_t exact_e = 0;
        if (small_tetration_lt(a, cur_h - 1, lim, &exact_e)) {
            mpz_ui_pow_ui(M5, 5, cur_v);
            mpz_mul_2exp(mod_z, M5, cur_u);
            mpz_set_ui(base_z, a);
            mpz_powm_ui(acc, base_z, exact_e, mod_z);
            break;
        }

        /* Guaranteed: cur_h >= 2 and T(a, cur_h - 1) > max(cur_u, cur_v). */
        uint32_t u_from_2 = 0;
        if (cur_u > 0 && (a % 2 != 0)) {
            if (cur_u == 1) u_from_2 = 0;
            else if (cur_u == 2) u_from_2 = 1;
            else u_from_2 = cur_u - 2;
        }

        uint32_t u_from_5 = 0;
        uint32_t v_from_5 = 0;
        if (cur_v > 0 && (a % 5 != 0)) {
            u_from_5 = 2;
            v_from_5 = cur_v - 1;
        }

        uint32_t nu = (u_from_2 > u_from_5) ? u_from_2 : u_from_5;
        uint32_t nv = v_from_5;

        stack[depth].h = cur_h;
        stack[depth].u = cur_u;
        stack[depth].v = cur_v;
        stack[depth].next_u = nu;
        stack[depth].next_v = nv;
        depth++;

        cur_h--;
        cur_u = nu;
        cur_v = nv;
    }

    mpz_set_ui(base_z, a);

    while (depth > 0) {
        depth--;
        ModFrame f = stack[depth];

        /* Modulo 2^f.u */
        if (f.u == 0 || (a % 2 == 0)) {
            mpz_set_ui(r2, 0);
        } else if (f.u == 1) {
            mpz_set_ui(r2, 1);
        } else {
            uint32_t lam2_exp = (f.u == 2) ? 1U : (f.u - 2U);
            mpz_set_ui(M2, 1);
            mpz_mul_2exp(M2, M2, f.u);
            mpz_fdiv_r_2exp(e2, acc, lam2_exp);
            mpz_powm(r2, base_z, e2, M2);
        }

        /* Modulo 5^f.v */
        if (f.v == 0) {
            mpz_set_ui(r5, 0);
        } else if (a % 5 == 0) {
            mpz_ui_pow_ui(M5, 5, f.v);
            mpz_set_ui(r5, 0);
        } else {
            mpz_ui_pow_ui(phi5, 5, f.v - 1);
            mpz_mul_ui(M5, phi5, 5);
            mpz_mul_2exp(phi5, phi5, 2); /* 4 * 5^(f.v - 1) */
            mpz_fdiv_r(e5, acc, phi5);
            mpz_powm(r5, base_z, e5, M5);
        }

        /* CRT recombination mod (2^f.u * 5^f.v) */
        if (f.u == 0) {
            mpz_set(acc, r5);
        } else if (f.v == 0) {
            mpz_set(acc, r2);
        } else {
            mpz_set_ui(M2, 1);
            mpz_mul_2exp(M2, M2, f.u);
            mpz_invert(inv5, M5, M2);
            mpz_sub(diff, r2, r5);
            mpz_mul(diff, diff, inv5);
            mpz_fdiv_r_2exp(t, diff, f.u);
            mpz_mul(acc, M5, t);
            mpz_add(acc, acc, r5);
        }
    }

    mpz_set(out, acc);

    mpz_clears(acc, base_z, M2, M5, phi5, mod_z, r2, r5, e2, e5, inv5, diff, t, NULL);
    free(stack);
}

char *tet_mod_pow10_str(uint64_t base, uint64_t height, size_t k)
{
    if (k == 0) return xstrdup("");

    mpz_t val;
    mpz_init(val);
    tet_mod_2_5(base, height, (uint32_t)k, (uint32_t)k, val);

    char *raw = mpz_get_str(NULL, 10, val);
    size_t raw_len = strlen(raw);

    char *out = (char *)xmalloc(k + 1);
    if (raw_len >= k) {
        memcpy(out, raw + (raw_len - k), k);
    } else {
        size_t pad = k - raw_len;
        memset(out, '0', pad);
        memcpy(out + pad, raw, raw_len);
    }
    out[k] = '\0';

    void (*gmp_free_fn)(void *, size_t);
    mp_get_memory_functions(NULL, NULL, &gmp_free_fn);
    gmp_free_fn(raw, raw_len + 1);
    mpz_clear(val);
    return out;
}

/* =========================================================================
 * Helper: Format mpz_t digit counts & scientific approximations
 * ========================================================================= */

static void sync_total_digits_u64(TetrationResult *res)
{
    if (!res->has_exact_digit_count) {
        res->total_digits_fits_u64 = false;
        res->total_digits_u64 = 0;
        return;
    }
    if (mpz_fits_ulong_p(res->total_digits)) {
        res->total_digits_fits_u64 = true;
        res->total_digits_u64 = (uint64_t)mpz_get_ui(res->total_digits);
    } else {
        /* On 64-bit Linux unsigned long == uint64_t, so if it doesn't fit ulong,
         * it exceeds UINT64_MAX. */
        res->total_digits_fits_u64 = false;
        res->total_digits_u64 = 0;
    }
}

static void format_mpz_summary(const mpz_t z, char *buf, size_t buf_sz)
{
    size_t approx_len = mpz_sizeinbase(z, 10);
    if (approx_len <= 30) {
        char *raw = mpz_get_str(NULL, 10, z);
        char *commas = tet_format_commas_str(raw);
        snprintf(buf, buf_sz, "%s", commas);
        free(commas);
        void (*gmp_free_fn)(void *, size_t);
        mp_get_memory_functions(NULL, NULL, &gmp_free_fn);
        gmp_free_fn(raw, strlen(raw) + 1);
    } else {
        char *raw = mpz_get_str(NULL, 10, z);
        size_t real_len = strlen(raw);
        char *len_commas = tet_format_commas_u64((uint64_t)real_len);
        snprintf(buf, buf_sz, "%.12s...%s (%s-digit integer)",
                 raw, raw + real_len - 8, len_commas);
        free(len_commas);
        void (*gmp_free_fn)(void *, size_t);
        mp_get_memory_functions(NULL, NULL, &gmp_free_fn);
        gmp_free_fn(raw, real_len + 1);
    }
}

static void build_sci_from_head_and_digits(TetrationResult *res)
{
    if (!res->has_exact_digit_count || !res->head_digits || res->head_len == 0) return;

    mpz_t exp10;
    mpz_init(exp10);
    mpz_sub_ui(exp10, res->total_digits, 1);

    if (mpz_cmp_ui(res->total_digits, 15) <= 0 && res->full_digits) {
        char *commas = tet_format_commas_str(res->full_digits);
        snprintf(res->sci_approx, sizeof(res->sci_approx), "%s (exact)", commas);
        free(commas);
        mpz_clear(exp10);
        return;
    }

    char mant[24];
    size_t take = res->head_len < 16 ? res->head_len : 16;
    mant[0] = res->head_digits[0];
    if (take > 1) {
        mant[1] = '.';
        memcpy(mant + 2, res->head_digits + 1, take - 1);
        mant[take + 1] = '\0';
    } else {
        mant[1] = '\0';
    }

    char exp_summary[96];
    size_t e_len = mpz_sizeinbase(exp10, 10);
    if (e_len <= 24) {
        char *raw = mpz_get_str(NULL, 10, exp10);
        char *commas = tet_format_commas_str(raw);
        snprintf(exp_summary, sizeof(exp_summary), "%s", commas);
        free(commas);
        void (*gmp_free_fn)(void *, size_t);
        mp_get_memory_functions(NULL, NULL, &gmp_free_fn);
        gmp_free_fn(raw, strlen(raw) + 1);
    } else {
        char *raw = mpz_get_str(NULL, 10, exp10);
        size_t rl = strlen(raw);
        snprintf(exp_summary, sizeof(exp_summary), "%c.%.6s...e+%zu",
                 raw[0], raw + 1, rl - 1);
        void (*gmp_free_fn)(void *, size_t);
        mp_get_memory_functions(NULL, NULL, &gmp_free_fn);
        gmp_free_fn(raw, rl + 1);
    }

    snprintf(res->sci_approx, sizeof(res->sci_approx), "%s... x 10^%s", mant, exp_summary);
    mpz_clear(exp10);
}

static void update_tail_convergence(TetrationResult *res)
{
    if (!res->tail_digits || res->tail_len == 0) return;

    if (res->mode == TET_MODE_EXACT_FULL ||
        (res->is_small_const && res->base <= 1)) {
        /* Still check how many rightmost digits match infinite tower limit ^^inf base */
    }
    if (res->base == 0) {
        res->converged_tail_digits = 0; /* 0^^b alternates 1, 0, 1, 0 */
        res->fully_converged_tail = false;
        return;
    }
    if (res->base == 1) {
        res->converged_tail_digits = 1;
        res->fully_converged_tail = true;
        return;
    }

    size_t k = res->tail_len;
    if (res->height >= (uint64_t)k + 3ULL) {
        res->converged_tail_digits = k;
        res->fully_converged_tail = true;
        return;
    }

    if (res->stripped_base == 1 && res->pow10_shift > 0) {
        /* Power of 10: all trailing zeros in tail_digits (except possibly leading '1') match 0 */
        size_t zeros = res->tail_len;
        if (res->tail_digits[0] == '1') zeros = res->tail_len - 1;
        res->converged_tail_digits = zeros;
        res->fully_converged_tail = (zeros == res->tail_len);
        return;
    }

    /* At finite height b, cap the comparison window to avoid redundant deep modular work. */
    size_t chk = (size_t)res->height * 4 + 32;
    if (chk > k) chk = k;
    if (res->full_digits && res->full_len < chk) {
        chk = res->full_len;
    }

    char *inf_tail = tet_mod_pow10_str(res->base, (uint64_t)chk + 4ULL, chk);
    const char *cmp_cur = res->tail_digits;

    size_t matched = 0;
    size_t cur_len = strlen(cmp_cur);
    size_t inf_len = strlen(inf_tail);
    while (matched < chk && matched < cur_len && matched < inf_len) {
        if (cmp_cur[cur_len - 1 - matched] != inf_tail[inf_len - 1 - matched]) {
            break;
        }
        matched++;
    }

    res->converged_tail_digits = matched;
    res->fully_converged_tail = (matched == res->tail_len && res->height >= (uint64_t)res->tail_len + 2ULL);

    free(inf_tail);
}

/* =========================================================================
 * Main Tetration Computation & On-Demand Horizon Expansion
 * ========================================================================= */

bool tet_ensure_head(TetrationResult *res, size_t need_head)
{
    if (need_head == 0) return true;

    if (res->mode == TET_MODE_EXACT_FULL) {
        return true;
    }
    if (res->mode == TET_MODE_ANALYTIC) {
        if (res->is_small_const) return true;
        /* Base is 10^m, height >= 1: 1 followed by zeros */
        if (res->head_len >= need_head) return true;
        free(res->head_digits);
        res->head_digits = (char *)xmalloc(need_head + 1);
        res->head_digits[0] = '1';
        if (need_head > 1) memset(res->head_digits + 1, '0', need_head - 1);
        res->head_digits[need_head] = '\0';
        res->head_len = need_head;
        return true;
    }
    if (res->mode == TET_MODE_TOWER_ASYMPTOTIC) {
        return false;
    }

    /* TET_MODE_DUAL_HORIZON */
    if (res->head_len >= need_head) return true;

    /* Clamp need_head if total_digits_fits_u64 and need_head > total_digits_u64 */
    if (res->total_digits_fits_u64 && need_head > res->total_digits_u64) {
        need_head = (size_t)res->total_digits_u64;
    }

    char *new_head = NULL;
    compute_log10_and_leading(res->exponent, res->stripped_base, need_head, NULL, &new_head);
    free(res->head_digits);
    res->head_digits = new_head;
    res->head_len = strlen(new_head);
    build_sci_from_head_and_digits(res);
    return true;
}

bool tet_ensure_tail(TetrationResult *res, size_t need_tail)
{
    if (need_tail == 0) return true;

    if (res->mode == TET_MODE_EXACT_FULL) {
        return true;
    }
    if (res->mode == TET_MODE_ANALYTIC) {
        if (res->is_small_const) return true;
        if (res->tail_len >= need_tail) return true;
        free(res->tail_digits);
        res->tail_digits = (char *)xmalloc(need_tail + 1);
        memset(res->tail_digits, '0', need_tail);
        if (res->total_digits_fits_u64 && need_tail >= res->total_digits_u64) {
            /* Only happens if total_digits_u64 <= need_tail */
            size_t td = (size_t)res->total_digits_u64;
            free(res->tail_digits);
            res->tail_digits = (char *)xmalloc(td + 1);
            res->tail_digits[0] = '1';
            if (td > 1) memset(res->tail_digits + 1, '0', td - 1);
            res->tail_digits[td] = '\0';
            res->tail_len = td;
            return true;
        }
        res->tail_digits[need_tail] = '\0';
        res->tail_len = need_tail;
        return true;
    }

    /* DUAL_HORIZON or TOWER_ASYMPTOTIC */
    if (res->total_digits_fits_u64 && need_tail > res->total_digits_u64) {
        need_tail = (size_t)res->total_digits_u64;
    }
    if (res->tail_len >= need_tail) return true;

    char *new_tail = tet_mod_pow10_str(res->base, res->height, need_tail);
    free(res->tail_digits);
    res->tail_digits = new_tail;
    res->tail_len = need_tail;
    update_tail_convergence(res);
    return true;
}

void tet_compute(TetrationResult *res, uint64_t base, uint64_t height, const TetConfig *cfg_in)
{
    double t0 = now_ms();
    TetConfig cfg = cfg_in ? *cfg_in : tet_default_config();

    memset(res, 0, sizeof(*res));
    res->base = base;
    res->height = height;
    mpz_init(res->total_digits);
    mpz_init(res->exponent);

    /* Decompose base = stripped_base * 10^pow10_shift */
    res->stripped_base = base;
    res->pow10_shift = 0;
    if (base >= 10) {
        while (res->stripped_base % 10 == 0) {
            res->stripped_base /= 10;
            res->pow10_shift++;
        }
    }

    /* Case 0: Trivial constants (height == 0, height == 1, base == 0, base == 1) */
    if (height == 0 || base == 0 || base == 1 || height == 1) {
        uint64_t val = 1;
        if (height == 0) val = 1;
        else if (base == 0) val = (height % 2 == 0) ? 1 : 0;
        else if (base == 1) val = 1;
        else val = base; /* height == 1 */

        res->mode = TET_MODE_EXACT_FULL;
        snprintf(res->small_const_str, sizeof(res->small_const_str), "%" PRIu64, val);
        res->full_digits = xstrdup(res->small_const_str);
        res->full_len = strlen(res->full_digits);
        res->head_digits = xstrdup(res->full_digits);
        res->head_len = res->full_len;
        res->tail_digits = xstrdup(res->full_digits);
        res->tail_len = res->full_len;

        res->has_exact_digit_count = true;
        mpz_set_ui(res->total_digits, (unsigned long)res->full_len);
        sync_total_digits_u64(res);

        res->has_exact_exponent = (height >= 1);
        if (height >= 1) mpz_set_ui(res->exponent, (height == 1) ? 1UL : 0UL);

        snprintf(res->tower_expr, sizeof(res->tower_expr), "%" PRIu64 " ^^ %" PRIu64 " = %s",
                 base, height, res->full_digits);
        format_mpz_summary(res->total_digits, res->digit_count_summary, sizeof(res->digit_count_summary));
        build_sci_from_head_and_digits(res);
        update_tail_convergence(res);
        res->compute_ms = now_ms() - t0;
        return;
    }

    /* Walk up the exponent tower h = 1 .. height - 1 as long as bit-size <= MAX_EXACT_EXP_BITS */
    mpz_t cur;
    mpz_init_set_ui(cur, base); /* T(base, 1) = base */
    uint64_t reached_h = 1;
    double log2_base = log2((double)base);

    while (reached_h < height - 1) {
        if (!mpz_fits_ulong_p(cur)) break;
        unsigned long e_ul = mpz_get_ui(cur);
        if ((double)e_ul * log2_base > (double)MAX_EXACT_EXP_BITS) break;
        mpz_ui_pow_ui(cur, base, e_ul);
        reached_h++;
    }

    bool exponent_is_exact = (reached_h == height - 1);
    if (exponent_is_exact) {
        res->has_exact_exponent = true;
        mpz_set(res->exponent, cur);

        /* Format human-readable tower expression: base ^ <exponent> */
        char exp_buf[96];
        format_mpz_summary(res->exponent, exp_buf, sizeof(exp_buf));
        snprintf(res->tower_expr, sizeof(res->tower_expr), "%" PRIu64 " ^ %s", base, exp_buf);

        /* Check if full integer fits within cfg.max_full_digits */
        bool do_full = false;
        unsigned long e_ul = 0;
        if (mpz_fits_ulong_p(res->exponent)) {
            e_ul = mpz_get_ui(res->exponent);
            double est_digits = floor((double)e_ul * log10((double)base)) + 1.0;
            if (est_digits <= (double)cfg.max_full_digits) {
                do_full = true;
            }
        }

        if (do_full) {
            res->mode = TET_MODE_EXACT_FULL;
            mpz_t full_z;
            mpz_init(full_z);
            mpz_ui_pow_ui(full_z, base, e_ul);

            char *raw = mpz_get_str(NULL, 10, full_z);
            res->full_len = strlen(raw);
            res->full_digits = xstrdup(raw);

            void (*gmp_free_fn)(void *, size_t);
            mp_get_memory_functions(NULL, NULL, &gmp_free_fn);
            gmp_free_fn(raw, res->full_len + 1);
            mpz_clear(full_z);

            res->has_exact_digit_count = true;
            mpz_set_ui(res->total_digits, (unsigned long)res->full_len);
            sync_total_digits_u64(res);

            size_t h_take = res->full_len < cfg.initial_head ? res->full_len : cfg.initial_head;
            res->head_digits = (char *)xmalloc(h_take + 1);
            memcpy(res->head_digits, res->full_digits, h_take);
            res->head_digits[h_take] = '\0';
            res->head_len = h_take;

            size_t t_take = res->full_len < cfg.initial_tail ? res->full_len : cfg.initial_tail;
            res->tail_digits = (char *)xmalloc(t_take + 1);
            memcpy(res->tail_digits, res->full_digits + (res->full_len - t_take), t_take);
            res->tail_digits[t_take] = '\0';
            res->tail_len = t_take;

            format_mpz_summary(res->total_digits, res->digit_count_summary, sizeof(res->digit_count_summary));
            build_sci_from_head_and_digits(res);
            update_tail_convergence(res);
            mpz_clear(cur);
            res->compute_ms = now_ms() - t0;
            return;
        }

        /* Special case: base = 10^m (stripped_base == 1) -> Analytic 1000...000! */
        if (res->stripped_base == 1) {
            res->mode = TET_MODE_ANALYTIC;
            res->has_exact_digit_count = true;
            mpz_mul_ui(res->total_digits, res->exponent, res->pow10_shift);
            mpz_add_ui(res->total_digits, res->total_digits, 1);
            sync_total_digits_u64(res);

            tet_ensure_head(res, cfg.initial_head > 0 ? cfg.initial_head : 64);
            tet_ensure_tail(res, cfg.initial_tail > 0 ? cfg.initial_tail : 64);
            res->converged_tail_digits = res->tail_len;
            res->fully_converged_tail = true;

            format_mpz_summary(res->total_digits, res->digit_count_summary, sizeof(res->digit_count_summary));
            char exp10_buf[96];
            mpz_t z_zeros;
            mpz_init(z_zeros);
            mpz_sub_ui(z_zeros, res->total_digits, 1);
            format_mpz_summary(z_zeros, exp10_buf, sizeof(exp10_buf));
            snprintf(res->sci_approx, sizeof(res->sci_approx), "1 x 10^%s (exact power of 10)", exp10_buf);
            mpz_clear(z_zeros);
            mpz_clear(cur);
            res->compute_ms = now_ms() - t0;
            return;
        }

        /* Regime C: TET_MODE_DUAL_HORIZON (Exact total_digits + Leading + Trailing) */
        res->mode = TET_MODE_DUAL_HORIZON;
        res->has_exact_digit_count = true;

        mpz_t I_c;
        mpz_init(I_c);
        size_t init_h = cfg.initial_head > 0 ? cfg.initial_head : 64;
        compute_log10_and_leading(res->exponent, res->stripped_base, init_h, I_c, &res->head_digits);
        res->head_len = strlen(res->head_digits);

        /* total_digits = (I_c + 1) + pow10_shift * E */
        mpz_add_ui(res->total_digits, I_c, 1);
        if (res->pow10_shift > 0) {
            mpz_addmul_ui(res->total_digits, res->exponent, res->pow10_shift);
        }
        mpz_clear(I_c);
        sync_total_digits_u64(res);

        size_t init_t = cfg.initial_tail > 0 ? cfg.initial_tail : 64;
        tet_ensure_tail(res, init_t);

        format_mpz_summary(res->total_digits, res->digit_count_summary, sizeof(res->digit_count_summary));
        build_sci_from_head_and_digits(res);
        mpz_clear(cur);
        res->compute_ms = now_ms() - t0;
        return;
    }

    /* Exponent itself exceeds MAX_EXACT_EXP_BITS (height >= reached_h + 2). */
    /* Check if base == 10^m (stripped_base == 1): still analytic 1000...000! */
    if (res->stripped_base == 1) {
        res->mode = TET_MODE_ANALYTIC;
        res->has_exact_digit_count = false;
        tet_ensure_head(res, cfg.initial_head > 0 ? cfg.initial_head : 64);
        tet_ensure_tail(res, cfg.initial_tail > 0 ? cfg.initial_tail : 64);
        res->converged_tail_digits = res->tail_len;
        res->fully_converged_tail = true;

        snprintf(res->tower_expr, sizeof(res->tower_expr),
                 "%" PRIu64 " ^^ %" PRIu64 " (power-of-10 tower)", base, height);
        snprintf(res->digit_count_summary, sizeof(res->digit_count_summary),
                 "1 + (%u x %" PRIu64 "^^%" PRIu64 ") digits",
                 res->pow10_shift, base, height - 1);
        snprintf(res->sci_approx, sizeof(res->sci_approx),
                 "10 ^ (%u x %" PRIu64 "^^%" PRIu64 ") (exact 1 followed by zeros)",
                 res->pow10_shift, base, height - 1);
        mpz_clear(cur);
        res->compute_ms = now_ms() - t0;
        return;
    }

    /* Regime D: TET_MODE_TOWER_ASYMPTOTIC
     * `cur` holds exact T(base, reached_h). Compute asymptotic base-10 power tower scale! */
    res->mode = TET_MODE_TOWER_ASYMPTOTIC;
    res->has_exact_digit_count = false;

    /* At height reached_h + 1: log10(T(base, reached_h + 1)) = cur * log10(base).
     * Compute log10(cur) + log10(log10(base)) in double so we know log10(log10(T(a, reached_h+1))). */
    long int cur_exp2 = 0;
    double cur_mant2 = mpz_get_d_2exp(&cur_exp2, cur);
    double log10_cur = log10(cur_mant2) + (double)cur_exp2 * log10(2.0);
    double log10_base = log10((double)base);
    double log10_log10_base = log10(log10_base);

    /* Let L1 = log10(T(a, reached_h + 1)) = cur * log10(base).
     * Notice log10(L1) = log10_cur + log10_log10_base. */
    double log10_L1 = log10_cur + log10_log10_base;
    uint64_t rem_steps = height - (reached_h + 1); /* >= 1 */

    snprintf(res->tower_expr, sizeof(res->tower_expr),
             "%" PRIu64 " ^ (%" PRIu64 " ^^ %" PRIu64 ")", base, base, height - 1);

    if (rem_steps == 1 && log10_L1 < 15.0) {
        /* Example: 3^^5 -> reached_h = 3 (cur = 3^27 = 7.625e12), height = 5 (rem_steps = 1).
         * log10(digits(3^^5)) = T(3, 4)*log10(3) -> wait:
         * digits(a^^(reached_h+2)) ≈ T(a, reached_h+1) * log10(a) = 10^(L1 + log10_log10_base)! */
        mpz_t I_top;
        mpz_init(I_top);
        /* Compute L1 = cur * log10(base) accurately when stripped_base >= 2:
         * L1 = cur * (pow10_shift + log10(stripped_base)). */
        size_t ebits = mpz_sizeinbase(cur, 2);
        size_t F = 96;
        size_t L_bits = ebits + F;
        mpz_t lnc, ln10, l10base, prod, int_L1, frac_L1;
        mpz_inits(lnc, ln10, l10base, prod, int_L1, frac_L1, NULL);
        fp_ln_ui(lnc, base, L_bits);
        fp_ln_ui(ln10, 10, L_bits);
        mpz_mul_2exp(prod, lnc, L_bits);
        mpz_tdiv_q(l10base, prod, ln10);
        mpz_mul(prod, cur, l10base);
        mpz_tdiv_q_2exp(int_L1, prod, L_bits);
        mpz_fdiv_r_2exp(frac_L1, prod, L_bits);
        long int f_exp = 0;
        double f_d = mpz_get_d_2exp(&f_exp, frac_L1) * ldexp(1.0, (int)(f_exp - (long)L_bits));

        /* log10(digit_count) = int_L1 + f_d + log10(log10(base)) */
        double total_frac = f_d + log10_log10_base;
        long delta = (long)floor(total_frac);
        double rem_f = total_frac - (double)delta;
        if (delta >= 0) mpz_add_ui(int_L1, int_L1, (unsigned long)delta);
        else mpz_sub_ui(int_L1, int_L1, (unsigned long)(-delta));

        char exp_commas_buf[96];
        format_mpz_summary(int_L1, exp_commas_buf, sizeof(exp_commas_buf));
        double lead_d = pow(10.0, rem_f);
        snprintf(res->digit_count_summary, sizeof(res->digit_count_summary),
                 "~ %.8f x 10^%s digits", lead_d, exp_commas_buf);
        snprintf(res->sci_approx, sizeof(res->sci_approx),
                 "10 ^ (%.8f x 10^%s)", lead_d, exp_commas_buf);

        mpz_clears(lnc, ln10, l10base, prod, int_L1, frac_L1, I_top, NULL);
    } else {
        /* General high tower: T(a, b) ≈ 10 ^^ (rem_steps + 1; top = log10_L1) */
        uint64_t tens_for_digits = rem_steps; /* digits ≈ 10^(10^(...^log10_L1)) with rem_steps 10s */
        if (tens_for_digits <= 4) {
            char prefix[64] = "";
            for (uint64_t i = 0; i < tens_for_digits; i++) {
                strcat(prefix, "10^");
            }
            snprintf(res->digit_count_summary, sizeof(res->digit_count_summary),
                     "~ %s(%.6f) digits", prefix, log10_L1);
            snprintf(res->sci_approx, sizeof(res->sci_approx),
                     "~ 10^%s(%.6f)", prefix, log10_L1);
        } else {
            snprintf(res->digit_count_summary, sizeof(res->digit_count_summary),
                     "~ (10 ^^ %" PRIu64 ") ^ %.6f digits", tens_for_digits, log10_L1);
            snprintf(res->sci_approx, sizeof(res->sci_approx),
                     "~ (10 ^^ %" PRIu64 ") ^ %.6f", tens_for_digits + 1, log10_L1);
        }
    }

    size_t init_t = cfg.initial_tail > 0 ? cfg.initial_tail : 64;
    tet_ensure_tail(res, init_t);

    mpz_clear(cur);
    res->compute_ms = now_ms() - t0;
}

/* =========================================================================
 * Unified Digit Range Slicing Engine
 * ========================================================================= */

DigitSlice tet_get_slice(TetrationResult *res, int64_t start_idx, int64_t end_idx)
{
    DigitSlice s;
    memset(&s, 0, sizeof(s));

    if (start_idx == 0 || end_idx == 0) {
        s.status = SLICE_INVALID_RANGE;
        snprintf(s.error_msg, sizeof(s.error_msg),
                 "Digit indices are 1-based from the start (1..N) or negative from the end (-N..-1); 0 is invalid.");
        return s;
    }

    /* Case A: Total digit count fits in uint64_t (e.g. EXACT_FULL, or 3^^4 with 3.638e12 digits,
     * or 10^^3 with 10,000,000,001 digits). We can normalize BOTH positive and negative indices
     * into exact 1-based coordinates [1 .. N]! */
    if (res->has_exact_digit_count && res->total_digits_fits_u64) {
        int64_t N = (int64_t)res->total_digits_u64;
        int64_t norm_s = (start_idx > 0) ? start_idx : (N + 1 + start_idx);
        int64_t norm_e = (end_idx > 0) ? end_idx : (N + 1 + end_idx);

        if (norm_s < 1 || norm_e < 1 || norm_s > N || norm_e > N) {
            s.status = SLICE_OUT_OF_BOUNDS;
            char *n_commas = tet_format_commas_u64(res->total_digits_u64);
            snprintf(s.error_msg, sizeof(s.error_msg),
                     "Requested range [%" PRId64 "..%" PRId64 "] is outside [1..%s].",
                     start_idx, end_idx, n_commas);
            free(n_commas);
            return s;
        }
        if (norm_s > norm_e) {
            s.status = SLICE_INVALID_RANGE;
            snprintf(s.error_msg, sizeof(s.error_msg),
                     "Range start (%" PRId64 ") is after range end (%" PRId64 ").",
                     norm_s, norm_e);
            return s;
        }

        size_t len = (size_t)(norm_e - norm_s + 1);
        s.start_index_1based = (uint64_t)norm_s;
        s.end_index_1based = (uint64_t)norm_e;
        s.start_offset_from_end = (uint64_t)(N - norm_s + 1);
        s.end_offset_from_end = (uint64_t)(N - norm_e + 1);
        s.from_end = (start_idx < 0 && end_idx < 0 && res->mode != TET_MODE_EXACT_FULL);

        if (res->mode == TET_MODE_EXACT_FULL) {
            s.digits = (char *)xmalloc(len + 1);
            memcpy(s.digits, res->full_digits + (norm_s - 1), len);
            s.digits[len] = '\0';
            s.len = len;
            s.status = SLICE_OK;
            return s;
        }

        if (res->mode == TET_MODE_ANALYTIC) {
            s.digits = (char *)xmalloc(len + 1);
            memset(s.digits, '0', len);
            if (norm_s == 1) s.digits[0] = '1';
            s.digits[len] = '\0';
            s.len = len;
            s.status = SLICE_OK;
            return s;
        }

        /* DUAL_HORIZON with uint64_t total_digits (e.g. 3^^4 = 3,638,334,640,025 digits):
         * Check if slice is near the leading horizon or near the trailing horizon! */
        const uint64_t MAX_ON_DEMAND_HORIZON = 50000ULL;
        if ((uint64_t)norm_e <= MAX_ON_DEMAND_HORIZON) {
            tet_ensure_head(res, (size_t)norm_e);
            s.digits = (char *)xmalloc(len + 1);
            memcpy(s.digits, res->head_digits + (norm_s - 1), len);
            s.digits[len] = '\0';
            s.len = len;
            s.status = SLICE_OK;
            return s;
        }

        uint64_t need_tail_u64 = (uint64_t)(N - norm_s + 1);
        if (need_tail_u64 <= MAX_ON_DEMAND_HORIZON) {
            size_t need_tail = (size_t)need_tail_u64;
            tet_ensure_tail(res, need_tail);
            /* In tail_digits[0..tail_len-1], offset `d` from end (1 = last char) is at `tail_len - d`. */
            size_t offset_in_tail = res->tail_len - need_tail;
            s.digits = (char *)xmalloc(len + 1);
            memcpy(s.digits, res->tail_digits + offset_in_tail, len);
            s.digits[len] = '\0';
            s.len = len;
            s.status = SLICE_OK;
            return s;
        }

        s.status = SLICE_UNREACHABLE_INTERIOR;
        char *n_commas = tet_format_commas_u64(res->total_digits_u64);
        snprintf(s.error_msg, sizeof(s.error_msg),
                 "Digits %" PRId64 "..%" PRId64 " lie deep inside a %s-digit number. "
                 "Leading ranges (up to 1..50,000) and trailing ranges (-50,000..-1) are computable exactly.",
                 norm_s, norm_e, n_commas);
        free(n_commas);
        return s;
    }

    /* Case B: Total digit count exceeds uint64_t (e.g. 2^^6 with ~10^19728 digits)
     * OR is asymptotic (e.g. 3^^5, 3^^100, 10^^100).
     * Positive indices [1..K] address from the start; negative indices [-K..-1] address from the end. */
    if ((start_idx > 0 && end_idx < 0) || (start_idx < 0 && end_idx > 0)) {
        s.status = SLICE_UNREACHABLE_INTERIOR;
        snprintf(s.error_msg, sizeof(s.error_msg),
                 "Range [%" PRId64 "..%" PRId64 "] spans the entire %s number and cannot fit in memory. "
                 "Query a leading slice (e.g. 1:200) or a trailing slice (e.g. -200:-1).",
                 start_idx, end_idx, res->digit_count_summary);
        return s;
    }

    if (start_idx > 0 && end_idx > 0) {
        if (start_idx > end_idx) {
            s.status = SLICE_INVALID_RANGE;
            snprintf(s.error_msg, sizeof(s.error_msg),
                     "Range start (%" PRId64 ") is after range end (%" PRId64 ").",
                     start_idx, end_idx);
            return s;
        }
        size_t len = (size_t)(end_idx - start_idx + 1);
        s.from_end = false;
        s.start_index_1based = (uint64_t)start_idx;
        s.end_index_1based = (uint64_t)end_idx;

        if (res->mode == TET_MODE_ANALYTIC) {
            s.digits = (char *)xmalloc(len + 1);
            memset(s.digits, '0', len);
            if (start_idx == 1) s.digits[0] = '1';
            s.digits[len] = '\0';
            s.len = len;
            s.status = SLICE_OK;
            return s;
        }

        if (res->mode == TET_MODE_TOWER_ASYMPTOTIC) {
            s.status = SLICE_UNREACHABLE_INTERIOR;
            snprintf(s.error_msg, sizeof(s.error_msg),
                     "Leading digits of %" PRIu64 " ^^ %" PRIu64 " are mathematically out of reach "
                     "(requires log10(%" PRIu64 ") to %" PRIu64 "^^%" PRIu64 " precision). "
                     "Trailing digit ranges (e.g. -200:-1) ARE computable exactly!",
                     res->base, res->height, res->base, res->base, res->height - 1);
            return s;
        }

        /* DUAL_HORIZON (e.g. 2^^6) */
        const int64_t MAX_HEAD = 20000;
        if (end_idx > MAX_HEAD) {
            s.status = SLICE_UNREACHABLE_INTERIOR;
            snprintf(s.error_msg, sizeof(s.error_msg),
                     "Requested leading index %" PRId64 " exceeds on-demand precision limit (%" PRId64 ").",
                     end_idx, MAX_HEAD);
            return s;
        }

        tet_ensure_head(res, (size_t)end_idx);
        s.digits = (char *)xmalloc(len + 1);
        memcpy(s.digits, res->head_digits + (start_idx - 1), len);
        s.digits[len] = '\0';
        s.len = len;
        s.status = SLICE_OK;
        return s;
    }

    /* Both start_idx < 0 and end_idx < 0 (e.g. -200 .. -1) */
    if (start_idx > end_idx) {
        s.status = SLICE_INVALID_RANGE;
        snprintf(s.error_msg, sizeof(s.error_msg),
                 "Negative range start (%" PRId64 ") must be <= end (%" PRId64 "), e.g. -100:-1.",
                 start_idx, end_idx);
        return s;
    }

    uint64_t dist_start = (uint64_t)(-start_idx); /* e.g. 200 for -200 */
    uint64_t dist_end = (uint64_t)(-end_idx);     /* e.g. 1 for -1 */
    size_t len = (size_t)(dist_start - dist_end + 1);

    s.from_end = true;
    s.start_offset_from_end = dist_start;
    s.end_offset_from_end = dist_end;

    if (res->mode == TET_MODE_ANALYTIC) {
        s.digits = (char *)xmalloc(len + 1);
        memset(s.digits, '0', len);
        s.digits[len] = '\0';
        s.len = len;
        s.status = SLICE_OK;
        return s;
    }

    const uint64_t MAX_TAIL = 50000ULL;
    if (dist_start > MAX_TAIL) {
        s.status = SLICE_UNREACHABLE_INTERIOR;
        snprintf(s.error_msg, sizeof(s.error_msg),
                 "Requested trailing offset -%" PRIu64 " exceeds on-demand modular horizon (-%" PRIu64 ").",
                 dist_start, MAX_TAIL);
        return s;
    }

    tet_ensure_tail(res, (size_t)dist_start);
    size_t offset_in_tail = res->tail_len - (size_t)dist_start;
    s.digits = (char *)xmalloc(len + 1);
    memcpy(s.digits, res->tail_digits + offset_in_tail, len);
    s.digits[len] = '\0';
    s.len = len;
    s.status = SLICE_OK;
    return s;
}

void tet_free_slice(DigitSlice *slice)
{
    if (!slice) return;
    free(slice->digits);
    slice->digits = NULL;
    slice->len = 0;
}

void tet_free(TetrationResult *res)
{
    if (!res) return;
    mpz_clear(res->total_digits);
    mpz_clear(res->exponent);
    free(res->full_digits);
    free(res->head_digits);
    free(res->tail_digits);
    memset(res, 0, sizeof(*res));
}
