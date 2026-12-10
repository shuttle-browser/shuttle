// Copyright 2015 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chrome/browser/ui/webui/history/browsing_history_handler.h"

#include <stddef.h>

#include <optional>
#include <set>
#include <string_view>

#include "base/check_deref.h"
#include "base/check_op.h"
#include "base/containers/flat_map.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/i18n/icubridge/date_time_formatter.h"
#include "base/i18n/icubridge/icu_bridge.h"
#include "base/i18n/rtl.h"
#include "base/i18n/time_formatting.h"
#include "base/metrics/histogram_functions.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/default_clock.h"
#include "base/time/time.h"
#include "chrome/browser/content_settings/host_content_settings_map_factory.h"
#include "chrome/browser/favicon/large_icon_service_factory.h"
#include "chrome/browser/history/history_service_factory.h"
#include "chrome/browser/history/history_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/browser_window/public/global_browser_collection.h"
#include "chrome/browser/ui/chrome_pages.h"
#include "chrome/browser/ui/ui_features.h"
#include "chrome/browser/ui/url_identity.h"
#include "chrome/browser/ui/webui/favicon_source.h"
#include "chrome/browser/ui/webui/top_chrome/top_chrome_web_ui_controller.h"
#include "chrome/common/buildflags.h"
#include "chrome/common/chrome_features.h"
#include "chrome/common/pref_names.h"
#include "components/favicon/core/fallback_url_util.h"
#include "components/favicon/core/large_icon_service.h"
#include "components/favicon_base/favicon_url_parser.h"
#include "components/history/core/browser/features.h"
#include "components/history/core/browser/time_period_filter_utils.h"
#include "components/keyed_service/core/service_access_type.h"
#include "components/prefs/pref_service.h"
#include "components/query_parser/snippet.h"
#include "components/strings/grit/components_strings.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/url_data_source.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_ui.h"
#include "mojo/public/cpp/bindings/message.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/l10n/time_format.h"
#include "ui/base/mojom/window_open_disposition.mojom.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition_utils.h"
#include "ui/webui/resources/cr_components/history/history.mojom.h"
#include "url/gurl.h"
#include "url/url_constants.h"

using history::BrowsingHistoryService;
using history::HistoryService;

namespace {

// Formats `entry`'s URL and title and adds them to `result`.
std::pair<std::string, std::string> SetHistoryEntryUrlAndTitle(
    const BrowsingHistoryService::HistoryEntry& entry) {
  bool using_url_as_the_title = false;
  std::u16string title_to_set(entry.title);
  if (entry.title.empty()) {
    using_url_as_the_title = true;
    title_to_set = base::UTF8ToUTF16(entry.url.spec());
  }

  // Since the title can contain BiDi text, we need to mark the text as either
  // RTL or LTR, depending on the characters in the string. If we use the URL
  // as the title, we mark the title as LTR since URLs are always treated as
  // left to right strings.
  if (base::i18n::IsRTL()) {
    if (using_url_as_the_title) {
      base::i18n::WrapStringWithLTRFormatting(&title_to_set);
    } else {
      base::i18n::AdjustStringForLocaleDirection(&title_to_set);
    }
  }

  // Number of chars to truncate titles when making them "short".
  static const size_t kShortTitleLength = 300;
  if (title_to_set.size() > kShortTitleLength) {
    title_to_set.resize(kShortTitleLength);
  }

  return std::make_tuple(entry.url.spec(), base::UTF16ToUTF8(title_to_set));
}

// Helper function to check if entry is present in user remote data (server-side
// history).
bool IsEntryInRemoteUserData(
    const BrowsingHistoryService::HistoryEntry& entry) {
  switch (entry.entry_type) {
    case BrowsingHistoryService::HistoryEntry::EntryType::EMPTY_ENTRY:
    case BrowsingHistoryService::HistoryEntry::EntryType::LOCAL_ENTRY:
      return false;
    case BrowsingHistoryService::HistoryEntry::EntryType::REMOTE_ENTRY:
    case BrowsingHistoryService::HistoryEntry::EntryType::COMBINED_ENTRY:
      return true;
  }
  NOTREACHED();
}

// Expected URL types for `UrlIdentity::CreateFromUrl()`.
constexpr UrlIdentity::TypeSet allowed_types = {
    UrlIdentity::Type::kDefault, UrlIdentity::Type::kFile,
    UrlIdentity::Type::kIsolatedWebApp, UrlIdentity::Type::kChromeExtension};
constexpr UrlIdentity::FormatOptions url_identity_options{
    .default_options = {UrlIdentity::DefaultFormatOptions::
                            kOmitSchemePathAndTrivialSubdomains}};

// Extracts the year from `time` in the local time zone.
int LocalYear(base::Time time) {
  base::Time::Exploded exploded;
  time.LocalExplode(&exploded);
  return exploded.year;
}

// Extracts the weekday from `time` in the local time zone.
std::u16string TimeFormatWeekday(base::Time time) {
  return base::i18n::IcuBridge::GetInstance().date_time_formatter().Format(
      time, base::i18n::datetime_options::E::Long());
}

// Formats the date with the full month name but without the year,
// e.g. "November 8".
std::u16string TimeFormatDateWithoutYear(base::Time time) {
  return base::i18n::IcuBridge::GetInstance().date_time_formatter().Format(
      time, base::i18n::datetime_options::MD::Long());
}

// Formats the date with the full month name and the year,
// e.g. "January 15, 2025".
std::u16string TimeFormatDateWithYear(base::Time time) {
  return base::i18n::IcuBridge::GetInstance().date_time_formatter().Format(
      time, base::i18n::datetime_options::YMD::Long());
}

// Converts `entry` to a history::mojom::QueryResult to be owned by the caller.
history::mojom::HistoryEntryPtr HistoryEntryToMojom(
    const BrowsingHistoryService::HistoryEntry& entry,
    Profile& profile,
    base::Clock* clock) {
  auto result_mojom = history::mojom::HistoryEntry::New();
  base::DictValue dictionary;
  auto url_and_title = SetHistoryEntryUrlAndTitle(entry);
  result_mojom->url = std::move(url_and_title.first);
  result_mojom->title = std::move(url_and_title.second);

  // UrlIdentity holds a user-identifiable string for a URL. We will display
  // this string to the user.
  std::u16string domain =
      UrlIdentity::CreateFromUrl(&profile, entry.url, allowed_types,
                                 url_identity_options)
          .name;

  // When the domain is empty, use the scheme instead. This allows for a
  // sensible treatment of e.g. file: URLs when group by domain is on.
  if (domain.empty()) {
    domain = base::UTF8ToUTF16(base::StrCat({entry.url.scheme(), ":"}));
  }

  // The items which are to be written into result are also described in
  // chrome/browser/resources/history/history.js in @typedef for
  // HistoryEntry. Please update it whenever you add or remove
  // any keys in result.
  result_mojom->domain = base::UTF16ToUTF8(domain);

  result_mojom->fallback_favicon_text =
      base::UTF16ToUTF8(favicon::GetFallbackIconText(entry.url));

  result_mojom->time = entry.time.InMillisecondsFSinceUnixEpoch();

  // Pass the timestamps in a map.
  base::flat_map<std::string, std::vector<double>> all_timestamps;
  for (const auto& [url, timestamps] : entry.all_timestamps) {
    std::vector<double> timestamps_for_url;
    // Add all timestamps for this URL.
    for (const base::Time& timestamp : timestamps) {
      timestamps_for_url.push_back(timestamp.InMillisecondsFSinceUnixEpoch());
    }
    all_timestamps[url.spec()] = std::move(timestamps_for_url);
  }
  result_mojom->all_timestamps = std::move(all_timestamps);

  // Always pass the short date since it is needed both in the search and in
  // the monthly view.
  result_mojom->date_short =
      base::UTF16ToUTF8(base::TimeFormatShortDate(entry.time));

  std::u16string snippet_string;
  std::u16string date_relative_day;
  std::u16string date_time_of_day;

  // Only pass in the strings we need (search results need a shortdate
  // and snippet, browse results need day and time information). Makes sure that
  // values of result are never undefined
  if (entry.is_search_result) {
    snippet_string = entry.snippet;
  } else {
    const base::Time now = clock->Now();
    const bool is_refresh_enabled = features::IsHistoryPageRefreshEnabled();

    std::u16string date_str =
        ui::TimeFormat::RelativeDate(entry.time, now.LocalMidnight());
    if (is_refresh_enabled) {
      if (date_str.empty()) {
        date_str = l10n_util::GetStringFUTF16(
            IDS_HISTORY_WEEKDAY_WITH_DATE, TimeFormatWeekday(entry.time),
            LocalYear(entry.time) == LocalYear(now)
                ? TimeFormatDateWithoutYear(entry.time)
                : TimeFormatDateWithYear(entry.time));
      }
    } else {
      if (date_str.empty()) {
        date_str = base::TimeFormatFriendlyDate(entry.time);
      } else {
        date_str = l10n_util::GetStringFUTF16(
            IDS_HISTORY_DATE_WITH_RELATIVE_TIME, date_str,
            base::TimeFormatFriendlyDate(entry.time));
      }
    }
    date_relative_day = date_str;
    date_time_of_day = base::TimeFormatTimeOfDay(entry.time);
  }

  result_mojom->host_filtering_behavior =
      history::mojom::FilteringBehavior::kUnknown;

  result_mojom->date_time_of_day = base::UTF16ToUTF8(date_time_of_day);
  result_mojom->date_relative_day = base::UTF16ToUTF8(date_relative_day);
  result_mojom->snippet = base::UTF16ToUTF8(snippet_string);
  result_mojom->starred = false;
  result_mojom->blocked_visit = false;
  result_mojom->is_url_in_remote_user_data = IsEntryInRemoteUserData(entry);
  result_mojom->remote_icon_url_for_uma = entry.remote_icon_url_for_uma.spec();
  result_mojom->is_actor_visit = entry.is_actor_visit;

  return result_mojom;
}

}  // namespace

BrowsingHistoryHandler::BrowsingHistoryHandler(
    mojo::PendingReceiver<history::mojom::PageHandler> pending_page_handler,
    Profile* profile,
    content::WebContents* web_contents)
    : profile_(profile),
      web_contents_(web_contents),
      page_handler_(this, std::move(pending_page_handler)),
      clock_(base::DefaultClock::GetInstance()),
      browsing_history_service_(nullptr) {
  HistoryService* local_history = HistoryServiceFactory::GetForProfile(
      profile_, ServiceAccessType::EXPLICIT_ACCESS);
  browsing_history_service_ =
      std::make_unique<BrowsingHistoryService>(this, local_history);
}

BrowsingHistoryHandler::~BrowsingHistoryHandler() {
  // Close the receiver before `query_history_callback_` and
  // `remove_visits_callbacks_` are destroyed. Destroying a pending Mojo
  // responder while its receiver is still bound DCHECKs.
  page_handler_.reset();
}

void BrowsingHistoryHandler::SetPage(
    mojo::PendingRemote<history::mojom::Page> pending_page) {
  page_.Bind(std::move(pending_page));
  // TODO(mfacey@): Explore whether deferred_callbacks_ can be removed.
  for (auto& deferred_callback : deferred_callbacks_) {
    std::move(deferred_callback).Run();
  }
  deferred_callbacks_.clear();
}

void BrowsingHistoryHandler::QueryHistory(
    const std::string& query,
    int max_count,
    std::optional<base::Time> begin_time,
    std::optional<base::Time> end_time,
    bool include_user_visits,
    bool include_actor_visits,
    const std::vector<std::string>& client_ids,
    const std::string& domain,
    QueryHistoryCallback callback) {
  // Reset the query history continuation callback. Since it is repopulated in
  // OnQueryComplete(), it cannot be reset earlier, as the early return above
  // prevents the QueryHistory() call to the browsing history service.
  query_history_continuation_.Reset();

  // Cancel the previous query if it is still in flight.
  if (query_history_callback_) {
    std::move(query_history_callback_).Run(history::mojom::QueryResult::New());
  }

  query_history_callback_ = std::move(callback);

  SendHistoryQuery(max_count, query, begin_time, end_time, include_user_visits,
                   include_actor_visits, client_ids, domain);
}

void BrowsingHistoryHandler::SendHistoryQuery(
    int max_count,
    const std::string& query,
    std::optional<base::Time> begin_time,
    std::optional<base::Time> end_time,
    bool include_user_visits,
    bool include_actor_visits,
    const std::vector<std::string>& client_ids,
    const std::string& domain) {
  query_timer_ = base::ElapsedTimer();
  history::QueryOptions options;
  options.max_count = max_count;
  options.policy_for_404_visits = history::VisitQuery404sPolicy::kExclude404s;
  // `BrowsingHistoryService` has more elaborate deduplication logic. Using the
  // DB-level deduplication would also drop some data, like the visit IDs of
  // the merged visits.
  options.duplicate_policy = history::QueryOptions::KEEP_ALL_DUPLICATES;
  options.include_actor_visits = include_actor_visits;
  options.include_user_visits = include_user_visits;
  std::string text_query;
  if (base::FeatureList::IsEnabled(history::kBrowsingHistoryFilterByDomain)) {
    base::TrimWhitespaceASCII(query, base::TRIM_ALL, &text_query);
    options.hostname_suffix = domain;
  } else {
    const std::string kHostPrefix = "host:";
    std::vector<std::string_view> tokens = base::SplitStringPiece(
        query, " ", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
    std::vector<std::string_view> other_tokens;
    for (std::string_view token : tokens) {
      if (options.hostname_suffix.empty() && token.starts_with(kHostPrefix)) {
        options.hostname_suffix =
            std::string(token.substr(kHostPrefix.length()));
      } else {
        other_tokens.push_back(token);
      }
    }
    text_query = base::JoinString(other_tokens, " ");

    query_hostname_suffix_ = options.hostname_suffix;
  }

  if (begin_time.has_value()) {
    options.begin_time = begin_time.value();
  }
  if (end_time.has_value()) {
    options.end_time = end_time.value();
  }

  options.client_ids = client_ids;

  browsing_history_service_->QueryHistory(base::UTF8ToUTF16(text_query),
                                          options);
}

void BrowsingHistoryHandler::QueryHistoryContinuation(
    QueryHistoryContinuationCallback callback) {
  // Cancel the previous query if it is still in flight.
  if (query_history_callback_) {
    std::move(query_history_callback_).Run(history::mojom::QueryResult::New());
  }
  query_history_callback_ = std::move(callback);

  if (!query_history_continuation_.is_null()) {
    std::move(query_history_continuation_).Run();
  }
}

void BrowsingHistoryHandler::RetryPendingWebHistoryNow() {
  browsing_history_service_->RetryPendingWebHistoryNow();
}

void BrowsingHistoryHandler::RemoveVisits(
    const std::vector<history::mojom::RemovalItemPtr> items,
    RemoveVisitsCallback callback) {
  remove_visits_callbacks_.push(std::move(callback));

  std::vector<BrowsingHistoryService::HistoryEntry> items_to_remove;
  items_to_remove.reserve(items.size());
  for (const auto& item : items) {
    const std::string& url = item->url;
    const std::vector<double>& timestamps = item->timestamps;
    if (url.empty()) {
      NOTREACHED() << "Unable to extract arguments";
    }

    CHECK_GT(timestamps.size(), 0U, base::NotFatalUntil::M162);
    BrowsingHistoryService::HistoryEntry entry;
    entry.url = GURL(url);

    for (const auto& timestamp : timestamps) {
      base::Time visit_time =
          base::Time::FromMillisecondsSinceUnixEpoch(timestamp);
      entry.all_timestamps[entry.url].insert(visit_time);
    }

    items_to_remove.push_back(entry);
  }

  browsing_history_service_->RemoveVisits(items_to_remove);
}

void BrowsingHistoryHandler::OpenClearBrowsingDataDialog() {
  BrowserWindowInterface* browser =
      GlobalBrowserCollection::GetInstance()->FindBrowserWithTab(web_contents_);
  if (browser) {
    chrome::ShowClearBrowsingDataDialog(browser);
  }
}

void BrowsingHistoryHandler::NavigateToUrl(
    const GURL& url,
    bool open_in_new_tab,
    ui::mojom::ClickModifiersPtr modifiers) {
  if (!url.is_valid() || url.SchemeIs(url::kJavaScriptScheme)) {
    mojo::ReportBadMessage("Invalid URL for NavigateToUrl.");
    return;
  }
  ui::mojom::WindowOpenDisposition disposition = ui::DispositionFromClick(
      modifiers->middle_button, modifiers->alt_key, modifiers->ctrl_key,
      modifiers->meta_key, modifiers->shift_key,
      open_in_new_tab ? ui::mojom::WindowOpenDisposition::kNewForegroundTab
                      : ui::mojom::WindowOpenDisposition::kCurrentTab);
  web_contents_->OpenURL(content::OpenURLParams::CreateBrowserInitiated(
                             url, disposition, ui::PAGE_TRANSITION_LINK),
                         /*navigation_handle_callback=*/{});
}

void BrowsingHistoryHandler::RemoveBookmark(const std::string& url) {}
//
// The Journeys tab is gone, so there is no tab selection to persist.
void BrowsingHistoryHandler::SetLastSelectedTab(const int last_tab) {}

void BrowsingHistoryHandler::OnQueryComplete(
    const std::vector<BrowsingHistoryService::HistoryEntry>& results,
    const BrowsingHistoryService::QueryResultsInfo& query_results_info,
    base::OnceClosure continuation_closure) {
  query_history_continuation_ = std::move(continuation_closure);
  CHECK(profile_);

  HandleQueryResults(results, query_results_info);
}

void BrowsingHistoryHandler::HandleQueryResults(
    const std::vector<BrowsingHistoryService::HistoryEntry>& results,
    const BrowsingHistoryService::QueryResultsInfo& query_results_info) {
  if (query_timer_.has_value()) {
    base::UmaHistogramTimes(
        "HistoryPage.QueryHistoryTotalTime.WithoutCriticalActions",
        query_timer_->Elapsed());
    query_timer_.reset();
  }

  std::vector<history::mojom::HistoryEntryPtr> results_mojom;
  results_mojom.reserve(results.size());
  for (const BrowsingHistoryService::HistoryEntry& entry : results) {
    history::mojom::HistoryEntryPtr entry_mojom =
        HistoryEntryToMojom(entry, *profile_, clock_);

    results_mojom.push_back(std::move(entry_mojom));
  }

  auto results_info = history::mojom::HistoryQuery::New();
  // The items which are to be written into results_info_ are also
  // described in ui/webui/resources/cr_components/history/history.mojom.
  // When `kBrowsingHistoryFilterByDomain` is disabled, fall back to
  // `query_hostname_suffix_` for legacy host-only queries (`search_text` empty)
  // so the frontend detects search mode. When enabled, `query_hostname_suffix_`
  // is never populated.
  // TODO(crbug.com/584210521): Remove the `query_hostname_suffix_` fallback
  // once `kBrowsingHistoryFilterByDomain` is launched.
  results_info->term = !query_results_info.search_text.empty()
                           ? base::UTF16ToUTF8(query_results_info.search_text)
                           : query_hostname_suffix_;
  results_info->finished = query_results_info.reached_beginning;

  auto final_results = history::mojom::QueryResult::New();
  final_results->info = std::move(results_info);
  final_results->value = std::move(results_mojom);

  if (query_history_callback_) {
    std::move(query_history_callback_).Run(std::move(final_results));
  }
}

void BrowsingHistoryHandler::OnRemoveVisitsComplete() {
  CHECK(!remove_visits_callbacks_.empty());
  std::move(remove_visits_callbacks_.front()).Run();
  remove_visits_callbacks_.pop();
}

void BrowsingHistoryHandler::OnRemoveVisitsFailed() {
  CHECK(!remove_visits_callbacks_.empty());
  std::move(remove_visits_callbacks_.front()).Run();
  remove_visits_callbacks_.pop();
}

void BrowsingHistoryHandler::HistoryDeleted() {
  if (page_) {
    page_->OnHistoryDeleted();
  } else {
    deferred_callbacks_.push_back(base::BindOnce(
        &BrowsingHistoryHandler::HistoryDeleted, weak_factory_.GetWeakPtr()));
  }
}

Profile* BrowsingHistoryHandler::GetProfile() {
  return profile_;
}

void BrowsingHistoryHandler::GetTimePeriodOptions(
    GetTimePeriodOptionsCallback callback) {
  std::vector<history::mojom::TimePeriodOptionPtr> options_mojom;
  for (const history::TimePeriodOption& option :
       history::ComputeTimePeriodOptions(clock_->Now())) {
    auto option_mojom = history::mojom::TimePeriodOption::New();
    option_mojom->id =
        static_cast<history::mojom::TimePeriodOptionId>(option.id);
    option_mojom->label = base::UTF16ToUTF8(option.label);
    if (!option.begin_time.is_null()) {
      option_mojom->begin_time = option.begin_time;
    }
    if (!option.end_time.is_null()) {
      option_mojom->end_time = option.end_time;
    }
    options_mojom.push_back(std::move(option_mojom));
  }
  std::move(callback).Run(std::move(options_mojom));
}

// Shuttle: no sync, so there are never synced devices to filter by.
void BrowsingHistoryHandler::GetSyncedDevicesForFiltering(
    GetSyncedDevicesForFilteringCallback callback) {
  std::move(callback).Run(std::vector<history::mojom::DevicePtr>());
}
