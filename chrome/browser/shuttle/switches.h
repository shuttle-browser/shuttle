// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_SWITCHES_H_
#define CHROME_BROWSER_SHUTTLE_SWITCHES_H_

namespace shuttle {

// With no URL arguments, open a window with chrome://agents (the user's home,
// like a Dock click on macOS). Used by the Linux desktop entry, and added at
// startup when a person starts Shuttle (macOS app launch, terminal); launches
// by programs stay windowless.
// Also applies to a launch forwarded to a running browser.
inline constexpr char kOpenAgentsSwitch[] = "shuttle-open-agents";

// Idle timeout of MCP sessions in minutes (0 = off; "<n>s" = seconds, for
// probes). Default 30. A session can override it (open-session,
// update-session idleTimeoutMinutes).
inline constexpr char kSessionIdleTimeoutSwitch[] =
    "shuttle-session-idle-timeout";
// For probes: idle timeout of every throwaway agent ("<n>s" = seconds, else
// minutes), instead of its idleMinutes.
inline constexpr char kThrowawayIdleTimeoutSwitch[] =
    "shuttle-throwaway-idle-timeout";
// Most throwaway agents alive at once (default 50; 0 = no throwaway agents).
inline constexpr char kMaxThrowawayAgentsSwitch[] =
    "shuttle-max-throwaway-agents";

// No update check (UpdateChecker): Shuttle never asks the website for the
// latest version. Headless mode never checks either.
inline constexpr char kDisableUpdateCheckSwitch[] =
    "shuttle-disable-update-check";
// For probes: fetch the latest version from this URL (https, or http on
// localhost) instead of the website.
inline constexpr char kUpdateCheckUrlSwitch[] = "shuttle-update-check-url";

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_SWITCHES_H_
