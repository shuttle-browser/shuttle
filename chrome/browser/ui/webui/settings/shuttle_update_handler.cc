// Copyright 2026 Silkweave
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/webui/settings/shuttle_update_handler.h"

#include <utility>

#include "base/functional/bind.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/shuttle/shuttle_service.h"
#include "chrome/browser/shuttle/update_checker.h"

namespace settings {

namespace {

shuttle::UpdateChecker* CheckerOf(Profile* profile) {
  shuttle::ShuttleService* service = shuttle::ShuttleService::Get(profile);
  return service ? &service->updates() : nullptr;
}

}  // namespace

ShuttleUpdateHandler::ShuttleUpdateHandler(Profile* profile)
    : profile_(profile) {}

ShuttleUpdateHandler::~ShuttleUpdateHandler() = default;

void ShuttleUpdateHandler::RegisterMessages() {
  web_ui()->RegisterMessageCallback(
      "getShuttleUpdateStatus",
      base::BindRepeating(&ShuttleUpdateHandler::HandleGetStatus,
                          base::Unretained(this)));
  web_ui()->RegisterMessageCallback(
      "setShuttleUpdateCheckEnabled",
      base::BindRepeating(&ShuttleUpdateHandler::HandleSetEnabled,
                          base::Unretained(this)));
  web_ui()->RegisterMessageCallback(
      "checkShuttleUpdateNow",
      base::BindRepeating(&ShuttleUpdateHandler::HandleCheckNow,
                          base::Unretained(this)));
}

void ShuttleUpdateHandler::OnJavascriptAllowed() {
  if (shuttle::UpdateChecker* checker = CheckerOf(profile_)) {
    subscription_ = checker->AddObserver(base::BindRepeating(
        &ShuttleUpdateHandler::OnStatusChanged, base::Unretained(this)));
  }
}

void ShuttleUpdateHandler::OnJavascriptDisallowed() {
  subscription_ = {};
  weak_factory_.InvalidateWeakPtrs();
}

void ShuttleUpdateHandler::HandleGetStatus(const base::ListValue& args) {
  // [callbackId]; ignore malformed messages.
  if (args.size() != 1 || !args[0].is_string()) {
    return;
  }
  AllowJavascript();
  ResolveJavascriptCallback(args[0], Status());
}

void ShuttleUpdateHandler::HandleSetEnabled(const base::ListValue& args) {
  shuttle::UpdateChecker* checker = CheckerOf(profile_);
  if (checker && !args.empty() && args[0].is_bool()) {
    checker->SetEnabled(args[0].GetBool());
  }
}

void ShuttleUpdateHandler::HandleCheckNow(const base::ListValue& args) {
  // [callbackId]; ignore malformed messages.
  if (args.size() != 1 || !args[0].is_string()) {
    return;
  }
  AllowJavascript();
  shuttle::UpdateChecker* checker = CheckerOf(profile_);
  if (!checker) {
    ResolveJavascriptCallback(args[0], base::Value());
    return;
  }
  checker->CheckNow(base::BindOnce(&ShuttleUpdateHandler::OnCheckDone,
                                   weak_factory_.GetWeakPtr(),
                                   args[0].Clone()));
}

void ShuttleUpdateHandler::OnCheckDone(base::Value callback_id) {
  if (IsJavascriptAllowed()) {
    ResolveJavascriptCallback(callback_id, Status());
  }
}

void ShuttleUpdateHandler::OnStatusChanged() {
  if (IsJavascriptAllowed()) {
    FireWebUIListener("shuttle-update-status-changed", Status());
  }
}

base::Value ShuttleUpdateHandler::Status() {
  shuttle::UpdateChecker* checker = CheckerOf(profile_);
  return checker ? base::Value(checker->GetStatus()) : base::Value();
}

}  // namespace settings
