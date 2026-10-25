#pragma once
#include <juce_core/juce_core.h>

namespace ayotbi {
inline bool isValidPluginStateEncoding(const juce::var &value) {
  if (!value.isString())
    return false;
  const auto encoded = value.toString();
  const auto separator = encoded.indexOfChar('.');
  if (separator <= 0 || separator > 7)
    return false;
  const auto prefix = encoded.substring(0, separator);
  if (!prefix.containsOnly("0123456789") || (prefix.length() > 1 && prefix.startsWithChar('0')))
    return false;
  const auto bytes = prefix.getIntValue();
  if (bytes > 4 * 1024 * 1024 ||
      encoded.length() != separator + 1 + ((bytes * 8 + 5) / 6))
    return false;
  juce::MemoryBlock decoded;
  return decoded.fromBase64Encoding(encoded) && decoded.toBase64Encoding() == encoded;
}
} // namespace ayotbi
