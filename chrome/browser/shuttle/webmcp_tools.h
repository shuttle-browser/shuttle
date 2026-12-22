// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_WEBMCP_TOOLS_H_
#define CHROME_BROWSER_SHUTTLE_WEBMCP_TOOLS_H_

#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/shuttle/mcp_tools.h"
#include "content/public/browser/web_contents_observer.h"
#include "url/gurl.h"
#include "url/origin.h"

namespace content {
class WebContents;
}

namespace shuttle {

// Tools a page registered itself through WebMCP (`document.modelContext`),
// reached over an internal DevTools session (domain `WebMCP`). Main frame
// only. Everything the page provides (names, descriptions, results, errors)
// is returned inside an envelope that names its origin and marks it untrusted.

// Longest page URL handed to an agent.
inline constexpr size_t kMaxEnvelopeUrlBytes = 2048;

// Largest JSON of a tool list or result handed to an agent. (An MCP result
// carries it twice: as text and as structured content.)
inline constexpr size_t kMaxWebMcpJsonBytes = 1024 * 1024;

// {origin, url, untrusted, notice}.
base::DictValue WebMcpEnvelope(const url::Origin& origin, const GURL& url);

// Puts `tools` into `envelope`, and `truncated` if some don't fit.
ToolResult WebMcpListResult(base::DictValue envelope,
                            base::ListValue tools,
                            bool truncated);

// Follows the tools of a tab's page: a DevTools session per document. Stays
// with the origin it started on.
class WebMcpWatcher : public content::WebContentsObserver {
 public:
  struct Tool {
    std::string tool_id;
    // name, description, inputSchema, outputSchema, annotations.
    base::DictValue definition;
  };

  // `changed` runs whenever tools() did. `gone` runs once, when the tab closed
  // or left the origin; the watcher is then useless.
  WebMcpWatcher(content::WebContents* contents,
                base::RepeatingClosure changed,
                base::OnceClosure gone);
  WebMcpWatcher(const WebMcpWatcher&) = delete;
  WebMcpWatcher& operator=(const WebMcpWatcher&) = delete;
  ~WebMcpWatcher() override;

  // Reads the tools (again).
  void Refresh();
  // Runs `callback` once the current read ended, with an error or "".
  void WhenReady(base::OnceCallback<void(std::string error)> callback);
  // No more callbacks, except pending WhenReady() ones (with an error).
  void Stop();

  const std::vector<Tool>& tools() const { return tools_; }
  bool truncated() const { return truncated_; }
  bool ready() const { return ready_; }
  // Why the last read failed, or "".
  const std::string& error() const { return error_; }
  bool IsLoading() const;
  const url::Origin& origin() const { return origin_; }
  GURL url() const;
  content::WebContents* contents() const { return web_contents(); }
  // Identifies the current document; unique in the browser process.
  int64_t document() const { return document_; }

  // content::WebContentsObserver:
  void DidFinishNavigation(content::NavigationHandle* handle) override;
  void PrimaryMainFrameRenderProcessGone(
      base::TerminationStatus status) override;
  void WebContentsDestroyed() override;

 private:
  class Connection;

  void Attach();
  // Ends the connection; its late events are ignored.
  void Disconnect();
  void Clear();
  void OnToolsAdded(base::ListValue& tools);
  void OnToolsRemoved(const base::ListValue& tools);
  void OnTooLarge();
  void OnDetached();
  void OnReady(std::string error);
  void Gone();

  base::RepeatingClosure changed_;
  base::OnceClosure gone_;
  const url::Origin origin_;
  int64_t document_;
  std::unique_ptr<Connection> connection_;
  std::vector<Tool> tools_;
  size_t bytes_ = 0;
  bool truncated_ = false;
  bool ready_ = false;
  std::string error_;
  std::vector<base::OnceCallback<void(std::string)>> waiting_;
  base::OneShotTimer timeout_;
  base::WeakPtrFactory<WebMcpWatcher> weak_factory_{this};
};

// Lists the page's tools with their `toolId`, once.
void ListWebMcpTools(content::WebContents* contents, ToolCallback callback);

// Runs the tool registered as `tool_id` and waits for its result, at most
// `timeout` (then its cancellation is requested). An id is minted per
// registration: an old one never reaches a different tool or document.
void CallWebMcpTool(content::WebContents* contents,
                    std::string tool_id,
                    base::DictValue arguments,
                    base::TimeDelta timeout,
                    ToolCallback callback);

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_WEBMCP_TOOLS_H_
