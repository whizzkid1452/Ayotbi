#include "project-format.h"
#include "../assets/asset-metadata.h"
#include "../audio-engine/plugin-state-validation.h"
#include <cmath>
#include <cstdio>
#include <fcntl.h>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
namespace ayotbi {
namespace {
juce::var obj(std::initializer_list<std::pair<juce::String, juce::var>> fields) {
  auto *o = new juce::DynamicObject();
  for (auto &[k, v] : fields)
    o->setProperty(k, v);
  return juce::var(o);
}
using Error = juce::String;
bool keys(const juce::var &v, std::initializer_list<const char *> names) {
  auto *o = v.getDynamicObject();
  if (!o || o->getProperties().size() != static_cast<int>(names.size()))
    return false;
  for (auto *n : names)
    if (!o->hasProperty(n))
      return false;
  return true;
}
bool hash(const juce::String &v) {
  return v.length() == 64 && v.containsOnly("0123456789abcdef");
}
bool id(const juce::var &v) {
  auto s = v.toString();
  return v.isString() && s.isNotEmpty() && s.length() <= 128 &&
         s.containsOnly("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") &&
         juce::CharacterFunctions::isLetterOrDigit(s[0]);
}
bool number(const juce::var &v, double lo, double hi, bool whole = false) {
  if (!v.isDouble() && !v.isInt() && !v.isInt64())
    return false;
  auto n = static_cast<double>(v);
  return std::isfinite(n) && n >= lo && n <= hi && (!whole || std::floor(n) == n);
}
bool text(const juce::var &v, int max) {
  return v.isString() && v.toString().isNotEmpty() && v.toString().length() <= max;
}
juce::var canonicalValue(const juce::var &value) {
  if (const auto *fields = value.getDynamicObject()) {
    juce::StringArray names;
    for (const auto &field : fields->getProperties())
      names.add(field.name.toString());
    names.sort(false);
    auto *sorted = new juce::DynamicObject();
    for (const auto &name : names)
      sorted->setProperty(name, canonicalValue(value[juce::Identifier(name)]));
    return juce::var(sorted);
  }
  if (const auto *entries = value.getArray()) {
    juce::Array<juce::var> sorted;
    for (const auto &entry : *entries)
      sorted.add(canonicalValue(entry));
    return sorted;
  }
  return value;
}
juce::String json(const juce::var &v) {
  return juce::JSON::toString(canonicalValue(v), true);
}
juce::String digest(const juce::var &v) {
  auto s = json(v);
  return juce::SHA256(s.toRawUTF8(), s.getNumBytesAsUTF8()).toHexString();
}
juce::var ref(const juce::File &f) {
  return obj({{"sha256", juce::SHA256(f).toHexString()}, {"byteLength", f.getSize()}});
}
juce::String fingerprint(juce::var v) {
  v = v.clone();
  v.getDynamicObject()->removeProperty("locks");
  return digest(v);
}
struct Folder {
  juce::File file;
  bool keep = false;
  ~Folder() {
    if (!keep && file != juce::File())
      file.deleteRecursively();
  }
};
bool sync(const juce::File &file) {
  const auto descriptor = ::open(file.getFullPathName().toRawUTF8(), O_RDONLY);
  if (descriptor < 0)
    return false;
  const bool saved = ::fsync(descriptor) == 0;
  ::close(descriptor);
  return saved;
}
bool save(const juce::File &file, const juce::var &v, Error &error) {
  const auto s = json(v);
  if (s.getNumBytesAsUTF8() > 64 * 1024 * 1024 || !file.replaceWithText(s)) {
    error = "Cannot save project metadata";
    return false;
  }
  chmod(file.getFullPathName().toRawUTF8(), 0600);
  if (!sync(file)) {
    error = "Cannot flush project metadata";
    return false;
  }
  return true;
}
struct Content {
  juce::File root;
  std::set<juce::String> used;
  Error error;
  std::set<juce::String> verifiedWavs;
  juce::var put(const juce::MemoryBlock &bytes) {
    if (bytes.getSize() == 0 || bytes.getSize() > 64 * 1024 * 1024) {
      error = "Blob size is invalid";
      return {};
    }
    auto h = juce::SHA256(bytes).toHexString();
    auto f = root.getChildFile("blobs/" + h);
    if (!f.existsAsFile() && !f.replaceWithData(bytes.getData(), bytes.getSize())) {
      error = "Cannot save blob";
      return {};
    }
    chmod(f.getFullPathName().toRawUTF8(), 0600);
    used.insert(h);
    return ref(f);
  }
  juce::var putJson(const juce::var &v) {
    auto s = json(v);
    return put(juce::MemoryBlock(s.toRawUTF8(), s.getNumBytesAsUTF8()));
  }
  juce::File get(const juce::var &r, juce::int64 maximum = 64 * 1024 * 1024) {
    const auto h = r["sha256"].toString();
    auto f = root.getChildFile("blobs/" + (hash(h) ? h : "invalid"));
    if (!keys(r, {"sha256", "byteLength"}) || !r["sha256"].isString() || !hash(h) ||
        !number(r["byteLength"], 1, static_cast<double>(maximum), true) || !f.existsAsFile() ||
        f.isSymbolicLink() || f.getSize() != static_cast<juce::int64>(r["byteLength"]) ||
        (!used.contains(h) && juce::SHA256(f).toHexString() != h)) {
      error = "Blob reference, length or checksum differs";
      return {};
    }
    used.insert(h);
    return f;
  }
};
juce::var normalizedNative(const juce::var &engine, const juce::String &sampleId) {
  auto v = engine.clone();
  v.getDynamicObject()->removeProperty("samplePath");
  v.getDynamicObject()->setProperty("sampleAssetId", sampleId);
  return v;
}
juce::var recipes(const juce::var &native) {
  juce::Array<juce::var> result;
  std::set<juce::String> seen;
  if (auto *a = native["projectProvenance"]["candidateRecipes"].getArray())
    for (auto &v : *a) {
      result.add(v);
      seen.insert(v["commandId"].toString());
    }
  if (auto *a = native["commands"].getArray())
    for (auto &v : *a) {
      const auto command = juce::JSON::parse(v["body"].toString());
      const auto op = command["operation"];
      if (op["type"].toString() == "branch.select" &&
          v["result"]["status"].toString() == "applied" &&
          seen.insert(command["commandId"].toString()).second)
        result.add(obj({{"commandId", command["commandId"]},
                        {"candidateId", op["candidateId"]},
                        {"recipe", op["recipe"]}}));
    }
  return result;
}
bool validRecipes(const juce::var &list) {
  if (!list.isArray() || list.size() > 4096)
    return false;
  std::set<juce::String> seen;
  for (auto &v : *list.getArray()) {
    auto r = v["recipe"];
    auto c = v["candidateId"].toString();
    if (!keys(v, {"commandId", "candidateId", "recipe"}) || !id(v["commandId"]) ||
        !seen.insert(v["commandId"].toString()).second || (c != "a" && c != "b" && c != "c") ||
        !keys(r, {"recipeVersion", "seed", "padIndex", "startBar", "barCount", "projectId",
                  "baselineRevision"}) ||
        !number(r["recipeVersion"], 1, 1, true) || !number(r["seed"], 0, 4294967295.0, true) ||
        !number(r["padIndex"], 0, 15, true) || !number(r["startBar"], 0, 7, true) ||
        !number(r["barCount"], 1, 8, true) ||
        static_cast<int>(r["startBar"]) + static_cast<int>(r["barCount"]) > 8 ||
        !id(r["projectId"]) || !number(r["baselineRevision"], 0, 9007199254740991.0, true))
      return false;
  }
  return true;
}
juce::var encodeState(const juce::var &native, const juce::var &assets, const juce::var &recipeList,
                      const juce::String &projectId, juce::int64 revision, Content &content,
                      const ProjectPluginAccess &access, std::map<juce::String, juce::var> &cache) {
  juce::Array<juce::var> plugins, tracks, pads;
  auto plugin = [&](const juce::var &p, const juce::String &slot) -> juce::var {
    auto path = p["pluginPath"].toString();
    if (path.isEmpty())
      return {};
    auto state = p["pluginState"].toString();
    if (!isValidPluginStateEncoding(state)) {
      content.error = "Invalid native plugin state";
      return {};
    }
    const auto key = path + ":" + state;
    juce::var identity;
    if (cache.contains(key))
      identity = cache[key].clone();
    else if (access.inspect) {
      identity = access.inspect(path, state, content.error);
      cache[key] = identity.clone();
    } else
      content.error = "Plugin inspector unavailable";
    if (content.error.isNotEmpty())
      return {};
    juce::MemoryBlock bytes;
    bytes.fromBase64Encoding(state);
    // Empty plugin states have a canonical one-byte envelope, to keep content refs nonempty.
    juce::MemoryBlock envelope;
    const unsigned char version = 1;
    envelope.append(&version, 1);
    envelope.append(bytes.getData(), bytes.getSize());
    auto *o = identity.getDynamicObject();
    if (!o) {
      content.error = "Plugin identity unavailable";
      return {};
    }
    o->setProperty("id", slot);
    o->setProperty("bypassed", p["bypassed"]);
    o->setProperty("state", content.put(envelope));
    plugins.add(identity);
    return slot;
  };
  auto seq = native["sequence"];
  if (seq.isVoid()) {
    for (int i = 0; i < 16; ++i) {
      juce::Array<juce::var> steps;
      for (int j = 0; j < 128; ++j)
        steps.add(0.0);
      pads.add(obj({{"assetId", ""}, {"steps", steps}, {"edits", juce::var()}}));
    }
    seq = obj({{"enabled", false},
               {"tempoBpm", 120.0},
               {"pads", pads},
               {"clips", juce::Array<juce::var>()}});
  }
  auto mixer = native["mixer"];
  for (int i = 0; i < 8; ++i) {
    auto t = mixer.isVoid() ? obj({{"gain", 1.0},
                                   {"pan", 0.0},
                                   {"muted", false},
                                   {"solo", false},
                                   {"plugin", juce::var()}})
                            : mixer["tracks"][i];
    tracks.add(obj({{"gain", t["gain"]},
                    {"pan", t["pan"]},
                    {"muted", t["muted"]},
                    {"solo", t["solo"]},
                    {"pluginInstanceId", plugin(t["plugin"], "track-" + juce::String(i))}}));
  }
  auto normalizedPads = seq["pads"].clone(), normalizedClips = seq["clips"].clone();
  for (auto *list : {normalizedPads.getArray(), normalizedClips.getArray()})
    if (list)
      for (auto &entry : *list)
        if (!entry.hasProperty("edits"))
          entry.getDynamicObject()->setProperty("edits", juce::var());
  auto preview =
      native["sampleAssetId"].toString().isEmpty()
          ? juce::var()
          : obj({{"assetId", native["sampleAssetId"]}, {"edits", native["sampleEdits"]}});
  auto state = obj({{"mode", static_cast<bool>(seq["enabled"]) ? "pattern" : "preview"},
                    {"preview", preview},
                    {"tempoBpm", seq["tempoBpm"]},
                    {"pads", normalizedPads},
                    {"clips", normalizedClips},
                    {"tracks", tracks},
                    {"masterPluginInstanceId", plugin(native, "master")},
                    {"masterBypassed", native["bypassed"]},
                    {"outputGain", native["outputGain"]},
                    {"locks", native.hasProperty("locks") ? native["locks"]
                                                          : juce::var(juce::Array<juce::var>())}});
  return obj({{"format", "ayotbi.project"},
              {"schemaVersion", 2},
              {"id", projectId},
              {"revision", revision},
              {"sampleRate", 48000},
              {"timeSignature", "4/4"},
              {"ticksPerBeat", 960},
              {"lengthBars", 8},
              {"assets", assets},
              {"plugins", plugins},
              {"state", state},
              {"candidateRecipes", recipeList}});
}
bool validIdentity(const juce::var &p) {
  if (!keys(p, {"id", "format", "identifierKind", "pluginId", "name", "vendor", "version",
                "architecture", "bypassed", "state", "parameters"}) ||
      !id(p["id"]) || p["format"].toString() != "vst3" ||
      p["identifierKind"].toString() != "juce-vst3-uniqueId" || !text(p["pluginId"], 8) ||
      !p["pluginId"].toString().containsOnly("0123456789abcdef") || !text(p["name"], 256) ||
      !text(p["vendor"], 256) || !text(p["version"], 128) ||
      (p["architecture"].toString() != "arm64" && p["architecture"].toString() != "x86_64") ||
      !p["bypassed"].isBool() || !p["parameters"].isArray() || p["parameters"].size() > 65536)
    return false;
  std::set<juce::String> ids;
  for (auto &v : *p["parameters"].getArray())
    if (!keys(v, {"id", "value"}) || !text(v["id"], 256) || !number(v["value"], 0, 1) ||
        !ids.insert(v["id"].toString()).second)
      return false;
  return true;
}
juce::var decodeState(const juce::var &document, Content &content,
                      const ProjectPluginAccess &access,
                      std::map<juce::String, juce::var> &pluginCache) {
  if (!keys(document,
            {"format", "schemaVersion", "id", "revision", "sampleRate", "timeSignature",
             "ticksPerBeat", "lengthBars", "assets", "plugins", "state", "candidateRecipes"}) ||
      document["format"].toString() != "ayotbi.project" ||
      !number(document["schemaVersion"], 2, 2, true) || !id(document["id"]) ||
      !number(document["revision"], 0, 9007199254740991.0, true) ||
      !number(document["sampleRate"], 48000, 48000, true) ||
      document["timeSignature"].toString() != "4/4" ||
      !number(document["ticksPerBeat"], 960, 960, true) ||
      !number(document["lengthBars"], 8, 8, true) || !document["assets"].isArray() ||
      document["assets"].size() > 1024 || !document["plugins"].isArray() ||
      document["plugins"].size() > 4 || !validRecipes(document["candidateRecipes"])) {
    content.error = "Invalid project v2 document";
    return {};
  }
  std::map<juce::String, juce::int64> assets;
  juce::int64 totalAssets = 0;
  for (auto &a : *document["assets"].getArray()) {
    auto metadata = obj({{"sourceBpm", a["sourceBpm"]}, {"rights", a["rights"]}});
    if (!keys(a, {"id", "name", "content", "format", "sampleRate", "channels", "frameCount",
                  "sourceBpm", "rights"}) ||
        !a["id"].isString() || !hash(a["id"].toString()) || !text(a["name"], 255) ||
        a["name"].toString().containsAnyOf("/\\\r\n") || a["format"].toString() != "wav" ||
        !number(a["sampleRate"], 48000, 48000, true) || !number(a["channels"], 1, 2, true) ||
        !number(a["frameCount"], 1, 48000 * 120, true) || !validAssetMetadataValue(metadata) ||
        a["content"]["sha256"].toString() != a["id"].toString() ||
        assets.contains(a["id"].toString())) {
      content.error = "Invalid asset metadata";
      return {};
    }
    auto f = content.get(a["content"]);
    if (content.error.isNotEmpty())
      return {};
    if ((totalAssets += f.getSize()) > 512 * 1024 * 1024) {
      content.error = "Asset aggregate exceeds 512MiB";
      return {};
    }
    juce::WavAudioFormat wave;
    std::unique_ptr<juce::AudioFormatReader> reader(
        wave.createReaderFor(f.createInputStream().release(), true));
    if (!reader || reader->sampleRate != 48000 ||
        reader->numChannels != static_cast<unsigned>(static_cast<int>(a["channels"])) ||
        reader->lengthInSamples != static_cast<juce::int64>(a["frameCount"])) {
      content.error = "WAV header differs from document";
      return {};
    }
    if (content.verifiedWavs.insert(a["id"].toString()).second) {
      juce::AudioBuffer<float> decoded(2, 8192);
      for (juce::int64 frame = 0; frame < reader->lengthInSamples;
           frame += decoded.getNumSamples()) {
        auto count = static_cast<int>(
            std::min<juce::int64>(decoded.getNumSamples(), reader->lengthInSamples - frame));
        if (!reader->read(&decoded, 0, count, frame, true, true)) {
          content.error = "WAV audio is truncated";
          return {};
        }
        for (unsigned channel = 0; channel < reader->numChannels; ++channel)
          for (int sample = 0; sample < count; ++sample)
            if (!std::isfinite(decoded.getSample(static_cast<int>(channel), sample))) {
              content.error = "WAV contains non-finite audio";
              return {};
            }
      }
    }
    assets[a["id"].toString()] = reader->lengthInSamples;
  }
  std::map<juce::String, juce::var> plugins;
  for (auto &p : *document["plugins"].getArray()) {
    if (!validIdentity(p) || plugins.contains(p["id"].toString())) {
      content.error = "Invalid plugin identity";
      return {};
    }
    auto file = content.get(p["state"], 4 * 1024 * 1024 + 1);
    if (content.error.isNotEmpty())
      return {};
    juce::MemoryBlock bytes;
    file.loadFileAsData(bytes);
    if (bytes.getSize() < 1 || static_cast<const unsigned char *>(bytes.getData())[0] != 1) {
      content.error = "Invalid opaque state envelope";
      return {};
    }
    juce::MemoryBlock raw(static_cast<const char *>(bytes.getData()) + 1, bytes.getSize() - 1);
    auto encoded = raw.toBase64Encoding();
    auto identity = p.clone();
    for (auto *key : {"id", "bypassed", "state"})
      identity.getDynamicObject()->removeProperty(key);
    auto cacheKey = digest(identity) + ":" + p["state"]["sha256"].toString();
    juce::String path;
    if (pluginCache.contains(cacheKey))
      path = pluginCache[cacheKey]["pluginPath"].toString();
    else {
      if (access.resolve)
        path = access.resolve(identity, content.error);
      else
        content.error = "Plugin resolver unavailable";
      if (content.error.isNotEmpty())
        return {};
      auto actual = access.inspect ? access.inspect(path, encoded, content.error) : juce::var();
      if (content.error.isNotEmpty() || json(actual) != json(identity)) {
        content.error = "Installed plugin identity, version or parameter state differs";
        return {};
      }
      pluginCache[cacheKey] = obj({{"pluginPath", path}});
    }
    plugins[p["id"].toString()] =
        obj({{"pluginPath", path}, {"pluginState", encoded}, {"bypassed", p["bypassed"]}});
  }
  auto s = document["state"];
  if (!keys(s, {"mode", "preview", "tempoBpm", "pads", "clips", "tracks", "masterPluginInstanceId",
                "masterBypassed", "outputGain", "locks"}) ||
      (s["mode"].toString() != "preview" && s["mode"].toString() != "pattern") ||
      !s["tracks"].isArray() || s["tracks"].size() != 8) {
    content.error = "Invalid project playback state";
    return {};
  }
  std::set<juce::String> assigned;
  auto plugin = [&](const juce::var &reference) -> juce::var {
    if (reference.isVoid())
      return {};
    auto key = reference.toString();
    if (!reference.isString() || !plugins.contains(key) || !assigned.insert(key).second) {
      content.error = "Invalid plugin slot reference";
      return {};
    }
    return plugins[key];
  };
  juce::Array<juce::var> tracks;
  for (auto &t : *s["tracks"].getArray()) {
    if (!keys(t, {"gain", "pan", "muted", "solo", "pluginInstanceId"})) {
      content.error = "Unknown track field";
      return {};
    }
    tracks.add(obj({{"gain", t["gain"]},
                    {"pan", t["pan"]},
                    {"muted", t["muted"]},
                    {"solo", t["solo"]},
                    {"plugin", plugin(t["pluginInstanceId"])}}));
  }
  auto master = plugin(s["masterPluginInstanceId"]);
  if (!master.isVoid() && master["bypassed"] != s["masterBypassed"]) {
    content.error = "Master bypass references differ";
    return {};
  }

  if (assigned.size() != plugins.size()) {
    content.error = "Unassigned plugin instance";
    return {};
  }
  auto preview = s["preview"];
  if (!preview.isVoid() && !keys(preview, {"assetId", "edits"})) {
    content.error = "Invalid preview";
    return {};
  }
  const auto sampleId = preview.isVoid() ? juce::String() : preview["assetId"].toString();
  auto native = obj({{"sampleAssetId", sampleId},
                     {"sampleEdits", preview["edits"]},
                     {"pluginPath", master.isVoid() ? juce::var("") : master["pluginPath"]},
                     {"pluginState", master.isVoid() ? juce::var("0.") : master["pluginState"]},
                     {"bypassed", s["masterBypassed"]},
                     {"outputGain", s["outputGain"]},
                     {"locks", s["locks"]},
                     {"mixer", obj({{"tracks", tracks}})},
                     {"sequence", obj({{"enabled", s["mode"].toString() == "pattern"},
                                       {"tempoBpm", s["tempoBpm"]},
                                       {"pads", s["pads"]},
                                       {"clips", s["clips"]}})}});
  auto region = [&](const juce::String &assetId, const juce::var &edits) {
    if (assetId.isEmpty())
      return edits.isVoid();
    return assets.contains(assetId) &&
           (edits.isVoid() || static_cast<juce::int64>(edits["endFrame"]) <= assets.at(assetId));
  };
  if (!region(sampleId, preview["edits"])) {
    content.error = "Preview asset or range differs";
    return {};
  }
  for (auto *list : {s["pads"].getArray(), s["clips"].getArray()}) {
    if (!list) {
      content.error = "Missing sequence arrays";
      return {};
    }
    for (auto &v : *list)
      if (!region(v["assetId"].toString(), v["edits"])) {
        content.error = "Sequence asset or range differs";
        return {};
      }
  }
  auto base = native.clone();
  base.getDynamicObject()->removeProperty("sampleAssetId");
  auto wrapper = obj({{"storageVersion", 2},
                      {"revision", document["revision"]},
                      {"sampleAssetId", sampleId},
                      {"engine", base},
                      {"history", obj({{"version", 1},
                                       {"undo", juce::Array<juce::var>()},
                                       {"redo", juce::Array<juce::var>()}})},
                      {"commands", juce::Array<juce::var>()}});
  auto validation = ProjectPackage::validateDocument(wrapper, false);
  if (validation.failed()) {
    content.error = validation.getErrorMessage();
    return {};
  }
  return native;
}
} // namespace
bool ProjectFormatV2::validAssetMetadata(const juce::var &v) {
  return validAssetMetadataValue(v);
}
juce::var ProjectFormatV2::defaultAssetMetadata() {
  return emptyAssetMetadata();
}
juce::Result ProjectFormatV2::write(const juce::File &destination, const juce::File &directory,
                                    const juce::var &native, const ProjectPluginAccess &access,
                                    const std::atomic<bool> *flag) {
  auto sanitized = native.clone();
  sanitized.getDynamicObject()->removeProperty("projectProvenance");
  sanitized.getDynamicObject()->setProperty("commands", juce::Array<juce::var>());
  auto checked = ProjectPackage::validateDocument(sanitized);
  if (checked.failed())
    return checked;
  Folder staging{
      destination.getParentDirectory().getChildFile(".ayotbi-format-" + juce::Uuid().toString())};
  staging.file.createDirectory();
  staging.file.getChildFile("blobs").createDirectory();
  chmod(staging.file.getFullPathName().toRawUTF8(), 0700);
  chmod(staging.file.getChildFile("blobs").getFullPathName().toRawUTF8(), 0700);
  Content content{staging.file, {}, {}};
  std::set<juce::String> assetIds;
  std::vector<juce::var> states;
  auto current = normalizedNative(native["engine"], native["sampleAssetId"].toString());
  for (auto &s : *native["history"]["undo"].getArray())
    states.push_back(s);
  const auto cursor = states.size();
  states.push_back(current);
  auto *future = native["history"]["redo"].getArray();
  for (int i = future->size() - 1; i >= 0; --i)
    states.push_back((*future)[i]);
  for (auto &state : states) {
    auto add = [&](const juce::var &v) {
      if (v.toString().isNotEmpty())
        assetIds.insert(v.toString());
    };
    add(state["sampleAssetId"]);
    for (auto key : {"pads", "clips"})
      if (auto *a = state["sequence"][key].getArray())
        for (auto &v : *a)
          add(v["assetId"]);
  }
  // Completed imports remain project assets even before placement or after their last history
  // reference is trimmed.
  for (const auto &file :
       directory.getChildFile("blobs").findChildFiles(juce::File::findFiles, false, "*.wav")) {
    const auto id = file.getFileNameWithoutExtension();
    if (!hash(id))
      return juce::Result::fail("Invalid local asset identity");
    assetIds.insert(id);
  }
  if (assetIds.size() > 1024)
    return juce::Result::fail("Asset count exceeds 1024");
  juce::Array<juce::var> assets;
  for (auto &id : assetIds) {
    if (flag && flag->load())
      return juce::Result::fail("Cancelled");
    auto file = directory.getChildFile("blobs/" + id + ".wav");
    if (!hash(id) || file.isSymbolicLink() || file.getSize() > 64 * 1024 * 1024 ||
        juce::SHA256(file).toHexString() != id)
      return juce::Result::fail("Original asset checksum differs");
    auto target = staging.file.getChildFile("blobs/" + id);
    if (!file.copyFileTo(target))
      return juce::Result::fail("Cannot copy original asset");
    chmod(target.getFullPathName().toRawUTF8(), 0600);
    juce::WavAudioFormat wave;
    std::unique_ptr<juce::AudioFormatReader> r(
        wave.createReaderFor(file.createInputStream().release(), true));
    if (!r)
      return juce::Result::fail("Cannot inspect WAV");
    auto metadata = juce::JSON::parse(directory.getChildFile("asset-metadata/" + id + ".json"));
    auto info = obj({{"sourceBpm", metadata["sourceBpm"]},
                     {"rights", metadata.hasProperty("rights") ? metadata["rights"]
                                                               : emptyAssetMetadata()["rights"]}});
    if (!validAssetMetadataValue(info))
      return juce::Result::fail("Invalid local asset metadata");
    auto name = metadata["name"].toString();
    if (name.isEmpty())
      name = "sample.wav";
    assets.add(obj({{"id", id},
                    {"name", name},
                    {"content", ref(target)},
                    {"format", "wav"},
                    {"sampleRate", 48000},
                    {"channels", static_cast<int>(r->numChannels)},
                    {"frameCount", r->lengthInSamples},
                    {"sourceBpm", info["sourceBpm"]},
                    {"rights", info["rights"]}}));
  }
  auto recipeList = recipes(native);
  if (!validRecipes(recipeList))
    return juce::Result::fail("Invalid candidate provenance");
  std::map<juce::String, juce::var> cache;
  std::vector<juce::var> documents, references;
  for (auto &state : states) {
    if (flag && flag->load())
      return juce::Result::fail("Cancelled");
    documents.push_back(encodeState(state, assets, recipeList, native["projectId"].toString(),
                                    static_cast<juce::int64>(native["revision"]), content, access,
                                    cache));
    if (content.error.isNotEmpty())
      return juce::Result::fail(content.error);
    references.push_back(content.putJson(documents.back()));
  }
  juce::Array<juce::var> entries;
  for (size_t i = 1; i < states.size(); ++i) {
    auto commandId = "migration-" + juce::String(static_cast<int>(i)) + "-" +
                     fingerprint(states[i]).substring(0, 24);
    juce::String origin = "migration-surrogate";
    if (auto *origins = native["projectProvenance"]["historyOrigins"].getArray())
      for (auto &v : *origins)
        if (v["before"].toString() == fingerprint(states[i - 1]) &&
            v["after"].toString() == fingerprint(states[i])) {
          commandId = v["commandId"].toString();
          origin = v["origin"].toString();
          break;
        }
    entries.add(obj({{"commandId", commandId},
                     {"origin", origin},
                     {"beforeCheckpoint", references[i - 1]},
                     {"afterCheckpoint", references[i]}}));
  }
  auto history = obj({{"format", "ayotbi.history"},
                      {"schemaVersion", 2},
                      {"projectId", native["projectId"]},
                      {"documentRevision", native["revision"]},
                      {"cursor", static_cast<int>(cursor)},
                      {"entries", entries}});
  if (!save(staging.file.getChildFile("project.json"), documents[cursor], content.error) ||
      !save(staging.file.getChildFile("history.json"), history, content.error))
    return juce::Result::fail(content.error);
  // Current document is directly stored; its blob is needed only when history refers to it.
  if (entries.isEmpty())
    staging.file.getChildFile("blobs/" + references[0]["sha256"].toString()).deleteFile();
  juce::TemporaryFile temporary(destination, juce::TemporaryFile::useHiddenFile);
  checked = ProjectPackage::createContentArchive(temporary.getFile(), staging.file);
  if (checked.failed())
    return checked;
  PreparedProjectPackage verified;
  checked = prepare(temporary.getFile(), destination.getParentDirectory(), verified, access, flag);
  if (checked.failed())
    return checked;
  verified.stagingDirectory.deleteRecursively();
  if ((flag && flag->load()) || std::rename(temporary.getFile().getFullPathName().toRawUTF8(),
                                            destination.getFullPathName().toRawUTF8()) != 0)
    return juce::Result::fail("Cannot atomically replace portable project");
  return juce::Result::ok();
}
juce::Result ProjectFormatV2::prepare(const juce::File &archive, const juce::File &parent,
                                      PreparedProjectPackage &prepared,
                                      const ProjectPluginAccess &access,
                                      const std::atomic<bool> *flag) {
  prepared = {};
  juce::File extracted;
  auto checked = ProjectPackage::extractContentArchive(archive, parent, extracted, flag);
  if (checked.failed())
    return checked;
  Folder staging{extracted};
  Content content{extracted, {}, {}};
  auto document = ProjectPackage::readCheckedJson(extracted.getChildFile("project.json"));
  auto h = ProjectPackage::readCheckedJson(extracted.getChildFile("history.json"));
  std::map<juce::String, juce::var> plugins;
  auto current = decodeState(document, content, access, plugins);
  if (content.error.isNotEmpty())
    return juce::Result::fail(content.error);
  if (!keys(h, {"format", "schemaVersion", "projectId", "documentRevision", "cursor", "entries"}) ||
      h["format"].toString() != "ayotbi.history" || !number(h["schemaVersion"], 2, 2, true) ||
      h["projectId"] != document["id"] || h["documentRevision"] != document["revision"] ||
      !h["entries"].isArray() || h["entries"].size() > 128 ||
      !number(h["cursor"], 0, h["entries"].size(), true))
    return juce::Result::fail("Invalid portable history");
  std::vector<juce::var> states;
  juce::Array<juce::var> origins;
  std::set<juce::String> commands;
  juce::var lastRef;
  const int cursor = static_cast<int>(h["cursor"]);
  int index = 0;
  for (auto &entry : *h["entries"].getArray()) {
    if (!keys(entry, {"commandId", "origin", "beforeCheckpoint", "afterCheckpoint"}) ||
        !id(entry["commandId"]) || !commands.insert(entry["commandId"].toString()).second ||
        (entry["origin"].toString() != "recorded" &&
         entry["origin"].toString() != "migration-surrogate") ||
        (index > 0 && json(lastRef) != json(entry["beforeCheckpoint"])))
      return juce::Result::fail("History checkpoint chain differs");
    auto decode = [&](const juce::var &reference) {
      auto file = content.get(reference);
      if (content.error.isNotEmpty())
        return juce::var();
      auto value = ProjectPackage::readCheckedJson(file);
      if (value["id"] != document["id"] || value["revision"] != document["revision"] ||
          json(value["assets"]) != json(document["assets"]) ||
          json(value["candidateRecipes"]) != json(document["candidateRecipes"])) {
        content.error = "History project identity differs";
        return juce::var();
      }
      return decodeState(value, content, access, plugins);
    };
    if (index == 0)
      states.push_back(decode(entry["beforeCheckpoint"]));
    auto next = decode(entry["afterCheckpoint"]);
    if (content.error.isNotEmpty())
      return juce::Result::fail(content.error);
    origins.add(obj({{"commandId", entry["commandId"]},
                     {"origin", entry["origin"]},
                     {"before", fingerprint(states.back())},
                     {"after", fingerprint(next)}}));
    states.push_back(next);
    lastRef = entry["afterCheckpoint"];
    ++index;
  }
  if (states.empty())
    states.push_back(current);
  if (json(states[static_cast<size_t>(cursor)]) != json(current))
    return juce::Result::fail("Current project and history cursor differ");
  // Reject hidden or unreferenced content, including opaque data not declared by a document.
  for (auto &f : extracted.getChildFile("blobs").findChildFiles(juce::File::findFiles, false))
    if (!content.used.contains(f.getFileName()))
      return juce::Result::fail("Unreferenced blob");
  juce::Array<juce::var> past, future;
  for (int i = 0; i < cursor; ++i)
    past.add(states[static_cast<size_t>(i)]);
  for (int i = static_cast<int>(states.size()) - 1; i > cursor; --i)
    future.add(states[static_cast<size_t>(i)]);
  auto engine = current.clone();
  engine.getDynamicObject()->removeProperty("sampleAssetId");
  auto native = obj({{"storageVersion", 2},
                     {"projectId", document["id"]},
                     {"revision", document["revision"]},
                     {"sampleAssetId", current["sampleAssetId"]},
                     {"engine", engine},
                     {"history", obj({{"version", 1}, {"undo", past}, {"redo", future}})},
                     {"commands", juce::Array<juce::var>()},
                     {"projectProvenance", obj({{"candidateRecipes", document["candidateRecipes"]},
                                                {"historyOrigins", origins}})}});
  auto validation = native.clone();
  validation.getDynamicObject()->removeProperty("projectProvenance");
  checked = ProjectPackage::validateDocument(validation);
  if (checked.failed())
    return checked;
  extracted.getChildFile("asset-metadata").createDirectory();
  extracted.getChildFile("uploads").createDirectory();
  for (auto &a : *document["assets"].getArray()) {
    auto assetId = a["id"].toString();
    auto f = extracted.getChildFile("blobs/" + assetId);
    if (!f.moveFileTo(extracted.getChildFile("blobs/" + assetId + ".wav")))
      return juce::Result::fail("Cannot install asset");
    if (!save(extracted.getChildFile("asset-metadata/" + assetId + ".json"),
              obj({{"name", a["name"]}, {"sourceBpm", a["sourceBpm"]}, {"rights", a["rights"]}}),
              content.error))
      return juce::Result::fail(content.error);
  }
  for (auto &f : extracted.getChildFile("blobs").findChildFiles(juce::File::findFiles, false))
    if (!f.hasFileExtension("wav"))
      f.deleteFile();
  extracted.getChildFile("history.json").deleteFile();
  if (!save(extracted.getChildFile("project.json"), native, content.error))
    return juce::Result::fail(content.error);
  for (const auto &folderName : {"blobs", "asset-metadata", "uploads"}) {
    const auto child = extracted.getChildFile(folderName);
    chmod(child.getFullPathName().toRawUTF8(), 0700);
    if (!sync(child))
      return juce::Result::fail("Cannot flush imported project directory");
  }
  if ((flag && flag->load()) || !sync(extracted))
    return juce::Result::fail("Project import cancelled or not flushed");
  prepared = {extracted, native};
  staging.keep = true;
  return juce::Result::ok();
}
} // namespace ayotbi
