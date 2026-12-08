#pragma once
void ota_github_start(void);
// Check for an update now instead of waiting for the next periodic check (web controller).
void ota_github_trigger(void);
// "idle", "queued", "checking", "up to date", "updating", "fetch failed", "bad manifest",
// "rolled back before", "failed", "no network", "disabled".
const char *ota_github_state(void);
