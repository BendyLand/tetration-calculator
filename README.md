# Tetration Calculator & Digit-Range Explorer

A fast C calculator and digit-viewport explorer for **tetration** ($^b a = a \uparrow\uparrow b$), capable of slicing and inspecting digit ranges across both exact multi-million-digit results and hyper-astronomical power towers.

## Capabilities

Tetration grows too fast for any single representation, so the engine automatically selects from four exact mathematical regimes:

1. **Exact Full Integer (`a ↑↑ b` up to millions of digits, e.g. `2 ↑↑ 5`, `6 ↑↑ 3`, `7 ↑↑ 3`)**
   - Materializes every decimal digit in memory via GMP so you can slice **any** interior range (`-r 5001:5200`), search for digit substrings (`--find`), or inspect digit frequency histograms (`--stats`).
2. **Dual-Horizon Exact (`3 ↑↑ 4` with 3.638 trillion digits, `2 ↑↑ 6` with $\sim 10^{19,728}$ digits, `6 ↑↑ 4`)**
   - Computes the exact exponent $E = a \uparrow\uparrow (b-1)$ and combines:
     - **Arbitrary-precision fixed-point $\log_{10}$** (with adaptive guard-bit boundary verification) for the **exact total digit count** and **exact leading digit ranges** (`1..K`).
     - **Linear-chain Chinese Remainder Theorem ($\bmod 2^u \cdot 5^v$) modular tower reduction** for **exact trailing digit ranges** (`-K..-1`).
3. **Asymptotic Power Tower + Exact 10-adic Tail (`3 ↑↑ 5`, `3 ↑↑ 1000000`, `99 ↑↑ 99999`)**
   - Reports power-tower magnitude and computes **exact trailing digit ranges** at arbitrary heights, highlighting digits that have permanently converged to the infinite 10-adic tower $^{\infty}a$.
4. **Closed-Form Power-of-10 Analytic (`10 ↑↑ 3`, `100 ↑↑ 50`)**
   - Evaluates arbitrary leading, interior, and trailing slices in $O(1)$.

## Building

Requires `gcc` and `libgmp` (`libgmp-dev` on Debian/Ubuntu):

```bash
make
```

## Usage

```bash
# Default overview (summary + head/midpoint/tail viewports)
./main 3 3
./main 2 5
./main 3^^4

# Inspect specific 1-based leading, interior, or negative trailing ranges
./main 2 5 -r 1:80 -r 9801:9880 -r -80:-1
./main 3^^4 --head 150 --tail 150
./main 3^^4 -r -1000:-901
./main 2^^6 --head 100 --tail 100
./main 3 1000000 --tail 200

# Search for a digit pattern and show digit frequency statistics
./main 2 5 --find 65536 --stats

# Emit raw digits only for scripting / pipelines
./main 3 4 --head 100 --raw

# Launch the interactive terminal Digit-Viewport Explorer
./main 2 5 -i
./main 3 4 -i
```

### Interactive Explorer Keys (`-i`)

| Key | Action |
|---|---|
| `↑` / `↓` or `k` / `j` | Scroll up / down one row |
| `PgUp` / `PgDn` or `u` / `d` | Scroll up / down one page (auto-expands precision/modulus at horizon edges) |
| `Tab` | Switch between Leading (`log10`) and Trailing (`mod 10^k`) horizons |
| `g` / `G` (`Home` / `End`) | Jump to first leading digit / final trailing digits |
| `:` | Jump to a specific digit index (`5000`), trailing offset (`-1000`), or percentage (`50%`) |
| `/` (`n` / `N`) | Search for a digit sequence (next / previous match) |
| `s` | Toggle live viewport digit frequency panel |
| `t` | Enter a new `base height` (e.g. `2 6` or `3^^4`) on the fly |
| `q` / `Esc` | Quit |
