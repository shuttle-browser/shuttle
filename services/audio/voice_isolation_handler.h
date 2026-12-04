// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SERVICES_AUDIO_VOICE_ISOLATION_HANDLER_H_
#define SERVICES_AUDIO_VOICE_ISOLATION_HANDLER_H_

#include <memory>
#include <string_view>

#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/time/time.h"

namespace media {
class AudioBus;
class AudioDebugRecordingManager;
class AudioParameters;
struct AudioGlitchInfo;
}  // namespace media

namespace audio {

class MlModelManager;

// Shuttle: TFLite is removed (media/webrtc/voice_isolation with it), so voice
// isolation never runs: MaybeCreate() always returns nullptr and no instance
// exists. The class keeps the interface its callers (InputController,
// AudioProcessorHandler) use.
class VoiceIsolationHandler {
 public:
  using DeliverProcessedAudioCallback = base::RepeatingCallback<void(
      const media::AudioBus& audio_bus,
      base::TimeTicks audio_capture_time,
      const media::AudioGlitchInfo& audio_glitch_info)>;
  using ErrorCallback = base::OnceClosure;
  using LogCallback = base::RepeatingCallback<void(std::string_view)>;

  VoiceIsolationHandler(const VoiceIsolationHandler&) = delete;
  VoiceIsolationHandler& operator=(const VoiceIsolationHandler&) = delete;

  ~VoiceIsolationHandler();

  // Always nullptr: no voice isolation model is ever available.
  static std::unique_ptr<VoiceIsolationHandler> MaybeCreate(
      MlModelManager& ml_model_manager,
      const media::AudioParameters& output_params,
      DeliverProcessedAudioCallback deliver_processed_audio_callback,
      ErrorCallback error_callback,
      LogCallback log_callback = base::DoNothing(),
      media::AudioDebugRecordingManager* debug_recording_manager = nullptr);

  void ProcessCapturedAudio(const media::AudioBus& audio_source,
                            base::TimeTicks audio_capture_time,
                            const media::AudioGlitchInfo& audio_glitch_info);
  void SetVoiceIsolation(bool enabled);
  void StartProcessing();
  void StopProcessing();
  bool HasProcessingThread() const;

 private:
  VoiceIsolationHandler();
};

}  // namespace audio

#endif  // SERVICES_AUDIO_VOICE_ISOLATION_HANDLER_H_
