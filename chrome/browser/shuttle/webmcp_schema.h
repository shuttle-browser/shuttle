// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_WEBMCP_SCHEMA_H_
#define CHROME_BROWSER_SHUTTLE_WEBMCP_SCHEMA_H_

#include <optional>

#include "base/values.h"

namespace shuttle {

// Reduces a page's `inputSchema` to a JSON Schema subset every MCP client
// accepts: one bad tool schema can make a client or its model API reject the
// whole tool list, Shuttle's own tools included. Unknown keywords are dropped;
// nullopt if the schema is malformed or uses something that can't be kept
// (references, combinators at the top level).
std::optional<base::DictValue> SafeToolSchema(const base::DictValue& schema);

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_WEBMCP_SCHEMA_H_
