// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/shuttle/update_checker.h"

#include <algorithm>
#include <utility>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/json/json_reader.h"
#include "base/path_service.h"
#include "base/strings/string_util.h"
#include "base/task/thread_pool.h"
#include "base/version.h"
#include "chrome/browser/headless/headless_mode_util.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/shuttle/pref_names.h"
#include "chrome/browser/shuttle/switches.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "content/public/browser/storage_partition.h"
#include "net/base/load_flags.h"
#include "net/base/url_util.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/fetch_api.mojom-shared.h"
#include "url/gurl.h"

namespace shuttle {

namespace {

constexpr char kUpdateCheckUrl[] = "https://www.shuttlebrowser.com/latest.json";
constexpr base::TimeDelta kCheckInterval = base::Days(1);
// Delay of the first check after startup (or after turning checks on), so it
// doesn't compete with startup.
constexpr base::TimeDelta kStartupDelay = base::Minutes(1);
// Retry after a failed check.
constexpr base::TimeDelta kRetryDelay = base::Hours(1);
// latest.json is a few dozen bytes.
constexpr size_t kMaxResponseBytes = 16 * 1024;
// A stalled server or proxy fails the check (and retries later) instead of
// leaving it running.
constexpr base::TimeDelta kRequestTimeout = base::Seconds(30);

constexpr net::NetworkTrafficAnnotationTag kTrafficAnnotation =
    net::DefineNetworkTrafficAnnotation("shuttle_update_check", R"(
      semantics {
        sender: "Shuttle"
        description:
          "Fetches the version number of the latest Shuttle release, to tell "
          "the user on chrome://agents and the About page when a newer one "
          "is out. Shuttle doesn't update itself."
        trigger:
          "About a minute after startup, then once a day while Shuttle runs; "
          "'Check now' on the About page."
        data: "None; the request carries no cookies or identifiers."
        destination: OTHER
      }
      policy {
        cookies_allowed: NO
        setting:
          "'Check for updates' on the About page, or start Shuttle with "
          "--shuttle-disable-update-check. Off in headless mode."
        policy_exception_justification: "Not implemented."
      })");

// A release version: three numeric components (159.0.1).
bool IsReleaseVersion(const base::Version& version) {
  return version.IsValid() && version.components().size() == 3;
}

// Runs on a thread that may block. Empty if there is no (valid) version file.
std::string ReadVersionFile() {
  base::FilePath assets;
  std::string contents;
  if (!base::PathService::Get(base::DIR_ASSETS, &assets) ||
      !base::ReadFileToStringWithMaxSize(
          assets.AppendASCII(UpdateChecker::kVersionFile), &contents, 64)) {
    return std::string();
  }
  std::string version(base::TrimWhitespaceASCII(contents, base::TRIM_ALL));
  return IsReleaseVersion(base::Version(version)) ? version : std::string();
}

// The URL to check: kUpdateCheckUrl, or --shuttle-update-check-url for probes
// (https, or http on localhost).
GURL CheckUrl() {
  const base::CommandLine& command_line =
      *base::CommandLine::ForCurrentProcess();
  if (command_line.HasSwitch(kUpdateCheckUrlSwitch)) {
    GURL url(command_line.GetSwitchValueASCII(kUpdateCheckUrlSwitch));
    if (url.SchemeIs(url::kHttpsScheme) ||
        (url.SchemeIs(url::kHttpScheme) && net::IsLocalhost(url))) {
      return url;
    }
  }
  return GURL(kUpdateCheckUrl);
}

}  // namespace

UpdateChecker::UpdateChecker(Profile* profile)
    : profile_(profile),
      command_line_disabled_(
          base::CommandLine::ForCurrentProcess()->HasSwitch(
              kDisableUpdateCheckSwitch) ||
          headless::IsHeadlessMode()) {
  pref_change_registrar_.Init(profile_->GetPrefs());
  pref_change_registrar_.Add(
      prefs::kUpdateCheckEnabled,
      base::BindRepeating(&UpdateChecker::OnEnabledChanged,
                          base::Unretained(this)));
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::MayBlock(), base::TaskPriority::BEST_EFFORT},
      base::BindOnce(&ReadVersionFile),
      base::BindOnce(&UpdateChecker::OnVersionRead,
                     weak_factory_.GetWeakPtr()));
}

UpdateChecker::~UpdateChecker() = default;

// static
void UpdateChecker::RegisterProfilePrefs(PrefRegistrySimple* registry) {
  registry->RegisterBooleanPref(prefs::kUpdateCheckEnabled, true);
  registry->RegisterStringPref(prefs::kUpdateLatestVersion, std::string());
  registry->RegisterTimePref(prefs::kUpdateLastCheck, base::Time());
  registry->RegisterStringPref(prefs::kUpdateDismissedVersion, std::string());
}

base::DictValue UpdateChecker::GetStatus() const {
  PrefService* prefs = profile_->GetPrefs();
  const std::string& latest = prefs->GetString(prefs::kUpdateLatestVersion);
  const base::Time last_check = prefs->GetTime(prefs::kUpdateLastCheck);
  const bool enabled = prefs->GetBoolean(prefs::kUpdateCheckEnabled);
  const bool supported = !current_version_.empty() && !command_line_disabled_;
  // Only what the last check found with checks on: a stale "update
  // available" from before the user turned checks off isn't shown.
  const bool update_available =
      supported && enabled && !latest.empty() &&
      base::Version(latest) > base::Version(current_version_);
  return base::DictValue()
      .Set("currentVersion", current_version_)
      .Set("supported", supported)
      .Set("enabled", enabled)
      .Set("checking", checking_)
      .Set("latestVersion", latest)
      .Set("updateAvailable", update_available)
      .Set("lastCheck", last_check.is_null()
                            ? std::string()
                            : base::TimeFormatAsIso8601(last_check))
      .Set("failed", failed_)
      .Set("dismissedVersion",
           prefs->GetString(prefs::kUpdateDismissedVersion))
      .Set("downloadUrl", kDownloadUrl);
}

void UpdateChecker::SetEnabled(bool enabled) {
  // OnEnabledChanged does the rest.
  profile_->GetPrefs()->SetBoolean(prefs::kUpdateCheckEnabled, enabled);
}

void UpdateChecker::CheckNow(base::OnceClosure done) {
  if (!CanCheck()) {
    std::move(done).Run();
    return;
  }
  pending_done_.push_back(std::move(done));
  if (!checking_) {
    StartCheck();
  }
}

void UpdateChecker::Dismiss(const std::string& version) {
  if (!IsReleaseVersion(base::Version(version))) {
    return;
  }
  profile_->GetPrefs()->SetString(prefs::kUpdateDismissedVersion, version);
  Notify();
}

base::CallbackListSubscription UpdateChecker::AddObserver(
    base::RepeatingClosure callback) {
  return observers_.Add(std::move(callback));
}

void UpdateChecker::OnVersionRead(std::string version) {
  current_version_ = std::move(version);
  version_read_ = true;
  Schedule();
  Notify();
}

bool UpdateChecker::CanCheck() const {
  return version_read_ && !current_version_.empty() &&
         !command_line_disabled_ &&
         profile_->GetPrefs()->GetBoolean(prefs::kUpdateCheckEnabled);
}

void UpdateChecker::Schedule() {
  timer_.Stop();
  if (!CanCheck() || checking_) {
    return;
  }
  const base::Time now = base::Time::Now();
  const base::Time last = profile_->GetPrefs()->GetTime(prefs::kUpdateLastCheck);
  base::TimeDelta delay = kStartupDelay;
  // A last check in the future (clock changed) counts as none.
  if (!last.is_null() && last <= now) {
    delay = std::max(last + kCheckInterval - now, kStartupDelay);
  }
  timer_.Start(FROM_HERE, delay,
               base::BindOnce(&UpdateChecker::StartCheck,
                              weak_factory_.GetWeakPtr()));
}

void UpdateChecker::StartCheck() {
  timer_.Stop();
  if (!CanCheck()) {
    Finish(/*ok=*/false);
    return;
  }
  checking_ = true;
  Notify();
  auto request = std::make_unique<network::ResourceRequest>();
  request->url = CheckUrl();
  request->credentials_mode = network::mojom::CredentialsMode::kOmit;
  request->load_flags = net::LOAD_DISABLE_CACHE;
  loader_ = network::SimpleURLLoader::Create(std::move(request),
                                             kTrafficAnnotation);
  loader_->SetTimeoutDuration(kRequestTimeout);
  loader_->DownloadToString(
      profile_->GetDefaultStoragePartition()
          ->GetURLLoaderFactoryForBrowserProcess()
          .get(),
      base::BindOnce(&UpdateChecker::OnFetched, weak_factory_.GetWeakPtr()),
      kMaxResponseBytes);
}

void UpdateChecker::OnFetched(std::optional<std::string> body) {
  loader_.reset();
  if (!body) {
    Finish(/*ok=*/false);
    return;
  }
  // base::JSONReader is the memory-safe Rust parser, fine for untrusted input.
  std::optional<base::Value> parsed =
      base::JSONReader::Read(*body, base::JSON_PARSE_RFC);
  const std::string* version =
      parsed && parsed->is_dict() ? parsed->GetDict().FindString("version")
                                  : nullptr;
  if (!version || !IsReleaseVersion(base::Version(*version))) {
    Finish(/*ok=*/false);
    return;
  }
  PrefService* prefs = profile_->GetPrefs();
  prefs->SetString(prefs::kUpdateLatestVersion, *version);
  prefs->SetTime(prefs::kUpdateLastCheck, base::Time::Now());
  Finish(/*ok=*/true);
}

void UpdateChecker::Finish(bool ok) {
  checking_ = false;
  failed_ = !ok && CanCheck();
  if (failed_) {
    timer_.Start(FROM_HERE, kRetryDelay,
                 base::BindOnce(&UpdateChecker::StartCheck,
                                weak_factory_.GetWeakPtr()));
  } else {
    Schedule();
  }
  std::vector<base::OnceClosure> done;
  done.swap(pending_done_);
  for (base::OnceClosure& callback : done) {
    std::move(callback).Run();
  }
  Notify();
}

void UpdateChecker::OnEnabledChanged() {
  if (!CanCheck()) {
    // Turned off: drop a check in flight.
    timer_.Stop();
    if (checking_) {
      loader_.reset();
      Finish(/*ok=*/false);
      return;
    }
    failed_ = false;
  } else {
    Schedule();
  }
  Notify();
}

void UpdateChecker::Notify() {
  observers_.Notify();
}

}  // namespace shuttle
