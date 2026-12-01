// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_SHUTTLE_UPDATE_CHECKER_H_
#define CHROME_BROWSER_SHUTTLE_UPDATE_CHECKER_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/expected.h"
#include "base/values.h"
#include "components/prefs/pref_change_registrar.h"

class PrefRegistrySimple;
class Profile;

namespace network {
class SimpleURLLoader;
}

namespace shuttle {

// Tells the user when a newer Shuttle release is out (no self-update): about a
// minute after startup and then once a day, fetches kUpdateCheckUrl (a small
// JSON file on the website, {"version": "X.Y.Z"}) and compares it with the
// version the release packaging wrote next to the binary (kVersionFile). The
// result is kept in prefs, so it shows right after a restart.
//
// Off when the user turned it off (prefs::kUpdateCheckEnabled), in headless
// mode, with --shuttle-disable-update-check, and in builds without a version
// file (dev builds). The request carries no cookies and no identifiers.
class UpdateChecker {
 public:
  // The page users get updates from (chrome://agents, About page).
  static constexpr char kDownloadUrl[] =
      "https://www.shuttlebrowser.com/download";
  // The version file release packaging writes into the assets directory
  // (macOS: the framework's Resources; Linux: next to the binary).
  static constexpr char kVersionFile[] = "shuttle-version";

  explicit UpdateChecker(Profile* profile);
  UpdateChecker(const UpdateChecker&) = delete;
  UpdateChecker& operator=(const UpdateChecker&) = delete;
  ~UpdateChecker();

  static void RegisterProfilePrefs(PrefRegistrySimple* registry);

  // For the WebUI pages: {currentVersion ("" in dev builds), supported (this
  // build can check), enabled (the user setting), checking, latestVersion
  // ("" until a check succeeded), updateAvailable, lastCheck (ISO 8601 or
  // ""), failed (the last check failed), dismissedVersion, downloadUrl}.
  base::DictValue GetStatus() const;

  // The user setting. Turning it on checks soon if the last check is old.
  void SetEnabled(bool enabled);
  // Checks now (About page "Check now"); `done` runs when it finished, also
  // when it can't run. A check in flight is joined, not restarted.
  void CheckNow(base::OnceClosure done);
  // chrome://agents hides its banner for `version` until a newer one is out.
  void Dismiss(const std::string& version);

  // Runs when the status changes (a check started or finished, the setting).
  base::CallbackListSubscription AddObserver(base::RepeatingClosure callback);

 private:
  void OnVersionRead(std::string version);
  bool CanCheck() const;
  // Arms the timer for the next check: a minute from now if the last check is
  // older than a day (or never ran), else when it turns a day old.
  void Schedule();
  void StartCheck();
  void OnFetched(std::optional<std::string> body);
  void OnParsed(base::expected<base::Value, std::string> result);
  void Finish(bool ok);
  void OnEnabledChanged();
  void Notify();

  raw_ptr<Profile> profile_;
  PrefChangeRegistrar pref_change_registrar_;
  // From kVersionFile; empty until read, and in builds without one.
  std::string current_version_;
  bool version_read_ = false;
  bool command_line_disabled_ = false;
  bool checking_ = false;
  // The last check failed (network, HTTP or a bad file); not persisted.
  bool failed_ = false;
  std::unique_ptr<network::SimpleURLLoader> loader_;
  std::vector<base::OnceClosure> pending_done_;
  base::OneShotTimer timer_;
  base::RepeatingClosureList observers_;
  base::WeakPtrFactory<UpdateChecker> weak_factory_{this};
};

}  // namespace shuttle

#endif  // CHROME_BROWSER_SHUTTLE_UPDATE_CHECKER_H_
