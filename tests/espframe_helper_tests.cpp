#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "components/espframe/date_utils.h"
#include "components/espframe/solar_times.h"
#include "components/espframe/configuration_contract_generated.h"
#include "components/espframe/duration_helpers.h"
#include "components/espframe/immich_helpers.h"
#include "components/espframe/immich_album_catalog.h"
#include "components/espframe/wireguard_helpers.h"
#include "components/espframe/wireguard_runtime.h"
#include "components/remote_image/jpeg_accelerator_helpers.h"

#include "components/espframe/slideshow_controller.h"
#include "components/espframe/slideshow_component.h"
#include "components/espframe/memory_pressure.h"
#include "components/espframe/slideshow_transition.h"
#include "components/espframe/slideshow_gesture.h"

static void test_memory_pressure_prefetch() {
  esphome::espframe::MemoryPressurePolicy policy;
  assert(policy.allow_background_work(48 * 1024, 16 * 1024));
  assert(!policy.allow_background_work(48 * 1024 - 1, 40 * 1024));
  assert(!policy.allow_background_work(60 * 1024, 40 * 1024));
  assert(!policy.allow_background_work(64 * 1024, 24 * 1024 - 1));
  assert(policy.allow_background_work(64 * 1024, 24 * 1024));
  assert(!policy.allow_background_work(100 * 1024, 16 * 1024 - 1));
  assert(!policy.allow_background_work(100 * 1024, 20 * 1024));
  assert(policy.allow_background_work(100 * 1024, 32 * 1024));

  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.slot0.ready = true;
  state.slot0.pending_asset_id = "active";
  state.target_slot = 2;
  state.active_slot_displayed = true;
  auto prefetch = [&](bool available) {
    return slideshow.request_prefetch(false, false, 1000, available);
  };
  assert(!prefetch(false));
  assert(state.target_slot == 2 && state.last_prefetch_start_ms == 0);
  assert(!any_slot_fetch_in_flight(state.slot_flags));
  SlideshowCommand command;
  assert(slideshow.pop_command(command));
  assert(command.kind == SLIDESHOW_COMMAND_PREFETCH_AFTER_DELAY);
  assert(!slideshow.has_command());
  assert(prefetch(true));
  assert(state.target_slot == 1 && state.last_prefetch_start_ms == 1000);
  assert(slideshow.pop_command(command));
  assert(command.kind == SLIDESHOW_COMMAND_FETCH_INTO_SLOT && command.slot == 1);
  // Pressure only gates speculative prefetch: active-slot image updates still run.
  assert(slideshow.request_deferred_slot_update(0));
  assert(slideshow.pop_command(command));
  assert(command.kind == SLIDESHOW_COMMAND_UPDATE_SLOT_IMAGE && command.slot == 0);
}

static void test_date_and_url_helpers() {
  assert(normalize_immich_base_url(" immich.local:2283/") == "http://immich.local:2283");
  assert(normalize_immich_base_url("photos.example.com") == "https://photos.example.com");
  assert(normalize_immich_base_url("photos.example.com:443/") == "https://photos.example.com:443");
  assert(normalize_immich_base_url("//photos.example.com/") == "https://photos.example.com");
  assert(normalize_immich_base_url("HTTPS://photos.example.com///") == "https://photos.example.com");
  assert(is_valid_http_url("https://photos.example.com"));
  assert(is_valid_http_url("http://immich.local:2283"));
  assert(!is_valid_http_url("ftp://photos.example.com"));
  assert(!is_valid_http_url("https://photos.example.com:abc"));
  assert(!is_valid_http_url("https://photos.example.com:0"));
  assert(!is_valid_http_url("https://photos.example.com:65536"));
  assert(!is_valid_http_url("https://"));
  assert(format_photo_age(2026, 4, 21, 2026, 4, 21) == "today");
  assert(format_photo_age(2026, 4, 1, 2026, 4, 21) == "20 days ago");
  assert(format_photo_date_full(2026, 4, 21) == "21 April, 2026");
  assert(format_photo_date_full(2026, 1, 1) == "1 January, 2026");
  assert(format_photo_date_month_day_year(2026, 1, 1) == "January 1, 2026");
  int shifted_year = 0;
  int shifted_month = 0;
  int shifted_day = 0;
  civil_from_days(days_from_civil(2026, 3, 1) - 2, shifted_year, shifted_month, shifted_day);
  assert(shifted_year == 2026);
  assert(shifted_month == 2);
  assert(shifted_day == 27);
}

static void test_wireguard_dns() {
  assert(espframe_normalize_wireguard_dns_servers(" 10.0.0.53 ") == "10.0.0.53");
  assert(espframe_normalize_wireguard_dns_servers("192.168.001.009 ,  10.0.0.2") == "192.168.1.9, 10.0.0.2");
  EspframeWireguardDnsServers servers{};
  assert(espframe_parse_wireguard_dns_servers("10.0.0.1", servers) && servers[0] == 0x0a000001 && !servers[1]);
  assert(espframe_parse_wireguard_dns_servers("  ", servers) && !servers[0] && !servers[1]);
  for (const char *invalid : {"dns.test", "::1", "10.0.0.1/32", "10.0.0.1:53", "10.0.0.256", "0.0.0.0",
                              "0.1.2.3", "127.0.0.1", "169.254.1.1", "224.0.0.1", "255.255.255.255",
                              "10.0.0.1,", ",10.0.0.1", "10.0.0.1 10.0.0.2", "10.0.0.1, 10.0.0.001",
                              "10.0.0.1, 10.0.0.2, 10.0.0.3"})
    assert(!espframe_parse_wireguard_dns_servers(invalid, servers));
  assert(!espframe_parse_wireguard_dns_servers(std::string(60, ' ') + "10.0.0.1", servers));

  using Override = EspframeWireguardDnsOverride<uint32_t, 3>;
  Override dns;
  const auto equal = [](auto a, auto b) { return a == b; };
  const Override::Servers wifi{1, 2, 3}, primary{4, 0, 0}, both{4, 5, 0};
  auto current = wifi;
  // Keep the Wi-Fi resolver while waiting for time and resolving the VPN endpoint.
  assert(!dns.update(current, nullptr, equal) && current == wifi);
  assert(dns.update(current, &primary, equal) && current == primary);
  assert(!dns.update(current, &primary, equal));  // Don't flush cached answers on every poll.
  assert(dns.update(current, &both, equal) && current == both);
  assert(dns.update(current, nullptr, equal) && current == wifi);
  assert(!dns.update(current, nullptr, equal));

  // A lease renewal may overwrite individual slots, even just before disconnect.
  assert(dns.update(current, &both, equal));
  current[0] = 6;
  assert(dns.update(current, &both, equal) && current == both);
  current[1] = 7;
  assert(dns.update(current, nullptr, equal));
  assert((current == Override::Servers{6, 7, 3}));
}

static void test_wireguard_helpers() {
  test_wireguard_dns();
  const std::string key = "YBk6X3pP8KjUnS4VvXG0Zk1d3b0Qn0q9yYQe2jqk0Gs=";
  const std::string peer = "n6XQ3yS2m0b5y4Vf8qkq1Qn0q9yYQe2jqk0GsYBk6X0=";
  assert(espframe_is_valid_wireguard_key(key));
  assert(espframe_is_valid_wireguard_key(peer));
  assert(!espframe_is_valid_wireguard_key(""));
  assert(!espframe_is_valid_wireguard_key(key.substr(1)));
  assert(!espframe_is_valid_wireguard_key(key.substr(0, 43) + "A"));
  assert(!espframe_is_valid_wireguard_key("YBk6X3pP8KjUnS4VvXG0Zk1d3b0Qn0q9yYQe2jqk0Gt="));
  assert(!espframe_is_valid_wireguard_key("YBk6X3pP8KjUnS4VvXG0Zk1d3b0Qn0q9yYQe2jqk-Gs="));

  uint32_t address = 0;
  assert(espframe_parse_ipv4("192.168.88.200", address) && address == 0xC0A858C8u);
  assert(!espframe_parse_ipv4("192.168.88", address));
  assert(!espframe_parse_ipv4("192.168.88.256", address));
  assert(!espframe_parse_ipv4("192.168.88.1.5", address));
  assert(!espframe_parse_ipv4("192.168.88.1 ", address));
  assert(!espframe_parse_ipv4("a.b.c.d", address));
  assert(espframe_is_valid_wireguard_address("10.0.0.2"));
  assert(!espframe_is_valid_wireguard_address("0.0.0.0"));
  assert(!espframe_is_valid_wireguard_address("255.255.255.255"));

  assert(espframe_is_valid_ipv4_netmask("255.255.255.255"));
  assert(espframe_is_valid_ipv4_netmask("255.255.255.0"));
  assert(espframe_is_valid_ipv4_netmask("0.0.0.0"));
  assert(!espframe_is_valid_ipv4_netmask("255.0.255.0"));
  assert(!espframe_is_valid_ipv4_netmask("0.255.255.255"));
  assert(!espframe_is_valid_ipv4_netmask("255.255.255"));

  assert(espframe_is_valid_wireguard_port(51820));
  assert(espframe_is_valid_wireguard_port(1));
  assert(espframe_is_valid_wireguard_port(65535));
  assert(!espframe_is_valid_wireguard_port(0));
  assert(!espframe_is_valid_wireguard_port(65536));

  assert(espframe_is_valid_wireguard_endpoint("vpn.example.com"));
  assert(espframe_is_valid_wireguard_endpoint("203.0.113.7"));
  assert(!espframe_is_valid_wireguard_endpoint(""));
  assert(!espframe_is_valid_wireguard_endpoint("vpn.example.com:51820"));
  assert(!espframe_is_valid_wireguard_endpoint("https://vpn.example.com"));
  assert(!espframe_is_valid_wireguard_endpoint("vpn example"));
  assert(!espframe_is_valid_wireguard_endpoint(".example.com"));

  std::vector<EspframeWireguardAllowedIp> allowed;
  assert(espframe_parse_wireguard_allowed_ips("192.168.88.0/24", allowed));
  assert(allowed.size() == 1 && allowed[0].first == "192.168.88.0" && allowed[0].second == "255.255.255.0");
  assert(espframe_parse_wireguard_allowed_ips("192.168.88.77/24, 10.0.0.5", allowed));
  assert(allowed.size() == 2 && allowed[0].first == "192.168.88.0");
  assert(allowed[1].first == "10.0.0.5" && allowed[1].second == "255.255.255.255");
  assert(espframe_normalize_wireguard_allowed_ips("192.168.88.77/24;10.0.0.5") == "192.168.88.0/24, 10.0.0.5/32");
  assert(espframe_normalize_wireguard_allowed_ips("0.0.0.0/0") == "0.0.0.0/0");
  assert(espframe_normalize_wireguard_allowed_ips("192.168.88.0/33").empty());
  assert(espframe_normalize_wireguard_allowed_ips("192.168.88.0/").empty());
  assert(espframe_normalize_wireguard_allowed_ips("").empty());
  assert(espframe_normalize_wireguard_allowed_ips("not-an-ip").empty());
  assert(espframe_normalize_wireguard_allowed_ips("10.0.0.0/8 10.1.0.0/16 10.2.0.0/16 10.3.0.0/16").size() > 0);
  assert(espframe_normalize_wireguard_allowed_ips(
             "10.0.0.0/8 10.1.0.0/16 10.2.0.0/16 10.3.0.0/16 10.4.0.0/16").empty());

  EspframeWireguardConfig config;
  std::string error;
  assert(espframe_build_wireguard_config(" vpn.example.com ", 51820, "192.168.88.200", "255.255.255.0",
                                         "192.168.88.0/24", peer, key, config, error));
  assert(config.endpoint == "vpn.example.com" && config.port == 51820 && config.address == "192.168.88.200");
  assert(config.allowed_ips.size() == 1 && config.private_key == key && config.peer_public_key == peer);
  assert(!config.dns_servers[0]);
  assert(espframe_build_wireguard_config("vpn.example.com", 51820, "192.168.88.200", "255.255.255.0",
                                         "192.168.88.0/24", peer, key, config, error, "192.168.88.53, 192.168.88.54"));
  assert(config.dns_servers[0] == 0xc0a85835 && config.dns_servers[1] == 0xc0a85836);
  assert(!espframe_build_wireguard_config("vpn.example.com", 51820, "192.168.88.200", "255.255.255.0",
                                          "192.168.88.0/24", peer, key, config, error, "invalid"));
  assert(error == "dns_servers");

  struct Case {
    const char *endpoint;
    long port;
    const char *address;
    const char *netmask;
    const char *allowed;
    const char *peer;
    const char *priv;
    const char *field;
  };
  const Case cases[] = {
      {"", 51820, "10.0.0.2", "255.255.255.255", "10.0.0.0/24", "PEER", "KEY", "endpoint"},
      {"vpn.example.com", 0, "10.0.0.2", "255.255.255.255", "10.0.0.0/24", "PEER", "KEY", "port"},
      {"vpn.example.com", 51820, "bad", "255.255.255.255", "10.0.0.0/24", "PEER", "KEY", "address"},
      {"vpn.example.com", 51820, "10.0.0.2", "255.0.255.0", "10.0.0.0/24", "PEER", "KEY", "netmask"},
      {"vpn.example.com", 51820, "10.0.0.2", "255.255.255.255", "", "PEER", "KEY", "allowed_ips"},
      {"vpn.example.com", 51820, "10.0.0.2", "255.255.255.255", "10.0.0.0/24", "short", "KEY", "peer_public_key"},
      {"vpn.example.com", 51820, "10.0.0.2", "255.255.255.255", "10.0.0.0/24", "PEER", "", "private_key"},
  };
  for (const auto &item : cases) {
    EspframeWireguardConfig rejected;
    error.clear();
    const std::string peer_key = std::string(item.peer) == "PEER" ? peer : item.peer;
    const std::string private_key = std::string(item.priv) == "KEY" ? key : item.priv;
    assert(!espframe_build_wireguard_config(item.endpoint, item.port, item.address, item.netmask, item.allowed,
                                            peer_key, private_key, rejected, error));
    assert(error == item.field);
  }

  // Tunnel interface ordering: the tunnel node ends up last, others keep order.
  struct Node {
    char tag;
    Node *next;
  };
  const auto is_tunnel = [](const Node *node) { return node->tag == 'w'; };
  auto order = [](Node *head) {
    std::string result;
    for (Node *node = head; node != nullptr; node = node->next) result += node->tag;
    return result;
  };
  bool moved = true;
  Node a{'a', nullptr}, b{'b', nullptr}, tunnel{'w', nullptr};
  tunnel.next = &a;
  a.next = &b;
  Node *head = espframe_move_to_tail(&tunnel, is_tunnel, moved);
  assert(moved && order(head) == "abw" && head == &a);
  head = espframe_move_to_tail(head, is_tunnel, moved);
  assert(!moved && order(head) == "abw");  // already last: unchanged
  a.next = &tunnel;
  tunnel.next = &b;
  b.next = nullptr;
  head = espframe_move_to_tail(&a, is_tunnel, moved);
  assert(moved && order(head) == "abw");  // tunnel in the middle
  Node only{'w', nullptr};
  head = espframe_move_to_tail(&only, is_tunnel, moved);
  assert(!moved && head == &only);  // single node
  Node plain{'a', nullptr};
  head = espframe_move_to_tail(&plain, is_tunnel, moved);
  assert(!moved && head == &plain);  // no tunnel node
  head = espframe_move_to_tail<Node>(nullptr, is_tunnel, moved);
  assert(!moved && head == nullptr);

  assert(espframe_wireguard_url_host("https://photos.example.com:2283/path") == "photos.example.com");
  assert(espframe_wireguard_url_host("http://192.168.88.10:2283") == "192.168.88.10");
  assert(espframe_wireguard_url_host("photos.example.com") == "photos.example.com");
  assert(espframe_wireguard_url_host("").empty());

  uint32_t immich = 0;
  assert(espframe_parse_ipv4("192.168.88.10", immich));
  assert(espframe_ipv4_in_network(immich, "192.168.88.0", "255.255.255.0"));
  assert(!espframe_ipv4_in_network(immich, "10.0.2.0", "255.255.255.0"));
  assert(!espframe_ipv4_in_network(immich, "bad", "255.255.255.0"));
  uint32_t public_ip = 0;
  assert(espframe_parse_ipv4("203.0.113.7", public_ip));
  EspframeWireguardConfig coverage_config;
  assert(espframe_build_wireguard_config("vpn.example.com", 51820, "192.168.88.200", "255.255.255.0",
                                         "192.168.88.0/24", peer, key, coverage_config, error));
  assert(espframe_wireguard_coverage(coverage_config, immich) ==
         "inside tunnel netmask: yes, inside allowed IPs: yes");
  assert(espframe_wireguard_coverage(coverage_config, public_ip) ==
         "inside tunnel netmask: no, inside allowed IPs: no");
  assert(espframe_build_wireguard_config("vpn.example.com", 51820, "10.8.0.2", "255.255.255.0",
                                         "192.168.88.0/24, 203.0.113.7/32", peer, key, coverage_config, error));
  assert(coverage_config.allows(immich));
  assert(coverage_config.allows(public_ip));
  assert(!coverage_config.allows(public_ip + 1));
  assert(!coverage_config.allows(0xc0a85900));
  assert(espframe_wireguard_coverage(coverage_config, immich) ==
         "inside tunnel netmask: no, inside allowed IPs: yes");
  assert(espframe_build_wireguard_config("vpn.example.com", 51820, "10.8.0.2", "255.255.255.0",
                                         "0.0.0.0/0", peer, key, coverage_config, error));
  assert(coverage_config.allows(public_ip + 1));
  assert(!espframe_wireguard_active());
}

static void test_duration_helpers() {
  assert(parse_duration_option_seconds("10 seconds", 15, 10, 86400) == 10);
  assert(parse_duration_option_seconds("15 seconds", 15, 10, 86400) == 15);
  assert(parse_duration_option_seconds("1 minute", 15, 10, 86400) == 60);
  assert(parse_duration_option_seconds("2 minutes", 15, 10, 86400) == 120);
  assert(parse_duration_option_seconds("10 minutes", 15, 10, 86400) == 600);
  assert(parse_duration_option_seconds("20 minutes", 15, 10, 86400) == 1200);
  assert(parse_duration_option_seconds("1 hour", 15, 10, 86400) == 3600);
  assert(parse_duration_option_seconds("24 hours", 15, 10, 86400) == 86400);
  assert(parse_duration_option_seconds("5 seconds", 15, 10, 86400) == 10);
  assert(parse_duration_option_seconds("48 hours", 15, 10, 86400) == 86400);
  assert(parse_duration_option_seconds("", 15, 10, 86400) == 15);
}

static void test_p4_jpeg_accelerator_helpers() {
  const std::vector<uint8_t> baseline{
      0xFF, 0xD8,
      0xFF, 0xE0, 0x00, 0x04, 0x00, 0x00,
      0xFF, 0xC0, 0x00, 0x11, 0x08, 0x05, 0xA0, 0x07, 0x7E, 0x03,
      0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01,
      0xFF, 0xDA,
  };
  esphome::remote_image::P4JpegInfo info;
  assert(esphome::remote_image::parse_p4_baseline_jpeg(baseline.data(), baseline.size(), &info));
  assert(info.width == 1918);
  assert(info.height == 1440);
  assert(info.padded_width == 1920);
  assert(info.padded_height == 1440);
  assert(info.decoded_bytes == 1920u * 1440u * 2u);
  assert(esphome::remote_image::p4_jpeg_fits_workspace(info, baseline.size()));
  const auto baseline_info = info;

  esphome::remote_image::P4JpegInfo largest_live_preview{
      2160, 1440, 2160, 1440, 2160u * 1440u * 2u};
  assert(esphome::remote_image::p4_jpeg_fits_workspace(largest_live_preview, baseline.size()));

  auto progressive = baseline;
  progressive[9] = 0xC2;
  assert(!esphome::remote_image::parse_p4_baseline_jpeg(
      progressive.data(), progressive.size(), &info));

  auto grayscale = baseline;
  grayscale[17] = 0x01;
  assert(!esphome::remote_image::parse_p4_baseline_jpeg(grayscale.data(), grayscale.size(), &info));

  auto invalid_segment = baseline;
  invalid_segment[10] = 0x00;
  invalid_segment[11] = 0x01;
  assert(!esphome::remote_image::parse_p4_baseline_jpeg(
      invalid_segment.data(), invalid_segment.size(), &info));

  esphome::remote_image::P4JpegInfo oversized{4096, 4096, 4096, 4096, 4096u * 4096u * 2u};
  assert(!esphome::remote_image::p4_jpeg_fits_workspace(oversized, baseline.size()));
  assert(!esphome::remote_image::p4_jpeg_fits_workspace(
      baseline_info, esphome::remote_image::P4_JPEG_MAX_INPUT_BYTES + 1));
}

static void test_shared_album_filter_requires_inclusion() {
  ImmichFilterConfig config;
  config.albums_enabled = true;
  config.excluded_album_ids = "22222222-2222-4222-8222-222222222222";
  assert(immich_filter_has_required_ids(config));

  config.shared_albums_only = true;
  assert(!immich_filter_has_required_ids(config));
  config.album_ids = "not-a-uuid";
  assert(!immich_filter_has_required_ids(config));
  config.album_ids = "11111111-1111-4111-8111-111111111111";
  assert(immich_filter_has_required_ids(config));
}

static void test_immich_body_helpers() {
  ImmichDateRange range = resolve_immich_date_filter(
      true, "Relative Range", 1, "Months", true, 2026, 3, 31, "", "");
  assert(range.from == "2026-02-28");
  assert(range.to == "2026-03-31");
  assert(immich_format_iso_date_offset(2026, 1, 1, -2) == "2025-12-30");
  assert(immich_format_iso_date_offset(2026, 12, 31, 2) == "2027-01-02");
  std::string csv;
  append_csv_value(csv, "a");
  append_csv_value(csv, "b");
  append_csv_value(csv, "c");
  assert(csv == "a,b,c");
  assert(csv_value_at(csv, 0) == "a");
  assert(csv_value_at(csv, 2) == "c");
  assert(csv_value_at(csv, 3).empty());
  assert(!range.relative_skipped_for_invalid_time);
  assert(build_immich_date_filter_extra(range) ==
         "\"takenAfter\":\"2026-02-28T00:00:00.000Z\","
         "\"takenBefore\":\"2026-03-31T23:59:59.999Z\"");
  ImmichFilterConfig dated_config;
  ImmichFilterBranch dated_branch;
  apply_immich_date_range(dated_config, range);
  assert(build_immich_filter_search_body(
             dated_config, dated_branch, ImmichApiGeneration::V31_FLAT, 6, true)
             .find("\"takenAfter\":\"2026-02-28T00:00:00.000Z\"") != std::string::npos);
  assert(build_immich_filter_search_body(
             dated_config, dated_branch, ImmichApiGeneration::V31_FLAT, 6, true)
             .find("\"takenBefore\":\"2026-03-31T23:59:59.999Z\"") != std::string::npos);

  ImmichDateRange skipped = resolve_immich_date_filter(
      true, "Relative Range", 2, "Years", false, 0, 0, 0, "", "");
  assert(skipped.relative_skipped_for_invalid_time);
  assert(skipped.from.empty());
  assert(skipped.to.empty());

  ImmichDateRange fixed = resolve_immich_date_filter(
      true, "Fixed Range", 1, "Months", true, 2026, 4, 21,
      "2024-05-01", "2024-05-31");
  assert(build_immich_companion_date_filter_extra("2024-05-10", fixed) ==
         "\"takenAfter\":\"2024-05-10T00:00:00.000Z\","
         "\"takenBefore\":\"2024-05-10T23:59:59.999Z\"");
  assert(portrait_pairing_range_days("Same Day") == 0);
  assert(portrait_pairing_range_days("Within 1 Day") == 1);
  assert(portrait_pairing_range_days("Within 2 Days") == 2);
  assert(portrait_pairing_range_days("Within 3 Days") == 3);
  assert(portrait_pairing_range_days("Within 5 Days") == 5);
  assert(portrait_pairing_range_days("Within 7 Days") == 7);
  assert(portrait_pairing_range_days("Within 14 Days") == 14);
  assert(portrait_pairing_range_days("Within 30 Days") == 30);
  assert(portrait_pairing_range_days("Any Time") == IMMICH_PORTRAIT_PAIR_ANY_TIME);
  ImmichDateRange no_filter;
  assert(build_immich_companion_date_filter_extra("2026-01-01", no_filter, 30) ==
         "\"takenAfter\":\"2025-12-02T00:00:00.000Z\","
         "\"takenBefore\":\"2026-01-31T23:59:59.999Z\"");
  assert(build_immich_companion_date_filter_extra("2026-01-01", no_filter, IMMICH_PORTRAIT_PAIR_ANY_TIME).empty());
  assert(build_immich_companion_date_filter_extra("", fixed, IMMICH_PORTRAIT_PAIR_ANY_TIME) ==
         build_immich_date_filter_extra(fixed));
  assert(build_immich_companion_date_filter_extra("2026-01-01", no_filter, 2) ==
         "\"takenAfter\":\"2025-12-30T00:00:00.000Z\","
         "\"takenBefore\":\"2026-01-03T23:59:59.999Z\"");
  assert(build_immich_companion_date_filter_extra("2024-03-01", no_filter, 1) ==
         "\"takenAfter\":\"2024-02-29T00:00:00.000Z\","
         "\"takenBefore\":\"2024-03-02T23:59:59.999Z\"");
  ImmichDateRange clipped{"2026-04-20", "2026-04-22", false};
  assert(build_immich_companion_date_filter_extra("2026-04-21", clipped, 2) ==
         "\"takenAfter\":\"2026-04-20T00:00:00.000Z\","
         "\"takenBefore\":\"2026-04-22T23:59:59.999Z\"");

  std::vector<ImmichPortraitCompanionCandidate> companion_candidates = {
      {"primary", "2026-04-21T12:00:00", true},
      {"landscape-near", "2026-04-21T12:01:00", false},
      {"portrait-far", "2026-04-23T12:00:00", true},
      {"portrait-close", "2026-04-21T13:00:00", true},
      {"portrait-tie", "2026-04-21T11:00:00", true},
  };
  assert(pick_closest_immich_portrait_companion_asset_id(
             companion_candidates, "primary", "2026-04-21T12:00:00") ==
         "portrait-close");

  assert(build_uuid_json_array(" a, b ,, c ") == "[\"a\",\"b\",\"c\"]");
  assert(immich_source_has_required_ids("All Photos", "", "", ""));
  assert(immich_source_has_required_ids("Favorites", "", "", ""));
  assert(immich_source_has_required_ids("Memories", "", "", ""));
  assert(immich_source_has_required_ids("Album", " a ", "", ""));
  assert(!immich_source_has_required_ids("Album", " , ", "", ""));
  assert(immich_source_has_required_ids("Person", "", " p1 ", ""));
  assert(!immich_source_has_required_ids("Person", "", "", ""));
  assert(immich_source_has_required_ids("Tag", "", "", " t1,t2 "));
  assert(!immich_source_has_required_ids("Tag", "", "", " , "));
  assert(immich_source_setup_title("Album") == "Album source needs setup");
  assert(immich_source_setup_title("Person") == "Person source needs setup");
  assert(immich_source_setup_title("Tag") == "Tag source needs setup");
  assert(immich_source_setup_message("Album") ==
         "Open ESPFrame settings and add at least one album, or choose All Photos.");
  assert(immich_source_setup_message("Person") ==
         "Open ESPFrame settings and add at least one person, or choose All Photos.");
  assert(immich_source_setup_message("Tag") ==
         "Open ESPFrame settings and add at least one tag, or choose All Photos.");
  assert(immich_source_setup_message("Custom") ==
         "Open ESPFrame settings and add IDs to every enabled group, or choose All Photos.");
  assert(!immich_dimensions_are_portrait(1920, 1080, "6", false));
  assert(immich_dimensions_are_portrait(1920, 1080, "6", true));
  assert(immich_dimensions_are_portrait(1080, 1920, "6", false));
  assert(immich_memory_asset_matches_orientation(1080, 1920, "", false, "Portrait Only"));
  assert(!immich_memory_asset_matches_orientation(1920, 1080, "", false, "Portrait Only"));
  assert(immich_memory_asset_matches_orientation(1920, 1080, "", false, "Landscape Only"));
  assert(immich_memory_asset_matches_orientation(1920, 1080, "6", true, "Portrait Only"));
  assert(!immich_memory_asset_matches_orientation(0, 0, "", false, "Landscape Only"));
  assert(pick_one_uuid_from_csv(" a, b ,, c ") == "a");
  assert(select_immich_tag_ids("t1,t2", "Any selected tag") == "t1");
  assert(select_immich_tag_ids("t1,t2", "All selected tags") == "t1,t2");
  assert(build_immich_metadata_count_cache_key(
             "Album", "album-a", "", "", "dates") ==
         "Album|album-a|||dates");
  int album_order_index = 0;
  assert(pick_album_id_for_metadata_search(" a, b, c ", "Album list order", album_order_index) == "a");
  assert(album_order_index == 1);
  assert(pick_album_id_for_metadata_search(" a, b, c ", "Album list order", album_order_index) == "b");
  assert(album_order_index == 2);
  assert(pick_album_id_for_metadata_search(" a, b, c ", "Album list order", album_order_index) == "c");
  assert(album_order_index == 0);
  album_order_index = 9;
  assert(pick_album_id_for_metadata_search(" a, b ", "Album list order", album_order_index) == "a");
  assert(album_order_index == 1);
  assert(pick_album_id_for_metadata_search(" , , ", "Album list order", album_order_index).empty());
  assert(album_order_index == 0);
  album_order_index = 1;
  assert(pick_album_id_for_metadata_search(" a, b, c ", "Random albums", album_order_index) == "a");
  assert(album_order_index == 1);
  assert(build_immich_search_body(1, true, "Favorites", "", "", "").find("\"isFavorite\":true") !=
         std::string::npos);
  assert(build_immich_search_body(1, true, "All Photos", "", "", "").find("\"visibility\":\"timeline\"") !=
         std::string::npos);
  assert(build_immich_search_body(1, false, "Person", "", "p1,p2", "").find("\"personIds\":[\"p1\"]") !=
         std::string::npos);
  assert(build_immich_search_body(1, false, "Tag", "", "", "t1,t2").find("\"tagIds\":[\"t1\",\"t2\"]") !=
         std::string::npos);
  assert(immich_metadata_page_for_total(0) == 1);
  assert(immich_metadata_page_for_total(848) == 1);
  assert(immich_metadata_page_for_total(848, 5) <= 170);
  assert(immich_metadata_page_count_for_total(0) == 1);
  assert(immich_metadata_page_count_for_total(753, 1) == 753);
  assert(immich_metadata_page_count_for_total(753, 5) == 151);
  ImmichRequestState metadata_state;
  initialize_immich_metadata_page_range(metadata_state, 753, 1, true);
  assert(metadata_state.metadata_page_size == 1);
  assert(metadata_state.metadata_max_page == 753);
  assert(metadata_state.metadata_page == 1);
  assert(metadata_state.metadata_page_bound_is_upper);
  metadata_state.metadata_page = 151;
  metadata_state.metadata_max_page = 151;
  assert(retry_empty_immich_metadata_page(metadata_state));
  assert(metadata_state.metadata_max_page == 150);
  assert(metadata_state.metadata_page == 75);
  assert(metadata_state.metadata_empty_page_probes == 1);
  // Probing is internal to the chosen album; it must not advance list order.
  assert(album_order_index == 1);
  metadata_state.metadata_page = 10;
  metadata_state.metadata_max_page = 10;
  for (uint8_t probe = metadata_state.metadata_empty_page_probes;
       probe < MAX_EMPTY_METADATA_PAGE_PROBES; probe++) {
    metadata_state.metadata_page = 10;
    metadata_state.metadata_max_page = 10;
    assert(retry_empty_immich_metadata_page(metadata_state));
  }
  assert(metadata_state.metadata_empty_page_probes == MAX_EMPTY_METADATA_PAGE_PROBES);
  metadata_state.metadata_page = 42;
  metadata_state.metadata_empty_page_probes = MAX_EMPTY_METADATA_PAGE_PROBES;
  assert(retry_empty_immich_metadata_page(metadata_state));
  assert(metadata_state.metadata_page == 1);
  assert(metadata_state.metadata_page1_fallback_attempted);
  assert(!retry_empty_immich_metadata_page(metadata_state));
  metadata_state.register_success();
  assert(metadata_state.metadata_empty_page_probes == 0);
  assert(!metadata_state.metadata_page_bound_is_upper);
  assert(!metadata_state.metadata_page1_fallback_attempted);
  initialize_immich_metadata_page_range(metadata_state, 109, 5, false);
  assert(metadata_state.metadata_max_page == 22);
  assert(!retry_empty_immich_metadata_page(metadata_state));
  assert(!immich_source_uses_metadata_search("All Photos"));
  assert(!immich_source_uses_metadata_search("Favorites"));
  assert(immich_source_uses_metadata_search("Album"));
  assert(!immich_source_uses_metadata_search("Person"));
  assert(!immich_source_uses_metadata_search("Tag"));
  std::string album_metadata = build_immich_metadata_search_body(
      7, 5, true, "Album", "album-a", "", "", "\"takenAfter\":\"2026-01-01T00:00:00.000Z\"");
  assert(album_metadata.find("\"page\":7") != std::string::npos);
  assert(album_metadata.find("\"size\":5") != std::string::npos);
  assert(album_metadata.find("\"visibility\":\"timeline\"") != std::string::npos);
  assert(album_metadata.find("\"albumIds\":[\"album-a\"]") != std::string::npos);
  assert(album_metadata.find("\"withPeople\":true") != std::string::npos);
  assert(album_metadata.find("\"takenAfter\":\"2026-01-01T00:00:00.000Z\"") !=
         std::string::npos);
  assert(build_immich_metadata_search_body(2, 1, true, "All Photos", "", "", "")
             .find("\"page\":2") != std::string::npos);
  assert(build_immich_metadata_search_body(3, 1, true, "Favorites", "", "", "")
             .find("\"isFavorite\":true") != std::string::npos);
  assert(build_immich_metadata_search_body(1, 1, false, "Person", "", "p1", "")
             .find("\"personIds\":[\"p1\"]") != std::string::npos);
  assert(build_immich_metadata_search_body(1, 1, false, "Tag", "", "", "t1,t2")
             .find("\"tagIds\":[\"t1\",\"t2\"]") != std::string::npos);
  std::string companion_search = build_immich_companion_search_body(
      IMMICH_COMPANION_SEARCH_SIZE, "Album", "album-a",
      "\"takenAfter\":\"2026-01-01T00:00:00.000Z\"");
  assert(companion_search.find("\"size\":20") != std::string::npos);
  assert(companion_search.find("\"albumIds\":[\"album-a\"]") != std::string::npos);
  assert(companion_search.find("\"page\"") == std::string::npos);
  assert(companion_search.find("\"withPeople\"") == std::string::npos);
  std::string companion_metadata = build_immich_companion_metadata_search_body(
      3, IMMICH_COMPANION_SEARCH_SIZE, "Album", "album-a",
      "\"takenAfter\":\"2026-01-01T00:00:00.000Z\"");
  assert(companion_metadata.find("\"page\":3") != std::string::npos);
  assert(companion_metadata.find("\"size\":20") != std::string::npos);
  assert(companion_metadata.find("\"albumIds\":[\"album-a\"]") != std::string::npos);
  std::string album_statistics = build_immich_statistics_search_body(
      "Album", "album-a", "", "", "\"takenAfter\":\"2026-01-01T00:00:00.000Z\"");
  assert(album_statistics.find("\"type\":\"IMAGE\"") != std::string::npos);
  assert(album_statistics.find("\"visibility\":\"timeline\"") != std::string::npos);
  assert(album_statistics.find("\"albumIds\":[\"album-a\"]") != std::string::npos);
  assert(album_statistics.find("\"takenAfter\":\"2026-01-01T00:00:00.000Z\"") !=
         std::string::npos);
  assert(album_statistics.find("\"page\"") == std::string::npos);
  assert(album_statistics.find("\"size\"") == std::string::npos);
  assert(build_immich_statistics_search_body("Person", "", "p1", "")
             .find("\"personIds\":[\"p1\"]") != std::string::npos);
  assert(build_immich_statistics_search_body("Tag", "", "", "t1,t2")
             .find("\"tagIds\":[\"t1\",\"t2\"]") != std::string::npos);

  std::vector<ImmichTimelineBucketInfo> large_album_buckets = {
      {"2026-05-01", 848},
      {"2026-04-01", 12},
  };
  ImmichTimelineBucketChoice bucket =
      pick_immich_timeline_bucket_from_choices(large_album_buckets);
  assert(bucket.time_bucket == "2026-05-01");
  assert(bucket.count == 848);
  assert(bucket.page == 1);
  assert(immich_album_page_for_count(848) == 1);
  assert(immich_album_page_for_count(848, 16) <= 53);

  std::vector<ImmichTimelineAssetCandidate> timeline_page = {
      {"video", false, true, 1.0f},
      {"portrait", true, true, 0.75f},
      {"landscape", true, true, 1.5f},
  };
  assert(pick_immich_timeline_asset_id_from_candidates(timeline_page, "Any") == "portrait");
  assert(pick_immich_timeline_asset_id_from_candidates(timeline_page, "Portrait Only") == "portrait");
  assert(pick_immich_timeline_asset_id_from_candidates(timeline_page, "Landscape Only") == "landscape");
  assert(pick_immich_timeline_asset_id_from_candidates({}, "Any").empty());
  assert(pick_immich_timeline_asset_id_from_candidates({{"no-ratio", true, false, 0.0f}},
                                                       "Portrait Only").empty());
}

static void test_smart_filter_helpers() {
  const std::string album1 = "11111111-1111-4111-8111-111111111111";
  const std::string album2 = "22222222-2222-4222-8222-222222222222";
  const std::string person1 = "33333333-3333-4333-8333-333333333333";
  const std::string tag1 = "44444444-4444-4444-8444-444444444444";
  const std::string excluded = "55555555-5555-4555-8555-555555555555";

  assert(immich_api_generation_for_version("3.1.9") == ImmichApiGeneration::V31_FLAT);
  assert(immich_api_generation_for_version("3.2.0") == ImmichApiGeneration::V32_STRUCTURED);
  assert(immich_api_generation_for_version("4.0.0") == ImmichApiGeneration::V32_STRUCTURED);
  assert(immich_api_generation_for_version("unknown") == ImmichApiGeneration::V31_FLAT);
  std::string discovered_version;
  ImmichApiGeneration discovered_generation = ImmichApiGeneration::V31_FLAT;
  assert(parse_immich_server_version(
      "{\"major\":3,\"minor\":2,\"patch\":7}", &discovered_version,
      &discovered_generation));
  assert(discovered_version == "3.2.7");
  assert(discovered_generation == ImmichApiGeneration::V32_STRUCTURED);
  assert(!parse_immich_server_version("{}", &discovered_version, &discovered_generation));
  assert(immich_json_escape("A\"B\\C\n") == "A\\\"B\\\\C\\n");
  assert(is_valid_immich_uuid(album1));
  assert(!is_valid_immich_uuid("not-a-uuid"));
  assert(build_valid_uuid_json_array(album1 + ",bad").find("bad") == std::string::npos);

  const std::string mixed = " , bad,  " + album1 + ",," + album2 + " , " + album1 + ",  ,";
  assert((split_uuid_csv(mixed) == std::vector<std::string>{"bad", album1, album2, album1}));
  assert((split_valid_uuid_csv(mixed) == std::vector<std::string>{album1, album2, album1}));
  assert(count_valid_uuids_up_to(mixed, 0) == 0);
  assert(count_valid_uuids_up_to(mixed, 2) == 2);
  assert(count_valid_uuids_up_to(mixed, 10) == 3);
  assert(count_valid_uuids_up_to(" , ,bad,\t" + album1, 1) == 0);

  ImmichFilterConfig empty;
  assert(!immich_filter_has_missing_enabled_ids(empty));
  ImmichFilterBranch no_branch;
  std::string flat_empty = build_immich_filter_search_body(
      empty, no_branch, ImmichApiGeneration::V31_FLAT, 6, true);
  assert(flat_empty.find("\"type\":\"IMAGE\"") != std::string::npos);
  assert(flat_empty.find("\"visibility\":\"timeline\"") != std::string::npos);
  assert(flat_empty.find("\"filter\"") == std::string::npos);

  ImmichFilterConfig constrained;
  constrained.favorites_enabled = true;
  constrained.location_enabled = true;
  constrained.favorite_mode = "Exclude favorites";
  constrained.taken_after = "2026-01-01T00:00:00.000Z";
  constrained.taken_before = "2026-12-31T23:59:59.999Z";
  constrained.country = "New » Zealand";
  constrained.state = "Wellington";
  constrained.city = "Te Aro";
  std::string flat = build_immich_filter_search_body(
      constrained, no_branch, ImmichApiGeneration::V31_FLAT, 1, false);
  assert(flat.find("\"isFavorite\":false") != std::string::npos);
  assert(flat.find("\"takenAfter\"") != std::string::npos);
  assert(flat.find("\"country\":\"New » Zealand\"") != std::string::npos);
  assert(flat.find("\"filter\"") == std::string::npos);
  assert(immich_filter_location_is_valid(constrained));
  constrained.country.clear();
  assert(immich_filter_location_is_valid(constrained));
  constrained.state.clear();
  assert(immich_filter_location_is_valid(constrained));

  ImmichFilterConfig combined;
  combined.albums_enabled = true;
  combined.people_enabled = true;
  combined.tags_enabled = true;
  combined.favorites_enabled = true;
  combined.rating_enabled = true;
  combined.album_ids = album1 + "," + album2;
  combined.person_ids = person1;
  combined.tag_ids = tag1;
  combined.album_matching = "All selected";
  combined.person_matching = "All selected";
  combined.tag_matching = "Any selected";
  combined.minimum_rating = 4;
  combined.excluded_album_ids = excluded;
  combined.favorite_mode = "Favorites only";
  assert(!immich_filter_has_missing_enabled_ids(combined));
  uint8_t group_index = 0;
  int album_index = 0;
  ImmichFilterBranch all = select_immich_filter_branch(
      combined, group_index, album_index, "Album list order",
      ImmichApiGeneration::V32_STRUCTURED);
  assert(all.group == "All");
  assert(all.album_ids == combined.album_ids);
  std::string structured = build_immich_filter_search_body(
      combined, all, ImmichApiGeneration::V32_STRUCTURED, 10, true, true, 3);
  assert(structured.find("\"page\"") == std::string::npos);
  assert(structured.find("\"filter\":{") != std::string::npos);
  assert(structured.find("\"type\":{\"eq\":\"IMAGE\"}") != std::string::npos);
  assert(structured.find("\"rating\":{\"gte\":4}") != std::string::npos);
  assert(structured.find("\"albumIds\":{\"all\"") != std::string::npos);
  assert(structured.find("\"none\":[\"" + excluded + "\"]") != std::string::npos);
  assert(structured.find("\"visibility\":\"timeline\"") == std::string::npos);
  std::string structured_cursor = build_immich_filter_search_body(
      combined, all, ImmichApiGeneration::V32_STRUCTURED, 10, true, true, 3,
      "cursor token");
  assert(structured_cursor.find("\"page\"") == std::string::npos);
  assert(structured_cursor.find("\"cursor\":\"cursor token\"") != std::string::npos);
  assert(immich_filter_branch_uses_legacy_metadata_search(
      all, ImmichApiGeneration::V31_FLAT));
  assert(!immich_filter_branch_uses_legacy_metadata_search(
      all, ImmichApiGeneration::V32_STRUCTURED));
  assert(immich_filter_branch_uses_metadata_search(
      all, ImmichApiGeneration::V31_FLAT));
  assert(!immich_filter_branch_uses_metadata_search(
      all, ImmichApiGeneration::V32_STRUCTURED));
  std::string statistics = build_immich_filter_statistics_body(
      combined, all, ImmichApiGeneration::V32_STRUCTURED);
  assert(statistics.find("\"size\"") == std::string::npos);
  assert(statistics.find("\"withExif\"") == std::string::npos);
  assert(statistics.find("\"filter\":{") != std::string::npos);
  assert(immich_filter_requires_v32(combined));
  assert(immich_filter_branch_uses_album(all));
  assert(!immich_filter_can_use_album_asset_count(combined, all));

  ImmichFilterConfig album_only;
  album_only.albums_enabled = true;
  album_only.album_ids = album1;
  ImmichFilterBranch album_only_branch;
  album_only_branch.group = "Album";
  album_only_branch.album_ids = album1;
  assert(immich_filter_can_use_album_asset_count(album_only, album_only_branch));
  album_only.favorite_mode = "Favorites only";
  album_only.favorites_enabled = true;
  assert(!immich_filter_can_use_album_asset_count(album_only, album_only_branch));
  album_only.favorite_mode = "Any";
  album_only.taken_after = "2026-01-01T00:00:00.000Z";
  assert(!immich_filter_can_use_album_asset_count(album_only, album_only_branch));
  album_only.taken_after.clear();
  album_only_branch.person_ids = person1;
  assert(!immich_filter_can_use_album_asset_count(album_only, album_only_branch));

  ImmichFilterConfig intersecting_any;
  intersecting_any.albums_enabled = true;
  intersecting_any.people_enabled = true;
  intersecting_any.album_ids = album1 + "," + album2;
  intersecting_any.person_ids = person1 + "," + excluded;
  intersecting_any.album_matching = "Any selected";
  intersecting_any.person_matching = "Any selected";
  intersecting_any.inclusion_matching = "Match all enabled groups";
  assert(immich_filter_requires_v32(intersecting_any));
  ImmichFilterBranch complete_intersection = select_immich_filter_branch(
      intersecting_any, group_index, album_index, "Album list order",
      ImmichApiGeneration::V32_STRUCTURED);
  assert(complete_intersection.group == "All");
  assert(complete_intersection.album_ids == album1);
  assert(complete_intersection.person_ids == intersecting_any.person_ids);
  std::string complete_intersection_body = build_immich_filter_search_body(
      intersecting_any, complete_intersection, ImmichApiGeneration::V32_STRUCTURED,
      10, true);
  assert(complete_intersection_body.find("\"albumIds\":{\"any\":[\"" + album1 +
                                         "\"]}") != std::string::npos);
  assert(complete_intersection_body.find("\"personIds\":{\"any\":[\"" + person1 +
                                         "\",\"" + excluded + "\"]}") != std::string::npos);
  ImmichFilterBranch sampled_flat_intersection = select_immich_filter_branch(
      intersecting_any, group_index, album_index, "Album list order",
      ImmichApiGeneration::V31_FLAT);
  assert(split_valid_uuid_csv(sampled_flat_intersection.person_ids).size() == 1);
  ImmichFilterConfig intersecting_any_tags = intersecting_any;
  intersecting_any_tags.people_enabled = false;
  intersecting_any_tags.person_ids.clear();
  intersecting_any_tags.tags_enabled = true;
  intersecting_any_tags.tag_ids = tag1 + "," + excluded;
  intersecting_any_tags.tag_matching = "Any selected";
  assert(immich_filter_requires_v32(intersecting_any_tags));
  intersecting_any.inclusion_matching = "Match any enabled group";
  assert(!immich_filter_requires_v32(intersecting_any));

  ImmichFilterConfig retry_any_person;
  retry_any_person.people_enabled = true;
  retry_any_person.person_ids = person1 + "," + excluded;
  retry_any_person.person_matching = "Any selected person";
  retry_any_person.inclusion_matching = "Match any enabled group";
  uint8_t retry_group_index = 0;
  int retry_album_index = 0;
  ImmichFilterBranch structured_any_person = select_immich_filter_branch(
      retry_any_person, retry_group_index, retry_album_index, "Random albums",
      ImmichApiGeneration::V32_STRUCTURED);
  assert(split_valid_uuid_csv(structured_any_person.person_ids).size() == 1);
  std::string structured_any_person_body = build_immich_filter_search_body(
      retry_any_person, structured_any_person, ImmichApiGeneration::V32_STRUCTURED,
      10, false);
  assert(structured_any_person_body.find("\"personIds\":{\"any\":[\"") != std::string::npos);
  assert(structured_any_person_body.find(person1 + "\",\"" + excluded) == std::string::npos);
  uint8_t empty_id_attempts = 0;
  assert(retry_next_any_selected_id(
      retry_any_person, ImmichApiGeneration::V32_STRUCTURED,
      empty_id_attempts, structured_any_person));
  assert(structured_any_person.person_ids == retry_any_person.person_ids);

  ImmichFilterConfig tag_scope_config = intersecting_any;
  tag_scope_config.tags_enabled = true;
  tag_scope_config.tag_ids = tag1 + "," + excluded;
  tag_scope_config.tag_matching = "Any selected tag";
  ImmichFilterBranch tag_scope_branch = complete_intersection;
  tag_scope_branch.tag_ids = tag_scope_config.tag_ids;
  assert(immich_filter_branch_requires_tag_scope_resolution(
      tag_scope_config, tag_scope_branch, ImmichApiGeneration::V32_STRUCTURED));
  assert(!immich_filter_branch_requires_tag_scope_resolution(
      tag_scope_config, tag_scope_branch, ImmichApiGeneration::V31_FLAT));
  tag_scope_config.tag_matching = "All selected tags";
  assert(!immich_filter_branch_requires_tag_scope_resolution(
      tag_scope_config, tag_scope_branch, ImmichApiGeneration::V32_STRUCTURED));

  retry_group_index = 0;
  ImmichFilterBranch flat_any_person = select_immich_filter_branch(
      retry_any_person, retry_group_index, retry_album_index, "Random albums",
      ImmichApiGeneration::V31_FLAT);
  const std::string first_flat_person = flat_any_person.person_ids;
  empty_id_attempts = 0;
  assert(retry_next_any_selected_id(
      retry_any_person, ImmichApiGeneration::V31_FLAT,
      empty_id_attempts, flat_any_person));
  assert(flat_any_person.person_ids != first_flat_person);
  assert(!retry_next_any_selected_id(
      retry_any_person, ImmichApiGeneration::V31_FLAT,
      empty_id_attempts, flat_any_person));

  ImmichFilterConfig all_albums_only;
  all_albums_only.albums_enabled = true;
  all_albums_only.album_ids = album1 + "," + album2;
  all_albums_only.album_matching = "All selected albums";
  assert(immich_filter_requires_v32(all_albums_only));
  all_albums_only.album_ids = album1;
  assert(!immich_filter_requires_v32(all_albums_only));
  all_albums_only.album_ids = album1 + "," + album2;
  all_albums_only.albums_enabled = false;
  assert(!immich_filter_requires_v32(all_albums_only));

  ImmichFilterConfig missing_enabled_ids;
  missing_enabled_ids.albums_enabled = true;
  assert(immich_filter_has_missing_enabled_ids(missing_enabled_ids));
  missing_enabled_ids.album_ids = album1;
  assert(!immich_filter_has_missing_enabled_ids(missing_enabled_ids));
  missing_enabled_ids.people_enabled = true;
  assert(immich_filter_has_missing_enabled_ids(missing_enabled_ids));
  missing_enabled_ids.person_ids = person1;
  missing_enabled_ids.tags_enabled = true;
  missing_enabled_ids.tag_ids = "not-a-uuid";
  assert(immich_filter_has_missing_enabled_ids(missing_enabled_ids));
  missing_enabled_ids.tag_ids = tag1;
  assert(!immich_filter_has_missing_enabled_ids(missing_enabled_ids));

  ImmichFilterConfig exclusion_only;
  exclusion_only.albums_enabled = true;
  exclusion_only.excluded_album_ids = excluded;
  assert(!immich_filter_has_missing_enabled_ids(exclusion_only));
  ImmichFilterBranch exclusion_branch;
  std::string exclusion_body = build_immich_filter_search_body(
      exclusion_only, exclusion_branch, ImmichApiGeneration::V32_STRUCTURED, 10, false);
  assert(exclusion_body.find("\"albumIds\":{\"none\":[\"" + excluded) != std::string::npos);

  ImmichFilterConfig disabled_values;
  disabled_values.favorite_mode = "Favorites only";
  disabled_values.minimum_rating = 5;
  disabled_values.country = "New Zealand";
  disabled_values.state = "Wellington";
  disabled_values.city = "Wellington";
  std::string disabled_body = build_immich_filter_search_body(
      disabled_values, no_branch, ImmichApiGeneration::V32_STRUCTURED, 1, false);
  assert(disabled_body.find("isFavorite") == std::string::npos);
  assert(disabled_body.find("rating") == std::string::npos);
  assert(disabled_body.find("country") == std::string::npos);

  combined.inclusion_matching = "Match any enabled group";
  ImmichFilterBranch first = select_immich_filter_branch(
      combined, group_index, album_index, "Album list order", ImmichApiGeneration::V31_FLAT);
  ImmichFilterBranch second = select_immich_filter_branch(
      combined, group_index, album_index, "Album list order", ImmichApiGeneration::V31_FLAT);
  ImmichFilterBranch third = select_immich_filter_branch(
      combined, group_index, album_index, "Album list order", ImmichApiGeneration::V31_FLAT);
  ImmichFilterBranch fourth = select_immich_filter_branch(
      combined, group_index, album_index, "Album list order", ImmichApiGeneration::V31_FLAT);
  assert(first.group == "Album");
  assert(second.group == "Person");
  assert(third.group == "Tag");
  assert(fourth.group == "Album");
  assert(first.album_ids == combined.album_ids);  // All-selected within the sampled group.
  assert(second.album_ids.empty() && !second.person_ids.empty());
  assert(third.person_ids.empty() && !third.tag_ids.empty());

  ImmichFilterConfig legacy;
  assert(legacy_source_for_filter(legacy) == "All Photos");
  legacy.favorite_mode = "Favorites only";
  legacy.favorites_enabled = true;
  assert(legacy_source_for_filter(legacy) == "Favorites");
  legacy.favorite_mode = "Any";
  legacy.albums_enabled = true;
  legacy.album_ids = album1;
  assert(legacy_source_for_filter(legacy) == "Album");
  legacy.minimum_rating = 1;
  legacy.rating_enabled = true;
  assert(legacy_source_for_filter(legacy) == "Custom");

  for (const std::string &source : {"All Photos", "Favorites", "Album", "Person", "Tag", "Memories"}) {
    ImmichFilterConfig migrated;
    migrated.album_ids = album1;
    migrated.person_ids = person1;
    migrated.tag_ids = tag1;
    migrated.taken_after = "2020-01-01T00:00:00.000Z";
    bool notice = false;
    apply_legacy_source_to_filter(source, &migrated, &notice);
    assert(migrated.albums_enabled == (source == "Album"));
    assert(migrated.people_enabled == (source == "Person"));
    assert(migrated.tags_enabled == (source == "Tag"));
    assert(migrated.favorite_mode == (source == "Favorites" ? "Favorites only" : "Any"));
    assert(notice == (source == "Memories"));
    assert(migrated.album_ids == album1 && migrated.person_ids == person1 && migrated.tag_ids == tag1);
    assert(!migrated.taken_after.empty());
  }
}

static void test_immich_request_state() {
  ImmichRequestState state;
  assert(!state.cooldown_active(100));
  assert(state.retry_delay_ms == 2000);
  assert(state.random_request_is_current());
  state.begin_random_request();
  assert(state.random_request_is_current());
  state.invalidate_photo_source_requests();
  assert(!state.random_request_is_current());
  state.begin_random_request();
  assert(state.random_request_is_current());
  uint32_t source_generation = state.photo_source_generation;
  state.reset();
  assert(state.photo_source_generation == source_generation + 1);
  assert(!state.random_request_is_current());
  assert(!state.filter_apply_pending);
  state.filter_apply_pending = true;
  state.reset();
  assert(!state.filter_apply_pending);
  assert(!state.register_capability_discovery_failure());
  assert(!state.register_capability_discovery_failure());
  assert(state.register_capability_discovery_failure());
  assert(state.capability_discovery_failures == IMMICH_CAPABILITY_DISCOVERY_MAX_ATTEMPTS);
  assert(state.server_version_discovered);
  state.register_capability_discovery_success();
  assert(state.capability_discovery_failures == 0);
  assert(state.server_version_discovered);
  uint32_t cached_total = 0;
  bool cached_upper_bound = false;
  assert(!state.find_metadata_count("album-a", 1000, &cached_total, &cached_upper_bound));
  state.remember_metadata_count("album-a", 123, true, 1000);
  assert(state.find_metadata_count("album-a", 1000, &cached_total, &cached_upper_bound));
  assert(cached_total == 123);
  assert(cached_upper_bound);
  assert(state.find_metadata_count(
      "album-a", 1000 + IMMICH_METADATA_COUNT_CACHE_TTL_MS - 1,
      &cached_total, &cached_upper_bound));
  assert(!state.find_metadata_count(
      "album-a", 1000 + IMMICH_METADATA_COUNT_CACHE_TTL_MS,
      &cached_total, &cached_upper_bound));
  state.remember_metadata_count("album-a", 99, false, 2000);
  assert(state.find_metadata_count("album-a", 2000, &cached_total, &cached_upper_bound));
  assert(cached_total == 99);
  assert(!cached_upper_bound);

  state.begin_memory_search();
  assert(state.memory_request_is_current());
  assert(state.memory_window_offset == -2);
  assert(state.memory_asset_id.empty());
  const uint32_t first_memory_generation = state.memory_request_generation;
  state.begin_memory_search(2, false);
  assert(state.memory_request_generation != first_memory_generation);
  assert(!state.memory_request_is_current(first_memory_generation));
  assert(state.memory_request_is_current(state.memory_request_generation));
  state.invalidate_photo_source_requests();
  assert(!state.memory_request_is_current());
  state.begin_memory_search();
  assert(state.memory_request_is_current());
  assert(!state.memory_request_is_current(first_memory_generation));
  assert(state.memory_request_is_current(state.memory_request_generation));
  state.begin_filter_scope_request(1, "stale-asset", "stale-tag");
  assert(state.filter_scope_request_pending());
  assert(state.filter_scope_request_is_current());
  state.invalidate_photo_source_requests();
  assert(!state.filter_scope_request_is_current());
  state.clear_filter_scope_request();
  assert(!state.filter_scope_request_pending());
  state.add_memory_image("asset-a");
  assert(state.memory_image_count == 1);
  state.add_memory_image("landscape", false);
  assert(state.memory_image_count == 1);
  assert(state.memory_asset_id == "asset-a");
  state.add_memory_image("");
  assert(state.memory_image_count == 1);
  state.add_memory_image("asset-b");
  assert(state.memory_image_count == 2);
  // One candidate is kept and replaced with probability 1/n; the stubbed
  // esp_random() always returns zero, so every replacement roll succeeds and the
  // most recent asset wins.
  assert(state.memory_asset_id == "asset-b");
  assert(state.reject_memory_asset("asset-b"));
  state.begin_memory_search(2, false);
  state.add_memory_image("asset-b");
  assert(state.memory_image_count == 0);
  state.add_memory_image("asset-c");
  assert(state.memory_image_count == 1);
  assert(state.memory_asset_id == "asset-c");
  state.begin_memory_search();
  state.add_memory_image("asset-b");
  assert(state.memory_image_count == 1);
  assert(state.advance_memory_window());
  assert(state.memory_window_offset == -1);
  state.begin_memory_search(0);
  assert(state.memory_window_offset == 0);
  assert(!state.advance_memory_window());
  state.begin_memory_search(7);
  assert(state.memory_window_offset == -7);
  for (int offset = -7; offset < 7; offset++) assert(state.advance_memory_window());
  assert(state.memory_window_offset == 7);
  assert(!state.advance_memory_window());
  assert(immich_memories_source_active("Memories"));
  assert(!immich_memories_source_active("All Photos"));
  assert(immich_memories_window_days("Same Day") == 0);
  assert(immich_memories_window_days("Within 1 Day") == 1);
  assert(immich_memories_window_days("Within 2 Days") == 2);
  assert(immich_memories_window_days("Within 3 Days") == 3);
  assert(immich_memories_window_days("Within 7 Days") == 7);

  assert(state.register_request_error() == 1);
  assert(state.prepare_retry_delay() == 2000);
  assert(state.register_request_error() == 2);
  assert(state.prepare_retry_delay() == 5000);
  assert(state.retry_available(3));
  assert(state.register_request_error() == 3);
  assert(!state.retry_available(3));
  assert(state.prepare_retry_delay() == 10000);

  state.reset();
  assert(state.register_fetch_failure(1000) == 3000);
  assert(state.cooldown_active(3999));
  assert(!state.cooldown_active(4000));
  assert(state.register_fetch_failure(5000) == 3000);
  assert(state.register_fetch_failure(9000) == 7000);
  assert(state.consecutive_failures == 3);

  state.register_success();
  assert(state.consecutive_failures == 0);
  assert(state.api_retries == 0);
  assert(!state.cooldown_active(9001));

  state.record_http_failure(503, 10000);
  assert(state.last_http_status == 503);
  assert(state.failure_window_started_ms == 10000);
  assert(state.cooldown_active(39999));
  state.reset_retries_and_pause(50000, 2500);
  assert(state.api_retries == 0);
  assert(state.cooldown_active(52499));

  state.reset();
  for (int i = 0; i < 4; i++) state.register_download_failure(60000 + i);
  assert(state.consecutive_failures == 4);
  assert(state.retry_cooldown_until_ms == 70003);
}

static SlotMeta make_slot(const std::string &asset_id, bool portrait) {
  SlotMeta meta;
  meta.asset_id = asset_id;
  meta.pending_asset_id = asset_id;
  meta.image_url = "https://example.test/" + asset_id;
  meta.datetime = "2026-04-21T12:34:56";
  meta.is_portrait = portrait;
  return meta;
}

static void test_slideshow_slot_actions() {
  SlotFlags flags;
  int noncritical_count = 0;
  int retries = 2;
  bool displayed = false;
  DisplayMeta current;
  PortraitState portrait;
  int companion_slot = -1;
  std::string search_datetime;
  std::string primary_asset_id;

  SlotMeta active = make_slot("landscape", false);
  flags.fetch_in_flight[0] = true;
  SlideshowAction action = SlideshowController::handle_slot_download_finished(
      0, active, flags, noncritical_count, retries, 0, true, displayed, current,
      portrait, companion_slot, -1, search_datetime, primary_asset_id);
  assert(action == SLIDESHOW_ACTION_DISPLAY_CURRENT);
  assert(active.ready);
  assert(displayed);
  assert(current.asset_id == "landscape");
  assert(!flags.fetch_in_flight[0]);
  assert(retries == 0);

  displayed = false;
  current = DisplayMeta{};
  SlotMeta active_portrait = make_slot("portrait-active", true);
  action = SlideshowController::handle_slot_download_finished(
      1, active_portrait, flags, noncritical_count, retries, 1, true, displayed, current,
      portrait, companion_slot, -1, search_datetime, primary_asset_id);
  assert(action == SLIDESHOW_ACTION_START_ACTIVE_PAIR);
  assert(!displayed);
  assert(current.asset_id.empty());

  SlotMeta queued_portrait = make_slot("portrait-prefetch", true);
  action = SlideshowController::handle_slot_download_finished(
      2, queued_portrait, flags, noncritical_count, retries, 0, true, displayed, current,
      portrait, companion_slot, -1, search_datetime, primary_asset_id);
  assert(action == SLIDESHOW_ACTION_FETCH_COMPANION);
  assert(companion_slot == 2);
  assert(search_datetime == queued_portrait.datetime);
  assert(primary_asset_id == queued_portrait.asset_id);

  SlotMeta stale = make_slot("new", false);
  stale.pending_asset_id = "old";
  flags.fetch_in_flight[0] = true;
  action = SlideshowController::handle_slot_download_finished(
      0, stale, flags, noncritical_count, retries, 0, true, displayed, current,
      portrait, companion_slot, -1, search_datetime, primary_asset_id);
  assert(action == SLIDESHOW_ACTION_NONE);
  assert(!stale.ready);
  assert(!flags.fetch_in_flight[0]);
}

static void test_compact_queue_slots_and_wraparound() {
  SlideshowCommandQueue commands;
  for (int round = 0; round < 3; ++round) {
    for (size_t i = 0; i < SlideshowCommandQueue::CAPACITY; ++i) {
      assert(commands.push(SLIDESHOW_COMMAND_FETCH_INTO_SLOT, int(i % 4) - 1, UINT32_MAX));
    }
    assert(!commands.push(SLIDESHOW_COMMAND_FETCH_INTO_SLOT, 0));
    for (size_t i = 0; i < SlideshowCommandQueue::CAPACITY; ++i) {
      SlideshowCommand command;
      assert(commands.pop(command));
      assert(command.slot == int(i % 4) - 1);
      assert(command.delay_ms == UINT32_MAX);
      assert(command.kind == SLIDESHOW_COMMAND_FETCH_INTO_SLOT);
      // Keep the queue full while moving the head through its ring storage.
      if (i == 0) assert(commands.push(SLIDESHOW_COMMAND_LOG_DIAG));
    }
    SlideshowCommand command;
    assert(commands.pop(command) && command.slot == -1);
    assert(commands.empty());
  }
  FetchQueue fetches;
  for (int slot = -1; slot <= 2; ++slot)
    assert(fetches.enqueue(FETCH_JOB_SLOT, slot, uint8_t(slot + 1), UINT32_MAX));
  for (int slot = 2; slot >= -1; --slot) {
    FetchJob job;
    assert(fetches.pop(job));
    assert(job.slot == slot && job.priority == slot + 1);
    assert(job.queued_ms == UINT32_MAX);
  }
  assert(fetches.empty());
}

static void test_fetch_queue_and_error_handling() {
  SlotMeta slot0 = make_slot("active", false);
  SlotMeta slot1 = make_slot("next", false);
  SlotMeta slot2 = make_slot("next-next", false);
  slot0.ready = true;
  slot1.ready = false;
  slot2.ready = false;

  SlotFlags flags;
  flags.fetch_in_flight[2] = true;
  FetchQueue queue;
  assert(SlideshowController::enqueue_prefetch_slots(queue, 0, slot0, slot1, slot2, flags, 1234));
  FetchJob job;
  assert(queue.pop(job));
  assert(job.kind == FETCH_JOB_SLOT);
  assert(job.slot == 1);
  assert(job.priority == 20);
  assert(job.queued_ms == 1234);
  assert(queue.empty());

  int noncritical_count = 1;
  std::string reason;
  int last_downloaded = -1;
  flags.fetch_in_flight[1] = true;
  flags.fetch_started_ms[1] = 4321;
  flags.noncritical_update[1] = true;
  SlideshowController::handle_slot_download_error(
      1, flags, noncritical_count, reason, last_downloaded, "slot1 image error");
  assert(!flags.fetch_in_flight[1]);
  assert(flags.fetch_started_ms[1] == 0);
  assert(!flags.noncritical_update[1]);
  assert(noncritical_count == 0);
  assert(reason == "slot1 image error");
  assert(last_downloaded == 1);
}

static void test_slideshow_component_commands() {
  EspFrameSlideshow slideshow;
  assert(!slideshow.has_command());
  slideshow.state().slot0 = make_slot("state-owned", false);
  slideshow.state().active_slot = 2;
  slideshow.state().portrait.workflow_busy = true;
  assert(slideshow.emit_command(SLIDESHOW_COMMAND_DISPLAY_CURRENT, 2));
  slideshow.reset_state();
  assert(slideshow.state().slot0.asset_id.empty());
  assert(slideshow.state().active_slot == 0);
  assert(!slideshow.state().portrait.workflow_busy);
  assert(!slideshow.has_command());

  assert(slideshow.emit_command(SLIDESHOW_COMMAND_DISPLAY_CURRENT, 1));
  assert(slideshow.emit_action(SLIDESHOW_ACTION_PREFETCH, 2));
  assert(slideshow.command_count() == 2);

  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_CURRENT);
  assert(cmd.slot == 1);
  assert(cmd.delay_ms == 0);

  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_PREFETCH_AFTER_DELAY);
  assert(cmd.slot == 2);
  assert(cmd.delay_ms == 500);
  assert(!slideshow.has_command());

  auto &state = slideshow.state();
  state.slot0 = make_slot("active-landscape", false);
  state.download_retries = 1;
  state.slot_flags.fetch_in_flight[0] = true;

  assert(slideshow.on_slot_download_finished(0, true) == SLIDESHOW_ACTION_DISPLAY_CURRENT);
  assert(state.slot0.ready && state.active_slot_displayed);
  assert(state.download_retries == 0 && !state.slot_flags.fetch_in_flight[0]);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_CURRENT);
  assert(cmd.slot == 0);

  state.slot_flags.fetch_in_flight[2] = true;
  state.slot2 = make_slot("background", false);
  slideshow.on_slot_download_error(2, "slot2 image error");
  assert(state.diagnostic_reason == "slot2 image error");
  assert(state.last_downloaded_slot == 2);
  assert(!state.slot_flags.fetch_in_flight[2]);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_DIAG);
  assert(cmd.slot == 2);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_HANDLE_SLOT_DOWNLOAD_ERROR);
  assert(cmd.slot == 2);
  assert(!slideshow.has_command());

  state.slot2.ready = true;
  const auto retry = slideshow.recover_slot_download(2);
  assert(retry.slot == 2 && retry.attempt == 1 && retry.retry);
  assert(!state.slot2.ready && state.slot2.asset_id.empty());
  assert(state.slot2.pending_asset_id.empty() && state.slot2.image_url.empty());
  assert(state.download_retries == 1);
  const auto cooldown = slideshow.recover_slot_download(2);
  assert(cooldown.slot == 2 && cooldown.attempt == 2 && !cooldown.retry);
  assert(state.download_retries == 0);
}

static void test_slideshow_component_prefetch_and_deferred_updates() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.slot0 = make_slot("active", false);
  state.slot1 = make_slot("next", false);
  state.slot2 = make_slot("next-next", false);
  state.slot0.ready = true;
  state.active_slot_displayed = true;
  auto &flags = state.slot_flags;
  auto &last_prefetch = state.last_prefetch_start_ms;
  auto &target_slot = state.target_slot;

  bool queued = slideshow.request_prefetch(false, false, 1000);
  assert(queued);
  assert(target_slot == 1);
  assert(last_prefetch == 1000);
  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_FETCH_INTO_SLOT);
  assert(cmd.slot == 1);

  queued = slideshow.request_prefetch(false, false, 1200);
  assert(!queued);
  assert(!slideshow.has_command());

  state.active_slot_displayed = false;
  queued = slideshow.request_prefetch(false, false, 2000);
  assert(!queued);
  assert(!slideshow.has_command());

  state.active_slot_displayed = true;
  flags.fetch_in_flight[2] = true;
  queued = slideshow.request_prefetch(false, false, 2600);
  assert(!queued);
  assert(!slideshow.has_command());
  flags.fetch_in_flight[2] = false;

  auto &noncritical_count = state.noncritical_remote_updates_in_flight;
  bool update = slideshow.request_deferred_slot_update(1);
  assert(update);
  assert(noncritical_count == 1);
  assert(flags.noncritical_update[1]);
  assert(flags.fetch_in_flight[1]);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_UPDATE_SLOT_IMAGE);
  assert(cmd.slot == 1);

  slideshow.defer_slot_update_due_to_busy(1);
  assert(!flags.fetch_in_flight[1]);
  assert(flags.fetch_started_ms[1] == 0);
  assert(!flags.noncritical_update[1]);
  assert(noncritical_count == 0);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_PREFETCH_AFTER_DELAY);
  assert(cmd.slot == 1);

  state.portrait.workflow_busy = true;
  update = slideshow.request_deferred_slot_update(2);
  assert(!update);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_PREFETCH_AFTER_DELAY);

  assert(!slideshow.request_preload_update(EspFrameSlideshow::PortraitSide::LEFT));
  assert(!slideshow.has_command());
  auto &preload_in_flight = state.preload_noncritical_in_flight;
  state.portrait_preload_slot = 1;
  state.portrait.workflow_busy = false;
  update = slideshow.request_preload_update(EspFrameSlideshow::PortraitSide::LEFT);
  assert(update);
  assert(preload_in_flight);
  assert(noncritical_count == 1);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_UPDATE_PRELOAD_LEFT);

  state.portrait.workflow_busy = true;
  update = slideshow.request_preload_update(EspFrameSlideshow::PortraitSide::RIGHT);
  assert(!update);
  assert(!preload_in_flight);
  assert(noncritical_count == 0);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_PREFETCH_AFTER_DELAY);
}

static void test_slideshow_pipeline_watchdog() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.active_slot = 1;
  state.target_slot = 2;
  state.active_slot_displayed = true;
  state.slot1 = make_slot("visible", false);
  state.slot1.ready = true;
  copy_slot_to_display(state.slot1, state.current_display);
  state.slot_flags.fetch_in_flight[2] = true;
  state.slot_flags.fetch_started_ms[2] = 1000;
  state.slot_flags.noncritical_update[2] = true;
  state.noncritical_remote_updates_in_flight = 2;
  state.preload_noncritical_in_flight = true;
  state.portrait.workflow_busy = true;
  state.portrait_preload_slot = 2;
  state.portrait_preload_left_ready = true;
  state.portrait_preload_right_ready = false;
  state.companion_target_slot = 2;
  state.portrait_companion_url = "https://example.test/companion";
  state.rejected_fetch_target = 0;
  assert(slideshow.emit_command(SLIDESHOW_COMMAND_FETCH_INTO_SLOT, 2));

  assert(!slideshow.pipeline_watchdog_timed_out(1000, true, true));
  assert(state.pipeline_blocked_tracking);
  assert(!slideshow.pipeline_watchdog_timed_out(
      1000 + EspFrameSlideshow::PIPELINE_STALL_TIMEOUT_MS - 1, true, true));
  assert(slideshow.pipeline_watchdog_timed_out(
      1000 + EspFrameSlideshow::PIPELINE_STALL_TIMEOUT_MS, true, true));

  slideshow.recover_stalled_pipeline();
  assert(state.active_slot == 1);
  assert(state.active_slot_displayed);
  assert(state.slot1.ready);
  assert(state.current_display.asset_id == "visible");
  assert(state.target_slot == 1);
  assert(!any_slot_fetch_in_flight(state.slot_flags));
  assert(!state.slot_flags.noncritical_update[2]);
  assert(state.noncritical_remote_updates_in_flight == 0);
  assert(!state.preload_noncritical_in_flight);
  assert(!state.portrait.workflow_busy);
  assert(state.portrait_preload_slot == -1);
  assert(state.companion_target_slot == -1);
  assert(state.portrait_companion_url.empty());
  assert(state.rejected_fetch_target == -1);
  assert(!state.pipeline_blocked_tracking);
  assert(!slideshow.has_command());

  assert(!slideshow.pipeline_watchdog_timed_out(5000, true, true));
  assert(state.pipeline_blocked_tracking);
  assert(!slideshow.pipeline_watchdog_timed_out(6000, false, true));
  assert(!state.pipeline_blocked_tracking);
  assert(!slideshow.pipeline_watchdog_timed_out(7000, true, true));
  assert(!slideshow.pipeline_watchdog_timed_out(8000, true, false));
  assert(!state.pipeline_blocked_tracking);

  const uint32_t wrap_start = 0xFFFFFF00u;
  assert(!slideshow.pipeline_watchdog_timed_out(wrap_start, true, true));
  const uint32_t wrap_timeout = wrap_start + EspFrameSlideshow::PIPELINE_STALL_TIMEOUT_MS;
  assert(slideshow.pipeline_watchdog_timed_out(wrap_timeout, true, true));
}

static void test_slideshow_component_portrait_flow() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  auto &slot0 = state.slot0;
  slot0 = make_slot("portrait-active", true);
  slot0.companion_url = "https://example.test/companion";
  SlotMeta slot1 = make_slot("slot1", false);
  SlotMeta slot2 = make_slot("slot2", false);
  auto &portrait = slideshow.state().portrait;
  auto &displayed = slideshow.state().active_slot_displayed;
  const auto &primary_id = state.portrait_primary_asset_id;
  const auto &companion_url = state.portrait_companion_url;
  const auto &search_datetime = state.portrait_search_datetime;
  auto &companion_slot = state.companion_target_slot;

  bool started = slideshow.start_active_portrait();
  assert(started);
  assert(portrait.workflow_busy);
  assert(portrait.companion_found);
  assert(portrait.left_requested);
  assert(primary_id == "portrait-active");
  assert(companion_url == slot0.companion_url);

  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_PORTRAIT_LEFT);
  assert(cmd.slot == 0);

  slideshow.on_portrait_download_finished(EspFrameSlideshow::PortraitSide::LEFT);
  assert(portrait.left_ready);
  assert(!portrait.left_requested);
  assert(portrait.right_requested);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_PORTRAIT_RIGHT);

  slideshow.on_portrait_download_finished(EspFrameSlideshow::PortraitSide::RIGHT);
  assert(portrait.right_ready);
  assert(!portrait.right_requested);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_PORTRAIT_PAIR);

  portrait = PortraitState{};
  auto &no_companion = slot0;
  no_companion = make_slot("portrait-search", true);
  no_companion.companion_url = "";
  bool search_started = slideshow.start_active_portrait();
  assert(search_started);
  assert(portrait.workflow_busy);
  assert(!portrait.companion_found);
  assert(companion_url.empty());
  assert(search_datetime == no_companion.datetime);
  assert(companion_slot == 0);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DEFER_COMPANION_SEARCH);

  const auto &reason = slideshow.state().diagnostic_reason;
  portrait.left_requested = true;
  slideshow.on_portrait_download_error(EspFrameSlideshow::PortraitSide::LEFT, false);
  assert(reason == "portrait left error");
  assert(displayed);
  assert(!portrait.workflow_busy);
  assert(portrait.no_companion_active);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_DIAG);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_CURRENT);
  slideshow.after_display_current(true);
  assert(!slideshow.has_command());

  portrait = PortraitState{};
  portrait.workflow_busy = true;
  portrait.companion_found = true;
  portrait.left_ready = true;
  portrait.right_requested = true;
  displayed = false;
  slideshow.on_portrait_download_error(EspFrameSlideshow::PortraitSide::RIGHT, false);
  assert(reason == "portrait right error");
  assert(displayed);
  assert(!portrait.workflow_busy);
  assert(portrait.no_companion_active);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_DIAG);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_CURRENT);
  slideshow.after_display_current(true);
  assert(!slideshow.has_command());

  // A transient pair download failure can occur while the previous image is
  // still visible. It must release the workflow gate or slideshow advancement
  // remains blocked indefinitely.
  portrait = PortraitState{};
  portrait.workflow_busy = true;
  portrait.left_requested = true;
  displayed = true;
  slideshow.on_portrait_download_error(EspFrameSlideshow::PortraitSide::LEFT, false);
  assert(displayed);
  assert(!portrait.workflow_busy);
  assert(!portrait.left_requested);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_DIAG);
  assert(!slideshow.has_command());

  portrait = PortraitState{};
  portrait.workflow_busy = true;
  portrait.right_requested = true;
  slideshow.on_portrait_download_error(EspFrameSlideshow::PortraitSide::RIGHT, false);
  assert(displayed);
  assert(!portrait.workflow_busy);
  assert(!portrait.right_requested);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_DIAG);
  assert(!slideshow.has_command());
}

static void test_slideshow_component_preload_flow() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.active_slot = 1;
  state.portrait_preload_slot = 1;
  state.slot1.companion_url = "https://example.test/preload-companion";
  state.preload_noncritical_in_flight = true;
  state.noncritical_remote_updates_in_flight = 1;

  slideshow.on_preload_right_finished();
  assert(!state.portrait_preload_right_ready);
  assert(!slideshow.has_command());

  slideshow.on_preload_left_finished();
  assert(state.portrait_preload_left_ready);
  assert(state.preload_noncritical_in_flight);
  assert(state.noncritical_remote_updates_in_flight == 1);
  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_PRELOAD_RIGHT && cmd.slot == 1);

  slideshow.on_preload_right_finished();
  assert(state.portrait_preload_right_ready);
  assert(!state.preload_noncritical_in_flight);
  assert(state.noncritical_remote_updates_in_flight == 0);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_PRELOADED_PAIR && cmd.slot == 1);

  slideshow.invalidate_filter_slots();
  slideshow.on_preload_left_finished();
  slideshow.on_preload_right_finished();
  slideshow.on_portrait_preload_error(EspFrameSlideshow::PortraitSide::RIGHT, 100, true);
  assert(!state.portrait_preload_left_ready && !state.portrait_preload_right_ready);
  assert(!slideshow.has_command());
}

static void test_slideshow_component_navigation_flow() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.slot0 = make_slot("slot0", false);
  state.slot1 = make_slot("slot1", false);
  state.slot2 = make_slot("slot2", true);
  state.slot0.ready = state.slot1.ready = state.slot2.ready = true;
  copy_slot_to_display(state.slot0, state.current_display);
  state.active_slot_displayed = true;

  slideshow.advance_forward(2000, false, true, false);
  assert(state.active_slot == 1);
  assert(state.active_slot_displayed);
  assert(state.previous_display.valid);
  assert(state.previous_display.asset_id == "slot0");
  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_CURRENT);
  assert(cmd.slot == 1);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_PREFETCH_AFTER_DELAY);

  slideshow.advance_forward(3000, false, true, false);
  assert(state.active_slot == 2);
  assert(!state.active_slot_displayed);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_ACTIVE_PAIR);
  assert(cmd.slot == 2);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_PREFETCH_AFTER_DELAY);

  state.slot2.ready = false;
  state.slot_flags.fetch_in_flight[2] = true;
  state.slot_flags.fetch_started_ms[2] = 1000;
  slideshow.advance_forward(20000, false, true, false);
  assert(state.diagnostic_reason == "h3 stuck slot");
  assert(!state.slot_flags.fetch_in_flight[2]);
  assert(state.target_slot == 2);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_ABORT_SLOT_DOWNLOAD);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_DIAG);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DEFER_FETCH_INTO_SLOT);
}

static void test_slideshow_component_previous_flow() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  auto &slot0 = state.slot0;
  slot0 = make_slot("current", false);
  slot0.filter_person_ids = "person-456,person-789";
  auto &slot2 = state.slot2;
  auto &current = state.current_display;
  copy_slot_to_display(slot0, current);
  assert(current.filter_person_ids == "person-456,person-789");
  auto &previous = state.previous_display;
  previous.asset_id = "previous";
  previous.image_url = "https://example.test/previous";
  previous.datetime = "2026-04-20T10:00:00";
  previous.companion_url = "https://example.test/previous-companion";
  previous.filter_album_ids = "album-123";
  previous.filter_display_album_ids = "album-123,album-789";
  previous.album = "Holiday, Family";
  previous.album_lookup_complete = true;
  previous.filter_tag_ids = "tag-456";
  previous.is_portrait = true;
  previous.valid = true;
  auto &flags = state.slot_flags;
  auto &active_slot = state.active_slot;
  auto &displayed = state.active_slot_displayed;
  displayed = true;

  flags.fetch_in_flight[2] = true;
  bool shown = slideshow.show_previous(1200);
  assert(!shown);
  assert(active_slot == 0);
  assert(current.asset_id == "current");
  assert(previous.asset_id == "previous");
  flags.fetch_in_flight[2] = false;

  shown = slideshow.show_previous(1234);
  assert(shown);
  assert(active_slot == 2);
  assert(!displayed);
  assert(current.asset_id == "previous");
  assert(current.filter_album_ids == "album-123");
  assert(current.filter_tag_ids == "tag-456");
  assert(previous.filter_person_ids == "person-456,person-789");
  assert(slot2.pending_asset_id == "previous");
  assert(slot2.is_portrait);
  assert(slot2.datetime == "2026-04-20T10:00:00");
  assert(slot2.companion_url == "https://example.test/previous-companion");
  assert(slot2.filter_album_ids == "album-123");
  assert(slot2.filter_display_album_ids == "album-123,album-789");
  assert(slot2.album == "Holiday, Family");
  assert(slot2.album_lookup_complete);
  assert(slot2.filter_person_ids.empty());
  assert(slot2.filter_tag_ids == "tag-456");
  assert(flags.fetch_in_flight[2]);
  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOAD_PREVIOUS_SLOT);
  assert(cmd.slot == 2);

  previous = DisplayMeta{};
  slideshow.show_previous(2000);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_NO_PREVIOUS);
}

static void test_slideshow_component_companion_result_flow() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  auto &slot0 = state.slot0;
  slot0 = make_slot("active-portrait", true);
  auto &slot1 = state.slot1;
  slot1 = make_slot("prefetch-portrait", true);
  auto &portrait = state.portrait;
  auto &companion_url = state.portrait_companion_url;
  const auto &preload_slot = state.portrait_preload_slot;
  state.portrait_preload_left_ready = state.portrait_preload_right_ready = true;
  state.companion_target_slot = 0;

  bool handled = slideshow.on_companion_found("https://example.test/companion");
  assert(handled);
  assert(portrait.companion_found);
  assert(portrait.left_requested);
  assert(companion_url == "https://example.test/companion");
  assert(slot0.companion_url == companion_url);
  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_PORTRAIT_LEFT);
  assert(cmd.slot == 0);

  portrait = PortraitState{};
  companion_url.clear();
  state.companion_target_slot = 1;
  handled = slideshow.on_companion_found("https://example.test/preload-companion");
  assert(handled);
  assert(preload_slot == 1);
  assert(!state.portrait_preload_left_ready);
  assert(!state.portrait_preload_right_ready);
  assert(slot1.companion_url == "https://example.test/preload-companion");
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_PRELOAD_LEFT);
  assert(cmd.slot == 1);

  state.companion_target_slot = 0;
  portrait.workflow_busy = true;
  slideshow.handle_companion_not_found(false);
  assert(!portrait.companion_found);
  assert(portrait.no_companion_active);
  assert(!portrait.workflow_busy);
  assert(state.active_slot_displayed);
  assert(slot0.companion_url.empty());
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_CURRENT);
}

static void test_visible_portrait_download_protection() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.active_slot = 1;
  state.slot1 = make_slot("next-pair", true);
  state.slot1.companion_url = "https://example.test/companion";
  state.portrait.workflow_busy = true;
  state.portrait.left_requested = true;
  SlideshowCommand cmd;

  assert(slideshow.prepare_portrait_download(false, false));
  assert(!slideshow.prepare_portrait_download(false, true));
  assert(!state.portrait.left_requested);
  assert(state.portrait_preload_slot == 1);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_PRELOAD_LEFT && cmd.slot == 1);
  assert(slideshow.request_preload_update(EspFrameSlideshow::PortraitSide::LEFT));
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_UPDATE_PRELOAD_LEFT);
  assert(!slideshow.start_active_portrait());
  assert(!slideshow.pop_command(cmd));
  slideshow.on_preload_left_finished();
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_PRELOAD_RIGHT);
  assert(!slideshow.pop_command(cmd));
  assert(slideshow.request_preload_update(EspFrameSlideshow::PortraitSide::RIGHT));
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_UPDATE_PRELOAD_RIGHT);
  slideshow.on_preload_right_finished();
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_PRELOADED_PAIR && cmd.slot == 1);
  assert(!slideshow.pop_command(cmd));
  slideshow.mark_portrait_pair_displayed(true);
  assert(state.active_slot_displayed && state.portrait.using_preload);

  // A completed rerouted pair must allow the next photo to prefetch without
  // waiting for navigation to reset the active portrait state.
  assert(slideshow.request_prefetch(false, false, 5000));
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_FETCH_INTO_SLOT && cmd.slot == 2);
  assert(!slideshow.pop_command(cmd));

  // While that preload bank is displayed, retain the next companion URL but
  // defer decoding; advancing can load it into the now-hidden active bank.
  state.portrait_preload_slot = 2;
  state.slot2.companion_url = "https://example.test/future-companion";
  state.preload_noncritical_in_flight = true;
  state.noncritical_remote_updates_in_flight = 1;
  assert(!slideshow.prepare_portrait_download(true, true));
  assert(state.portrait_preload_slot == -1);
  assert(!state.preload_noncritical_in_flight);
  assert(state.noncritical_remote_updates_in_flight == 0);
  assert(!state.slot2.companion_url.empty());
  assert(state.active_slot_displayed && state.portrait.using_preload);
  assert(!slideshow.pop_command(cmd));
}

static void test_portrait_single_display_guard() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.slot0 = make_slot("previous-landscape", false);
  state.slot1 = make_slot("next-portrait", true);
  state.slot1.ready = true;
  state.active_slot = 1;
  copy_slot_to_display(state.slot0, state.current_display);
  SlideshowCommand cmd;

  // A queued single display must start pairing without replacing visible metadata.
  assert(!slideshow.prepare_single_display(true, true));
  assert(state.current_display.asset_id == "previous-landscape");
  assert(!state.active_slot_displayed);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_ACTIVE_PAIR);
  assert(!slideshow.pop_command(cmd));

  // Only a complete preload can be presented, regardless of pairs-only mode.
  state.portrait_preload_slot = 1;
  state.portrait_preload_left_ready = true;
  assert(!slideshow.prepare_single_display(true, false));
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_START_ACTIVE_PAIR);
  state.portrait_preload_right_ready = true;
  assert(!slideshow.prepare_single_display(true, true));
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_PRELOADED_PAIR);

  state.portrait = PortraitState{};
  state.portrait.no_companion_active = true;
  assert(slideshow.prepare_single_display(true, false));
  assert(!slideshow.prepare_single_display(true, true));
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_REJECT_PORTRAIT_SLOT);
  assert(slideshow.prepare_single_display(false, true));
  state.active_slot = 0;
  assert(slideshow.prepare_single_display(true, true));
  assert(!slideshow.pop_command(cmd));

  // A slideshow tick during a slow second image must not display the first.
  state.active_slot = 1;
  state.portrait = PortraitState{};
  state.portrait.workflow_busy = true;
  state.portrait.companion_found = true;
  state.portrait.left_ready = true;
  state.portrait.right_requested = true;
  slideshow.advance_forward(20000, false, true, false);
  assert(!state.active_slot_displayed);
  assert(state.portrait.workflow_busy);
  assert(state.portrait.right_requested);
  assert(state.current_display.asset_id == "previous-landscape");
  assert(!slideshow.pop_command(cmd));
  slideshow.on_portrait_download_finished(EspFrameSlideshow::PortraitSide::RIGHT);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_PORTRAIT_PAIR);

  // Completions arriving after rejection cannot resurrect an abandoned pair.
  slideshow.reject_portrait_slot(21000, 1);
  slideshow.clear_commands();
  assert(!slideshow.request_portrait_update(EspFrameSlideshow::PortraitSide::LEFT));
  assert(!slideshow.request_portrait_update(EspFrameSlideshow::PortraitSide::RIGHT));
  slideshow.on_portrait_download_finished(EspFrameSlideshow::PortraitSide::LEFT);
  slideshow.on_portrait_download_finished(EspFrameSlideshow::PortraitSide::RIGHT);
  assert(!state.portrait.left_ready && !state.portrait.right_ready);
  assert(!slideshow.pop_command(cmd));
}

static void test_slideshow_component_display_current_flow() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.slot0 = make_slot("landscape", false);
  state.slot1 = make_slot("portrait", true);

  assert(!slideshow.begin_display_current(true));
  assert(state.active_slot_displayed);
  assert(state.current_display.asset_id == "landscape");
  assert(!state.portrait.workflow_busy);

  state.active_slot = 1;
  state.active_slot_displayed = false;
  state.portrait.workflow_busy = true;
  auto &preload_slot = state.portrait_preload_slot;
  preload_slot = 1;
  state.portrait_preload_left_ready = state.portrait_preload_right_ready = true;
  assert(slideshow.begin_display_current(true));
  assert(!state.active_slot_displayed);
  slideshow.after_display_current(true);
  assert(!state.active_slot_displayed);
  assert(state.portrait.is_pair);
  assert(state.portrait.using_preload);
  assert(preload_slot == 1);
  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_PRELOADED_PAIR);

  bool preload_left = true;
  bool preload_right = true;
  bool preload_in_flight = true;
  int noncritical_count = 1;
  bool cleared = slideshow.clear_preload_for_slot(
      1, preload_slot, preload_left, preload_right, preload_in_flight, noncritical_count);
  assert(cleared);
  assert(preload_slot == -1);
  assert(!preload_left);
  assert(!preload_right);
  assert(!preload_in_flight);
  assert(noncritical_count == 0);
}

static void test_slideshow_component_paired_only_flow() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.active_slot = 1;
  state.active_slot_displayed = false;
  state.current_display.asset_id = "last-visible";
  state.current_display.valid = true;
  state.slot1 = make_slot("unpaired-active", true);
  state.slot1.ready = true;
  state.portrait.workflow_busy = true;
  state.companion_target_slot = 1;
  state.portrait_preload_slot = 1;
  state.portrait_preload_left_ready = true;
  state.portrait_preload_right_ready = false;
  state.preload_noncritical_in_flight = true;
  state.noncritical_remote_updates_in_flight = 1;
  state.target_slot = 2;
  state.slot_flags.fetch_in_flight[2] = true;

  slideshow.reject_portrait_slot(5000, 1);
  assert(!state.slot1.ready);
  assert(state.slot1.companion_url.empty());
  assert(!state.active_slot_displayed);
  assert(state.current_display.asset_id == "last-visible");
  assert(!state.portrait.workflow_busy);
  assert(!slideshow.portrait_search_response_is_current());
  assert(state.portrait_preload_slot == -1);
  assert(!state.preload_noncritical_in_flight);
  assert(state.noncritical_remote_updates_in_flight == 0);
  // Rejecting a portrait must not retarget the unrelated request already in
  // flight. The rejected slot is claimed by the delayed serialized fetch.
  assert(state.target_slot == 2);
  assert(state.rejected_fetch_target == 1);
  assert(state.slot_flags.fetch_in_flight[2]);
  assert(state.last_advance_ms == 5000);
  SlideshowCommand cmd;
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_REFETCH_REJECTED_SLOT);
  assert(cmd.slot == 1);
  assert(cmd.delay_ms == 1200);

  state.slot0 = make_slot("unpaired-prefetch", true);
  state.slot0.ready = true;
  state.active_slot = 1;
  state.active_slot_displayed = true;
  slideshow.reject_portrait_slot(6000, 0);
  assert(!state.slot0.ready);
  assert(state.active_slot_displayed);
  assert(state.current_display.asset_id == "last-visible");
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_REFETCH_REJECTED_SLOT);
  assert(cmd.slot == 0);

  slideshow.clear_commands();
  PortraitState portrait;
  portrait.workflow_busy = true;
  std::string companion_url;
  bool displayed = false;
  SlotMeta slot0 = make_slot("unpaired", true);
  SlotMeta slot1 = make_slot("slot1", false);
  SlotMeta slot2 = make_slot("slot2", false);
  state.portrait = portrait;
  state.slot0 = slot0;
  state.active_slot = state.companion_target_slot = 0;
  state.active_slot_displayed = false;
  slideshow.handle_companion_not_found(true);
  assert(!state.active_slot_displayed);
  assert(!state.portrait.workflow_busy);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_REJECT_PORTRAIT_SLOT);
  assert(cmd.slot == 0);

  slideshow.clear_commands();
  portrait = PortraitState{};
  portrait.workflow_busy = true;
  std::string reason;
  slideshow.state().portrait = portrait;
  slideshow.state().active_slot_displayed = displayed;
  slideshow.state().portrait.right_requested = true;
  slideshow.on_portrait_download_error(EspFrameSlideshow::PortraitSide::RIGHT, true);
  portrait = slideshow.state().portrait;
  displayed = slideshow.state().active_slot_displayed;
  reason = slideshow.state().diagnostic_reason;
  assert(!displayed);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_LOG_DIAG);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_REJECT_PORTRAIT_SLOT);

  slideshow.clear_commands();
  state.active_slot = 0;
  state.active_slot_displayed = false;
  state.portrait = PortraitState{};
  state.portrait.workflow_busy = true;
  state.slot0 = slot0;
  state.slot0.ready = true;
  slideshow.advance_forward(7000, false, true, true);
  assert(!state.active_slot_displayed);
  assert(!state.portrait.workflow_busy);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_REJECT_PORTRAIT_SLOT);
  assert(cmd.slot == 0);

  state.active_slot = 2;
  state.slot2 = make_slot("complete-pair", true);
  state.portrait.workflow_busy = true;
  slideshow.mark_portrait_pair_displayed(false);
  assert(state.active_slot_displayed);
  assert(state.current_display.asset_id == "complete-pair");
  assert(state.portrait.is_pair);
  assert(!state.portrait.workflow_busy);

  slideshow.clear_commands();
  state.active_slot = 0;
  state.active_slot_displayed = false;
  state.slot0 = make_slot("invalid-preload-fallback", true);
  state.portrait_preload_slot = 0;
  state.portrait_preload_left_ready = true;
  state.portrait_preload_right_ready = true;
  state.portrait.workflow_busy = true;
  slideshow.fallback_preloaded_pair_to_single(0);
  assert(state.portrait_preload_slot == -1);
  assert(!state.portrait_preload_left_ready);
  assert(!state.portrait_preload_right_ready);
  assert(state.portrait.no_companion_active);
  assert(state.active_slot_displayed);
  assert(slideshow.pop_command(cmd));
  assert(cmd.kind == SLIDESHOW_COMMAND_DISPLAY_CURRENT);
  assert(cmd.slot == 0);

  slideshow.clear_commands();
  state.companion_target_slot = 1;
  state.portrait_search_generation = 10;
  slideshow.mark_portrait_search_request_started();
  assert(slideshow.portrait_search_response_is_current());
  slideshow.reject_portrait_slot(8000, 1);
  assert(!slideshow.portrait_search_response_is_current());

  assert(!slideshow.on_companion_found("https://example.test/stale"));
  assert(state.slot1.companion_url.empty());
  slideshow.clear_commands();
  slideshow.handle_companion_not_found(true);
  assert(!slideshow.has_command());
  assert(state.slot1.companion_url.empty());
}

static void test_configuration_contract_capabilities() {
  using namespace esphome::espframe::contract;
  static_assert(CONTRACT_VERSION == 2);
  static_assert(API_VERSION == 1);
  static_assert(SETTING_COUNT == 60);
  static_assert(CONFIGURATION_FIELD_COUNT == 90);
  bool has_language = false;
  bool has_progress_ring = false;
  int wireguard_fields = 0;
  bool private_key_is_secret = false;
  for (const auto &field : CONFIGURATION_FIELDS) {
    if (std::string(field.key) == "device_language") {
      has_language = std::string(field.domain) == "select" && std::string(field.entity_name) == "Device: Language";
    }
    if (std::string(field.key) == "slideshow_progress_ring_enabled") {
      has_progress_ring = std::string(field.domain) == "switch" &&
                          std::string(field.entity_name) == "Photos: Slideshow Progress Ring" && !field.secret;
    }
    if (std::string(field.key).rfind("wireguard_", 0) == 0) {
      wireguard_fields++;
      // Only the private key is a write-only secret.
      const bool is_private_key = std::string(field.key) == "wireguard_private_key";
      assert(field.secret == is_private_key);
      if (is_private_key) private_key_is_secret = std::string(field.domain) == "text";
    }
  }
  assert(has_language);
  assert(has_progress_ring);
  assert(wireguard_fields == 9);
  assert(private_key_is_secret);
  assert(std::string(CAPABILITIES_PATH) == "/espframe/api/v1/capabilities");
  assert(std::string(CONFIGURATION_PATH) == "/espframe/api/v1/configuration");
  const std::string capabilities(CAPABILITIES_JSON);
  assert(capabilities.find("\"contract_version\":2") != std::string::npos);
  assert(capabilities.find("\"backup_versions\":[1,2,3]") != std::string::npos);
  assert(capabilities.find("\"legacy_entity_api\":true") != std::string::npos);
  assert(capabilities.find("\"configuration_read\":true") != std::string::npos);
  assert(capabilities.find("\"configuration_write\":true") != std::string::npos);
  assert(capabilities.find("\"configuration_parameter\":\"configuration\"") != std::string::npos);
}

static void test_filter_invalidation_preserves_display_and_clears_work() {
  EspFrameSlideshow slideshow;
  auto &state = slideshow.state();
  state.active_slot = 1;
  state.target_slot = 2;
  slideshow.capture_deferred_fetch_target();
  state.target_slot = 0;
  assert(slideshow.claim_deferred_fetch(false) && state.target_slot == 2);
  assert(!slideshow.claim_deferred_fetch(false));
  slideshow.capture_deferred_fetch_target();
  state.rejected_fetch_target = 0;
  assert(state.fetch_queue.enqueue(FETCH_JOB_SLOT, 0, 1, 100));
  state.active_slot_displayed = true;
  state.portrait.left_requested = true;
  state.portrait.right_requested = true;
  state.portrait.workflow_busy = true;
  state.companion_target_slot = 2;
  slideshow.mark_portrait_search_request_started();
  assert(slideshow.portrait_search_response_is_current());
  slideshow.emit_command(SLIDESHOW_COMMAND_START_PORTRAIT_RIGHT);
  state.current_display.asset_id = "visible-photo";
  state.current_display.valid = true;
  state.previous_display.asset_id = "old-filter-photo";
  state.previous_display.valid = true;
  state.portrait_preload_slot = 2;
  state.portrait_preload_left_ready = state.portrait_preload_right_ready = true;
  state.preload_noncritical_in_flight = true;
  state.noncritical_remote_updates_in_flight = 3;
  for (int slot = 0; slot < 3; ++slot) {
    state.slot(slot) = make_slot("old-filter-asset", false);
    state.slot(slot).ready = true;
    state.slot_flags.fetch_in_flight[slot] = true;
    state.slot_flags.fetch_started_ms[slot] = 1234;
    state.slot_flags.noncritical_update[slot] = true;
  }
  slideshow.invalidate_filter_slots();
  assert(state.fetch_queue.empty());
  assert(!slideshow.claim_deferred_fetch(false));
  assert(!slideshow.claim_deferred_fetch(true));
  assert(slideshow.on_slot_download_finished(1, true) == SLIDESHOW_ACTION_NONE);
  slideshow.on_slot_download_error(2, "late error");
  assert(!slideshow.request_deferred_slot_update(2));
  slideshow.on_portrait_download_finished(EspFrameSlideshow::PortraitSide::LEFT);
  slideshow.on_portrait_download_error(EspFrameSlideshow::PortraitSide::RIGHT, false);
  assert(!slideshow.has_command());
  assert(!slideshow.portrait_search_response_is_current());
  assert(!state.portrait.workflow_busy);
  assert(state.active_slot == 1 && state.target_slot == 1);
  assert(!state.active_slot_displayed);
  assert(state.current_display.valid && state.current_display.asset_id == "visible-photo");
  assert(!state.previous_display.valid && state.previous_display.asset_id.empty());
  assert(state.portrait_preload_slot == -1);
  assert(!state.portrait_preload_left_ready && !state.portrait_preload_right_ready);
  assert(!state.preload_noncritical_in_flight && state.noncritical_remote_updates_in_flight == 0);
  for (int slot = 0; slot < 3; ++slot) {
    assert(!state.slot(slot).ready);
    assert(!state.slot_flags.fetch_in_flight[slot] && state.slot_flags.fetch_started_ms[slot] == 0);
    assert(!state.slot_flags.noncritical_update[slot]);
    clear_noncritical(slot, state.slot_flags, state.noncritical_remote_updates_in_flight);
  }
  assert(state.noncritical_remote_updates_in_flight == 0);
  // The same production deferred-update helper can restart prefetch after invalidation.
  esphome::test_millis = 2468;
  assert(prepare_deferred_slot_update(2, state.active_slot, state.slot_flags, false,
                                      state.noncritical_remote_updates_in_flight));
  assert(state.slot_flags.fetch_started_ms[2] == 2468);
  assert(state.noncritical_remote_updates_in_flight == 1);
  slideshow.invalidate_filter_slots();
  assert(state.noncritical_remote_updates_in_flight == 0);
}

static void test_structured_companion_pagination() {
  SlideshowRuntimeState state;
  assert(state.advance_portrait_search(0, "", true, 1));
  assert(state.portrait_search_exhaustive && !state.portrait_search_expanded);
  assert(state.advance_portrait_search(0, "opaque-page-2", true, 1));
  assert(state.portrait_search_cursor == "opaque-page-2");
  assert(state.advance_portrait_search(0, "opaque-page-3", true, 1));
  assert(state.advance_portrait_search(0, "", true, 1));
  assert(state.portrait_search_expanded && state.portrait_search_cursor.empty());
  assert(state.advance_portrait_search(0, "expanded-page-2", true, 1));
  assert(!state.advance_portrait_search(0, "expanded-page-2", true, 1));
  state.reset();
  assert(state.portrait_search_cursor.empty());
  assert(state.advance_portrait_search(0, "", false, 0));
  assert(state.advance_portrait_search(2, "ignored", false, 0));
  assert(state.portrait_search_page == 2 && state.portrait_search_cursor.empty());
  assert(!state.advance_portrait_search(0, "ignored", false, 0));
  for (bool structured : {false, true}) {
    state.reset();
    const int any_time = IMMICH_PORTRAIT_PAIR_ANY_TIME;
    assert(state.advance_portrait_search(0, "", structured, any_time));
    assert(state.advance_portrait_search(2, "page-2", structured, any_time));
    assert(state.advance_portrait_search(3, "page-3", structured, any_time));
    assert(!state.advance_portrait_search(4, "page-4", structured, any_time));
    assert(!state.portrait_search_expanded);
  }
  ImmichFilterConfig config;
  ImmichFilterBranch branch;
  const std::string cursor = "opaque\"cursor";
  auto structured = build_immich_filter_search_body(
      config, branch, ImmichApiGeneration::V32_STRUCTURED, 20, false, true, 3, cursor);
  assert(structured.find("\"cursor\":\"opaque\\\"cursor\"") != std::string::npos);
  assert(structured.find("\"page\"") == std::string::npos);
  auto legacy = build_immich_filter_search_body(
      config, branch, ImmichApiGeneration::V31_FLAT, 20, false, true, 3, cursor);
  assert(legacy.find("\"page\":3") != std::string::npos);
  assert(legacy.find("\"cursor\"") == std::string::npos);
  auto random = build_immich_filter_search_body(
      config, branch, ImmichApiGeneration::V32_STRUCTURED, 20, false, false, 3, cursor);
  assert(random.find("\"cursor\"") == std::string::npos);
}

static void test_device_translations() {
  assert(std::string(espframe_i18n_key("wifi_setup")) == "WiFi Setup");
  set_espframe_language("de");
  assert(std::string(espframe_i18n_key("wifi_setup")) == "WLAN einrichten");
  assert(format_photo_date_full(2026, 3, 1) == "1 März, 2026");
  assert(format_photo_date_month_day_year(2026, 10, 8) == "Oktober 8, 2026");
  assert(format_photo_date(2026, 12) == "Dez 2026");
  assert(format_photo_date_month_year(2026, 12) == "Dezember 2026");
  assert(format_photo_date_month_year(2026, 0).empty());
  assert(format_photo_date_month_year(0, 12).empty());
  assert(format_photo_date_full(2026, 0, 1).empty());
  assert(format_photo_age(2026, 4, 21, 2026, 4, 21) == "heute");
  assert(format_photo_age(2026, 4, 20, 2026, 4, 21) == "vor 1 Tag");
  assert(format_photo_age(2026, 4, 1, 2026, 4, 21) == "vor 20 Tagen");
  assert(format_photo_age(2026, 3, 21, 2026, 4, 21) == "vor 1 Monat");
  assert(format_photo_age(2026, 2, 21, 2026, 4, 21) == "vor 2 Monaten");
  assert(format_photo_age(2025, 4, 21, 2026, 4, 21) == "vor 1 Jahr");
  assert(format_photo_age(2024, 4, 21, 2026, 4, 21) == "vor 2 Jahren");
  assert(format_time_ago(2025, 4, 2026, 4) == "vor 1 Jahr");
  assert(format_time_ago(2026, 2, 2026, 4) == "vor 2 Monaten");
  assert(format_photo_age(0, 0, 0, 2026, 4, 21).empty());
  assert(immich_source_setup_title("Album") == "Albumquelle muss eingerichtet werden");
  assert(immich_source_setup_message("Person").find("mindestens eine Person") != std::string::npos);
  assert(std::string(espframe_i18n_retranslate("Invalid API Key")) == "Ungültiger API-Schlüssel");
  assert(std::string(espframe_i18n_retranslate("München")) == "München");
  assert(std::string(espframe_i18n_key("unknown_key")) == "unknown_key");
  assert(std::string(espframe_i18n(nullptr)).empty());
  assert(std::string(espframe_i18n_key(nullptr)).empty());
  assert(std::string(espframe_i18n_retranslate(nullptr)).empty());
  const std::string instructions = espframe_wifi_instructions("Frame {address} 100%", "192.168.4.1");
  assert(instructions.find("'Frame {address} 100%'\n") != std::string::npos);
  assert(instructions.find("öffne dann 192.168.4.1") != std::string::npos);
  set_espframe_language("en");
  assert(std::string(espframe_i18n_retranslate("Ungültiger API-Schlüssel")) == "Invalid API Key");
  assert(format_photo_date_full(2026, 3, 1) == "1 March, 2026");
  assert(espframe_wifi_instructions("", "192.168.4.1") ==
         "Enter WiFi in the installer,\nor connect to the WiFi hotspot\nand visit 192.168.4.1");
  set_espframe_language("unsupported");
  assert(format_photo_age(2026, 4, 20, 2026, 4, 21) == "1 day ago");

  struct LocaleExample {
    const char *code, *march, *december_short, *day, *days, *month, *months, *year, *years;
  };
  const LocaleExample examples[] = {
    {"fr", "Mars", "Déc.", "il y a 1 jour", "il y a 2 jours", "il y a 1 mois", "il y a 2 mois", "il y a 1 an", "il y a 2 ans"},
    {"es", "Marzo", "Dic.", "hace 1 día", "hace 2 días", "hace 1 mes", "hace 2 meses", "hace 1 año", "hace 2 años"},
    {"it", "Marzo", "Dic.", "1 giorno fa", "2 giorni fa", "1 mese fa", "2 mesi fa", "1 anno fa", "2 anni fa"},
    {"nl", "Maart", "Dec.", "1 dag geleden", "2 dagen geleden", "1 maand geleden", "2 maanden geleden", "1 jaar geleden", "2 jaar geleden"},
    {"pt", "Março", "Dez.", "há 1 dia", "há 2 dias", "há 1 mês", "há 2 meses", "há 1 ano", "há 2 anos"},
  };
  for (const auto &locale : examples) {
    set_espframe_language(locale.code);
    assert(format_photo_date_full(2026, 3, 1) == std::string("1 ") + locale.march + ", 2026");
    assert(format_photo_date_month_day_year(2026, 3, 1) == std::string(locale.march) + " 1, 2026");
    assert(format_photo_date(2026, 12) == std::string(locale.december_short) + " 2026");
    assert(format_photo_age(2026, 4, 20, 2026, 4, 21) == locale.day);
    assert(format_photo_age(2026, 4, 19, 2026, 4, 21) == locale.days);
    assert(format_photo_age(2026, 3, 21, 2026, 4, 21) == locale.month);
    assert(format_photo_age(2026, 2, 21, 2026, 4, 21) == locale.months);
    assert(format_photo_age(2025, 4, 21, 2026, 4, 21) == locale.year);
    assert(format_photo_age(2024, 4, 21, 2026, 4, 21) == locale.years);
    const std::string message = espframe_wifi_instructions("Frame {address}", "192.168.4.1");
    assert(message.find("'Frame {address}'\n") != std::string::npos);
    assert(message.find("192.168.4.1") != std::string::npos);
  }
  set_espframe_language("en");
}

static void test_slide_transitions() {
  using namespace esphome::espframe;
  assert(parse_slide_transition("None") == SlideTransition::NONE);
  assert(parse_slide_transition("Cross Fade") == SlideTransition::CROSS_FADE);
  assert(parse_slide_transition("Fade to White") == SlideTransition::FADE_WHITE);
  assert(parse_slide_transition("Slide Left") == SlideTransition::SLIDE_LEFT);
  assert(parse_slide_transition("Gallery Right") == SlideTransition::NONE);
  assert(parse_slide_transition("Random") == SlideTransition::NONE);

  // Random covers every animated transition and never repeats the previous one.
  bool seen[16] = {};
  for (uint32_t r = 0; r < 64; ++r) {
    const auto picked = resolve_slide_transition("Random", r, SlideTransition::SLIDE_UP);
    assert(picked != SlideTransition::NONE);
    assert(picked != SlideTransition::SLIDE_UP);
    seen[static_cast<int>(picked)] = true;
  }
  for (const auto t : RANDOM_SLIDE_TRANSITIONS) {
    if (t != SlideTransition::SLIDE_UP) assert(seen[static_cast<int>(t)]);
  }
  assert(resolve_slide_transition("Slide Up", 5, SlideTransition::SLIDE_UP) == SlideTransition::SLIDE_UP);

  // Exclude the last visible transition in both navigation directions, even
  // when consecutive backward steps would reverse a different raw choice.
  for (const bool reverse : {false, true}) {
    for (const auto previous : RANDOM_SLIDE_TRANSITIONS) {
      bool choices[16] = {};
      for (uint32_t r = 0; r < 64; ++r) {
        const auto picked = resolve_slide_transition("Random", r, previous, reverse);
        assert(picked != previous && picked != SlideTransition::NONE);
        choices[static_cast<int>(picked)] = true;
      }
      for (const auto transition : RANDOM_SLIDE_TRANSITIONS) {
        assert(choices[static_cast<int>(transition)] == (transition != previous));
      }
    }
  }
  assert(resolve_slide_transition("Random", 3, SlideTransition::SLIDE_LEFT, true) != SlideTransition::SLIDE_LEFT);
  assert(resolve_slide_transition("Slide Left", 0, SlideTransition::NONE, true) == SlideTransition::SLIDE_RIGHT);
  assert(resolve_slide_transition("Cross Fade", 0, SlideTransition::NONE, true) == SlideTransition::CROSS_FADE);
  assert(resolve_slide_transition("None", 0, SlideTransition::NONE, true) == SlideTransition::NONE);

  assert(reverse_slide_transition(SlideTransition::SLIDE_LEFT) == SlideTransition::SLIDE_RIGHT);
  assert(reverse_slide_transition(SlideTransition::SLIDE_UP) == SlideTransition::SLIDE_DOWN);
  assert(reverse_slide_transition(SlideTransition::FADE_BLACK) == SlideTransition::FADE_BLACK);

  assert(slide_transition_duration_ms("Fast") == 500);
  assert(slide_transition_duration_ms("Normal") == 1000);
  assert(slide_transition_duration_ms("Slow") == 1500);
  assert(slide_transition_duration_ms("unknown") == 1000);

  assert(slide_transition_plan(SlideTransition::CROSS_FADE).blend == TransitionBlend::CROSS_FADE);
  auto plan = slide_transition_plan(SlideTransition::FADE_WHITE);
  assert(plan.blend == TransitionBlend::FADE_THROUGH && plan.color_rgb888 == 0xFFFFFF);
  plan = slide_transition_plan(SlideTransition::FADE_BLACK);
  assert(plan.blend == TransitionBlend::FADE_THROUGH && plan.color_rgb888 == 0);
  plan = slide_transition_plan(SlideTransition::SLIDE_LEFT);
  assert(plan.blend == TransitionBlend::MOVE && plan.dx == -1 && plan.dy == 0);
  assert(slide_transition_plan(SlideTransition::NONE).blend == TransitionBlend::NONE);

  // Screen directions map onto the panel's native axes per rotation.
  int8_t dx = 0, dy = -1;  // up on screen
  screen_to_panel_direction(0, dx, dy);
  assert(dx == 0 && dy == -1);
  dx = 0, dy = -1;
  screen_to_panel_direction(90, dx, dy);
  assert(dx == 1 && dy == 0);
  dx = -1, dy = 0;  // left on screen
  screen_to_panel_direction(90, dx, dy);
  assert(dx == 0 && dy == -1);
  dx = -1, dy = 0;
  screen_to_panel_direction(180, dx, dy);
  assert(dx == 1 && dy == 0);
  dx = 0, dy = -1;
  screen_to_panel_direction(270, dx, dy);
  assert(dx == -1 && dy == 0);
}

static void test_slideshow_swipe_threshold() {
  using esphome::espframe::is_slideshow_swipe;
  assert(!is_slideshow_swipe(0, 0, 1280));
  assert(!is_slideshow_swipe(63, 0, 1280));
  assert(is_slideshow_swipe(64, 0, 1280));
  assert(is_slideshow_swipe(-64, -42, 1280));
  assert(!is_slideshow_swipe(-64, -43, 1280));
  assert(!is_slideshow_swipe(47, 0, 800));
  assert(is_slideshow_swipe(-48, 0, 800));
  assert(!is_slideshow_swipe(48, 32, 800));
  assert(!is_slideshow_swipe(0, 200, 800));
}

static void test_solar_brightness() {
  constexpr int sunrise = 6 * 60;
  constexpr int sunset = 18 * 60;
  constexpr int rise = sunrise * 60;
  constexpr int set = sunset * 60;
  assert(solar_brightness_at(rise - 1, sunrise, sunset, 100, 40, 0, 0) == 40);
  assert(solar_brightness_at(rise, sunrise, sunset, 100, 40, 0, 0) == 100);
  assert(solar_brightness_at(set, sunrise, sunset, 100, 40, 0, 0) == 40);
  for (int minutes : {10, 30, 60, 120}) {
    const int duration = minutes * 60;
    assert(solar_brightness_at(rise, sunrise, sunset, 100, 40, minutes, 0) == 40);
    assert(solar_brightness_at(rise + duration / 2, sunrise, sunset, 100, 40, minutes, 0) == 70);
    assert(solar_brightness_at(rise + duration, sunrise, sunset, 100, 40, minutes, 0) == 100);
    assert(solar_brightness_at(set + duration / 2, sunrise, sunset, 100, 40, 0, minutes) == 70);
    assert(solar_brightness_at(set + duration, sunrise, sunset, 100, 40, 0, minutes) == 40);
  }
  assert(solar_brightness_at(0, sunrise, 23 * 60, 100, 40, 0, 120) == 70);
  assert(solar_brightness_at(rise + 30 * 60, sunrise, sunrise + 60, 100, 40, 120, 0) == 70);
  assert(solar_brightness_at(rise + 300, sunrise, sunset, 30, 90, 10, 0) == 60);
  assert(brightness_transition_minutes("45 minutes") == -1);
}

static void test_immich_album_catalog() {
  using esphome::espframe::ImmichAlbumCatalog;
  constexpr char uuid[] = "11111111-1111-4111-8111-111111111111";
  const std::string expected = R"([{"id":"11111111-1111-4111-8111-111111111111","name":"Family \"2026\""}])";
  std::string buffer(expected.size(), '\0');
  ImmichAlbumCatalog catalog(buffer.data(), buffer.size());
  catalog.add("invalid", "Invalid");
  catalog.add(uuid, "Family \"2026\"");
  assert(catalog.finish());
  assert(catalog.size() == expected.size());
  assert(buffer == expected);
  ImmichAlbumCatalog insufficient(buffer.data(), buffer.size() - 1);
  insufficient.add(uuid, "Family \"2026\"");
  assert(!insufficient.finish());
  ImmichAlbumCatalog empty(buffer.data(), buffer.size());
  assert(empty.finish());
  assert(std::string_view(buffer.data(), empty.size()) == "[]");
}

int main() {
  test_immich_album_catalog();
  test_solar_brightness();
  test_slideshow_swipe_threshold();
  test_structured_companion_pagination();
  test_memory_pressure_prefetch();
  test_filter_invalidation_preserves_display_and_clears_work();
  test_date_and_url_helpers();
  test_duration_helpers();
  test_wireguard_helpers();
  test_p4_jpeg_accelerator_helpers();
  test_immich_body_helpers();
  test_shared_album_filter_requires_inclusion();
  test_smart_filter_helpers();
  test_immich_request_state();
  test_slideshow_slot_actions();
  test_compact_queue_slots_and_wraparound();
  test_fetch_queue_and_error_handling();
  test_slideshow_component_commands();
  test_slideshow_component_prefetch_and_deferred_updates();
  test_slideshow_pipeline_watchdog();
  test_slideshow_component_portrait_flow();
  test_slideshow_component_preload_flow();
  test_slideshow_component_navigation_flow();
  test_slideshow_component_previous_flow();
  test_slideshow_component_companion_result_flow();
  test_slideshow_component_display_current_flow();
  test_portrait_single_display_guard();
  test_visible_portrait_download_protection();
  test_slideshow_component_paired_only_flow();
  test_configuration_contract_capabilities();
  test_device_translations();
  test_slide_transitions();
  std::cout << "espframe helper tests passed\n";
  return 0;
}
