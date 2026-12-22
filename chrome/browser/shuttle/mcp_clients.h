// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_MCP_CLIENTS_H_
#define CHROME_BROWSER_SHUTTLE_MCP_CLIENTS_H_

#include <stdint.h>

#include <map>
#include <memory>
#include <string>
#include <string_view>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/values.h"
#include "chrome/browser/shuttle/mcp_tools.h"

namespace content {
class WebContents;
}

namespace shuttle {

class SessionManager;

// MCP clients that initialized with a session id (Mcp-Session-Id; not to be
// confused with agent sessions), their event streams, and the page tools
// (WebMCP) each of them enabled. Clients without an id aren't known here.
class McpClients {
 public:
  explicit McpClients(SessionManager* sessions);
  McpClients(const McpClients&) = delete;
  McpClients& operator=(const McpClients&) = delete;
  ~McpClients();

  // Returns the new client's id, or "" when all slots have open streams (the
  // client then works without a session).
  std::string Create();
  // Whether `client_id` exists; counts as its activity.
  bool Touch(const std::string& client_id);
  // The client sent a request after initialize.
  void MarkUsed(const std::string& client_id);
  void Remove(const std::string& client_id);

  // Makes a socket the client's event stream; an earlier stream is closed.
  // Returns what to run when the socket closes.
  base::OnceClosure OpenStream(const std::string& client_id,
                               base::RepeatingCallback<void(std::string)> write,
                               base::RepeatingClosure close);

  // Adds the client's page tools to a tools/list result.
  void ListPageTools(const std::string& client_id, base::ListValue& tools);

  // webmcp-enable and webmcp-disable for a leased tab.
  void Enable(const std::string& client_id,
              content::WebContents* contents,
              ToolCallback callback);
  bool Disable(const std::string& client_id, const std::string& target_id);

  // Runs the page tool listed to the client as `name`. Returns false (leaving
  // `callback` alone) if the client was never given that name. `arguments` is
  // null if absent.
  bool CallPageTool(const std::string& client_id,
                    const std::string& name,
                    const base::Value* arguments,
                    ToolCallback& callback);

  // The agent session ended: its tabs lapse.
  void OnSessionClosed(const std::string& session_id);

  void Shutdown();

 private:
  struct Client;
  struct EnabledTab;

  Client* Find(const std::string& client_id) const;
  EnabledTab* FindTab(const std::string& client_id,
                      const std::string& target_id) const;
  // Drops tabs whose lease changed hands.
  void DropLapsedTabs(Client& client);
  void DropTab(const std::string& client_id, const std::string& target_id);
  void OnToolsChanged(const std::string& client_id,
                      const std::string& target_id);
  // The tab as it was enabled by one webmcp-enable call; null if it was
  // disabled since, even if it is enabled again.
  EnabledTab* FindTab(const std::string& client_id,
                      const std::string& target_id,
                      int64_t enabled_id) const;
  void OnRead(const std::string& client_id,
              const std::string& target_id,
              int64_t enabled_id,
              int64_t call,
              std::string error);
  void ReplyEnabled(const std::string& client_id,
                    const std::string& target_id,
                    int64_t enabled_id,
                    int64_t call);
  // Answers the webmcp-enable `call`, unless it was answered already.
  void Answer(int64_t call, ToolResult result);
  void ScheduleNotification(Client& client);
  void NotifyWhenSettled(const std::string& client_id);
  void Notify(Client& client);
  // Answers webmcp-enable calls up to `last`, which wait for the client to
  // fetch its new list.
  void ReleaseHolds(const std::string& client_id, int last);
  void OnStreamClosed(const std::string& client_id, int64_t stream);
  // Keep-alive comments and expiry.
  void OnTimer();
  bool MakeRoom();

  const raw_ptr<SessionManager> sessions_;
  std::map<std::string, std::unique_ptr<Client>> clients_;
  // webmcp-enable calls not answered yet.
  std::map<int64_t, ToolCallback> enable_calls_;
  // For streams, enabled tabs and webmcp-enable calls.
  int64_t next_id_ = 1;
  // For the documents' tool names. Shared by all clients and random at start:
  // a client that initialized again (also after a browser restart) may still
  // hold old names.
  int next_number_;
  base::RepeatingTimer timer_;
  base::WeakPtrFactory<McpClients> weak_factory_{this};
};

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_MCP_CLIENTS_H_
