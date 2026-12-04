// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// Shuttle: voice isolation stub (TFLite removed); see the header.

#include "services/audio/voice_isolation_handler.h"

#include "base/notreached.h"

namespace audio {

VoiceIsolationHandler::VoiceIsolationHandler() = default;
VoiceIsolationHandler::~VoiceIsolationHandler() = default;

// static
std::unique_ptr<VoiceIsolationHandler> VoiceIsolationHandler::MaybeCreate(
    MlModelManager& ml_model_manager,
    const media::AudioParameters& output_params,
    DeliverProcessedAudioCallback deliver_processed_audio_callback,
    ErrorCallback error_callback,
    LogCallback log_callback,
    media::AudioDebugRecordingManager* debug_recording_manager) {
  return nullptr;
}

void VoiceIsolationHandler::ProcessCapturedAudio(
    const media::AudioBus& audio_source,
    base::TimeTicks audio_capture_time,
    const media::AudioGlitchInfo& audio_glitch_info) {
  NOTREACHED();
}

void VoiceIsolationHandler::SetVoiceIsolation(bool enabled) {
  NOTREACHED();
}

void VoiceIsolationHandler::StartProcessing() {
  NOTREACHED();
}

void VoiceIsolationHandler::StopProcessing() {
  NOTREACHED();
}

bool VoiceIsolationHandler::HasProcessingThread() const {
  NOTREACHED();
}

}  // namespace audio
