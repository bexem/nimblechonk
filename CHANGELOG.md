# Changelog

All notable changes to NimbleChonk are documented here.

## v1.2.5 (2026-12-30)

### Fixed
- **Engine & HTTP worker exception safety:** Wrapped engine-queue dispatch jobs (`run_http_server`) and HTTP worker `handle_client` calls in `try/catch` guards so an unexpected exception records a sanitized `runtime_error` and cleanly unblocks waiting clients instead of deadlocking or terminating the server.

### Added
- **`nimblechonk doctor` diagnostic command:** Prints version/commit, CPU ISA capabilities (AVX-512 / BF16 / AVX-VNNI), host RAM total/available, disk free space, model bundle & `experts2.ncx` / `vision.safetensors` checks, GPU/driver summary via `nvidia-smi`, and update/telemetry settings.
- **Automated stability & regression tooling:** Added `scripts/soak_test.py` (health, malformed 400 checks, underscored streaming `tool_calls`, abrupt mid-stream disconnects, concurrent `/api/stats` polling, and repeated CPU vision requests), expanded `tests/t_radix_kv.cpp` with `parse_messages_json` and 1-byte `StopFilter` boundary checks.

## v1.2.3 (2026-12-30)

### Fixed
- **OpenAI streaming `tool_calls` truncation (#3):** Buffer `OutputParser::TOOL_NAME` deltas until the tool name completes (`[ARGS]`, `{`, next tool call, or EOS) and emit the complete `function.name` in a single opening SSE chunk. Fixes multi-token underscored tool names (e.g. `ask_advisor` → `ask`, `search_files` → `search`, `read_file` → `file`) in Pi, Cline, Roo Code, and standard OpenAI streaming clients.
- **CPU Pixtral ViT worker race:** Added an `in_flight_` worker generation barrier to `CpuPool::run()` in `core/vision/vision.cpp` so late-waking workers can never dereference a destroyed stack lambda on consecutive image encodes.
- **Live telemetry 1-frame TPS spikes:** Guarded `live_decode_tps` and `best_decode_tps`/`best_prefill_tps` against sub-20 ms first-token deltas immediately after prefill.

### Added
- **AVX2 & AVX-VNNI compact `.ncxmodel` kernels (#2, closes #1 — by @CHC0815):** Evaluates `experts2.ncx` compact records directly on CPUs without AVX-512 (`NC_CPU_KERNEL=auto|avx512|avxvnni|avx2`), fixes Intel hybrid P-core/E-core engine thread placement, adds `t_compact` bit-exact verification across all three kernels, and adds `BENCHMARKS.md` + `tools/bench_api.py`.
- **Updater (`nimblechonk update`) & setup-consented auto-update:** Added `nimblechonk update [--check] [--yes]`, startup update checks, and interactive `"Auto update (this is recommended)? [Y/n]"` setup in `install.sh` (`updates.auto_update` in `config.yaml`, `--no-auto-update` / `--offline` overrides).
- **Daily UTC basic stats & opt-in extended telemetry:** Added `handling/telemetry/reporter.{h,cpp}` with CSPRNG 48-hex installation ID (`~/.config/nimblechonk/installation_id`), idempotent UTC-dated daily spool & missed-day catch-up (`~/.cache/nimblechonk/telemetry_spool.json`), opt-in extended telemetry prompt in `install.sh` (version, hardware specs/utilized, model, decode/prefill speeds, sanitized error counts, public-only GitHub fork check), `nimblechonk telemetry show|reset-id|extended on|off`, and `--offline` mode.
- **Documentation clarity:** Clarified in `README.md` that `experts2.ncx` NVMe access is 100% read-only (`O_DIRECT`) and optional `kv_host_kv` uses pinned host RAM over PCIe (zero NVMe writes).

## v1.2.1 (2026-12-29)
- Refactored HTTP server into `http_proto`, `runtime`, and `http_server`; replaced legacy UI with SvelteKit 5 console (`handling/web-svelte/`) and full JSON stats at `/api/stats`.
- Overhauled Radix prefix/state cache (`msg-continue`, `radix-turn-rewind`, semantic JSON tool-arg matching, NVMe ancestor superseding).
- Added native zero-VRAM CPU Pixtral ViT vision encoder (`AVX-512 BF16` + `AVX2` fallback).
