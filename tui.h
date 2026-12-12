#pragma once

#include "tetration.h"

/* Launch interactive terminal digit-range explorer on `res`.
 * Allows scrolling, horizon switching, offset jumping, pattern searching,
 * live stats, and recomputing new tetrations dynamically.
 * Returns 0 on normal exit, non-zero if stdin/stdout is not a TTY. */
int tui_run(TetrationResult* res, const TetConfig* cfg);

