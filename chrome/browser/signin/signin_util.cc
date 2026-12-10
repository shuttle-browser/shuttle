// Copyright 2017 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/signin/signin_util.h"

#include <memory>
#include <optional>
#include <string_view>

#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/metrics/histogram_functions.h"
#include "base/notreached.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/supports_user_data.h"
#include "chrome/browser/browser_process.h"
#include "chrome/browser/enterprise/util/managed_browser_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/profiles/profiles_state.h"
#include "chrome/browser/signin/identity_manager_factory.h"
#include "chrome/common/pref_names.h"
#include "chrome/common/url_constants.h"
#include "components/google/core/common/google_util.h"
#include "components/prefs/pref_service.h"
#include "components/signin/public/base/signin_pref_names.h"
#include "components/signin/public/identity_manager/account_managed_status_finder.h"
#include "components/signin/public/identity_manager/accounts_mutator.h"
#include "google_apis/gaia/gaia_auth_util.h"
#include "google_apis/gaia/gaia_constants.h"
#include "google_apis/gaia/gaia_id.h"
#include "ui/base/l10n/l10n_util.h"

#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
#include "chrome/browser/ui/dialogs/browser_dialogs.h"
#include "components/strings/grit/components_strings.h"
#include "ui/base/interaction/element_identifier.h"
#include "ui/base/models/dialog_model.h"
#endif  // BUILDFLAG(IS_LINUX) ||  BUILDFLAG(IS_MAC) ||  BUILDFLAG(IS_WIN)

#if BUILDFLAG(ENABLE_DICE_SUPPORT)
#include "chrome/browser/metrics/profile_metrics_service_factory.h"
#include "chrome/browser/signin/chrome_signin_client_factory.h"
#include "components/signin/public/base/consent_level.h"
#include "components/signin/public/base/signin_client.h"
#include "components/signin/public/identity_manager/account_info.h"
#include "components/signin/public/identity_manager/identity_manager.h"
#include "components/signin/public/identity_manager/identity_utils.h"
#include "components/signin/public/identity_manager/primary_account_mutator.h"
#include "components/signin/public/identity_manager/tribool.h"
#include "google_apis/gaia/core_account_id.h"
#endif  // BUILDFLAG(ENABLE_DICE_SUPPORT)

namespace signin_util {

namespace {

enum ForceSigninPolicyCache {
  NOT_CACHED = 0,
  ENABLE,
  DISABLE
} g_is_force_signin_enabled_cache = NOT_CACHED;

void SetForceSigninPolicy(bool enable) {
  g_is_force_signin_enabled_cache = enable ? ENABLE : DISABLE;
}

}  // namespace

DEFINE_ELEMENT_IDENTIFIER_VALUE(kSigninErrorDialogId);
DEFINE_ELEMENT_IDENTIFIER_VALUE(kSigninErrorDialogOkButtonId);

ScopedForceSigninSetterForTesting::ScopedForceSigninSetterForTesting(
    bool enable) {
  SetForceSigninForTesting(enable);  // IN-TEST
}

ScopedForceSigninSetterForTesting::~ScopedForceSigninSetterForTesting() {
  ResetForceSigninForTesting();  // IN-TEST
}

bool IsForceSigninEnabled() {
  if (g_is_force_signin_enabled_cache == NOT_CACHED) {
    PrefService* prefs = g_browser_process->local_state();
    if (prefs) {
      SetForceSigninPolicy(prefs->GetBoolean(prefs::kForceBrowserSignin));
    } else {
      return false;
    }
  }
  return (g_is_force_signin_enabled_cache == ENABLE);
}

void SetForceSigninForTesting(bool enable) {
  SetForceSigninPolicy(enable);
}

void ResetForceSigninForTesting() {
  g_is_force_signin_enabled_cache = NOT_CACHED;
}

bool IsProfileDeletionAllowed(Profile* profile) {
#if BUILDFLAG(IS_ANDROID)
  return false;
#else
  return true;
#endif
}

#if !BUILDFLAG(IS_ANDROID)
#if !BUILDFLAG(IS_CHROMEOS)
// Returns true if managed accounts signin are required to create a new profile
// by policies set in `profile`.
bool IsProfileSeparationEnforcedByProfile(
    Profile* profile,
    std::string_view intercepted_account_email) {
  if (!intercepted_account_email.empty() &&
      !IsAccountExemptedFromEnterpriseProfileSeparation(
          profile, intercepted_account_email)) {
    return true;
  }
  std::string legacy_policy_for_current_profile =
      profile->GetPrefs()->GetString(prefs::kManagedAccountsSigninRestriction);
  bool enforced_by_existing_profile = base::StartsWith(
      legacy_policy_for_current_profile, "primary_account_strict");
  bool enforced_at_machine_level =
      base::StartsWith(legacy_policy_for_current_profile, "primary_account") &&
      profile->GetPrefs()->GetBoolean(
          prefs::kManagedAccountsSigninRestrictionScopeMachine);
  return enforced_by_existing_profile || enforced_at_machine_level;
}

bool IsAccountExemptedFromEnterpriseProfileSeparation(Profile* profile,
                                                      std::string_view email) {
  if (profile->GetPrefs()
          ->FindPreference(prefs::kProfileSeparationDomainExceptionList)
          ->IsDefaultValue()) {
    return true;
  }

  const std::string domain = gaia::ExtractDomainName(email);
  const auto& allowed_domains = profile->GetPrefs()->GetList(
      prefs::kProfileSeparationDomainExceptionList);
  return allowed_domains.contains(domain);
}
#endif  // !BUILDFLAG(IS_CHROMEOS)

void RecordEnterpriseProfileCreationUserChoice(bool enforced_by_policy,
                                               bool created) {
  base::UmaHistogramBoolean(
      enforced_by_policy
          ? "Signin.Enterprise.WorkProfile.ProfileCreatedWithPolicySet"
          : "Signin.Enterprise.WorkProfile.ProfileCreatedwithPolicyUnset",
      created);
}

#endif  // !BUILDFLAG(IS_ANDROID)

PrimaryAccountError SetPrimaryAccountWithInvalidToken(
    Profile* profile,
    const std::string& user_email,
    const GaiaId& gaia_id,
    bool is_under_advanced_protection,
    signin_metrics::AccessPoint access_point,
    signin_metrics::SourceForRefreshTokenOperation source) {
  auto* identity_manager = IdentityManagerFactory::GetForProfile(profile);

  CHECK(identity_manager->FindExtendedAccountInfoByEmailAddress(user_email)
            .IsEmpty());
  CHECK(!identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSignin));

  DVLOG(1) << "Adding user with gaia id <" << gaia_id << "> and email <"
           << user_email << "> with invalid refresh token.";

  CoreAccountId account_id =
      identity_manager->GetAccountsMutator()->AddOrUpdateAccount(
          gaia_id, user_email, GaiaConstants::kInvalidRefreshToken,
          is_under_advanced_protection, access_point, source);

  DVLOG(1) << "Account id <" << account_id.ToString()
           << "> has been added to the profile with invalid token.";

  auto set_primary_account_result =
      identity_manager->GetPrimaryAccountMutator()->SetPrimaryAccount(
          account_id, signin::ConsentLevel::kSignin, access_point);
  DVLOG(1) << "Operation of setting account id <" << account_id.ToString()
           << "> received the following result: "
           << static_cast<int>(set_primary_account_result);

  return set_primary_account_result;
}

bool IsSigninPending(signin::IdentityManager* identity_manager) {
  return !identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSync) &&
         identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSignin) &&
         identity_manager->HasAccountWithRefreshTokenInPersistentErrorState(
             identity_manager->GetPrimaryAccountId(
                 signin::ConsentLevel::kSignin));
}

SignedInState GetSignedInState(
    const signin::IdentityManager* identity_manager) {
  if (!identity_manager) {
    return SignedInState::kSignedOut;
  }

  if (identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSync)) {
    if (identity_manager->HasAccountWithRefreshTokenInPersistentErrorState(
            identity_manager->GetPrimaryAccountId(
                signin::ConsentLevel::kSync))) {
      return SignedInState::kSyncPaused;
    }
    return SignedInState::kSyncing;
  }

  if (identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSignin)) {
    return identity_manager->HasAccountWithRefreshTokenInPersistentErrorState(
               identity_manager->GetPrimaryAccountId(
                   signin::ConsentLevel::kSignin))
               ? SignedInState::kSignInPending
               : SignedInState::kSignedIn;
  }

  // Not signed, but at least one account is signed in on the web.
  if (!identity_manager->GetAccountsWithRefreshTokens().empty()) {
    return SignedInState::kWebOnlySignedIn;
  }

  return SignedInState::kSignedOut;
}

std::string SignedInStateToString(SignedInState state) {
  switch (state) {
    case SignedInState::kSignedOut:
      return "Signed Out";
    case SignedInState::kSignedIn:
      return "Signed In";
    case SignedInState::kSyncing:
      return "Syncing";
    case SignedInState::kSignInPending:
      return "Sign-in Pending";
    case SignedInState::kWebOnlySignedIn:
      return "Web Only Signed In";
    case SignedInState::kSyncPaused:
      return "Sync Paused";
    default:
      NOTREACHED();
  }
}

#if BUILDFLAG(IS_LINUX) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN)
void ShowErrorDialogWithMessage(BrowserWindowInterface* browser,
                                int error_message_id) {
  if (!browser) {
    return;
  }

  auto dialog_model =
      ui::DialogModel::Builder()
          .AddParagraph(ui::DialogModelLabel(error_message_id),
                        /*header=*/std::u16string(), kSigninErrorDialogId)
          .AddOkButton(base::DoNothing(),
                       ui::DialogModel::Button::Params()
                           .SetLabel(l10n_util::GetStringUTF16(IDS_OK))
                           .SetId(kSigninErrorDialogOkButtonId))
          .Build();

  chrome::ShowBrowserModal(browser, std::move(dialog_model));
}

#endif  // BUILDFLAG(IS_LINUX) ||  BUILDFLAG(IS_MAC) ||  BUILDFLAG(IS_WIN)

std::vector<net::SchemefulSite> GetDeviceBoundSessionRestrictedSites() {
  return {net::SchemefulSite(GURL("https://google.com")),
          net::SchemefulSite(GURL("https://youtube.com"))};
}

#if BUILDFLAG(ENABLE_DICE_SUPPORT)
SwitchPrimaryAccountWithinProfileResult SwitchPrimaryAccountWithinProfile(
    Profile* profile,
    const PrefService* local_state,
    const CoreAccountId& target_account_id,
    signin_metrics::AccessPoint access_point) {
  // TODO(crbug.com/587799673): Extract and reuse a shared non-UI sign-in
  // eligibility helper (shared with `CanOfferSignin()`) for the generic profile
  // and account eligibility checks below.
  if (!profile || !profile->IsRegularProfile()) {
    return SwitchPrimaryAccountWithinProfileResult::kInvalidProfile;
  }

  signin::IdentityManager* identity_manager =
      IdentityManagerFactory::GetForProfile(profile);
  signin::PrimaryAccountMutator* primary_account_mutator =
      identity_manager ? identity_manager->GetPrimaryAccountMutator() : nullptr;
  SigninClient* signin_client =
      ChromeSigninClientFactory::GetForProfile(profile);
  if (!identity_manager || !primary_account_mutator || !signin_client) {
    return SwitchPrimaryAccountWithinProfileResult::kSigninServicesUnavailable;
  }

  if (!profile->GetPrefs()->GetBoolean(prefs::kSigninAllowed)) {
    return SwitchPrimaryAccountWithinProfileResult::kSigninNotAllowed;
  }

  if (!signin_client->AreSigninCookiesAllowed()) {
    return SwitchPrimaryAccountWithinProfileResult::kSigninCookiesDisallowed;
  }

  if (!signin_client->IsClearPrimaryAccountAllowed()) {
    return SwitchPrimaryAccountWithinProfileResult::kSignoutDisallowed;
  }

  if (IsForceSigninEnabled()) {
    return SwitchPrimaryAccountWithinProfileResult::kForceSigninEnabled;
  }

  // TODO(crbug.com/588424046): Check and confirm how Sync state should be
  // handled here, both for `ConsentLevel::kSync` primary accounts (ignored for
  // now because clearing the primary account would silently revoke Sync consent
  // without confirmation and leave local synced data under the new primary
  // account) and for `ConsentLevel::kSignin` accounts with unsynced data
  // (`SyncService::GetTypesWithUnsyncedData()`).
  if (identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSync)) {
    return SwitchPrimaryAccountWithinProfileResult::
        kPrimaryAccountHasSyncConsent;
  }

  if (!identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSignin)) {
    return SwitchPrimaryAccountWithinProfileResult::kNoPrimaryAccount;
  }

  if (target_account_id.empty()) {
    return SwitchPrimaryAccountWithinProfileResult::kEmptyTargetAccountId;
  }

  if (identity_manager->GetPrimaryAccountId(signin::ConsentLevel::kSignin) ==
      target_account_id) {
    return SwitchPrimaryAccountWithinProfileResult::kAlreadyPrimaryAccount;
  }

  if (!identity_manager->AreRefreshTokensLoaded()) {
    return SwitchPrimaryAccountWithinProfileResult::kRefreshTokensNotLoaded;
  }

  if (!identity_manager->HasAccountWithRefreshToken(target_account_id)) {
    return SwitchPrimaryAccountWithinProfileResult::
        kTargetAccountMissingRefreshToken;
  }

  if (identity_manager->HasAccountWithRefreshTokenInPersistentErrorState(
          target_account_id)) {
    return SwitchPrimaryAccountWithinProfileResult::
        kTargetAccountRefreshTokenInError;
  }

  const AccountInfo target_account_info =
      identity_manager->FindExtendedAccountInfoByAccountId(target_account_id);
  if (target_account_info.IsEmpty() || target_account_info.GetEmail().empty() ||
      target_account_info.GetGaiaId().empty()) {
    return SwitchPrimaryAccountWithinProfileResult::
        kTargetAccountInfoIncomplete;
  }

  if (!signin::IsUsernameAllowedByPatternFromPrefs(
          local_state, target_account_info.GetEmail())) {
    return SwitchPrimaryAccountWithinProfileResult::
        kUsernameNotAllowedByPattern;
  }

  if (target_account_info.IsManaged() == signin::Tribool::kTrue ||
      target_account_info.IsMemberOfFlexOrg()) {
    return SwitchPrimaryAccountWithinProfileResult::kTargetAccountManaged;
  }

  // Fail closed when management status is unknown on a potentially enterprise
  // domain to avoid triggering the post-signin enterprise disclaimer flow.
  if (target_account_info.IsManaged() == signin::Tribool::kUnknown &&
      signin::AccountManagedStatusFinder::MayBeEnterpriseUserBasedOnEmail(
          target_account_info.GetEmail())) {
    return SwitchPrimaryAccountWithinProfileResult::
        kTargetAccountManagementStatusUnknown;
  }

  if (!IsAccountExemptedFromEnterpriseProfileSeparation(
          profile, target_account_info.GetEmail())) {
    return SwitchPrimaryAccountWithinProfileResult::kProfileSeparationRequired;
  }

  if (signin_client->IsAccountSignedInOnOtherProfile(
          target_account_info.GetGaiaId())) {
    return SwitchPrimaryAccountWithinProfileResult::
        kAccountSignedInOnOtherProfile;
  }

  // Lock `AccountReconcilor` across the two-step switch so that it does not
  // reconcile in cookie-based consistency mode during the transient signed-out
  // state between clearing the old primary account and setting the new one
  // (which could otherwise revoke refresh tokens for accounts not currently
  // valid in cookies).
  std::optional<AccountReconcilor::Lock> reconcilor_lock;
  if (AccountReconcilor* account_reconcilor =
          AccountReconcilorFactory::GetForProfile(profile)) {
    reconcilor_lock.emplace(account_reconcilor);
  }

  if (!primary_account_mutator->RemovePrimaryAccountButKeepTokens(
          signin_metrics::ProfileSignout::kSignoutForAccountSwitching) ||
      identity_manager->HasPrimaryAccount(signin::ConsentLevel::kSignin)) {
    return SwitchPrimaryAccountWithinProfileResult::kSignoutFailed;
  }

  signin_metrics::RecordSigninUserActionForAccessPoint(access_point);
  signin_metrics::LogSignInStarted(
      access_point, *ProfileMetricsServiceFactory::GetForProfile(profile));

  if (primary_account_mutator->SetPrimaryAccount(
          target_account_id, signin::ConsentLevel::kSignin, access_point) !=
      signin::PrimaryAccountMutator::PrimaryAccountError::kNoError) {
    return SwitchPrimaryAccountWithinProfileResult::kSigninFailed;
  }

  return SwitchPrimaryAccountWithinProfileResult::kSuccess;
}
#endif  // BUILDFLAG(ENABLE_DICE_SUPPORT)

}  // namespace signin_util
