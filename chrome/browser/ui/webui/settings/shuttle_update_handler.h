// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CHROME_BROWSER_UI_WEBUI_SETTINGS_SHUTTLE_UPDATE_HANDLER_H_
#define CHROME_BROWSER_UI_WEBUI_SETTINGS_SHUTTLE_UPDATE_HANDLER_H_

#include "base/callback_list.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "chrome/browser/ui/webui/settings/settings_page_ui_handler.h"

class Profile;

namespace settings {

// The About page's Shuttle update row: shows shuttle::UpdateChecker's status,
// turns the check on and off, and runs "Check now". Pushes
// "shuttle-update-status-changed" while the page is open.
class ShuttleUpdateHandler : public SettingsPageUIHandler {
 public:
  explicit ShuttleUpdateHandler(Profile* profile);
  ShuttleUpdateHandler(const ShuttleUpdateHandler&) = delete;
  ShuttleUpdateHandler& operator=(const ShuttleUpdateHandler&) = delete;
  ~ShuttleUpdateHandler() override;

  // SettingsPageUIHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override;
  void OnJavascriptDisallowed() override;

 private:
  // [callbackId]: resolves with the status (UpdateChecker::GetStatus), or
  // null in profiles without agents.
  void HandleGetStatus(const base::ListValue& args);
  // [enabled]
  void HandleSetEnabled(const base::ListValue& args);
  // [callbackId]: resolves with the status once the check finished.
  void HandleCheckNow(const base::ListValue& args);
  void OnCheckDone(base::Value callback_id);
  void OnStatusChanged();
  base::Value Status();

  raw_ptr<Profile> profile_;
  base::CallbackListSubscription subscription_;
  base::WeakPtrFactory<ShuttleUpdateHandler> weak_factory_{this};
};

}  // namespace settings

#endif  // CHROME_BROWSER_UI_WEBUI_SETTINGS_SHUTTLE_UPDATE_HANDLER_H_
