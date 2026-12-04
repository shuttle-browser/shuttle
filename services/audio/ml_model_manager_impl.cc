// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Shuttle: TFLite is removed, so the audio service never serves ML models.
// Model files from the browser are dropped and GetModel() always returns
// nullptr: no neural residual echo estimator and no voice isolation.

#include <utility>

#include "base/check.h"
#include "base/files/file.h"
#include "media/webrtc/ml_model_handle.h"
#include "services/audio/ml_model_manager.h"

namespace audio {

class MlModelManagerImpl::ServedModel {};

MlModelManagerImpl::MlModelManagerImpl() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
}

MlModelManagerImpl::~MlModelManagerImpl() {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
}

void MlModelManagerImpl::BindReceiver(
    mojo::PendingReceiver<mojom::MlModelManager> receiver) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  CHECK(!receiver_.has_value());
  receiver_.emplace(this, std::move(receiver));
}

void MlModelManagerImpl::SetModel(mojom::MlModelType model_type,
                                  base::File tflite_file) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
}

void MlModelManagerImpl::StopServingModel(mojom::MlModelType model_type) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
}

scoped_refptr<media::MlModelHandle> MlModelManagerImpl::GetModel(
    mojom::MlModelType model_type) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  return nullptr;
}

void MlModelManagerImpl::InvalidateModel(
    mojom::MlModelType model_type,
    scoped_refptr<media::MlModelHandle> failing_model) {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
}

bool MlModelManagerImpl::HasPendingTasksForTesting() const {
  return false;
}

}  // namespace audio
