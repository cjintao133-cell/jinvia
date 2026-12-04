# Changelog

All notable changes to this project are documented here. Format based on [Keep a Changelog](https://keepachangelog.com/), versioning [SemVer](https://semver.org/).

## [0.2.0] - 2026-12-04

### Security (5 fixes, each with regression tests in `tests/test_security.c`)
- **MCP JSON input budget**: depth ≤ 32, ≤ 200k nodes, line ≤ 1 MiB, file ≤ 1 MiB. Deep nesting no longer recurses into stack overflow; oversized lines are drained and rejected instead of growing without bound.
- **Capability binding by name**: `HOST k` now resolves to `needs[k]` through a host-side map, not the host registration order. Added `jinvia_set_grants()`: `needs` is only a *request*; the host's explicit grant table is the approval (default-deny). Duplicate host registration is idempotent.
- **Wall-clock budget that covers host calls**: the VM switched from `clock()` (CPU time) to `CLOCK_MONOTONIC`; the budget is checked before and after every `OP_HOST`, so a blocking host function can no longer outlive the budget. New distinct error codes `J_ERR_TIMEOUT` / `J_ERR_HOSTBUDGET`.
- **Load-time limits & entry-path validation**: module bytes ≤ 8 MiB, total decoded code ≤ 4 MiB, `capability.conf` ≤ 64 KiB; `entry` rejects `/`, `\`, `..`, absolute and hidden paths in both `jinvia_load` and MCP. `j_parse` now bounds the DATA section and total code.
- **Tool identity & host quota**: duplicate tool names are marked ambiguous, hidden from `tools/list`, and refused at `tools/call`; JSON strings containing U+0000 are rejected (prevents name truncation collisions); `j_vm_set_host_budget()` caps HOST calls per invocation (CLI/MCP default 1,000,000).

### Added
- **Bytecode verifier on the untrusted path**: `jinvia_load` runs `j_verify` before creating the VM (verifies stack height, jump targets, terminators). `j_vm_new` stays raw for direct-engine tests (`j_vm_last_error()` distinguishes causes).
- **C subset: `char`, pointers, bounded arrays, string literals**: `int*`/`char*`, `&`/`*`, `a[i]`, `int a[10]`, `char b[64]`, `"..."` with escapes. Array indexing performs a signed bounds check and traps (`OP_TRAP`) instead of touching out-of-object memory. New `OP_TRAP`, DATA section (id 5), `.data <off> <hex...>` assembler directive.
- **Tool entry points with parameters**: `j_cc_compile_tool()` / `jinvia cc --entry NAME`; entry may take `(ptr,len)` string slots. MCP injects string arguments *after* the module's static area (`jinvia_static_size`), so literals/arrays are never overwritten.
- **Per-call linear-memory reset**: after every `j_vm_call`, memory is zeroed and the DATA section restored, so one invocation cannot leak state into the next.
- **C tool examples**: `strlen_c`, `count_char`, `kv_get`, built by `examples/build-c-tools.sh`; end-to-end MCP test in `test-c.sh`.
- Version macros `JINVIA_VERSION_*` (0.2.0) and `serverInfo.version` now report it; `jinvia_last_error()` gives a readable reason.

### Verified
- C-GATE GREEN: 18 suites × (normal + ASan+UBSan + Valgrind) + CLI integration (incl. C tools end-to-end) + sandbox-showdown 7/7 + fuzz.
- Coverage gate now also runs the C-compiler, MCP and security suites against instrumented engine objects; core line coverage 81.9% (gate ≥80%), whole tree 74.2%.

## [0.1.4] - 2026-11-25

### Security
- **Sandbox: enforce iron law #1 (default-deny).** A capability may now only `HOST`-call a host whose name it declared in `needs`; previously any *registered* host was callable by index, so a capability declaring `read:temp` could still invoke `open:door`. Added a `name_in_needs` check in `jinvia_load` and an `examples/sneaky` regression case (denied with exit 3). Found via self-audit — see `docs/REVIEW.md`.
- **VM: wall-clock time budget.** In addition to the step limit, each call is now bounded by a wall-clock budget (default 2 s in CLI/MCP, checked every 4096 steps), so a slow or hostile capability can no longer hang the single-threaded MCP server. New `jinvia_set_time_budget()`. ABI-safe: `JLimits` is unchanged (budget kept internal).

### Docs
- README / README.en: TL;DR + 30-second quickstart on the first screen; added an honest **Limitations** section (MCU/bare-metal is a design goal, not yet hardware-validated; single-instance serial; ~270 MIPS is a micro-benchmark; not WASM-compatible; restricted C subset only).
- SPEC.md: corrected `main.wasm` -> `main.jcb` (JCB bytecode).
- Added `docs/REVIEW.md`: a security / robustness self-audit (what was found, verified, fixed — including two false alarms that were checked and dismissed).

### Verified
- C-GATE GREEN: 17 suites × (normal + ASan+UBSan + Valgrind) + CLI integration (incl. `undeclared-host bypass denied(3)`) + sandbox-showdown 7/7 + fuzz 250000×4.

## [0.1.3] - 2026-11-23

### Fixed
- Memory safety (from static analysis): no longer double-free a realloc'd pointer in `jcb_asm` (split realloc checks); don't free `ins` before handing it to the caller in `jcb_verify`; guard nullable locals in `jcb_vm`.
- `mcp`: `jesc()` guards a NULL string (prevents a crash when an incoming JSON field is missing).
- Portability: replace POSIX-only `getline()` with a portable `read_line()` — fixes the Windows/mingw build.
- Explicit integer casts in `jcb_read`, `jcb_vm`, `jcb_asm` for clean `-Wconversion -Wsign-conversion` builds.

### Verified
- gcc/clang {c11,gnu11,c17} x {O0,O2,O3,Os}; ASan+UBSan, Valgrind; clang-analyzer and cppcheck clean.
- Builds & runs on Linux (x86-64, aarch64), Alpine/musl, and Windows (mingw). `-Wconversion -Werror` clean on gcc and clang. C-GATE GREEN.

## [Unreleased]

### Added
- **MCP tool arguments**: `capability.conf` now accepts `params: a, b` (or `name:bool` / `name:string`); `tools/list` emits a typed `inputSchema` (integer/boolean/string, all required), and `tools/call` maps the JSON `arguments` by name into `j_vm_call`. `string` params are copied into the tool's linear memory and passed as `(ptr,len)` (requires `.memory N`). New `jinvia_call_args` / `jinvia_entry_nparams` / `jinvia_mem_size` / `jinvia_mem_write` API. Example tools `examples/add` (a+b), `examples/scale` (bool), `examples/strlen` (string).
- Fixed Windows/MinGW `-Werror` build: replaced non-portable `%zu` with `%llu` + cast in `jcb_cc.c` / `main.c` (MinGW CRT lacks `%zu`).
- Expanded MCP tests (JSON escapes, surrogate pairs, nested args, error paths) and C-compiler negative tests; MCP JSON layer coverage 57%->76%.
- README badge set (CI, license, C11, 0-deps, coverage, throughput, release, platforms, MCP, PRs); prepared OpenSSF Scorecard + CodeQL workflows under `docs/publish/`.
- **MCP stdio server** (`jinvia mcp <tools-dir>`): exposes capability packages as MCP tools; `tools/call` runs untrusted bytecode inside the sandbox with default-deny. Methods: initialize / tools/list / tools/call / ping. Self-contained JSON parser (zero deps). Docs: `docs/mcp.md`.
- Pure-C **C-subset compiler** (`jinvia cc in.c out.jcbasm`): `int` globals/locals, functions/recursion, arithmetic, comparisons, `&& || !`, `if/else/while/return`, `extern int host(int)`. Tests: normal + ASan/UBSan + Valgrind.
- `examples/cc/` — five runnable C programs (fib, gcd, primes, collatz, sensor-double).
- `examples/sandbox-showdown/` — 7 malicious capabilities, all blocked; `showdown.sh` (+ `--check`).
- `make bench` — throughput / load / latency numbers.
- GitHub Actions CI: gcc/clang gate, coverage, portability, x86-32, aarch64 via QEMU, cppcheck.
- Apache-2.0 `LICENSE` file; English `README.en.md`.

### Fixed
- `Makefile` omitted `src/jinvia.c` (link failure).
- C-subset compiler: `memcpy(dst, NULL, 0)` UB; freeing uninitialized state on early-error paths.

## [0.1.0] — unreleased
- Initial engine: JCB bytecode, VM with DoS budgets, default-deny capability gate, assembler/disassembler, load-time verifier, library API.
