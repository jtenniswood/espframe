#include "c6_firmware_manifest.h"
#include "cJSON.h"

#include <cassert>
#include <cstdlib>
#include <fstream>
#include <iterator>

using namespace espframe::native;

static void test_allocation_failures(std::string_view manifest, const HostedVersion &host) {
  static size_t allocations, fail_at;
  cJSON_Hooks hooks{
      [](size_t bytes) -> void * { return ++allocations == fail_at ? nullptr : std::malloc(bytes); },
      std::free};
  cJSON_InitHooks(&hooks);
  allocations = fail_at = 0;
  assert(read_c6_release(manifest, host));
  const auto count = allocations;
  // Fail each allocation in turn, including after a valid entry was read.
  for (fail_at = 1; fail_at <= count; ++fail_at) {
    allocations = 0;
    assert(!read_c6_release(manifest, host));
  }
  cJSON_InitHooks(nullptr);
}

int main(int argc, char **argv) {
  const HostedVersion host{3, 1, 0};
  assert(parse_hosted_version("3.1.0") == host);
  assert(!parse_hosted_version("3.1"));
  assert(!parse_hosted_version("3.1.0-rc.1"));
  assert(!parse_hosted_version("3.1."));
  assert(!parse_hosted_version("30000000000.1.0"));
  assert(!read_c6_release(R"({"versions":[]})", host));
  assert(!read_c6_release(R"({"versions":[]} trailing)", host));
  const std::string manifest = R"({"versions":[
    {"version":"3.2.0","url":"https://esphome.github.io/esp-hosted-firmware/v3.2.0/network_adapter_esp32c6.bin","sha256":"2222222222222222222222222222222222222222222222222222222222222222"},
    {"version":"3.1.0","url":"https://example.test/esp-hosted-firmware/v3.1.0/network_adapter_esp32c6.bin","sha256":"2222222222222222222222222222222222222222222222222222222222222222"},
    {"version":"3.1.0","url":"https://esphome.github.io/esp-hosted-firmware/v3.1.0/network_adapter_esp32c6.factory.bin","sha256":"2222222222222222222222222222222222222222222222222222222222222222"},
    {"version":"2.12.8","url":"https://esphome.github.io/esp-hosted-firmware/v2.12.8/network_adapter_esp32c6.bin","sha256":"2222222222222222222222222222222222222222222222222222222222222222"},
    {"version":"3.0.9","url":"https://esphome.github.io/esp-hosted-firmware/v3.0.9/network_adapter_esp32c6.bin","sha256":"80e85881783840ff7c533878b679b9a6d72c426d0696e2f15ee064ca8b6c12db"},
    {"version":"3.1.0","url":"https://esphome.github.io/esp-hosted-firmware/v3.1.0/network_adapter_esp32c6.bin","sha256":"222222222222222222222222222222222222222222222222222222222222222g"}
  ]})";
  test_allocation_failures(manifest, host);
  const auto candidate = read_c6_release(manifest, host);
  assert(candidate && hosted_version_text(candidate->version) == "3.0.9");
  assert(candidate->url == "https://esphome.github.io/esp-hosted-firmware/v3.0.9/network_adapter_esp32c6.bin");
  assert(candidate->sha256.front() == 0x80 && candidate->sha256.back() == 0xdb);

  const auto entry = [](char digit) {
    return R"({"version":"3.1.0","url":"https://esphome.github.io/esp-hosted-firmware/v3.1.0/network_adapter_esp32c6.bin","sha256":")" +
           std::string(64, digit) + R"("})";
  };
  assert(read_c6_release(R"({"versions":[)" + entry('a') + "," + entry('a') + "]}", host));
  assert(!read_c6_release(R"({"versions":[)" + entry('a') + "," + entry('b') + "]}", host));

  const auto release_with_url = [&](std::string_view url) {
    auto text = entry('a');
    const auto start = text.find("https://");
    text.replace(start, text.find('"', start) - start, url);
    return read_c6_release(R"({"versions":[)" + text + "]}", host);
  };
  const auto origin = std::string(hosted_firmware_origin);
  constexpr auto suffix = "/network_adapter_esp32c6.bin";
  assert(!release_with_url(origin + suffix));
  assert(!release_with_url(origin + "v" + suffix));
  assert(!release_with_url(origin + "v3.1.00" + suffix));
  assert(!release_with_url(origin + "v3.1.1" + suffix));
  assert(!release_with_url(origin + "v3.1.0" + suffix + "?extra"));
  const auto owned = release_with_url(origin + "v3.1.0" + suffix);
  assert(owned && owned->url == origin + "v3.1.0" + suffix);

  const auto concatenated = manifest + "{}";
  const auto bounded = read_c6_release(std::string_view(concatenated).substr(0, manifest.size()), host);
  assert(bounded && bounded->url == candidate->url && bounded->sha256 == candidate->sha256);
  assert(!read_c6_release(concatenated, host));
  assert(!read_c6_release(manifest + " \ttrailing", host));
  assert(!read_c6_release(manifest + '\0', host));
  assert(!read_c6_release(std::string_view(manifest).substr(0, manifest.size() - 1), host));

  auto padded = manifest + "\r\n\t";
  padded.resize(c6_manifest_limit, ' ');
  const auto at_limit = read_c6_release(padded, host);
  assert(at_limit && at_limit->version == candidate->version);
  padded.push_back(' ');
  assert(!read_c6_release(padded, host));

  if (argc > 1) {
    std::ifstream file(argv[1]);
    const std::string json(std::istreambuf_iterator<char>{file}, {});
    const auto live = read_c6_release(json, host);
    assert(live && live->version == host);
  }
}
