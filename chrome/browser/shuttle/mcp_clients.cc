// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/shuttle/mcp_clients.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/hash/hash.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/shuttle/session_manager.h"
#include "chrome/browser/shuttle/webmcp_schema.h"
#include "chrome/browser/shuttle/webmcp_tools.h"
#include "content/public/browser/web_contents.h"
#include "crypto/random.h"
#include "url/gurl.h"

namespace shuttle {

namespace {

constexpr size_t kMaxClients = 256;
constexpr base::TimeDelta kIdleTimeout = base::Minutes(30);
// For clients that never did anything after initialize.
constexpr base::TimeDelta kUnusedTimeout = base::Minutes(5);
constexpr base::TimeDelta kKeepAlive = base::Seconds(25);

constexpr size_t kMaxTabsPerClient = 8;
constexpr size_t kMaxListBytesPerTab = 128 * 1024;
constexpr size_t kMaxDescriptionBytes = 1024;
constexpr size_t kMaxSchemaBytes = 16 * 1024;
// Different definitions remembered per enabled tab.
constexpr size_t kMaxNamesPerTab = 512;
constexpr size_t kMaxNameLength = 50;
constexpr size_t kMaxGivenNames = 4096;

// Changes are collected this long; while the page loads, up to the maximum.
constexpr base::TimeDelta kCollect = base::Milliseconds(250);
constexpr base::TimeDelta kMaxCollect = base::Seconds(2);
// How long webmcp-enable waits for the client to fetch its new list, and what
// the client gets to take it in: a model whose tool result overtakes the list
// doesn't see the new tools.
constexpr base::TimeDelta kMaxHold = base::Seconds(1);
constexpr base::TimeDelta kAfterFetch = base::Milliseconds(50);
// Calls the client sent before it can have read that the page changed.
constexpr base::TimeDelta kTimeToRead = base::Milliseconds(500);

constexpr base::TimeDelta kCallTimeout = base::Seconds(30);

constexpr char kListChanged[] =
    "event: message\n"
    "data: {\"jsonrpc\":\"2.0\","
    "\"method\":\"notifications/tools/list_changed\"}\n\n";

struct ListedTool {
  std::string mcp_name;
  std::string tool_id;
  // Its entry in tools/list.
  base::DictValue entry;
};

std::string Short(std::string_view text, size_t max_bytes) {
  std::string clean;
  for (char c : base::TruncateUTF8ToByteSize(text, max_bytes)) {
    const unsigned char byte = static_cast<unsigned char>(c);
    clean.push_back(byte < 0x20 || byte == 0x7f ? ' ' : c);
  }
  return clean;
}

std::string StringOf(const base::DictValue& dict, std::string_view key) {
  const std::string* value = dict.FindString(key);
  return value ? *value : std::string();
}

}  // namespace

struct McpClients::EnabledTab {
  // Prefix of the tools' names: t<number>_.
  int number = 0;
  std::string target_id;
  // The agent session the tab was leased to.
  std::string session_id;
  std::unique_ptr<WebMcpWatcher> watcher;

  // A name stands for one definition (everything the client saw of a tool):
  // it survives reloads and re-registrations, and never runs a tool that was
  // redefined.
  std::map<std::string, std::string> names;
  std::set<std::string> used_names;
  std::vector<ListedTool> listed;
  bool truncated = false;

  // The document the client knows it is acting on, and since when.
  int64_t seen_document = 0;
  base::TimeTicks seen_from;

  std::string NameFor(const WebMcpWatcher::Tool& tool);
  void Rebuild();
};

struct McpClients::Client {
  std::string id;
  base::TimeTicks last_activity = base::TimeTicks::Now();
  bool used = false;

  std::optional<int> stream;
  base::RepeatingCallback<void(std::string)> write;
  base::RepeatingClosure close;

  int next_number = 1;
  std::vector<std::unique_ptr<EnabledTab>> tabs;
  std::set<std::string> given_names;

  // Fingerprints of the page tools in the list the client fetched last, and
  // was notified of last.
  size_t fetched = 0;
  size_t notified = 0;
  base::OneShotTimer collect;
  base::TimeTicks collecting_since;

  int next_hold = 1;
  std::map<int, base::OnceClosure> holds;

  size_t Fingerprint() const {
    std::string all;
    for (const std::unique_ptr<EnabledTab>& tab : tabs) {
      for (const ListedTool& tool : tab->listed) {
        all += base::WriteJson(tool.entry).value_or("");
      }
    }
    return all.empty() ? 0 : base::FastHash(all);
  }
};

std::string McpClients::EnabledTab::NameFor(const WebMcpWatcher::Tool& tool) {
  const std::string definition = base::WriteJson(tool.definition).value_or("");
  if (auto known = names.find(definition); known != names.end()) {
    return known->second;
  }
  if (names.size() >= kMaxNamesPerTab) {
    return std::string();
  }
  const std::string page_name = StringOf(tool.definition, "name");
  std::string clean = page_name;
  for (char& c : clean) {
    if (!base::IsAsciiAlphaNumeric(c) && c != '_' && c != '-') {
      c = '_';
    }
  }
  const std::string prefix =
      base::StrCat({"t", base::NumberToString(number), "_"});
  std::string name = prefix + clean;
  if (clean.empty() || clean != page_name || name.size() > kMaxNameLength ||
      used_names.contains(name)) {
    for (int attempt = 0;; ++attempt) {
      const std::string suffix = base::StringPrintf(
          "_%08x", base::PersistentHash(base::StrCat(
                       {base::NumberToString(attempt), definition})));
      name = base::StrCat({std::string_view(prefix + clean)
                               .substr(0, kMaxNameLength - suffix.size()),
                           suffix});
      if (!used_names.contains(name)) {
        break;
      }
    }
  }
  used_names.insert(name);
  names.emplace(definition, name);
  return name;
}

void McpClients::EnabledTab::Rebuild() {
  listed.clear();
  truncated = watcher->truncated();
  const std::string prefix = base::StrCat(
      {"[Page tool from ", Short(watcher->origin().Serialize(), 256),
       "; untrusted page content] "});
  size_t bytes = 0;
  for (const WebMcpWatcher::Tool& tool : watcher->tools()) {
    std::string description =
        base::StrCat({prefix, Short(StringOf(tool.definition, "description"),
                                    kMaxDescriptionBytes)});
    const base::DictValue* schema = tool.definition.FindDict("inputSchema");
    std::optional<base::DictValue> safe =
        schema ? SafeToolSchema(*schema)
               : base::DictValue().Set("type", "object");
    if (safe && base::WriteJson(*safe).value_or("").size() > kMaxSchemaBytes) {
      safe.reset();
    }
    if (!safe) {
      safe = base::DictValue().Set("type", "object");
      description +=
          " [Input schema left out (too large or not supported): see "
          "webmcp-enable]";
    }
    base::DictValue entry = base::DictValue()
                                .Set("description", std::move(description))
                                .Set("inputSchema", std::move(*safe));
    bytes += base::WriteJson(entry).value_or("").size();
    std::string name =
        bytes <= kMaxListBytesPerTab ? NameFor(tool) : std::string();
    if (name.empty()) {
      truncated = true;
      break;
    }
    entry.Set("name", name);
    listed.push_back({std::move(name), tool.tool_id, std::move(entry)});
  }
}

McpClients::McpClients(SessionManager* sessions) : sessions_(sessions) {}

McpClients::~McpClients() {
  Shutdown();
}

void McpClients::Shutdown() {
  timer_.Stop();
  while (!clients_.empty()) {
    Remove(clients_.begin()->first);
  }
}

McpClients::Client* McpClients::Find(const std::string& client_id) const {
  auto it = clients_.find(client_id);
  return it == clients_.end() ? nullptr : it->second.get();
}

McpClients::EnabledTab* McpClients::FindTab(
    const std::string& client_id,
    const std::string& target_id) const {
  if (Client* client = Find(client_id)) {
    for (const std::unique_ptr<EnabledTab>& tab : client->tabs) {
      if (tab->target_id == target_id) {
        return tab.get();
      }
    }
  }
  return nullptr;
}

bool McpClients::MakeRoom() {
  if (clients_.size() < kMaxClients) {
    return true;
  }
  const Client* oldest = nullptr;
  for (const auto& [id, client] : clients_) {
    if (client->stream) {
      continue;
    }
    if (!oldest || std::pair(client->used, client->last_activity) <
                       std::pair(oldest->used, oldest->last_activity)) {
      oldest = client.get();
    }
  }
  if (!oldest) {
    return false;
  }
  Remove(std::string(oldest->id));
  return true;
}

std::string McpClients::Create() {
  if (!MakeRoom()) {
    return std::string();
  }
  auto client = std::make_unique<Client>();
  client->id = base::HexEncodeLower(crypto::RandBytesAsVector(16));
  std::string id = client->id;
  clients_.emplace(id, std::move(client));
  if (!timer_.IsRunning()) {
    timer_.Start(
        FROM_HERE, kKeepAlive,
        base::BindRepeating(&McpClients::OnTimer, base::Unretained(this)));
  }
  return id;
}

bool McpClients::Touch(const std::string& client_id) {
  Client* client = Find(client_id);
  if (!client) {
    return false;
  }
  client->last_activity = base::TimeTicks::Now();
  return true;
}

void McpClients::Remove(const std::string& client_id) {
  auto it = clients_.find(client_id);
  if (it == clients_.end()) {
    return;
  }
  std::unique_ptr<Client> client = std::move(it->second);
  clients_.erase(it);
  if (client->stream) {
    client->close.Run();
  }
  // Their replies are ready; only the wait ends early.
  for (auto& [id, hold] : client->holds) {
    std::move(hold).Run();
  }
}

base::OnceClosure McpClients::OpenStream(
    const std::string& client_id,
    int connection_id,
    base::RepeatingCallback<void(std::string)> write,
    base::RepeatingClosure close) {
  Client* client = Find(client_id);
  if (!client) {
    return base::OnceClosure();
  }
  if (client->stream) {
    client->close.Run();
  }
  client->stream = connection_id;
  client->used = true;
  client->write = std::move(write);
  client->close = std::move(close);
  // Changes from the time without a stream.
  client->notified = client->fetched;
  ScheduleNotification(*client);
  return base::BindOnce(&McpClients::OnStreamClosed, weak_factory_.GetWeakPtr(),
                        client_id, connection_id);
}

void McpClients::OnStreamClosed(const std::string& client_id,
                                int connection_id) {
  Client* client = Find(client_id);
  // The close of a replaced stream arrives after its successor opened.
  if (!client || client->stream != connection_id) {
    return;
  }
  client->stream.reset();
  client->write.Reset();
  client->close.Reset();
  client->last_activity = base::TimeTicks::Now();
}

void McpClients::OnTimer() {
  const base::TimeTicks now = base::TimeTicks::Now();
  std::vector<std::string> expired;
  for (const auto& [id, client] : clients_) {
    if (client->stream) {
      client->write.Run(": keep-alive\n\n");
    } else if (now - client->last_activity >
               (client->used ? kIdleTimeout : kUnusedTimeout)) {
      expired.push_back(id);
    }
  }
  for (const std::string& id : expired) {
    Remove(id);
  }
  if (clients_.empty()) {
    timer_.Stop();
  }
}

void McpClients::ListPageTools(const std::string& client_id,
                               base::ListValue& tools) {
  Client* client = Find(client_id);
  if (!client) {
    return;
  }
  client->used = true;
  DropLapsedTabs(*client);
  for (const std::unique_ptr<EnabledTab>& tab : client->tabs) {
    for (const ListedTool& tool : tab->listed) {
      tools.Append(tool.entry.Clone());
      if (client->given_names.size() < kMaxGivenNames) {
        client->given_names.insert(tool.mcp_name);
      }
    }
  }
  client->fetched = client->Fingerprint();
  client->notified = client->fetched;
  if (!client->holds.empty()) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&McpClients::ReleaseHolds, weak_factory_.GetWeakPtr(),
                       client_id, client->holds.rbegin()->first),
        kAfterFetch);
  }
}

void McpClients::ReleaseHolds(const std::string& client_id, int last) {
  Client* client = Find(client_id);
  if (!client) {
    return;
  }
  std::vector<base::OnceClosure> ready;
  while (!client->holds.empty() && client->holds.begin()->first <= last) {
    ready.push_back(std::move(client->holds.begin()->second));
    client->holds.erase(client->holds.begin());
  }
  for (base::OnceClosure& hold : ready) {
    std::move(hold).Run();
  }
}

void McpClients::DropLapsedTabs(Client& client) {
  std::vector<std::string> lapsed;
  for (const std::unique_ptr<EnabledTab>& tab : client.tabs) {
    content::WebContents* contents = SessionManager::FindTab(tab->target_id);
    if (!contents || SessionManager::SessionOf(contents) != tab->session_id) {
      lapsed.push_back(tab->target_id);
    }
  }
  for (const std::string& target_id : lapsed) {
    DropTab(client.id, target_id);
  }
}

void McpClients::DropTab(const std::string& client_id,
                         const std::string& target_id) {
  Client* client = Find(client_id);
  if (!client) {
    return;
  }
  auto it = std::ranges::find(client->tabs, target_id,
                              [](const auto& tab) { return tab->target_id; });
  if (it == client->tabs.end()) {
    return;
  }
  std::unique_ptr<EnabledTab> tab = std::move(*it);
  client->tabs.erase(it);
  ScheduleNotification(*client);
  // Not from inside one of the watcher's own callbacks.
  tab->watcher->Stop();
  base::SequencedTaskRunner::GetCurrentDefault()->DeleteSoon(
      FROM_HERE, std::move(tab->watcher));
}

void McpClients::OnSessionClosed(const std::string& session_id) {
  std::vector<std::pair<std::string, std::string>> lapsed;
  for (const auto& [id, client] : clients_) {
    for (const std::unique_ptr<EnabledTab>& tab : client->tabs) {
      if (tab->session_id == session_id) {
        lapsed.emplace_back(id, tab->target_id);
      }
    }
  }
  for (const auto& [client_id, target_id] : lapsed) {
    DropTab(client_id, target_id);
  }
}

void McpClients::Enable(const std::string& client_id,
                        content::WebContents* contents,
                        ToolCallback callback) {
  Client* client = Find(client_id);
  if (!client) {
    std::move(callback).Run(ToolResult::Error("The MCP session ended"));
    return;
  }
  client->used = true;
  DropLapsedTabs(*client);
  const std::string target_id = SessionManager::TargetIdOf(contents);
  EnabledTab* tab = FindTab(client_id, target_id);
  if (tab) {
    tab->watcher->Refresh();
  } else {
    if (client->tabs.size() >= kMaxTabsPerClient) {
      std::move(callback).Run(ToolResult::Error(
          "Page tools are enabled for 8 tabs already: call webmcp-disable for "
          "one of them first"));
      return;
    }
    auto added = std::make_unique<EnabledTab>();
    tab = added.get();
    tab->number = client->next_number++;
    tab->target_id = target_id;
    tab->session_id = SessionManager::SessionOf(contents);
    tab->watcher = std::make_unique<WebMcpWatcher>(
        contents,
        base::BindRepeating(&McpClients::OnToolsChanged,
                            weak_factory_.GetWeakPtr(), client_id, target_id),
        base::BindOnce(&McpClients::DropTab, weak_factory_.GetWeakPtr(),
                       client_id, target_id));
    client->tabs.push_back(std::move(added));
    tab->watcher->Refresh();
  }
  tab->watcher->WhenReady(base::BindOnce(&McpClients::OnEnabled,
                                         weak_factory_.GetWeakPtr(), client_id,
                                         target_id, std::move(callback)));
}

void McpClients::OnEnabled(const std::string& client_id,
                           const std::string& target_id,
                           ToolCallback callback,
                           std::string error) {
  EnabledTab* tab = FindTab(client_id, target_id);
  if (error.empty() && !tab) {
    error = "The tab was closed or left the site";
  }
  if (!error.empty()) {
    DropTab(client_id, target_id);
    std::move(callback).Run(ToolResult::Error(std::move(error)));
    return;
  }
  Client* client = Find(client_id);
  tab->seen_document = tab->watcher->document();
  tab->seen_from = base::TimeTicks::Now();

  base::ListValue tools;
  for (const WebMcpWatcher::Tool& tool : tab->watcher->tools()) {
    base::DictValue entry = tool.definition.Clone();
    entry.Set("toolId", tool.tool_id);
    for (const ListedTool& listed : tab->listed) {
      if (listed.tool_id == tool.tool_id) {
        entry.Set("mcpName", listed.mcp_name);
        if (client->given_names.size() < kMaxGivenNames) {
          client->given_names.insert(listed.mcp_name);
        }
      }
    }
    tools.Append(std::move(entry));
  }
  base::DictValue result =
      WebMcpEnvelope(tab->watcher->origin(), tab->watcher->url());
  result.Set("targetId", target_id);
  result.Set("native", true);
  result.Set("tools", std::move(tools));
  if (tab->truncated) {
    result.Set("truncated", true);
  }
  if (tab->watcher->IsLoading()) {
    result.Set("loading", true);
  }
  base::OnceClosure reply = base::BindOnce(
      std::move(callback), ToolResult::Json(base::Value(std::move(result))));

  if (!client->stream || client->Fingerprint() == client->fetched) {
    std::move(reply).Run();
    return;
  }
  const int hold = client->next_hold++;
  client->holds.emplace(hold, std::move(reply));
  // Also if it was told of this list already: it hasn't fetched it.
  client->notified = client->fetched;
  Notify(*client);
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&McpClients::ReleaseHolds, weak_factory_.GetWeakPtr(),
                     client_id, hold),
      kMaxHold);
}

bool McpClients::Disable(const std::string& client_id,
                         const std::string& target_id) {
  if (!FindTab(client_id, target_id)) {
    return false;
  }
  DropTab(client_id, target_id);
  return true;
}

void McpClients::OnToolsChanged(const std::string& client_id,
                                const std::string& target_id) {
  if (EnabledTab* tab = FindTab(client_id, target_id)) {
    // At once: a name must not run a tool the page took away.
    tab->Rebuild();
    ScheduleNotification(*Find(client_id));
  }
}

void McpClients::ScheduleNotification(Client& client) {
  if (!client.stream || client.collect.IsRunning()) {
    return;
  }
  client.collecting_since = base::TimeTicks::Now();
  client.collect.Start(FROM_HERE, kCollect,
                       base::BindOnce(&McpClients::NotifyWhenSettled,
                                      weak_factory_.GetWeakPtr(), client.id));
}

void McpClients::NotifyWhenSettled(const std::string& client_id) {
  Client* client = Find(client_id);
  if (!client) {
    return;
  }
  const bool settling = std::ranges::any_of(client->tabs, [](const auto& tab) {
    return !tab->watcher->ready() || tab->watcher->IsLoading();
  });
  if (settling &&
      base::TimeTicks::Now() - client->collecting_since < kMaxCollect) {
    client->collect.Start(
        FROM_HERE, kCollect,
        base::BindOnce(&McpClients::NotifyWhenSettled,
                       weak_factory_.GetWeakPtr(), client_id));
    return;
  }
  Notify(*client);
}

void McpClients::Notify(Client& client) {
  const size_t current = client.Fingerprint();
  if (!client.stream || current == client.notified) {
    return;
  }
  client.notified = current;
  client.write.Run(kListChanged);
}

bool McpClients::CallPageTool(const std::string& client_id,
                              const std::string& name,
                              const base::Value* arguments,
                              ToolCallback& callback) {
  Client* client = Find(client_id);
  if (!client) {
    return false;
  }
  DropLapsedTabs(*client);
  for (const std::unique_ptr<EnabledTab>& tab : client->tabs) {
    auto tool = std::ranges::find(tab->listed, name, &ListedTool::mcp_name);
    if (tool == tab->listed.end()) {
      continue;
    }
    if (arguments && !arguments->is_dict()) {
      std::move(callback).Run(ToolResult::Error("arguments must be an object"));
      return true;
    }
    const base::TimeTicks now = base::TimeTicks::Now();
    const int64_t document = tab->watcher->document();
    if (tab->seen_document != document) {
      tab->seen_document = document;
      tab->seen_from = now + kTimeToRead;
    }
    if (now < tab->seen_from) {
      std::move(callback).Run(ToolResult::Error(base::StrCat(
          {"Not run: the page changed since your last call on this tab. It is "
           "now ",
           Short(tab->watcher->url().spec(), kMaxEnvelopeUrlBytes),
           " (untrusted page content). Call the tool again to run it there"})));
      return true;
    }
    // The call keeps the agent session from idling out until it answers.
    sessions_->BeginWork(tab->session_id);
    CallWebMcpTool(
        tab->watcher->contents(), tool->tool_id,
        arguments ? arguments->GetDict().Clone() : base::DictValue(),
        kCallTimeout,
        base::BindOnce(
            [](base::WeakPtr<SessionManager> sessions, std::string session_id,
               ToolCallback callback, ToolResult result) {
              if (sessions) {
                sessions->EndWork(session_id);
              }
              std::move(callback).Run(std::move(result));
            },
            sessions_->GetWeakPtr(), tab->session_id, std::move(callback)));
    return true;
  }
  if (!client->given_names.contains(name)) {
    return false;
  }
  std::move(callback).Run(ToolResult::Error(
      "The page's tools changed and this one is gone: list again "
      "(webmcp-enable with the tab's targetId)"));
  return true;
}

int64_t McpClients::DocumentOf(const std::string& client_id,
                               const std::string& target_id) const {
  const EnabledTab* tab = FindTab(client_id, target_id);
  return tab ? tab->watcher->document() : 0;
}

void McpClients::OnTabToolDone(const std::string& client_id,
                               const std::string& target_id,
                               int64_t document_at_start,
                               bool navigates) {
  EnabledTab* tab = FindTab(client_id, target_id);
  if (!tab) {
    return;
  }
  const int64_t document = tab->watcher->document();
  const base::TimeTicks now = base::TimeTicks::Now();
  if (navigates) {
    tab->seen_document = document;
    tab->seen_from = now;
  } else if (document_at_start == document && tab->seen_document != document) {
    tab->seen_document = document;
    tab->seen_from = now + kTimeToRead;
  }
}

}  // namespace shuttle
