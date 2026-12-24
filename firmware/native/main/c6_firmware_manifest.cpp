#include "c6_firmware_manifest.h"

#include "cJSON.h"

#include <charconv>
#include <memory>

namespace espframe::native {

std::optional<HostedVersion> parse_hosted_version(std::string_view text) {
  HostedVersion version{};
  if (text.empty() || text.size() > 32)
    return {};
  for (size_t i = 0; i < version.size(); ++i) {
    const auto result = std::from_chars(text.data(), text.data() + text.size(), version[i]);
    if (result.ec != std::errc{})
      return {};
    text.remove_prefix(result.ptr - text.data());
    if (i + 1 == version.size())
      return text.empty() ? std::optional{version} : std::nullopt;
    if (!text.starts_with('.'))
      return {};
    text.remove_prefix(1);
  }
  return {};
}

std::string hosted_version_text(const HostedVersion &version) {
  return std::to_string(version[0]) + "." + std::to_string(version[1]) + "." + std::to_string(version[2]);
}

namespace {

bool matches_firmware_url(std::string_view url, const HostedVersion &version) {
  constexpr std::string_view suffix = "/network_adapter_esp32c6.bin";
  if (!url.starts_with(hosted_firmware_origin) || !url.ends_with(suffix))
    return false;
  url.remove_prefix(hosted_firmware_origin.size());
  if (!url.starts_with('v') || url.size() <= suffix.size() + 1)
    return false;
  url.remove_prefix(1);
  url.remove_suffix(suffix.size());
  return url == hosted_version_text(version);
}

}  // namespace

std::optional<C6Release> read_c6_release(std::string_view json, const HostedVersion &host) {
  if (json.empty() || json.size() > c6_manifest_limit || json.find('\0') != json.npos)
    return {};
  const char *end{};
  const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(
      cJSON_ParseWithLengthOpts(json.data(), json.size(), &end, false), cJSON_Delete);
  if (!cJSON_IsObject(root.get()) || json.substr(end - json.data()).find_first_not_of(" \r\n\t") != json.npos)
    return {};
  const auto *versions = cJSON_GetObjectItemCaseSensitive(root.get(), "versions");
  if (!cJSON_IsArray(versions))
    return {};
  C6Release best{};
  std::string_view best_url;
  const cJSON *entry;
  cJSON_ArrayForEach(entry, versions) {
    const auto *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "version"));
    const auto version = name ? parse_hosted_version(name) : std::nullopt;
    if (!version || *version > host || *version < best.version)
      continue;
    const auto *url = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "url"));
    const auto *hash = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(entry, "sha256"));
    if (!url || !hash || std::string_view(hash).size() != 64 || !matches_firmware_url(url, *version))
      continue;
    std::array<uint8_t, 32> digest{};
    bool valid = true;
    for (size_t i = 0; i < digest.size(); ++i) {
      const auto *start = hash + 2 * i;
      const auto result = std::from_chars(start, start + 2, digest[i], 16);
      valid &= result.ec == std::errc{} && result.ptr == start + 2;
    }
    if (!valid)
      continue;
    if (!best_url.empty() && best.version == *version && best.sha256 != digest)
      return {};
    best.version = *version;
    best.sha256 = digest;
    best_url = url;
  }
  if (best_url.empty())
    return {};
  // The parsed document owns all candidate URLs. Copy only the selected one
  // while the document is still alive.
  best.url = best_url;
  return best;
}

}  // namespace espframe::native
