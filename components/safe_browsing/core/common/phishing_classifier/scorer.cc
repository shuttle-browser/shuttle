// Copyright 2011 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/safe_browsing/core/common/phishing_classifier/scorer.h"

#include <math.h>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "base/containers/span.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/memory/read_only_shared_memory_region.h"
#include "base/memory/shared_memory_mapping.h"
#include "base/metrics/histogram_functions.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_view_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "base/trace_event/trace_event.h"
#include "build/build_config.h"
#include "components/safe_browsing/core/common/features.h"
#include "components/safe_browsing/core/common/phishing_classifier/features.h"
#include "components/safe_browsing/core/common/proto/client_model.pb.h"
#include "components/safe_browsing/core/common/proto/csd.pb.h"
#include "components/safe_browsing/core/common/visual_utils.h"
#include "crypto/sha2.h"
#include "skia/ext/image_operations.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "third_party/skia/include/core/SkColorSpace.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image.h"

namespace safe_browsing {

namespace {

void RecordScorerCreationStatus(ScorerCreationStatus status) {
  base::UmaHistogramExactLinear(
      "SBClientPhishing.FlatBufferScorer.CreationStatus", status,
      SCORER_STATUS_MAX);
}

SkBitmap ResizeImageForModel(const gfx::Image& image,
                             int width,
                             int height,
                             [[maybe_unused]] bool image_embedding = false) {
  if (image.IsEmpty() || width <= 0 || height <= 0) {
    return SkBitmap();
  }
#if BUILDFLAG(IS_IOS)
  // On iOS, we must resize via CoreGraphics to avoid contiguous memory OOMs
  // that occur when extracting full-resolution SkBitmaps.
  //
  // `gfx::ResizedImage(...).AsBitmap()` is deliberately not used here:
  // `AsBitmap()` upsamples by the maximum supported resource scale factor
  // (e.g. 3x), which would allocate a 9x-area intermediate and then require a
  // second `skia::ImageOperations::Resize()` pass back down to
  // (`width`, `height`) on the calling (UI) thread. Neither pass adds detail,
  // since the CoreGraphics resize already produced the exact target
  // dimensions.
  //
  // As a result `kConditionalImageResize` has no effect on iOS: the skia
  // interpolation-quality choice below only ever applied to that redundant
  // second pass.
  return visual_utils::GetResizedImageAsSkBitmap(image,
                                                 gfx::Size(width, height));
#else
  // On other platforms, we can safely extract the SkBitmap and resize it using
  // Skia, which allows us to respect the `kConditionalImageResize`
  // interpolation quality feature flag.
  SkBitmap bitmap = image.AsBitmap();
  if (bitmap.drawsNothing()) {
    return bitmap;
  }
  return skia::ImageOperations::Resize(
      bitmap,
      image_embedding && base::FeatureList::IsEnabled(kConditionalImageResize)
          ? skia::ImageOperations::RESIZE_BEST
          : skia::ImageOperations::RESIZE_GOOD,
      width, height);
#endif
}

}  // namespace

// Shuttle: TFLite is removed, so the visual classification and image
// embedding models can't run; callers get empty results (as for an invalid
// model). The flatbuffer phishing scorer is unaffected.
void Scorer::ApplyVisualTfLiteModelHelper(
    const SkBitmap& bitmap,
    int input_width,
    int input_height,
    std::string model_data,
    scoped_refptr<base::SequencedTaskRunner> callback_task_runner,
    base::OnceCallback<void(std::vector<double>)> callback) {
  callback_task_runner->PostTask(
      FROM_HERE, base::BindOnce(std::move(callback), std::vector<double>()));
}

void Scorer::ApplyImageEmbeddingTfLiteModelHelper(
    const SkBitmap& bitmap,
    int input_width,
    int input_height,
    std::string model_data,
    scoped_refptr<base::SequencedTaskRunner> callback_task_runner,
    base::OnceCallback<void(ImageFeatureEmbedding)> callback) {
  callback_task_runner->PostTask(
      FROM_HERE, base::BindOnce(std::move(callback), ImageFeatureEmbedding()));
}

Scorer::Scorer() {
  DETACH_FROM_SEQUENCE(sequence_checker_);
}
Scorer::~Scorer() = default;

#if !BUILDFLAG(IS_IOS)
// static
ScorerStorage* ScorerStorage::GetInstance() {
  static base::NoDestructor<ScorerStorage> instance;
  return instance.get();
}

ScorerStorage::ScorerStorage() = default;
ScorerStorage::~ScorerStorage() = default;
#endif

/* static */
std::unique_ptr<Scorer> Scorer::Create(base::ReadOnlySharedMemoryRegion region,
                                       base::File visual_tflite_model) {
  std::unique_ptr<Scorer> scorer(new Scorer());

  if (!region.IsValid()) {
    RecordScorerCreationStatus(SCORER_FAIL_FLATBUFFER_INVALID_REGION);
    return nullptr;
  }

  base::ReadOnlySharedMemoryMapping mapping = region.Map();
  if (!mapping.IsValid()) {
    RecordScorerCreationStatus(SCORER_FAIL_FLATBUFFER_INVALID_MAPPING);
    return nullptr;
  }

  const auto model_bytes = base::span(mapping);
  flatbuffers::Verifier verifier(model_bytes.data(), model_bytes.size());
  if (!flat::VerifyClientSideModelBuffer(verifier)) {
    RecordScorerCreationStatus(SCORER_FAIL_FLATBUFFER_FAILED_VERIFY);
    return nullptr;
  }
  scorer->flatbuffer_model_ = flat::GetClientSideModel(model_bytes.data());
  if (!scorer->flatbuffer_model_ ||
      !scorer->flatbuffer_model_->tflite_metadata()) {
    RecordScorerCreationStatus(SCORER_FAIL_MODEL_MISSING_FIELDS);
    return nullptr;
  }

  // Only do this part if the visual model file exists
  if (visual_tflite_model.IsValid()) {
    if (!scorer->visual_tflite_model_.Initialize(
            std::move(visual_tflite_model))) {
      RecordScorerCreationStatus(SCORER_FAIL_MAP_VISUAL_TFLITE_MODEL);
      return nullptr;
    } else {
      if (!scorer->flatbuffer_model_->tflite_metadata()->thresholds()) {
        RecordScorerCreationStatus(SCORER_FAIL_MODEL_MISSING_FIELDS);
        return nullptr;
      }
      for (const flat::TfLiteModelMetadata_::Threshold* flat_threshold :
           *(scorer->flatbuffer_model_->tflite_metadata()->thresholds())) {
        if (!flat_threshold || !flat_threshold->label()) {
          RecordScorerCreationStatus(SCORER_FAIL_MODEL_MISSING_FIELDS);
          return nullptr;
        }
        // While the threshold comparison is done on the browser side, threshold
        // fields are added so that the verdict score results size check with
        // threshold size can be done
        TfLiteModelMetadata::Threshold* threshold = scorer->thresholds_.Add();
        threshold->set_label(flat_threshold->label()->str());
      }
    }
  }

  RecordScorerCreationStatus(SCORER_SUCCESS);
  scorer->flatbuffer_mapping_ = std::move(mapping);
  scorer->SetClassificationDimensions(
      scorer->flatbuffer_model_->tflite_metadata()->input_width(),
      scorer->flatbuffer_model_->tflite_metadata()->input_height());

  return scorer;
}

std::unique_ptr<Scorer> Scorer::CreateScorerWithImageEmbeddingModel(
    base::ReadOnlySharedMemoryRegion region,
    base::File visual_tflite_model,
    base::File image_embedding_model) {
  std::unique_ptr<Scorer> scorer =
      Create(std::move(region), std::move(visual_tflite_model));

  if (!scorer) {
    return nullptr;
  }

  if (image_embedding_model.IsValid()) {
    if (!scorer->image_embedding_model_.Initialize(
            std::move(image_embedding_model))) {
      RecordScorerCreationStatus(
          SCORER_FAIL_FLATBUFFER_INVALID_IMAGE_EMBEDDING_TFLITE_MODEL);
      return nullptr;
    } else {
      if (!scorer->flatbuffer_model_->img_embedding_metadata()) {
        RecordScorerCreationStatus(SCORER_FAIL_MODEL_MISSING_FIELDS);
        return nullptr;
      }
      scorer->SetImageEmbeddingDimensions(
          scorer->flatbuffer_model_->img_embedding_metadata()->input_width(),
          scorer->flatbuffer_model_->img_embedding_metadata()->input_height());
    }
  }

  return scorer;
}

std::unique_ptr<Scorer> Scorer::Create(int classification_input_width,
                                       int classification_input_height,
                                       base::File tflite_visual_model) {
  std::unique_ptr<Scorer> scorer = std::make_unique<Scorer>();

  if (tflite_visual_model.IsValid()) {
    if (!scorer->visual_tflite_model_.Initialize(
            std::move(tflite_visual_model))) {
      RecordScorerCreationStatus(SCORER_FAIL_MAP_VISUAL_TFLITE_MODEL);
      return nullptr;
    }
  }

  // TODO(crbug.com/475518063): Add unit tests that test these dimensions are
  // checked in the scorer object.
  scorer->SetClassificationDimensions(classification_input_width,
                                      classification_input_height);

  return scorer;
}

std::unique_ptr<Scorer> Scorer::CreateScorerWithImageEmbeddingModel(
    int classification_input_width,
    int classification_input_height,
    base::File tflite_visual_model,
    int image_embedding_input_width,
    int image_embedding_input_height,
    base::File image_embedding_model) {
  std::unique_ptr<Scorer> scorer = std::make_unique<Scorer>();

  if (tflite_visual_model.IsValid()) {
    if (!scorer->visual_tflite_model_.Initialize(
            std::move(tflite_visual_model))) {
      RecordScorerCreationStatus(SCORER_FAIL_MAP_VISUAL_TFLITE_MODEL);
      return nullptr;
    }
  }

  if (image_embedding_model.IsValid()) {
    if (!scorer->image_embedding_model_.Initialize(
            std::move(image_embedding_model))) {
      RecordScorerCreationStatus(
          SCORER_FAIL_FLATBUFFER_INVALID_IMAGE_EMBEDDING_TFLITE_MODEL);
      return nullptr;
    }
  }

  scorer->SetClassificationDimensions(classification_input_width,
                                      classification_input_height);
  scorer->SetImageEmbeddingDimensions(image_embedding_input_width,
                                      image_embedding_input_height);

  return scorer;
}

void Scorer::AttachImageEmbeddingModel(base::File image_embedding_model) {
  if (image_embedding_model.IsValid()) {
    if (!image_embedding_model_.Initialize(std::move(image_embedding_model))) {
      RecordScorerCreationStatus(
          SCORER_FAIL_FLATBUFFER_INVALID_IMAGE_EMBEDDING_TFLITE_MODEL);
      return;
    }
  }

  if (!flatbuffer_model_ || !flatbuffer_model_->img_embedding_metadata()) {
    return;
  }

  SetImageEmbeddingDimensions(
      flatbuffer_model_->img_embedding_metadata()->input_width(),
      flatbuffer_model_->img_embedding_metadata()->input_height());
}

void Scorer::AttachImageEmbeddingModel(int image_embedding_input_width,
                                       int image_embedding_input_height,
                                       base::File image_embedding_model) {
  if (image_embedding_model.IsValid()) {
    if (!image_embedding_model_.Initialize(std::move(image_embedding_model))) {
      RecordScorerCreationStatus(
          SCORER_FAIL_FLATBUFFER_INVALID_IMAGE_EMBEDDING_TFLITE_MODEL);
      return;
    }
  }

  SetImageEmbeddingDimensions(image_embedding_input_width,
                              image_embedding_input_height);
}

void Scorer::ApplyVisualTfLiteModel(
    const gfx::Image& image,
    base::OnceCallback<void(std::vector<double>)> callback) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (visual_tflite_model_.IsValid()) {
    SkBitmap model_bitmap = ResizeImageForModel(
        image, classification_input_width_, classification_input_height_);

    base::ThreadPool::PostTask(
        FROM_HERE,
        {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
         base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
        base::BindOnce(
            &Scorer::ApplyVisualTfLiteModelHelper, std::move(model_bitmap),
            classification_input_width_, classification_input_height_,
            std::string(base::as_string_view(visual_tflite_model_.bytes())),
            base::SequencedTaskRunner::GetCurrentDefault(),
            std::move(callback)));
  } else {
    std::move(callback).Run(std::vector<double>());
  }
}

void Scorer::ApplyVisualTfLiteModelImageEmbedding(
    const gfx::Image& image,
    base::OnceCallback<void(ImageFeatureEmbedding)> callback) const {
  DCHECK_CALLED_ON_VALID_SEQUENCE(sequence_checker_);
  if (image_embedding_model_.IsValid()) {
    SkBitmap embedder_bitmap = ResizeImageForModel(
        image, image_embedding_input_width_, image_embedding_input_height_,
        /*image_embedding=*/true);

    base::Time start_post_task_time = base::Time::Now();
    base::ThreadPool::PostTask(
        FROM_HERE,
        {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
         base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
        base::BindOnce(
            &Scorer::ApplyImageEmbeddingTfLiteModelHelper,
            std::move(embedder_bitmap), image_embedding_input_width_,
            image_embedding_input_height_,
            std::string(base::as_string_view(image_embedding_model_.bytes())),
            base::SequencedTaskRunner::GetCurrentDefault(),
            std::move(callback)));
    base::UmaHistogramTimes(
        "SBClientPhishing.ImageEmbeddingModelLoadTime.FlatbufferScorer",
        base::Time::Now() - start_post_task_time);
  } else {
    std::move(callback).Run(ImageFeatureEmbedding());
  }
}

bool Scorer::HasVisualTfLiteModel() const {
  return flatbuffer_model_ != nullptr;
}

int Scorer::tflite_model_version() const {
  return flatbuffer_model_ ? flatbuffer_model_->tflite_metadata()->version()
                           : 0;
}
const google::protobuf::RepeatedPtrField<TfLiteModelMetadata::Threshold>&
Scorer::tflite_thresholds() const {
  return thresholds_;
}

void Scorer::SetClassificationDimensions(int classification_input_width,
                                         int classification_input_height) {
  classification_input_width_ = classification_input_width;
  classification_input_height_ = classification_input_height;
}

void Scorer::SetImageEmbeddingDimensions(int image_embedding_input_width,
                                         int image_embedding_input_height) {
  image_embedding_input_width_ = image_embedding_input_width;
  image_embedding_input_height_ = image_embedding_input_height;
}

int Scorer::image_embedding_tflite_model_version() const {
  return (flatbuffer_model_ && flatbuffer_model_->img_embedding_metadata())
             ? flatbuffer_model_->img_embedding_metadata()->version()
             : 0;
}

#if !BUILDFLAG(IS_IOS)
void ScorerStorage::SetScorer(std::unique_ptr<Scorer> scorer) {
  if (scorer_) {
    // The Scorer contains a TensorFlow Lite model. Destroying it can take a
    // non-trivial amount of time and may involve blocking I/O operations (like
    // unmapping memory-mapped files). To avoid blocking the main thread and
    // causing UI jank, we post the destruction of the old scorer to a
    // background task.
    base::ThreadPool::PostTask(
        FROM_HERE,
        {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
         base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
        base::DoNothingWithBoundArgs(std::move(scorer_)));
  }
  scorer_ = std::move(scorer);
  for (Observer& obs : observers_) {
    obs.OnScorerChanged();
  }
}

void ScorerStorage::ClearScorer() {
  SetScorer(nullptr);
}

Scorer* ScorerStorage::GetScorer() const {
  return scorer_.get();
}

void ScorerStorage::AddObserver(ScorerStorage::Observer* observer) {
  observers_.AddObserver(observer);
}

void ScorerStorage::RemoveObserver(ScorerStorage::Observer* observer) {
  observers_.RemoveObserver(observer);
}
#endif  // !BUILDFLAG(IS_IOS)

}  // namespace safe_browsing
