#pragma once

#include "tetration.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
    bool use_color;
    size_t cols_per_row;          /* Default: 50 */
    size_t group_size;            /* Default: 5 */
    const char *highlight_pattern; /* Optional digit substring to highlight */
} ViewStyle;

ViewStyle view_default_style(bool use_color);

const char *view_mode_name(TetMode mode);

void view_print_summary(FILE *out, const TetrationResult *res, const ViewStyle *style);

void view_print_slice(
    FILE *out,
    const TetrationResult *res,
    const DigitSlice *slice,
    const char *label,
    const ViewStyle *style);

void view_print_slice_error(
    FILE *out,
    const DigitSlice *slice,
    const char *raw_spec,
    const ViewStyle *style);

void view_print_default_overview(FILE *out, TetrationResult *res, const ViewStyle *style);

void view_print_stats(
    FILE *out,
    const char *digits,
    size_t len,
    const char *scope_label,
    const ViewStyle *style);

void view_search_and_print(
    FILE *out,
    TetrationResult *res,
    const char *pattern,
    size_t context_radius,
    size_t max_matches,
    const ViewStyle *style);
