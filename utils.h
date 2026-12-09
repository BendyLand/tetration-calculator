#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int64_t start;
    int64_t end;
    char label[64];
} RangeSpec;

/* Parse a flexible digit range specification:
 *   "1:100", "1..100", ":100"       -> [1, 100]
 *   "-100:-1", "-100..-1", "-100:"  -> [-100, -1]
 *   "-500:-401"                     -> [-500, -401]
 *   "42"                            -> [42, 42]
 * Returns true on valid syntax, false otherwise. */
bool parse_range_spec(const char *spec, RangeSpec *out);

/* Parse a standalone unsigned 64-bit integer strictly. */
bool parse_u64_strict(const char *s, uint64_t *out);

/* Parse compact tetration token like "3^^4" or "2↑↑5". */
bool parse_tetration_token(const char *s, uint64_t *out_base, uint64_t *out_height);

/* Validate that a string consists solely of ASCII decimal digits '0'..'9'. */
bool is_digits_only(const char *s);
