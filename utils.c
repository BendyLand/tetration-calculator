#include "utils.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool is_digits_only(const char *s)
{
    if (!s || !*s) return false;
    for (size_t i = 0; s[i]; i++) {
        if (!isdigit((unsigned char)s[i])) return false;
    }
    return true;
}

bool parse_u64_strict(const char *s, uint64_t *out)
{
    if (!s || !*s) return false;
    if (!isdigit((unsigned char)*s)) return false;
    errno = 0;
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno != 0 || !end || *end != '\0') return false;
    *out = (uint64_t)v;
    return true;
}

static bool parse_i64_part(const char *s, size_t len, int64_t *out)
{
    if (len == 0 || len >= 32) return false;
    char buf[32];
    memcpy(buf, s, len);
    buf[len] = '\0';

    const char *p = buf;
    if (*p == '-' || *p == '+') p++;
    if (!isdigit((unsigned char)*p)) return false;

    errno = 0;
    char *end = NULL;
    long long v = strtoll(buf, &end, 10);
    if (errno != 0 || !end || *end != '\0' || v == 0) return false;
    *out = (int64_t)v;
    return true;
}

bool parse_range_spec(const char *spec, RangeSpec *out)
{
    if (!spec || !*spec || !out) return false;

    /* Locate delimiter: ".." or ":" or "," */
    const char *delim = strstr(spec, "..");
    size_t dlen = 2;
    if (!delim) {
        delim = strchr(spec, ':');
        dlen = 1;
    }
    if (!delim) {
        delim = strchr(spec, ',');
        dlen = 1;
    }

    if (!delim) {
        /* Single index */
        int64_t idx = 0;
        if (!parse_i64_part(spec, strlen(spec), &idx)) return false;
        out->start = idx;
        out->end = idx;
        snprintf(out->label, sizeof(out->label), "Digit %" PRId64, idx);
        return true;
    }

    size_t left_len = (size_t)(delim - spec);
    const char *right_str = delim + dlen;
    size_t right_len = strlen(right_str);

    if (left_len == 0 && right_len == 0) return false;

    int64_t s = 1;
    int64_t e = -1;

    if (left_len > 0) {
        if (!parse_i64_part(spec, left_len, &s)) return false;
    } else {
        s = 1; /* ":100" -> "1:100" */
    }

    if (right_len > 0) {
        if (!parse_i64_part(right_str, right_len, &e)) return false;
    } else {
        /* "100:" is ambiguous for huge numbers unless negative "-100:" -> "-100:-1" */
        if (s < 0) {
            e = -1;
        } else {
            return false;
        }
    }

    out->start = s;
    out->end = e;
    snprintf(out->label, sizeof(out->label), "Range %s", spec);
    return true;
}

bool parse_tetration_token(const char *s, uint64_t *out_base, uint64_t *out_height)
{
    if (!s) return false;
    const char *sep = strstr(s, "^^");
    size_t slen = 2;
    if (!sep) {
        /* UTF-8 double up-arrow "↑↑" (\xe2\x86\x91\xe2\x86\x91) */
        sep = strstr(s, "\xe2\x86\x91\xe2\x86\x91");
        slen = 6;
    }
    if (!sep) return false;

    size_t left_len = (size_t)(sep - s);
    if (left_len == 0 || left_len >= 32) return false;

    char left_buf[32];
    memcpy(left_buf, s, left_len);
    left_buf[left_len] = '\0';

    uint64_t a = 0, b = 0;
    if (!parse_u64_strict(left_buf, &a)) return false;
    if (!parse_u64_strict(sep + slen, &b)) return false;

    *out_base = a;
    *out_height = b;
    return true;
}
