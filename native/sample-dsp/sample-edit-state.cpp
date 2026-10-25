#include "sample-edit-state.h"
#include <cmath>

namespace ayotbi {
juce::var sampleEditsState(const SampleEdits &edits) {
  auto *value = new juce::DynamicObject();
  const std::initializer_list<std::pair<juce::String, juce::var>> fields{{"startFrame", edits.startFrame}, {"endFrame", edits.endFrame},
                 {"gain", edits.gain}, {"reversed", edits.reversed},
                 {"pitchSemitones", edits.pitchSemitones}, {"timeStretch", edits.timeStretch},
                 {"fadeInFrames", edits.fadeInFrames}, {"fadeOutFrames", edits.fadeOutFrames}};
  for (const auto &[key, field] : fields) value->setProperty(key, field);
  return juce::var(value);
}
bool readSampleEdits(const juce::var &value, SampleEdits &edits) {
  auto *object = value.getDynamicObject();
  if (!object || object->getProperties().size() != 8)
    return false;
  for (const auto *name : {"startFrame", "endFrame", "gain", "pitchSemitones", "timeStretch",
                           "fadeInFrames", "fadeOutFrames"}) {
    const auto number = value[name];
    if ((!number.isInt() && !number.isInt64() && !number.isDouble()) ||
        !std::isfinite(static_cast<double>(number)))
      return false;
  }
  if (!value["reversed"].isBool())
    return false;
  for (const auto *name : {"startFrame", "endFrame", "fadeInFrames", "fadeOutFrames"}) {
    const auto number = static_cast<double>(value[name]);
    if (number < 0 || number > 48000 * 240 || std::floor(number) != number)
      return false;
  }
  edits = {static_cast<int>(value["startFrame"]), static_cast<int>(value["endFrame"]),
           static_cast<double>(value["gain"]), static_cast<bool>(value["reversed"]),
           static_cast<double>(value["pitchSemitones"]), static_cast<double>(value["timeStretch"]),
           static_cast<int>(value["fadeInFrames"]), static_cast<int>(value["fadeOutFrames"])};
  return validateSampleEdits(edits, 48000 * 120).empty();
}

} // namespace ayotbi
