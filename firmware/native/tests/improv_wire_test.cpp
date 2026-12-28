#include "improv_wire.h"
#include "usb_setup.h"

#include <cassert>
#include <string>

using namespace espframe::native;
using namespace espframe::native::improv;

void test_setup_reads() {
  UsbSetupChunk chunk;
  std::string_view available;
  uint32_t waited{};
  const auto read = [&](char *buffer, size_t length, uint32_t ticks) {
    if (ticks) {
      assert(length == 1);
      waited = ticks;
    }
    const auto count = std::min(length, available.size());
    available.copy(buffer, count);
    available.remove_prefix(count);
    return static_cast<int>(count);
  };

  // An Improv request may need a network poll even without new serial data.
  assert(read_usb_setup_chunk(chunk, 100, read) == 0 && waited == 100);
  constexpr std::string_view hello = "\nESPFRAME_SETUP 1 HELLO ace6c621-8c99-4d4a-b151-7cec3ffee421\n";
  available = hello;
  assert(read_usb_setup_chunk(chunk, UINT32_MAX, read) == static_cast<int>(hello.size()));
  assert(waited == UINT32_MAX && available.empty() && std::string_view(chunk.data(), hello.size()) == hello);

  const std::string payload(chunk.size() + 1, 'a');
  available = payload;
  assert(read_usb_setup_chunk(chunk, UINT32_MAX, read) == static_cast<int>(chunk.size()));
  assert(available.size() == 1 && std::string_view(chunk.data(), chunk.size()) == payload.substr(0, chunk.size()));
  assert(read_usb_setup_chunk(chunk, UINT32_MAX, read) == 1 && chunk.front() == 'a' && available.empty());

  // A failed nonblocking drain must not discard a byte already received.
  assert(read_usb_setup_chunk(chunk, 100, [](char *buffer, size_t, uint32_t ticks) {
    if (!ticks)
      return -1;
    *buffer = 'I';
    return 1;
  }) == 1 && chunk.front() == 'I');
}

void test_setup_replies() {
  UsbSetupChunk output;
  constexpr std::string_view challenge = "ace6c621-8c99-4d4a-b151-7cec3ffee421";
  const auto reply = [&](std::string_view status, std::string_view detail = {}) {
    const auto size = format_usb_setup_reply(output, status, challenge, detail);
    return std::string_view(output.data(), size);
  };
  assert(reply("READY") == "\r\nESPFRAME_SETUP 1 READY ace6c621-8c99-4d4a-b151-7cec3ffee421\r\n");
  assert(reply("CONNECTED", "255.255.255.255 2") ==
         "\r\nESPFRAME_SETUP 1 CONNECTED ace6c621-8c99-4d4a-b151-7cec3ffee421 255.255.255.255 2\r\n");
  assert(reply("PAIRING_UNAVAILABLE") ==
         "\r\nESPFRAME_SETUP 1 PAIRING_UNAVAILABLE ace6c621-8c99-4d4a-b151-7cec3ffee421\r\n");
  assert(reply("CONNECTED", std::string(output.size(), 'X')).empty());
}

int main() {
  test_setup_reads();
  test_setup_replies();
  const std::array<uint8_t, 13> state_command{'I', 'M', 'P', 'R', 'O', 'V', 1, 3, 2, 2, 0, 0xe5, '\n'};
  const std::array<uint8_t, 2> state_payload{2, 0};
  const auto outgoing = encode(Type::Command, state_payload);
  assert(outgoing.size == state_command.size());
  assert(std::equal(state_command.begin(), state_command.end(), outgoing.bytes.begin()));

  Reader reader;
  for (size_t i = 0; i < state_command.size() - 2; ++i)
    assert(reader.feed(state_command[i]) == Read::Partial);
  assert(reader.active() && reader.feed(state_command[11]) == Read::Complete);
  assert(!reader.active() && valid_command(reader.payload()) && reader.payload().front() == 2);

  for (size_t i = 0; i < state_command.size() - 2; ++i)
    assert(reader.feed(state_command[i]) == Read::Partial);
  assert(reader.feed(0) == Read::Invalid && !reader.active());
  assert(reader.feed('I') == Read::Partial && reader.feed('X') == Read::Invalid);

  const std::array<uint8_t, 9> credentials{3, 'L', 'a', 'b', 4, 'a', '\n', 'b', 'c'};
  const auto wifi = read_wifi(credentials);
  assert(wifi && std::string_view(wifi->ssid.data()) == "Lab" && std::string_view(wifi->password.data()) == "a\nbc");
  assert(!read_wifi(std::span(credentials).first(8)));
  auto bad = credentials;
  bad[2] = '\0';
  assert(!read_wifi(bad));
  bad[0] = 255;
  assert(!read_wifi(bad));

  const std::array<uint8_t, 2> bad_length{1, 255};
  assert(!valid_command(bad_length));
  const auto networks = result(Command::Scan, {"Lab", "-50", "YES"});
  const std::array<uint8_t, 14> expected{4, 12, 3, 'L', 'a', 'b', 3, '-', '5', '0', 3, 'Y', 'E', 'S'};
  assert(networks.bytes[7] == 4 && networks.bytes[8] == expected.size());
  assert(std::equal(expected.begin(), expected.end(), networks.bytes.begin() + payload_offset));
  const auto end = result(Command::Scan, {});
  assert(end.bytes[8] == 2 && end.bytes[9] == 4 && end.bytes[10] == 0);

  for (const auto type : {Type::State, Type::Error}) {
    for (unsigned value = 0; value <= UINT8_MAX; ++value) {
      const auto byte = static_cast<uint8_t>(value);
      const auto compact = encode<1>(type, {&byte, 1});
      const auto standard = encode(type, {&byte, 1});
      assert(compact.size == compact.bytes.size() && compact.size == standard.size);
      assert(std::equal(compact.bytes.begin(), compact.bytes.end(), standard.bytes.begin()));
    }
  }
  assert(encode<1>(Type::State, state_payload).size == 0);

  const auto fields = result(Command::Info, {"", std::string_view("a\0b", 3), ""});
  const std::array<uint8_t, 8> info_payload{3, 6, 0, 3, 'a', 0, 'b', 0};
  const auto info = encode(Type::Result, info_payload);
  assert(fields.size == info.size && fields.bytes == info.bytes);

  std::array<char, 253> field;
  field.fill('X');
  const std::string_view full(field.data(), 252);
  const auto largest = result(Command::State, {full});
  assert(largest.size == 266 && largest.bytes[8] == 255);
  assert(largest.bytes[9] == 2 && largest.bytes[10] == 253 && largest.bytes[11] == 252);
  assert(std::equal(full.begin(), full.end(), largest.bytes.begin() + 12));
  assert(largest.bytes[264] == checksum({largest.bytes.data(), 264}) && largest.bytes[265] == '\n');
  assert(result(Command::State, {full, ""}).size == 0);
  assert(result(Command::State, {std::string_view(field.data(), field.size())}).size == 0);
  const std::array<uint8_t, 256> oversized{};
  assert(encode(Type::Result, oversized).size == 0);
}
