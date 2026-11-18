#pragma once

#include "SampleMetadata.h"
#include "storage/ProjectStore.h"

namespace ayotbi::desktop {

struct SamplePreviewTransform {
    std::optional<double> sourceBpm;
    double projectBpm = 120.0;
    int transpose = 0;

    [[nodiscard]] bool active() const { return sourceBpm || transpose != 0; }
};

[[nodiscard]] SamplePreviewTransform samplePreviewTransform(const SampleMetadata&, const project::Project&, double position);
[[nodiscard]] storage::StoreResult<std::shared_ptr<juce::TemporaryFile>> prepareSamplePreview(
    const juce::File&, const SamplePreviewTransform&, const std::function<bool()>& cancelled);

}
