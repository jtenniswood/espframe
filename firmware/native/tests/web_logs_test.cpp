#include "native_release_warning.h"
#include "web_logs.h"

#include <cassert>
#include <string>
#include <string_view>

void test_release_warnings() {
  using namespace espframe::native;
  using Result = FirmwareUpdateResult;
  assert(release_stage_error(Result::Staged, nullptr) == nullptr);
  assert(std::string_view(release_stage_error(Result::Interrupted, nullptr)).find("timed out") != std::string_view::npos);
  const auto *checksum = release_stage_error(Result::Interrupted, "SHA-256 checksum mismatch");
  const auto warning = release_stage_warning("v3", "v2.1.3", checksum, 4001280, 4001280);
  assert(std::string_view(warning.data()) == "v3 v2.1.3: SHA-256 checksum mismatch (4001280/4001280 bytes received)");

  WebLogBuffer buffer;
  std::array<WebLogLine, 1> lines{};
  uint32_t after = 0;
  for (auto result : {Result::Unavailable, Result::RestartPending, Result::Size, Result::WrongBoard,
                      Result::Interrupted, Result::Invalid, Result::WriteFailed}) {
    const auto *reason = release_stage_error(result, "HTTP read failed");
    assert(reason && std::string_view(reason) != "Unknown staging error");
    const auto message = release_stage_warning("v1", "v1234567890.1234567890.12345678", reason, 1234567, 4194304);
    const auto line = std::string("W (4294967295) native-release: ") + message.data();
    assert(line.ends_with("(1234567/4194304 bytes received)"));
    buffer.append(line);
    assert(buffer.read(1, after, lines).count == 1);
    assert(lines[0].level == 2 && std::string_view(lines[0].message.data()) == line);
    after = lines[0].id;
  }
}

int main() {
  test_release_warnings();
  using espframe::native::WebLogBuffer;
  using espframe::native::WebLogLine;
  using espframe::native::empty_web_log_response;
  WebLogBuffer buffer;
  std::array<WebLogLine, 3> lines{};
  assert(buffer.read(17, 0, lines).count == 0);
  assert(std::string_view(empty_web_log_response(0).data()) == R"({"boot":0,"more":false,"lines":[]})");
  const auto restarted = buffer.read(UINT32_MAX, 99, lines);
  assert(!restarted.count && !restarted.more);
  assert(std::string_view(empty_web_log_response(restarted.boot).data()) ==
         R"({"boot":4294967295,"more":false,"lines":[]})");
  {
    WebLogBuffer routes;
    routes.append("I (1) wireguard: Private library details");
    routes.append("I (2) esp_wireguard: Private peer details");
    routes.append("I (3) wireguard-route: Using WireGuard DNS");
    routes.append("I (4) wireguard-route: Tunnel up; Immich host photos.test -> 10.0.0.2 via wg");
    assert(routes.read(17, 0, lines).count == 2);
    assert(std::string_view(lines[0].message.data()).ends_with("Using WireGuard DNS"));
    assert(std::string_view(lines[1].message.data()).ends_with("via wg"));
  }
  buffer.append("W (1) http_transport: SDK diagnostics");
  buffer.append("I (broken tag prefix");
  buffer.append("E (12) immich: Preview failed\n");
  buffer.append("\x1b[0;33mW (13) network: Disconnected\x1b[0m\n");
  buffer.append("I swipe-probe: " + std::string(280, 'x'));
  buffer.append("D firmware-update: Details");
  auto page = buffer.read(17, 0, lines);
  assert(page.boot == 17 && page.count == 3 && page.more);
  assert(lines[0].id == 1 && lines[0].level == 1 && std::string_view(lines[0].message.data()) == "E (12) immich: Preview failed");
  assert(lines[1].id == 2 && lines[1].level == 2 && std::string_view(lines[1].message.data()).starts_with("\x1b[0;33mW"));
  assert(lines[2].id == 3 && lines[2].level == 3 && std::string_view(lines[2].message.data()).size() == lines[2].message.size() - 1);
  std::array<char, WebLogBuffer::export_capacity> text{};
  const auto start = buffer.position();
  assert(buffer.export_text(start, text) == 0);
  const std::string_view recent(text.data(), buffer.export_text(1, text));
  assert(recent.starts_with("W (13) network: Disconnected\nI swipe-probe: "));
  assert(recent.ends_with("\nD firmware-update: Details\n"));
  assert(recent.find('\x1b') == std::string_view::npos);
  page = buffer.read(17, 3, lines);
  assert(page.count == 1 && !page.more && lines[0].id == 4 && lines[0].level == 5);
  assert(buffer.read(17, 99, lines).count == 0);

  for (size_t i = 0; i < WebLogBuffer::capacity + 2; ++i)
    buffer.append("I network: Connected");
  const std::string_view wrapped(text.data(), buffer.export_text(start, text));
  assert(std::ranges::count(wrapped, '\n') == WebLogBuffer::capacity);
  assert(wrapped.starts_with("I network: Connected\n") && wrapped.find("firmware-update") == std::string_view::npos);
  page = buffer.read(17, 4, lines);
  assert(page.count == 3 && page.more && lines[0].id == 7 && lines[2].id == 9);
  page = buffer.read(17, WebLogBuffer::capacity + 5, lines);
  assert(page.count == 1 && !page.more && lines[0].id == WebLogBuffer::capacity + 6);

  const std::string_view memory =
      "I (123456) native-memory: tailnet-http-success internal_used=120000 internal_free=400000 internal_min=360000 "
      "internal_largest=300000 psram_used=5000000 psram_free=27000000 psram_min=26000000 psram_largest=25000000";
  buffer.append(memory);
  page = buffer.read(17, WebLogBuffer::capacity + 6, lines);
#if NATIVE_MEMORY_TRACE
  assert(page.count == 1 && std::string_view(lines[0].message.data()) == memory);
#else
  assert(page.count == 0);
#endif
}
