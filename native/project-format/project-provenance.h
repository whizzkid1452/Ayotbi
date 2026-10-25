#pragma once
#include <cmath>
#include <juce_core/juce_core.h>
#include <set>
namespace ayotbi {
inline bool validProjectProvenance(const juce::var &v) {
  auto keys = [](const juce::var &a, std::initializer_list<const char *> k) {
    auto *o = a.getDynamicObject();
    if (!o || o->getProperties().size() != static_cast<int>(k.size()))
      return false;
    for (auto *n : k)
      if (!o->hasProperty(n))
        return false;
    return true;
  };
  auto identifier = [](const juce::var &a) {
    auto s = a.toString();
    return a.isString() && s.isNotEmpty() && s.length() <= 128 &&
           s.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") &&
           juce::CharacterFunctions::isLetterOrDigit(s[0]);
  };
  auto integer = [](const juce::var &a, double max) {
    auto d = static_cast<double>(a);
    return (a.isInt() || a.isInt64() || a.isDouble()) && std::isfinite(d) && d >= 0 && d <= max &&
           std::floor(d) == d;
  };
  auto hash = [](const juce::var &a) {
    return a.isString() && a.toString().length() == 64 &&
           a.toString().containsOnly("0123456789abcdef");
  };
  if (!keys(v, {"candidateRecipes", "historyOrigins"}) || !v["candidateRecipes"].isArray() ||
      v["candidateRecipes"].size() > 4096 || !v["historyOrigins"].isArray() ||
      v["historyOrigins"].size() > 128)
    return false;
  std::set<juce::String> seen;
  for (auto &a : *v["candidateRecipes"].getArray()) {
    auto r = a["recipe"];
    auto c = a["candidateId"].toString();
    if (!keys(a, {"commandId", "candidateId", "recipe"}) || !identifier(a["commandId"]) ||
        !seen.insert(a["commandId"].toString()).second || (c != "a" && c != "b" && c != "c") ||
        !keys(r, {"recipeVersion", "seed", "padIndex", "startBar", "barCount", "projectId",
                  "baselineRevision"}) ||
        !integer(r["recipeVersion"], 1) || static_cast<int>(r["recipeVersion"]) != 1 ||
        !integer(r["seed"], 4294967295.0) || !integer(r["padIndex"], 15) ||
        !integer(r["startBar"], 7) || !integer(r["barCount"], 8) ||
        static_cast<int>(r["barCount"]) < 1 ||
        static_cast<int>(r["barCount"]) + static_cast<int>(r["startBar"]) > 8 ||
        !identifier(r["projectId"]) || !integer(r["baselineRevision"], 9007199254740991.0))
      return false;
  }
  seen.clear();
  for (auto &a : *v["historyOrigins"].getArray())
    if (!keys(a, {"commandId", "origin", "before", "after"}) || !identifier(a["commandId"]) ||
        !seen.insert(a["commandId"].toString()).second || !hash(a["before"]) || !hash(a["after"]) ||
        (a["origin"].toString() != "recorded" && a["origin"].toString() != "migration-surrogate"))
      return false;
  return true;
}
inline juce::var emptyProjectProvenance() {
  auto *o = new juce::DynamicObject();
  o->setProperty("candidateRecipes", juce::Array<juce::var>());
  o->setProperty("historyOrigins", juce::Array<juce::var>());
  return juce::var(o);
}
} // namespace ayotbi
