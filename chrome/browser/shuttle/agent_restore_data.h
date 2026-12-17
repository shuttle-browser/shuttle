// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_AGENT_RESTORE_DATA_H_
#define CHROME_BROWSER_SHUTTLE_AGENT_RESTORE_DATA_H_

namespace shuttle {

// A creation time distinguishes a deleted identity from a reused human name.
inline constexpr char kRestoreOrdinary[] = "shuttle.ordinary";
inline constexpr char kRestoreAgent[] = "shuttle.agent";
inline constexpr char kRestoreAgentCreated[] = "shuttle.agent-created";

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_AGENT_RESTORE_DATA_H_
