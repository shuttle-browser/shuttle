// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/shuttle/shuttle_service.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/json/json_reader.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/values.h"
#include "base/version_info/version_info.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/shuttle/agent_usage.h"
#include "chrome/browser/shuttle/avatar_cache.h"
#include "chrome/browser/shuttle/mcp_clients.h"
#include "chrome/browser/shuttle/mcp_tools.h"
#include "chrome/browser/shuttle/page_tools.h"
#include "chrome/browser/shuttle/profile_registry.h"
#include "chrome/browser/shuttle/session_cdp_filter.h"
#include "chrome/browser/shuttle/session_manager.h"
#include "chrome/browser/shuttle/shuttle_service_factory.h"
#include "chrome/browser/shuttle/switches.h"
#include "chrome/browser/shuttle/update_checker.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/storage_partition.h"
#include "content/public/browser/web_contents.h"

namespace shuttle {

namespace {

// Newest first; the client's version is echoed if supported.
constexpr std::string_view kProtocolVersions[] = {"2025-06-18", "2025-03-26",
                                                  "2024-11-05"};

constexpr char kInstructions[] =
    "Shuttle runs agents in tabs. An agent has an identity (name, "
    "color, avatar: shown on its tabs) and its own storage (logins "
    "persist). Flow: create-agent (once) -> open-session (agent id) -> "
    "allocate-tab -> snapshot / click / fill ... (page tools, take the "
    "targetId from allocate-tab; refs are @eN from snapshot) -> release-tab / "
    "close-session when done. A page may offer its own tools (WebMCP): "
    "webmcp-enable adds them to your tool list, then call them directly "
    "(webmcp-call if they don't show up). Or drive the tab yourself through "
    "the session's "
    "cdpEndpoint (Playwright connectOverCDP(cdpEndpoint), agent-browser --cdp "
    "<cdpEndpoint>): it only sees the session's tabs and the agent's storage. "
    "Don't use the browser-wide endpoint (/json/version) for agent work.";

// JSON-RPC error codes.
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kSessionNotFound = -32001;

constexpr int kHttpOk = 200;
constexpr int kHttpAccepted = 202;
constexpr int kHttpBadRequest = 400;
constexpr int kHttpNotFound = 404;
constexpr int kHttpMethodNotAllowed = 405;
constexpr int kHttpNotAcceptable = 406;
constexpr char kJson[] = "application/json";
constexpr char kText[] = "text/plain";

std::string Serialize(const base::DictValue& message) {
  return base::WriteJson(message).value_or("{}");
}

std::string ResultMessage(const base::Value& id, base::DictValue result) {
  return Serialize(base::DictValue()
                       .Set("jsonrpc", "2.0")
                       .Set("id", id.Clone())
                       .Set("result", std::move(result)));
}

std::string ErrorMessage(const base::Value& id,
                         int code,
                         std::string_view message) {
  return Serialize(
      base::DictValue()
          .Set("jsonrpc", "2.0")
          .Set("id", id.Clone())
          .Set("error",
               base::DictValue().Set("code", code).Set("message", message)));
}

// Tools that leave the client knowing which page the tab ended up on.
bool IsNavigationTool(std::string_view name) {
  return name == "navigate-tab" || name == "open" || name == "back" ||
         name == "forward" || name == "reload";
}

// `list_changed`: the client can be told about changes (it has a session).
base::DictValue InitializeResult(const base::DictValue* params,
                                 bool list_changed) {
  std::string_view version = kProtocolVersions[0];
  if (params) {
    if (const std::string* requested = params->FindString("protocolVersion")) {
      for (std::string_view supported : kProtocolVersions) {
        if (*requested == supported) {
          version = supported;
        }
      }
    }
  }
  return base::DictValue()
      .Set("protocolVersion", version)
      .Set("capabilities",
           base::DictValue().Set(
               "tools", base::DictValue().Set("listChanged", list_changed)))
      .Set("serverInfo", base::DictValue()
                             .Set("name", "shuttle")
                             .Set("version", version_info::GetVersionNumber()))
      .Set("instructions", kInstructions);
}

base::DictValue ToolsListResult() {
  base::ListValue tools;
  for (const Tool& tool : GetTools()) {
    std::optional<base::DictValue> schema =
        base::JSONReader::ReadDict(tool.input_schema, base::JSON_PARSE_RFC);
    CHECK(schema) << "Bad input schema for " << tool.name;
    tools.Append(base::DictValue()
                     .Set("name", tool.name)
                     .Set("description", tool.description)
                     .Set("inputSchema", std::move(*schema)));
  }
  for (base::Value& tool : PageToolManager::ListTools()) {
    tools.Append(std::move(tool));
  }
  return base::DictValue().Set("tools", std::move(tools));
}

constexpr size_t kDefaultMaxThrowawayAgents = 50;
constexpr base::TimeDelta kThrowawayCheckInterval = base::Seconds(10);

size_t MaxThrowawayAgents() {
  static const size_t max = [] {
    const base::CommandLine* command_line =
        base::CommandLine::ForCurrentProcess();
    if (!command_line->HasSwitch(kMaxThrowawayAgentsSwitch)) {
      return kDefaultMaxThrowawayAgents;
    }
    size_t value = 0;
    if (!base::StringToSizeT(
            command_line->GetSwitchValueASCII(kMaxThrowawayAgentsSwitch),
            &value)) {
      LOG(WARNING) << "Ignoring --" << kMaxThrowawayAgentsSwitch;
      return kDefaultMaxThrowawayAgents;
    }
    return value;
  }();
  return max;
}

// --shuttle-throwaway-idle-timeout, or nullopt.
std::optional<base::TimeDelta> ThrowawayIdleTimeoutOverride() {
  static const std::optional<base::TimeDelta> timeout =
      []() -> std::optional<base::TimeDelta> {
    const base::CommandLine* command_line =
        base::CommandLine::ForCurrentProcess();
    if (!command_line->HasSwitch(kThrowawayIdleTimeoutSwitch)) {
      return std::nullopt;
    }
    std::string value =
        command_line->GetSwitchValueASCII(kThrowawayIdleTimeoutSwitch);
    const bool seconds = !value.empty() && value.back() == 's';
    if (seconds) {
      value.pop_back();
    }
    int amount = 0;
    if (!base::StringToInt(value, &amount) || amount <= 0) {
      LOG(WARNING) << "Ignoring --" << kThrowawayIdleTimeoutSwitch;
      return std::nullopt;
    }
    return seconds ? base::Seconds(amount) : base::Minutes(amount);
  }();
  return timeout;
}

}  // namespace

ShuttleService::ShuttleService(Profile* profile)
    : profiles_(std::make_unique<ProfileRegistry>(profile)),
      sessions_(std::make_unique<SessionManager>(profile, profiles_.get())),
      avatars_(std::make_unique<AvatarCache>(
          profile,
          profiles_.get(),
          base::BindRepeating(&SessionManager::RefreshGroups,
                              base::Unretained(sessions_.get())))),
      page_tools_(std::make_unique<PageToolManager>(sessions_.get(),
                                                    profiles_.get(),
                                                    profile->GetPath())),
      mcp_clients_(std::make_unique<McpClients>(sessions_.get())),
      usage_(std::make_unique<AgentUsageService>(profile)),
      updates_(std::make_unique<UpdateChecker>(profile)) {
  sessions_->SetSessionClosedCallback(base::BindRepeating(
      &ShuttleService::OnSessionClosed, weak_factory_.GetWeakPtr()));
}

ShuttleService::~ShuttleService() = default;

// static
ShuttleService* ShuttleService::Get(Profile* profile) {
  return ShuttleServiceFactory::GetForProfile(profile);
}

void ShuttleService::OnSessionClosed(const std::string& session_id) {
  page_tools_->OnSessionClosed(session_id);
  mcp_clients_->OnSessionClosed(session_id);
}

void ShuttleService::HandleMcpRequest(McpRequest request,
                                      McpResponseCallback callback) {
  const bool known =
      !request.session_id.empty() && mcp_clients_->Touch(request.session_id);
  if (request.method != "POST" &&
      (request.session_id.empty() ||
       (request.method != "GET" && request.method != "DELETE"))) {
    McpResponse response(kHttpMethodNotAllowed, kText,
                         "The MCP endpoint accepts POST, and GET and DELETE "
                         "with an Mcp-Session-Id.");
    response.allow = request.session_id.empty() ? "POST" : "GET, POST, DELETE";
    std::move(callback).Run(std::move(response));
    return;
  }
  if (!request.session_id.empty() && !known) {
    // The client is expected to initialize again.
    std::move(callback).Run(McpResponse(
        kHttpNotFound, kJson,
        ErrorMessage(base::Value(), kSessionNotFound, "Session not found")));
    return;
  }
  if (request.method == "POST") {
    HandleMcpPost(std::move(request), std::move(callback));
    return;
  }
  if (request.method == "DELETE") {
    mcp_clients_->Remove(request.session_id);
    std::move(callback).Run(McpResponse(kHttpOk, kText, std::string()));
    return;
  }
  if (base::ToLowerASCII(request.accept).find("text/event-stream") ==
      std::string::npos) {
    std::move(callback).Run(McpResponse(kHttpNotAcceptable, kText,
                                        "GET needs Accept: text/event-stream"));
    return;
  }
  McpResponse response;
  response.stream = true;
  response.stream_closed = mcp_clients_->OpenStream(
      request.session_id, request.connection_id,
      std::move(request.write_stream), std::move(request.close_stream));
  std::move(callback).Run(std::move(response));
}

void ShuttleService::HandleMcpPost(McpRequest request,
                                   McpResponseCallback callback) {
  const base::Value null_id;
  std::optional<base::Value> parsed =
      base::JSONReader::Read(request.body, base::JSON_PARSE_RFC);
  if (!parsed) {
    std::move(callback).Run(
        McpResponse(kHttpBadRequest, kJson,
                    ErrorMessage(null_id, kParseError, "Parse error")));
    return;
  }
  if (!parsed->is_dict()) {
    // JSON-RPC batches were removed from MCP in 2025-06-18.
    std::move(callback).Run(McpResponse(
        kHttpBadRequest, kJson,
        ErrorMessage(null_id, kInvalidRequest, "Expected a JSON-RPC object")));
    return;
  }
  const base::DictValue& message = parsed->GetDict();
  const std::string* method = message.FindString("method");
  const base::Value* id = message.Find("id");
  if (!method) {
    // A response or malformed message; nothing to answer.
    std::move(callback).Run(McpResponse(kHttpAccepted, kJson, std::string()));
    return;
  }
  if (!id) {
    // Notifications (notifications/initialized, cancelled, ...).
    std::move(callback).Run(McpResponse(kHttpAccepted, kJson, std::string()));
    return;
  }
  const base::DictValue* params = message.FindDict("params");

  auto reply = [&callback](std::string body) {
    std::move(callback).Run(McpResponse(kHttpOk, kJson, std::move(body)));
  };

  if (*method == "initialize") {
    std::string client_id = mcp_clients_->Create();
    McpResponse response(
        kHttpOk, kJson,
        ResultMessage(*id, InitializeResult(params, !client_id.empty())));
    response.session_id = std::move(client_id);
    std::move(callback).Run(std::move(response));
    return;
  }
  if (*method == "ping") {
    reply(ResultMessage(*id, base::DictValue()));
    return;
  }
  if (*method == "tools/list") {
    base::DictValue result = ToolsListResult();
    mcp_clients_->ListPageTools(request.session_id, *result.FindList("tools"));
    reply(ResultMessage(*id, std::move(result)));
    return;
  }
  if (*method != "tools/call") {
    reply(ErrorMessage(*id, kMethodNotFound, "Method not found: " + *method));
    return;
  }

  const std::string* name = params ? params->FindString("name") : nullptr;
  const base::DictValue* arguments =
      params ? params->FindDict("arguments") : nullptr;
  auto [on_result, on_unknown] = base::SplitOnceCallback(std::move(callback));
  ToolCallback done = base::BindOnce(
      [](base::Value id, McpResponseCallback callback, ToolResult result) {
        std::move(callback).Run(McpResponse(
            kHttpOk, kJson, ResultMessage(id, std::move(result).ToValue())));
      },
      id->Clone(), std::move(on_result));

  const Tool* tool = nullptr;
  if (name) {
    for (const Tool& candidate : GetTools()) {
      if (candidate.name == *name) {
        tool = &candidate;
      }
    }
  }
  const bool sidecar_tool = !tool && name && PageToolManager::IsPageTool(*name);
  // Before the arguments are read as Shuttle's: they are the page tool's own.
  if (!tool && !sidecar_tool && name &&
      mcp_clients_->CallPageTool(request.session_id, *name,
                                 params->Find("arguments"), done)) {
    return;
  }
  if (!tool && !sidecar_tool) {
    std::move(on_unknown)
        .Run(McpResponse(
            kHttpOk, kJson,
            ErrorMessage(*id, kInvalidParams,
                         base::StrCat({"Unknown tool: ", name ? *name : ""}))));
    return;
  }

  base::DictValue empty_arguments;
  ToolContext context{this, request.host, request.session_id};
  if (const std::string working =
          arguments ? TouchSessionOf(*arguments) : std::string();
      !working.empty()) {
    // The call keeps its session from idling out until it answers (or its
    // callback is dropped).
    sessions_->BeginWork(working);
    done = base::BindOnce(
        [](base::ScopedClosureRunner end_work, ToolCallback done,
           ToolResult result) {
          end_work.RunAndReset();
          std::move(done).Run(std::move(result));
        },
        base::ScopedClosureRunner(base::BindOnce(
            &SessionManager::EndWork, sessions_->GetWeakPtr(), working)),
        std::move(done));
  }
  const std::string* target_id =
      arguments ? arguments->FindString("targetId") : nullptr;
  if (const int64_t document =
          target_id ? mcp_clients_->DocumentOf(request.session_id, *target_id)
                    : 0) {
    done = base::BindOnce(
        [](base::WeakPtr<ShuttleService> service, std::string client_id,
           std::string target_id, int64_t document, bool navigates,
           ToolCallback done, ToolResult result) {
          if (service && !result.is_error) {
            service->mcp_clients_->OnTabToolDone(client_id, target_id, document,
                                                 navigates);
          }
          std::move(done).Run(std::move(result));
        },
        weak_factory_.GetWeakPtr(), request.session_id, *target_id, document,
        IsNavigationTool(*name), std::move(done));
  }
  if (sidecar_tool) {
    // Page tools answer asynchronously (the sidecar round trip).
    page_tools_->Call(*name, context, arguments ? *arguments : empty_arguments,
                      std::move(done));
    return;
  }
  tool->run(context, arguments ? *arguments : empty_arguments, std::move(done));
}

base::expected<std::string, std::string> ShuttleService::CreateThrowawayAgent(
    const ProfileRegistry::Identity& identity) {
  const size_t max = MaxThrowawayAgents();
  if (profiles_->ThrowawayIds().size() >= max) {
    return base::unexpected(
        max == 0 ? std::string("Throwaway agents are turned off in this "
                               "browser (--shuttle-max-throwaway-agents=0)")
                 : base::StrCat({"Too many throwaway agents (max ",
                                 base::NumberToString(max),
                                 "): delete one or wait for one to expire"}));
  }
  if (!profiles_->StartupCleanupDone()) {
    // The previous run's throwaway files are still being removed (a moment
    // after startup).
    return base::unexpected(
        std::string("Shuttle is still starting up: retry in a second"));
  }
  std::string id = profiles_->CreateThrowaway(identity);
  UpdateThrowawayTimer();
  return base::ok(std::move(id));
}

void ShuttleService::DeleteAgent(const std::string& agent_id,
                                 base::OnceClosure done) {
  sessions_->CloseProfileSessions(agent_id);
  profiles_->Delete(agent_id, std::move(done));
  UpdateThrowawayTimer();
}

base::TimeDelta ShuttleService::IdleTimeoutOf(
    const ProfileRegistry::Entry& entry) const {
  return ThrowawayIdleTimeoutOverride().value_or(entry.idle_timeout);
}

base::TimeTicks ShuttleService::LastActivityOf(
    const std::string& agent_id) const {
  return std::max(profiles_->ThrowawayLastActive(agent_id),
                  sessions_->LastActivityOf(agent_id));
}

std::optional<base::Time> ShuttleService::ThrowawayExpiry(
    const std::string& agent_id) const {
  std::optional<ProfileRegistry::Entry> entry = profiles_->Get(agent_id);
  if (!entry || !entry->throwaway) {
    return std::nullopt;
  }
  const base::TimeDelta idle =
      base::TimeTicks::Now() - LastActivityOf(agent_id);
  return base::Time::Now() +
         std::max(base::TimeDelta(), IdleTimeoutOf(*entry) - idle);
}

void ShuttleService::UpdateThrowawayTimer() {
  if (profiles_->ThrowawayIds().empty()) {
    throwaway_timer_.Stop();
  } else if (!throwaway_timer_.IsRunning()) {
    // Probes with a timeout of seconds check more often.
    base::TimeDelta interval = kThrowawayCheckInterval;
    if (std::optional<base::TimeDelta> override =
            ThrowawayIdleTimeoutOverride()) {
      interval = std::min(interval, *override / 4);
    }
    throwaway_timer_.Start(FROM_HERE, interval,
                           base::BindRepeating(&ShuttleService::CheckThrowaways,
                                               base::Unretained(this)));
  }
}

void ShuttleService::CheckThrowaways() {
  const base::TimeTicks now = base::TimeTicks::Now();
  for (const std::string& id : profiles_->ThrowawayIds()) {
    // A running tool call or a person looking at one of its tabs is activity.
    if (sessions_->IsAgentBusy(id)) {
      profiles_->TouchThrowaway(id);
      continue;
    }
    std::optional<ProfileRegistry::Entry> entry = profiles_->Get(id);
    if (!entry || now - LastActivityOf(id) < IdleTimeoutOf(*entry)) {
      continue;
    }
    LOG(WARNING) << "Shuttle: deleting throwaway agent " << id << " after "
                 << IdleTimeoutOf(*entry).InSeconds() << " s without activity";
    DeleteAgent(id, base::DoNothing());
  }
}

std::vector<ShuttleService::AgentSummary> ShuttleService::ListAgents()
    const {
  std::vector<AgentSummary> agents;
  for (const ProfileRegistry::Entry& entry : profiles_->List()) {
    agents.push_back(
        {entry.id, entry.name, !sessions_->SessionsOf(entry.id).empty()});
  }
  std::ranges::sort(agents, [](const AgentSummary& a, const AgentSummary& b) {
    if (a.open != b.open) {
      return a.open;
    }
    return base::ToLowerASCII(a.name) < base::ToLowerASCII(b.name);
  });
  return agents;
}

content::WebContents* ShuttleService::OpenNewTabInAgent(
    const std::string& agent_id,
    const TabPlacement& placement) {
  return sessions_->OpenTabForUser(agent_id, GURL(), placement)
      .value_or(nullptr);
}

void ShuttleService::CloseAgentSessions(const std::string& agent_id) {
  sessions_->CloseProfileSessions(agent_id);
}

std::string ShuttleService::AgentOfTab(
    content::WebContents* contents) const {
  // A window with no active tab (closing) passes null.
  return contents ? sessions_->AgentOf(contents) : std::string();
}

std::optional<ProfileRegistry::Entry> ShuttleService::IdentityOfTab(
    content::WebContents* contents) const {
  if (!contents) {
    return std::nullopt;
  }
  const auto& config =
      contents->GetPrimaryMainFrame()->GetStoragePartition()->GetConfig();
  return profiles_->Get(ProfileRegistry::IdForConfig(config));
}

std::string ShuttleService::AgentOfGroup(
    const tab_groups::TabGroupId& group) const {
  return sessions_->AgentOfGroup(group);
}

gfx::ImageSkia ShuttleService::AvatarOfGroup(
    const tab_groups::TabGroupId& group) {
  std::string agent_id = sessions_->AgentOfGroup(group);
  return agent_id.empty() ? gfx::ImageSkia() : avatars_->Get(agent_id);
}

std::string ShuttleService::TouchSessionOf(
    const base::DictValue& arguments) {
  std::string working;
  if (const std::string* target_id = arguments.FindString("targetId")) {
    if (content::WebContents* contents = SessionManager::FindTab(*target_id)) {
      working = SessionManager::SessionOf(contents);
      sessions_->Touch(working);
    }
  }
  if (const std::string* session_id = arguments.FindString("sessionId")) {
    sessions_->Touch(*session_id);
    if (sessions_->Get(*session_id)) {
      working = *session_id;
    }
  }
  return working;
}

void ShuttleService::HandTabToAgent(content::WebContents* contents,
                                        const std::string& agent_id) {
  sessions_->HandTabToAgent(contents, agent_id);
}

void ShuttleService::TakeBackTab(content::WebContents* contents) {
  sessions_->TakeBackTab(contents);
}

void ShuttleService::Shutdown() {
  // Cookies set shortly before exit are otherwise lost (seen in the
  // partition spike with Browser.close).
  throwaway_timer_.Stop();
  sessions_->RecordAllActivity();
  profiles_->FlushAllCookies();
  page_tools_->Shutdown();
  mcp_clients_->Shutdown();
}

std::unique_ptr<content::DevToolsManagerDelegate::ConnectionFilter>
ShuttleService::CreateConnectionFilter(const std::string& session_id,
                                           const std::string& target_id) {
  if (!session_id.empty()) {
    if (!sessions_->Get(session_id)) {
      return nullptr;
    }
    return std::make_unique<SessionCdpFilter>(sessions_->GetWeakPtr(),
                                              session_id,
                                              /*page_connection=*/false);
  }
  content::WebContents* contents = SessionManager::FindTab(target_id);
  std::string owner = contents ? SessionManager::SessionOf(contents) : "";
  if (owner.empty()) {
    return nullptr;
  }
  return std::make_unique<SessionCdpFilter>(sessions_->GetWeakPtr(), owner,
                                            /*page_connection=*/true,
                                            target_id);
}

}  // namespace shuttle
