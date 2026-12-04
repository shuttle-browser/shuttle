// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef MEDIA_WEBRTC_ML_MODEL_HANDLE_H_
#define MEDIA_WEBRTC_ML_MODEL_HANDLE_H_

#include "base/component_export.h"
#include "base/memory/ref_counted.h"

namespace media {

// Shuttle: TFLite is removed, so there is no model to hand out. The type stays
// so the audio processing APIs keep their shape; callers always pass nullptr
// and the neural residual echo estimator is never created (plain AEC3).
class COMPONENT_EXPORT(MEDIA_WEBRTC) MlModelHandle
    : public base::RefCountedThreadSafe<MlModelHandle> {
 protected:
  friend class base::RefCountedThreadSafe<MlModelHandle>;
  virtual ~MlModelHandle() = default;
};

}  // namespace media

#endif  // MEDIA_WEBRTC_ML_MODEL_HANDLE_H_
