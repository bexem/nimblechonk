// reporter.h — Transparent daily UTC basic usage stats + opt-in extended telemetry for NimbleChonk.
//
// Basic stats (documented in README.md, disabled with --offline):
//   - Persistent random 24-byte (48-hex) installation_id at ~/.config/nimblechonk/installation_id
//   - UTC-dated daily active ping + cumulative tokens generated (00:00 UTC + idempotent catch-up)
//   - Zero IP retention on collector; manual ID reset via `nimblechonk telemetry reset-id`
//
// Extended telemetry (opt-in during install.sh or `nimblechonk telemetry extended on`):
//   - Engine version, commit SHA, dirty flag, public-only GitHub fork check
//   - Hardware specs & hardware utilized by engine, model name, decode/prefill TPS, sanitized error counts
#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "config/yaml_config.h"

namespace nc {

struct TelemetryHardwareInfo {
    std::string gpu_name;
    std::string gpu_arch;
    std::string cpu_isa;
    double vram_total_gb = 0.0;
    double vram_slab_gb = 0.0;
    double ram_total_gb = 0.0;
    double ram_arena_gib = 0.0;
    int cpu_cores = 0;
    int cpu_threads = 0;
    std::string model_name;
};

struct DailySpoolEntry {
    std::string day;              // YYYY-MM-DD (UTC)
    uint64_t tokens = 0;          // cumulative tokens generated on this UTC day
    uint64_t requests = 0;
    uint64_t reported_tokens = 0; // last successfully uploaded watermark (idempotent)
    bool finalized = false;       // true once a past UTC day's final report succeeded
    double decode_tps_peak = 0.0;
    double decode_tps_sum = 0.0;
    uint64_t decode_samples = 0;
    double prefill_tps_peak = 0.0;
    std::map<std::string, uint64_t> errors; // sanitized category -> count
};

// Format current UTC date as YYYY-MM-DD (or from a custom unix timestamp).
std::string utc_day_string(int64_t unix_sec = -1);

// Generate 24 CSPRNG bytes as 48 lowercase hex chars.
std::string generate_installation_id();

// Validate 48-character lowercase hex ID.
bool valid_installation_id(const std::string& id);

// Load existing installation ID from path, or generate and write atomically if missing/invalid.
std::string load_or_create_installation_id(const std::string& path);

// Overwrite installation ID file with a fresh 48-hex ID (strict overwrite, never appends).
std::string reset_installation_id(const std::string& path);

// Detect whether the repo at root_dir is a fork of hamb1y/nimblechonk whose GitHub repo is publicly accessible.
// Never sends or exposes private or non-GitHub remotes.
void detect_public_github_fork(const std::string& root_dir, bool offline, bool& is_public_fork, std::string& public_repo);

class StatsReporter {
  public:
    StatsReporter() = default;
    ~StatsReporter();

    void init(const NimbleConfig& cfg, const std::string& root_dir, const TelemetryHardwareInfo& hw);
    void start_scheduler(); // starts 00:00 UTC rollover + catch-up background thread (for `serve`)
    void stop();

    void record_generation(uint64_t gen_tokens, double decode_tps, double prefill_tps);
    void record_error(const std::string& category); // sanitized enum: parse_error|vision_error|vram_guardrail|ram_guardrail|runtime_error

    // Flush any pending unreported past UTC days (and optionally today's snapshot).
    // Returns number of days successfully posted (0 if offline or no endpoint configured).
    int flush_pending(bool include_today = false);

    // Inspect current state & exact JSON payload that would be posted (for `nimblechonk telemetry show`).
    std::string build_payload_json(const std::string& day) const;
    std::string describe_status() const;

    const std::string& installation_id() const { return install_id_; }
    bool is_offline() const { return offline_; }
    bool is_extended() const { return extended_; }
    std::string effective_endpoint() const { return endpoint_; }

    // Exposed for unit testing spool persistence
    void save_spool_locked() const;
    void load_spool_locked();

  private:
    bool post_day_payload(const std::string& payload_json) const;
    void scheduler_loop();

    mutable std::mutex mu_;
    std::string install_id_;
    std::string id_path_;
    std::string spool_path_;
    std::string endpoint_;
    std::string root_dir_;
    bool offline_ = false;
    bool extended_ = false;
    bool fork_checked_ = false;
    bool fork_public_ = false;
    std::string fork_repo_;
    TelemetryHardwareInfo hw_;
    std::map<std::string, DailySpoolEntry> spool_;

    std::atomic<bool> running_{false};
    std::thread sched_thread_;
};

} // namespace nc
