// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/metrics/debug/metrics_internals_handler_base.h"

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/values.h"
#include "components/metrics/debug/metrics_internals_utils.h"
#include "components/metrics/metrics_service.h"
#include "components/ukm/ukm_service.h"
#include "third_party/abseil-cpp/absl/time/time.h"

namespace metrics {

MetricsInternalsHandlerBase::MetricsInternalsHandlerBase(
    Delegate* delegate,
    MetricsService* metrics_service,
    ukm::UkmService* ukm_service,
    metrics_services_manager::MetricsServicesManager* metrics_services_manager)
    : delegate_(delegate),
      metrics_service_(metrics_service),
      ukm_service_(ukm_service),
      metrics_services_manager_(metrics_services_manager) {
  if (metrics_service_) {
    if (!ShouldUseMetricsServiceObserver()) {
      uma_log_observer_ = std::make_unique<MetricsServiceObserver>(
          MetricsServiceObserver::MetricsServiceType::UMA);
      metrics_service_->AddLogsObserver(uma_log_observer_.get());
    }
  }
  if (ukm_service_) {
    if (!ShouldUseUkmServiceObserver()) {
      ukm_log_observer_ = std::make_unique<MetricsServiceObserver>(
          MetricsServiceObserver::MetricsServiceType::UKM);
      ukm_service_->AddLogsObserver(ukm_log_observer_.get());
    }
  }
}

MetricsInternalsHandlerBase::~MetricsInternalsHandlerBase() {
  StopObserving();
  if (uma_log_observer_ && metrics_service_) {
    metrics_service_->RemoveLogsObserver(uma_log_observer_.get());
  }
  if (ukm_log_observer_ && ukm_service_) {
    ukm_service_->RemoveLogsObserver(ukm_log_observer_.get());
  }
}

void MetricsInternalsHandlerBase::StartObserving() {
  if (metrics_service_ && !uma_log_notified_subscription_) {
    uma_log_notified_subscription_ =
        GetUmaObserver()->AddNotifiedCallback(base::BindRepeating(
            &MetricsInternalsHandlerBase::OnUmaLogCreatedOrEvent,
            weak_ptr_factory_.GetWeakPtr()));
  }
  if (ukm_service_ && !ukm_log_notified_subscription_) {
    ukm_log_notified_subscription_ =
        GetUkmObserver()->AddNotifiedCallback(base::BindRepeating(
            &MetricsInternalsHandlerBase::OnUkmLogCreatedOrEvent,
            weak_ptr_factory_.GetWeakPtr()));
  }
}

void MetricsInternalsHandlerBase::StopObserving() {
  uma_log_notified_subscription_ = base::CallbackListSubscription();
  ukm_log_notified_subscription_ = base::CallbackListSubscription();
}

bool MetricsInternalsHandlerBase::ShouldUseMetricsServiceObserver() {
  return metrics_service_ && metrics_service_->logs_event_observer() != nullptr;
}

bool MetricsInternalsHandlerBase::ShouldUseUkmServiceObserver() {
  return ukm_service_ && ukm_service_->logs_event_observer() != nullptr;
}

MetricsServiceObserver* MetricsInternalsHandlerBase::GetUmaObserver() {
  return ShouldUseMetricsServiceObserver()
             ? metrics_service_->logs_event_observer()
             : uma_log_observer_.get();
}

MetricsServiceObserver* MetricsInternalsHandlerBase::GetUkmObserver() {
  return ShouldUseUkmServiceObserver() ? ukm_service_->logs_event_observer()
                                       : ukm_log_observer_.get();
}

void MetricsInternalsHandlerBase::HandleFetchVariationsSummary(
    const base::Value& callback_id) {
  delegate_->ResolvePageCallback(
      callback_id, GetVariationsSummary(metrics_services_manager_));
}

void MetricsInternalsHandlerBase::HandleFetchStoredSeedInfo(
    variations::VariationsSeedStore::SeedType seed_type,
    const base::Value& callback_id) {
  base::OnceCallback<void(base::ValueView)> resolve_js_callback =
      base::BindOnce(&MetricsInternalsHandlerBase::ResolveJsCallbackHelper,
                     weak_ptr_factory_.GetWeakPtr(), callback_id.Clone());
  GetStoredSeedInfo(std::move(resolve_js_callback), metrics_services_manager_,
                    seed_type);
}

void MetricsInternalsHandlerBase::ResolveJsCallbackHelper(
    base::Value callback_id,
    base::ValueView result) {
  delegate_->ResolvePageCallback(callback_id, result);
}

void MetricsInternalsHandlerBase::HandleFetchUmaSummary(
    const base::Value& callback_id) {
  delegate_->ResolvePageCallback(callback_id, GetUmaSummary(metrics_service_));
}

void MetricsInternalsHandlerBase::HandleFetchUmaLogsData(
    const base::Value& callback_id,
    bool include_log_proto_data) {
  std::string logs_json;
  auto* observer = GetUmaObserver();
  if (observer) {
    bool result =
        observer->ExportLogsAsJson(include_log_proto_data, &logs_json);
    DCHECK(result);
  }
  delegate_->ResolvePageCallback(callback_id,
                                 base::Value(std::move(logs_json)));
}

void MetricsInternalsHandlerBase::HandleFetchUkmSummary(
    const base::Value& callback_id) {
  delegate_->ResolvePageCallback(callback_id, GetUkmSummary(ukm_service_));
}

void MetricsInternalsHandlerBase::HandleFetchUkmLogsData(
    const base::Value& callback_id,
    bool include_log_proto_data) {
  std::string logs_json;
  if (ukm_service_ && !ukm_service_->IsDebugDataAllowed()) {
    MetricsServiceObserver empty_observer(
        MetricsServiceObserver::MetricsServiceType::UKM);
    bool result =
        empty_observer.ExportLogsAsJson(include_log_proto_data, &logs_json);
    DCHECK(result);
  } else if (auto* observer = GetUkmObserver()) {
    bool result =
        observer->ExportLogsAsJson(include_log_proto_data, &logs_json);
    DCHECK(result);
  }
  delegate_->ResolvePageCallback(callback_id,
                                 base::Value(std::move(logs_json)));
}

void MetricsInternalsHandlerBase::HandleFetchEncryptionPublicKey(
    const base::Value& callback_id) {
  // Shuttle: no DWA upload service, so no encryption key.
  base::DictValue result;
  delegate_->ResolvePageCallback(callback_id, base::Value(std::move(result)));
}

void MetricsInternalsHandlerBase::HandleIsUsingMetricsServiceObserver(
    const base::Value& callback_id) {
  delegate_->ResolvePageCallback(
      callback_id, base::Value(ShouldUseMetricsServiceObserver()));
}

void MetricsInternalsHandlerBase::HandleIsUsingUkmServiceObserver(
    const base::Value& callback_id) {
  delegate_->ResolvePageCallback(callback_id,
                                 base::Value(ShouldUseUkmServiceObserver()));
}

void MetricsInternalsHandlerBase::OnUmaLogCreatedOrEvent() {
  delegate_->FireWebUIListener("uma-log-created-or-event");
}

void MetricsInternalsHandlerBase::OnUkmLogCreatedOrEvent() {
  delegate_->FireWebUIListener("ukm-log-created-or-event");
}

}  // namespace metrics
