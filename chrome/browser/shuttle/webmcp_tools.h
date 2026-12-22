// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_WEBMCP_TOOLS_H_
#define CHROME_BROWSER_SHUTTLE_WEBMCP_TOOLS_H_

#include <string>

#include "base/time/time.h"
#include "base/values.h"
#include "chrome/browser/shuttle/mcp_tools.h"

namespace content {
class WebContents;
}

namespace shuttle {

// Tools a page registered itself through WebMCP (`document.modelContext`),
// reached over an internal DevTools session (domain `WebMCP`). Main frame
// only. Everything the page provides (names, descriptions, results, errors)
// is returned inside an envelope that names its origin and marks it untrusted.

// Lists the page's tools with their `toolId`.
void ListWebMcpTools(content::WebContents* contents, ToolCallback callback);

// Runs the tool registered as `tool_id` and waits for its result, at most
// `timeout` (then the tool is cancelled). An id is minted per registration: an
// old one never reaches a different tool or document.
void CallWebMcpTool(content::WebContents* contents,
                    std::string tool_id,
                    base::DictValue arguments,
                    base::TimeDelta timeout,
                    ToolCallback callback);

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_WEBMCP_TOOLS_H_
