// updater.h — Explicit `nimblechonk update` and setup-consented startup auto-updater.
#pragma once

#include <string>

#include "config/yaml_config.h"

namespace nc {

struct UpdateCheckResult {
    bool ok = false;
    bool update_available = false;
    std::string current_version;
    std::string latest_version;
    std::string release_url;
    std::string error;
};

// Compare two semver strings (leading 'v' optional). Returns <0 if a < b, 0 if equal, >0 if a > b.
int compare_semver(const std::string& a, const std::string& b);

// Check latest GitHub release tag for repo (e.g. "hamb1y/nimblechonk").
UpdateCheckResult check_latest_release(const std::string& repo, int timeout_s = 3);

// Run `nimblechonk update [--check] [--yes]`.
// Returns 0 on up-to-date/updated, 10 on `--check` with update available, 1 on error.
int cmd_update(const NimbleConfig& cfg, const std::string& root_dir, bool check_only, bool assume_yes);

// Called at startup of `serve`/`run`:
//  - No-op when cfg.telemetry.offline or NIMBLECHONK_OFFLINE=1 or NIMBLECHONK_UPDATED=1.
//  - When cfg.updates.auto_update is true (consented in install.sh), visibly pulls & rebuilds and re-execs.
//  - Otherwise prints a passive one-line update notice if cfg.updates.check_on_startup is true.
void maybe_handle_startup_update(const NimbleConfig& cfg, const std::string& root_dir, int argc, char** argv);

} // namespace nc
