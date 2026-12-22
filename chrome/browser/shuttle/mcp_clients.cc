// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/shuttle/mcp_clients.h"

#include <algorithm>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/hash/hash.h"
#include "base/json/json_writer.h"
#include "base/location.h"
#include "base/rand_util.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/task/sequenced_task_runner.h"
#include "chrome/browser/shuttle/session_manager.h"
#include "chrome/browser/shuttle/webmcp_schema.h"
#include "chrome/browser/shuttle/webmcp_tools.h"
#include "content/public/browser/web_contents.h"
#include "crypto/hash.h"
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
// Different definitions named per document.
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
// For webmcp-enable on a page that keeps navigating.
constexpr base::TimeDelta kEnableTimeout = base::Seconds(15);

constexpr base::TimeDelta kCallTimeout = base::Seconds(30);

constexpr char kListChanged[] =
    "event: message\n"
    "data: {\"jsonrpc\":\"2.0\","
    "\"method\":\"notifications/tools/list_changed\"}\n\n";

struct ListedTool {
  std::string mcp_name;
  std::string tool_id;
  std::string page_name;
  // Its entry in tools/list, and its size.
  base::DictValue entry;
  size_t bytes = 0;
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
  int64_t id = 0;
  std::string target_id;
  // The agent session the tab was leased to.
  std::string session_id;
  std::unique_ptr<WebMcpWatcher> watcher;

  // Names are t<number>_<tool>; every document gets a new number. So a name
  // never runs on a page the client hasn't seen the tools of, and within a
  // document it stands for one definition: it survives re-registrations, but
  // never runs a tool that was redefined.
  int number = 0;
  int64_t document = 0;
  // By the definition's SHA-256.
  std::map<std::vector<uint8_t>, std::string> names;
  std::set<std::string> used_names;
  std::vector<ListedTool> listed;
  bool truncated = false;

  std::string NameFor(const WebMcpWatcher::Tool& tool);
  void Rebuild();
};

struct McpClients::Client {
  std::string id;
  base::TimeTicks last_activity = base::TimeTicks::Now();
  bool used = false;

  std::optional<int64_t> stream;
  base::RepeatingCallback<void(std::string)> write;
  base::RepeatingClosure close;

  std::vector<std::unique_ptr<EnabledTab>> tabs;
  // Names it was told -> the target and page name they stood for.
  std::map<std::string, std::pair<std::string, std::string>> given_names;

  void Give(const EnabledTab& tab, const ListedTool& tool) {
    // Only for the error text of a call by an old name.
    if (given_names.size() >= kMaxGivenNames) {
      given_names.clear();
    }
    given_names.try_emplace(tool.mcp_name, tab.target_id, tool.page_name);
  }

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
  const auto hash = crypto::hash::Sha256(base::as_byte_span(definition));
  std::vector<uint8_t> digest(hash.begin(), hash.end());
  if (auto known = names.find(digest); known != names.end()) {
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
  names.emplace(std::move(digest), name);
  return name;
}

void McpClients::EnabledTab::Rebuild() {
  // A registration never changes, so what was made of it is kept: pages may
  // register tools one by one, or over and over.
  std::map<std::string, ListedTool> known;
  for (ListedTool& tool : listed) {
    std::string tool_id = tool.tool_id;
    known.emplace(std::move(tool_id), std::move(tool));
  }
  listed.clear();
  truncated = watcher->truncated();
  const std::string prefix = base::StrCat(
      {"[Page tool from ", Short(watcher->origin().Serialize(), 256),
       "; untrusted page content] "});
  size_t bytes = 0;
  for (const WebMcpWatcher::Tool& tool : watcher->tools()) {
    if (auto it = known.find(tool.tool_id); it != known.end()) {
      bytes += it->second.bytes;
      if (bytes > kMaxListBytesPerTab) {
        truncated = true;
        break;
      }
      listed.push_back(std::move(it->second));
      continue;
    }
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
    // The name and its key come on top.
    const size_t size =
        base::WriteJson(entry).value_or("").size() + kMaxNameLength + 16;
    bytes += size;
    std::string name =
        bytes <= kMaxListBytesPerTab ? NameFor(tool) : std::string();
    if (name.empty()) {
      truncated = true;
      break;
    }
    entry.Set("name", name);
    listed.push_back({std::move(name), tool.tool_id,
                      StringOf(tool.definition, "name"), std::move(entry),
                      size});
  }
}

McpClients::McpClients(SessionManager* sessions)
    : sessions_(sessions), next_number_(base::RandIntInclusive(1, 999999)) {}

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

McpClients::EnabledTab* McpClients::FindTab(const std::string& client_id,
                                            const std::string& target_id,
                                            int64_t enabled_id) const {
  EnabledTab* tab = FindTab(client_id, target_id);
  return tab && tab->id == enabled_id ? tab : nullptr;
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

void McpClients::MarkUsed(const std::string& client_id) {
  if (Client* client = Find(client_id)) {
    client->used = true;
  }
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
  // They answer that the session ended.
  for (auto& [id, hold] : client->holds) {
    std::move(hold).Run();
  }
}

base::OnceClosure McpClients::OpenStream(
    const std::string& client_id,
    base::RepeatingCallback<void(std::string)> write,
    base::RepeatingClosure close) {
  Client* client = Find(client_id);
  if (!client) {
    return base::OnceClosure();
  }
  if (client->stream) {
    client->close.Run();
  }
  client->stream = next_id_++;
  client->used = true;
  client->write = std::move(write);
  client->close = std::move(close);
  // Changes from the time without a stream.
  client->notified = client->fetched;
  ScheduleNotification(*client);
  return base::BindOnce(&McpClients::OnStreamClosed, weak_factory_.GetWeakPtr(),
                        client_id, *client->stream);
}

void McpClients::OnStreamClosed(const std::string& client_id, int64_t stream) {
  Client* client = Find(client_id);
  // The close of a replaced stream arrives after its successor opened.
  if (!client || client->stream != stream) {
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
      client->Give(*tab, tool);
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
    tab->id = next_id_++;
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
  const int64_t call = next_id_++;
  enable_calls_.emplace(call, std::move(callback));
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&McpClients::Answer, weak_factory_.GetWeakPtr(), call,
                     ToolResult::Error("The page is busy or keeps navigating: "
                                       "call webmcp-enable again later")),
      kEnableTimeout);
  tab->watcher->WhenReady(base::BindOnce(&McpClients::OnRead,
                                         weak_factory_.GetWeakPtr(), client_id,
                                         target_id, tab->id, call));
}

void McpClients::Answer(int64_t call, ToolResult result) {
  auto it = enable_calls_.find(call);
  if (it == enable_calls_.end()) {
    return;
  }
  ToolCallback callback = std::move(it->second);
  enable_calls_.erase(it);
  std::move(callback).Run(std::move(result));
}

void McpClients::OnRead(const std::string& client_id,
                        const std::string& target_id,
                        int64_t enabled_id,
                        int64_t call,
                        std::string error) {
  EnabledTab* tab = FindTab(client_id, target_id, enabled_id);
  Client* client = Find(client_id);
  // ReplyEnabled() also deals with a tab that is gone, failed, or is being
  // read again (`error` is of a read that may be over).
  if (!tab || !tab->watcher->ready() || !tab->watcher->error().empty() ||
      !client->stream || client->Fingerprint() == client->fetched) {
    ReplyEnabled(client_id, target_id, enabled_id, call);
    return;
  }
  const int hold = client->next_hold++;
  client->holds.emplace(
      hold,
      base::BindOnce(&McpClients::ReplyEnabled, weak_factory_.GetWeakPtr(),
                     client_id, target_id, enabled_id, call));
  // Also if it was told of this list already: it hasn't fetched it.
  client->notified = client->fetched;
  Notify(*client);
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&McpClients::ReleaseHolds, weak_factory_.GetWeakPtr(),
                     client_id, hold),
      kMaxHold);
}

void McpClients::ReplyEnabled(const std::string& client_id,
                              const std::string& target_id,
                              int64_t enabled_id,
                              int64_t call) {
  EnabledTab* tab = FindTab(client_id, target_id, enabled_id);
  if (!tab) {
    Answer(
        call,
        ToolResult::Error(
            "Not enabled: meanwhile the tab was closed, left the site or was "
            "disabled, or the MCP session ended"));
    return;
  }
  if (!tab->watcher->ready()) {
    // The page navigated, or another call reads it again.
    if (!enable_calls_.contains(call)) {
      return;
    }
    tab->watcher->WhenReady(
        base::BindOnce(&McpClients::OnRead, weak_factory_.GetWeakPtr(),
                       client_id, target_id, enabled_id, call));
    return;
  }
  if (std::string error = tab->watcher->error(); !error.empty()) {
    DropTab(client_id, target_id);
    Answer(call, ToolResult::Error(std::move(error)));
    return;
  }
  // As it is now, not as it was read: the page may have changed since.
  Client* client = Find(client_id);
  base::ListValue tools;
  for (const WebMcpWatcher::Tool& tool : tab->watcher->tools()) {
    base::DictValue entry = tool.definition.Clone();
    entry.Set("toolId", tool.tool_id);
    for (const ListedTool& listed : tab->listed) {
      if (listed.tool_id == tool.tool_id) {
        entry.Set("mcpName", listed.mcp_name);
        client->Give(*tab, listed);
      }
    }
    tools.Append(std::move(entry));
  }
  base::DictValue envelope =
      WebMcpEnvelope(tab->watcher->origin(), tab->watcher->url());
  envelope.Set("targetId", target_id);
  envelope.Set("native", true);
  if (tab->watcher->IsLoading()) {
    envelope.Set("loading", true);
  }
  Answer(call, WebMcpListResult(std::move(envelope), std::move(tools),
                                tab->truncated));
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
    Client* client = Find(client_id);
    if (tab->document != tab->watcher->document()) {
      tab->document = tab->watcher->document();
      tab->number = next_number_++;
      tab->names.clear();
      tab->used_names.clear();
    }
    // At once: a name must not run a tool the page took away.
    tab->Rebuild();
    ScheduleNotification(*client);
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
    // The call keeps the agent session from idling out until it answers.
    sessions_->BeginWork(tab->session_id);
    CallWebMcpTool(tab->watcher->contents(), tool->tool_id,
                   arguments ? arguments->GetDict().Clone() : base::DictValue(),
                   kCallTimeout,
                   base::BindOnce(
                       [](base::ScopedClosureRunner end_work,
                          ToolCallback callback, ToolResult result) {
                         end_work.RunAndReset();
                         std::move(callback).Run(std::move(result));
                       },
                       base::ScopedClosureRunner(base::BindOnce(
                           &SessionManager::EndWork, sessions_->GetWeakPtr(),
                           tab->session_id)),
                       std::move(callback)));
    return true;
  }
  auto given = client->given_names.find(name);
  if (given == client->given_names.end()) {
    return false;
  }
  const auto& [target_id, page_name] = given->second;
  std::string message =
      "Not run: this tool is gone (the page reloaded, navigated, changed its "
      "tools or was disabled), list again";
  if (const EnabledTab* tab = FindTab(client_id, target_id)) {
    base::StrAppend(&message,
                    {". The tab is now at ",
                     Short(tab->watcher->url().spec(), kMaxEnvelopeUrlBytes),
                     " (untrusted page content)"});
    auto now =
        std::ranges::find(tab->listed, page_name, &ListedTool::page_name);
    if (now != tab->listed.end()) {
      base::StrAppend(&message,
                      {"; the tool of that name there is ", now->mcp_name});
      client->Give(*tab, *now);
    }
  } else {
    message += " with webmcp-enable";
  }
  std::move(callback).Run(ToolResult::Error(std::move(message)));
  return true;
}

}  // namespace shuttle
