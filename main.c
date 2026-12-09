#define _POSIX_C_SOURCE 200809L

#include "tetration.h"
#include "tui.h"
#include "utils.h"
#include "view.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_RANGES 64

static void print_usage(const char *prog)
{
    printf(
        "Tetration Calculator & Digit-Range Explorer\n"
        "\n"
        "Usage:\n"
        "  %s <base> <height> [options]\n"
        "  %s <base>^^<height> [options]\n"
        "  %s -i [<base> <height>]\n"
        "\n"
        "Digit-Range Views (1-based from start, negative from end):\n"
        "  -r, --range START:END     Display slice of digits (repeatable; also START..END)\n"
        "                              1:100      first 100 digits (most significant)\n"
        "                              5001:5200  interior digits 5,001 through 5,200\n"
        "                              -100:-1    last 100 digits (-100: shorthand)\n"
        "                              -500:-401  100 digits ending 401 places from right\n"
        "      --head K              Display the first K digits (alias for -r 1:K)\n"
        "      --tail K              Display the last K digits (alias for -r -K:-1)\n"
        "      --at POS [-w WIDTH]   Display WIDTH digits (default 100) starting at POS\n"
        "      --full                Display every digit (when full value fits in memory)\n"
        "\n"
        "Exploration & Analysis:\n"
        "  -i, --interactive         Launch interactive terminal digit-viewport explorer\n"
        "  -f, --find PATTERN        Search for a digit sequence and show highlighted context\n"
        "      --context N           Context digits around each search match (default: 25)\n"
        "      --max-matches N       Maximum search match cards to display (default: 10)\n"
        "  -s, --stats               Show digit frequency histogram & uniformity score\n"
        "\n"
        "Formatting & Engine:\n"
        "      --cols N              Digits per row in grid view (default: 50)\n"
        "      --group N             Digits per column group (default: 5)\n"
        "      --raw                 Print raw digits only for requested slice(s)\n"
        "      --no-color            Disable ANSI colors\n"
        "      --max-full-digits N   Threshold for full integer materialization (default: 2000000)\n"
        "  -h, --help                Show this help message\n"
        "\n"
        "Examples:\n"
        "  %s 3 3                                   # Exact 13-digit result of 3↑↑3\n"
        "  %s 2 5 -r 1:80 -r 9801:9880 -r -80:-1    # Head, middle, and tail of 2↑↑5 (19,729 digits)\n"
        "  %s 3^^4 --head 150 --tail 150            # Exact outer horizons of 3↑↑4 (3.638 trillion digits)\n"
        "  %s 2^^6 --head 100 --tail 100            # Exact horizons of 2↑↑6 (~10^19,728 digits)\n"
        "  %s 3 1000000 --tail 200                  # Exact last 200 digits of 3↑↑1,000,000\n"
        "  %s 2 5 --find 65536 --stats              # Search for '65536' and inspect digit frequencies\n"
        "  %s 3 4 -i                                # Scroll interactively through 3↑↑4\n",
        prog, prog, prog, prog, prog, prog, prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
    if (argc <= 1) {
        print_usage(argv[0]);
        return 0;
    }

    bool have_base = false;
    bool have_height = false;
    uint64_t base = 0;
    uint64_t height = 0;

    RangeSpec ranges[MAX_RANGES];
    size_t num_ranges = 0;

    bool has_at = false;
    int64_t at_pos = 1;
    uint64_t at_window = 100;

    bool show_full = false;
    bool interactive = false;
    bool show_stats = false;
    bool raw_output = false;
    bool force_no_color = (getenv("NO_COLOR") != NULL);

    const char *find_pattern = NULL;
    uint64_t find_context = 25;
    uint64_t find_max_matches = 10;

    uint64_t cols_per_row = 50;
    uint64_t group_size = 5;
    TetConfig cfg = tet_default_config();

    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(arg, "-i") == 0 || strcmp(arg, "--interactive") == 0) {
            interactive = true;
        } else if (strcmp(arg, "--full") == 0 || strcmp(arg, "--all") == 0) {
            show_full = true;
        } else if (strcmp(arg, "-s") == 0 || strcmp(arg, "--stats") == 0) {
            show_stats = true;
        } else if (strcmp(arg, "--raw") == 0) {
            raw_output = true;
        } else if (strcmp(arg, "--no-color") == 0) {
            force_no_color = true;
        } else if (strcmp(arg, "-r") == 0 || strcmp(arg, "--range") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: %s requires a START:END argument.\n", arg);
                return 1;
            }
            const char *spec = argv[++i];
            if (num_ranges >= MAX_RANGES) {
                fprintf(stderr, "Error: too many --range specifications (max %d).\n", MAX_RANGES);
                return 1;
            }
            if (!parse_range_spec(spec, &ranges[num_ranges])) {
                fprintf(stderr, "Error: invalid range \"%s\" (expected e.g. 1:100, 500..600, or -100:-1).\n", spec);
                return 1;
            }
            num_ranges++;
        } else if (strcmp(arg, "--head") == 0) {
            uint64_t k = 0;
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &k) || k == 0) {
                fprintf(stderr, "Error: --head requires a positive integer count.\n");
                return 1;
            }
            if (num_ranges < MAX_RANGES) {
                ranges[num_ranges].start = 1;
                ranges[num_ranges].end = (int64_t)k;
                snprintf(ranges[num_ranges].label, sizeof(ranges[num_ranges].label),
                         "Leading %" PRIu64 " Digits", k);
                num_ranges++;
            }
        } else if (strcmp(arg, "--tail") == 0) {
            uint64_t k = 0;
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &k) || k == 0) {
                fprintf(stderr, "Error: --tail requires a positive integer count.\n");
                return 1;
            }
            if (num_ranges < MAX_RANGES) {
                ranges[num_ranges].start = -(int64_t)k;
                ranges[num_ranges].end = -1;
                snprintf(ranges[num_ranges].label, sizeof(ranges[num_ranges].label),
                         "Trailing %" PRIu64 " Digits", k);
                num_ranges++;
            }
        } else if (strcmp(arg, "--at") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --at requires a non-zero digit position.\n");
                return 1;
            }
            RangeSpec tmp;
            if (!parse_range_spec(argv[++i], &tmp) || tmp.start != tmp.end) {
                fprintf(stderr, "Error: invalid --at position \"%s\".\n", argv[i]);
                return 1;
            }
            has_at = true;
            at_pos = tmp.start;
        } else if (strcmp(arg, "-w") == 0 || strcmp(arg, "--window") == 0) {
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &at_window) || at_window == 0) {
                fprintf(stderr, "Error: %s requires a positive window size.\n", arg);
                return 1;
            }
        } else if (strcmp(arg, "-f") == 0 || strcmp(arg, "--find") == 0 || strcmp(arg, "--search") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: %s requires a digit pattern.\n", arg);
                return 1;
            }
            find_pattern = argv[++i];
            if (!is_digits_only(find_pattern)) {
                fprintf(stderr, "Error: search pattern \"%s\" must contain digits 0-9 only.\n", find_pattern);
                return 1;
            }
        } else if (strcmp(arg, "--context") == 0) {
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &find_context)) {
                fprintf(stderr, "Error: --context requires a non-negative integer.\n");
                return 1;
            }
        } else if (strcmp(arg, "--max-matches") == 0) {
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &find_max_matches) || find_max_matches == 0) {
                fprintf(stderr, "Error: --max-matches requires a positive integer.\n");
                return 1;
            }
        } else if (strcmp(arg, "--cols") == 0) {
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &cols_per_row) || cols_per_row == 0) {
                fprintf(stderr, "Error: --cols requires a positive integer.\n");
                return 1;
            }
        } else if (strcmp(arg, "--group") == 0) {
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &group_size) || group_size == 0) {
                fprintf(stderr, "Error: --group requires a positive integer.\n");
                return 1;
            }
        } else if (strcmp(arg, "--max-full-digits") == 0) {
            uint64_t lim = 0;
            if (i + 1 >= argc || !parse_u64_strict(argv[++i], &lim)) {
                fprintf(stderr, "Error: --max-full-digits requires a non-negative integer.\n");
                return 1;
            }
            cfg.max_full_digits = (size_t)lim;
        } else if (!have_base && parse_tetration_token(arg, &base, &height)) {
            have_base = true;
            have_height = true;
        } else if (!have_base && parse_u64_strict(arg, &base)) {
            have_base = true;
        } else if (have_base && !have_height && parse_u64_strict(arg, &height)) {
            have_height = true;
        } else {
            fprintf(stderr, "Error: unrecognized argument \"%s\". Run with --help for usage.\n", arg);
            return 1;
        }
    }

    if (has_at && num_ranges < MAX_RANGES) {
        ranges[num_ranges].start = at_pos;
        if (at_pos > 0) {
            ranges[num_ranges].end = at_pos + (int64_t)at_window - 1;
        } else {
            int64_t e = at_pos + (int64_t)at_window - 1;
            if (e > -1) e = -1;
            ranges[num_ranges].end = e;
        }
        snprintf(ranges[num_ranges].label, sizeof(ranges[num_ranges].label),
                 "Window at %" PRId64 " (%s%" PRIu64 " digits)",
                 at_pos, at_pos < 0 ? "up to " : "", at_window);
        num_ranges++;
    }

    if (!have_base || !have_height) {
        if (interactive && !have_base) {
            /* Default showcase in standalone `-i` mode: 2 ↑↑ 5 (19,729 exact digits) */
            base = 2;
            height = 5;
            have_base = true;
            have_height = true;
        } else {
            fprintf(stderr, "Error: please specify both <base> and <height> (e.g. '%s 2 5' or '%s 3^^4').\n",
                    argv[0], argv[0]);
            return 1;
        }
    }

    /* Tune initial head/tail precomputation to match requested ranges right away */
    for (size_t i = 0; i < num_ranges; i++) {
        if (ranges[i].end > 0 && (size_t)ranges[i].end > cfg.initial_head && ranges[i].end <= 20000) {
            cfg.initial_head = (size_t)ranges[i].end;
        }
        if (ranges[i].start < 0 && (size_t)(-ranges[i].start) > cfg.initial_tail && (-ranges[i].start) <= 50000) {
            cfg.initial_tail = (size_t)(-ranges[i].start);
        }
    }

    TetrationResult res;
    tet_compute(&res, base, height, &cfg);

    if (interactive) {
        int rc = tui_run(&res, &cfg);
        tet_free(&res);
        return rc;
    }

    bool use_color = !force_no_color && isatty(STDOUT_FILENO);
    ViewStyle style = view_default_style(use_color);
    style.cols_per_row = (size_t)cols_per_row;
    style.group_size = (size_t)group_size;
    style.highlight_pattern = find_pattern;

    /* Raw output mode: emit plain digits without decorative headers */
    if (raw_output) {
        int exit_code = 0;
        if (show_full || num_ranges == 0) {
            if (res.mode == TET_MODE_EXACT_FULL && res.full_digits) {
                puts(res.full_digits);
            } else {
                fprintf(stderr, "Error: full raw output unavailable for %s; specify a range (e.g. --head 100 or --tail 100).\n",
                        res.digit_count_summary);
                exit_code = 1;
            }
        } else {
            for (size_t i = 0; i < num_ranges; i++) {
                DigitSlice sl = tet_get_slice(&res, ranges[i].start, ranges[i].end);
                if (sl.status == SLICE_OK && sl.digits) {
                    puts(sl.digits);
                } else {
                    fprintf(stderr, "Error (%s): %s\n", ranges[i].label, sl.error_msg);
                    exit_code = 1;
                }
                tet_free_slice(&sl);
            }
        }
        tet_free(&res);
        return exit_code;
    }

    /* Formatted output mode */
    int exit_code = 0;

    if (show_full) {
        view_print_summary(stdout, &res, &style);
        if (res.mode == TET_MODE_EXACT_FULL) {
            DigitSlice all = tet_get_slice(&res, 1, (int64_t)res.total_digits_u64);
            view_print_slice(stdout, &res, &all, "Full Exact Result", &style);
            tet_free_slice(&all);
        } else {
            fprintf(stdout,
                    "\nFull expansion of %" PRIu64 " ↑↑ %" PRIu64 " (%s) cannot be materialized in memory.\n"
                    "Use --head K, --tail K, -r START:END, or -i to view specific digit ranges.\n",
                    base, height, res.digit_count_summary);
            exit_code = 1;
        }
    } else if (num_ranges > 0) {
        view_print_summary(stdout, &res, &style);
        for (size_t i = 0; i < num_ranges; i++) {
            DigitSlice sl = tet_get_slice(&res, ranges[i].start, ranges[i].end);
            if (sl.status != SLICE_OK) exit_code = 1;
            view_print_slice(stdout, &res, &sl, ranges[i].label, &style);
            if (show_stats && sl.status == SLICE_OK) {
                view_print_stats(stdout, sl.digits, sl.len, ranges[i].label, &style);
            }
            tet_free_slice(&sl);
        }
    } else if (find_pattern) {
        view_print_summary(stdout, &res, &style);
    } else {
        view_print_default_overview(stdout, &res, &style);
    }

    if (find_pattern) {
        view_search_and_print(stdout, &res, find_pattern, (size_t)find_context, (size_t)find_max_matches, &style);
    }

    if (show_stats && num_ranges == 0) {
        if (res.mode == TET_MODE_EXACT_FULL && res.full_digits) {
            view_print_stats(stdout, res.full_digits, res.full_len, "All Digits", &style);
        } else {
            if (res.head_digits && res.head_len > 0) {
                view_print_stats(stdout, res.head_digits, res.head_len, "Cached Leading Horizon", &style);
            }
            if (res.tail_digits && res.tail_len > 0) {
                view_print_stats(stdout, res.tail_digits, res.tail_len, "Cached Trailing Horizon", &style);
            }
        }
    }

    tet_free(&res);
    return exit_code;
}
