#include "native_tailscale.h"

#include "memory_trace.h"
#include "tailscale_url.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_timer.h"
#include "microlink.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <array>
#include <atomic>
#include <mutex>
#include <utility>

extern "C" bool espframe_tailscale_prepare_peer(microlink_t *client, uint32_t peer);
extern "C" void espframe_tailscale_reconnect_relay(microlink_t *client);

namespace espframe::native {
namespace {

constexpr char store_namespace[] = "frame_tailscale";
enum class Enrollment : uint8_t { Off, On, Forget };
std::atomic<unsigned> pending{};
std::atomic<uint32_t> station{};
std::atomic<uint32_t> generation{};
std::atomic<uint32_t> published_lease{};
std::atomic<bool> wireguard{};
std::mutex worker_mutex;
TaskHandle_t worker{};
bool initialized{};
std::string device_name;
std::string photo_host;
uint32_t photo_ip{};
std::string active_photo_host;
uint32_t active_photo_ip{};
std::atomic<uint32_t> priority_peer{};
std::atomic<uint16_t> relay_region{};
std::atomic<uint16_t> connected_region{};
uint32_t reset_epoch{};
std::mutex client_mutex;
std::mutex photo_host_mutex;
uint32_t next_generation{};
std::mutex status_mutex;
TailscaleStatus status;
uint32_t admin_ipv4{};
std::string admin_name;
microlink_t *client{};
Enrollment enrollment{};
bool reconnect_after_forget{};
bool restart_client{};
uint32_t active_lease{};
int64_t retry_start_after{};

void publish(TailscaleStatus next) {
  const std::lock_guard lock(status_mutex);
  next.enabled = enrollment != Enrollment::Off;
  status = std::move(next);
}

bool save_enrollment(Enrollment value) {
  nvs_handle_t storage{};
  if (nvs_open(store_namespace, NVS_READWRITE, &storage) != ESP_OK)
    return false;
  const uint64_t record = (uint64_t{reset_epoch} << 8) | static_cast<uint8_t>(value);
  const bool saved = nvs_set_u64(storage, "enrollment", record) == ESP_OK && nvs_commit(storage) == ESP_OK;
  nvs_close(storage);
  if (saved)
    enrollment = value;
  return saved;
}

Enrollment restore_enrollment() {
  nvs_handle_t storage{};
  if (nvs_flash_init() != ESP_OK || nvs_open(store_namespace, NVS_READONLY, &storage) != ESP_OK)
    return Enrollment::Off;
  uint64_t record{};
  const bool saved = nvs_get_u64(storage, "enrollment", &record) == ESP_OK;
  nvs_close(storage);
  if (!saved)
    return Enrollment::Off;
  // A reset may have happened under an image built without Tailscale.
  if ((record >> 8) != reset_epoch)
    return Enrollment::Forget;
  const auto state = static_cast<uint8_t>(record);
  return state <= static_cast<uint8_t>(Enrollment::Forget) ? static_cast<Enrollment>(state) : Enrollment::Forget;
}

bool stop_client() {
  if (!client)
    return true;
  if (microlink_stop(client) != ESP_OK)
    return false;
  microlink_destroy(client);
  client = nullptr;
  active_lease = 0;
  trace_memory("tailscale-stopped");
  return true;
}

TailscaleStatus read_status(uint32_t &ipv4) {
  switch (microlink_get_state(client)) {
    case ML_STATE_NEEDS_LOGIN: {
      std::array<char, MICROLINK_AUTH_URL_MAX> url{};
      if (microlink_get_auth_url(client, url.data(), url.size()) == ESP_OK &&
          std::string_view(url.data()).starts_with("https://login.tailscale.com/"))
        return {.state = "needs_login", .address = {}, .login_url = url.data()};
      return {.state = "connecting", .address = {}, .login_url = {}};
    }
    case ML_STATE_CONNECTED: {
      std::array<char, 16> address{};
      ipv4 = microlink_get_vpn_ip(client);
      microlink_ip_to_str(ipv4, address.data());
      return {.state = "connected", .address = address.data(), .login_url = {}};
    }
    case ML_STATE_AUTH_FAILED:
      return {.state = "auth_failed", .address = {}, .login_url = {}};
    case ML_STATE_ERROR:
      return {.state = "error", .address = {}, .login_url = {}};
    default:
      return {.state = "connecting", .address = {}, .login_url = {}};
  }
}

void service_tailscale(uint32_t station_lease, unsigned action) {
  {
    const std::lock_guard lock(photo_host_mutex);
    if (client && !same_dns_name(photo_host, active_photo_host))
      restart_client = true;
  }
  uint32_t previous_generation = generation.load();
  if (action || enrollment == Enrollment::Forget || restart_client || station_lease != active_lease)
    generation.store(0, std::memory_order_release);
  if (action) {
    const bool connect = action == static_cast<unsigned>(TailscaleAction::Connect) + 1;
    bool auth_failed;
    {
      const std::lock_guard lock(status_mutex);
      auth_failed = std::string_view(status.state) == "auth_failed";
    }
    const bool forget = !connect || enrollment == Enrollment::Forget || auth_failed;
    if (!save_enrollment(forget ? Enrollment::Forget : Enrollment::On))
      return publish({.state = "error", .address = {}, .login_url = {}});
    retry_start_after = 0;
    reconnect_after_forget = connect;
    restart_client = true;
  }
  if (restart_client || enrollment == Enrollment::Forget) {
    if (!stop_client())
      return publish({.state = "error", .address = {}, .login_url = {}});
    restart_client = false;
    previous_generation = 0;
  }
  if (enrollment == Enrollment::Forget) {
    if (microlink_factory_reset() != ESP_OK || !save_enrollment(reconnect_after_forget ? Enrollment::On : Enrollment::Off))
      return publish({.state = "error", .address = {}, .login_url = {}});
  }
  if (enrollment != Enrollment::On)
    return publish({});
  if (!station_lease)
    return publish({.state = "waiting_wifi", .address = {}, .login_url = {}});
  if (station_lease != active_lease || action)
    previous_generation = 0;
  if (!client) {
    if (esp_timer_get_time() < retry_start_after)
      return;
    {
      const std::lock_guard lock(photo_host_mutex);
      active_photo_host = photo_host;
      active_photo_ip = photo_ip;
    }
    priority_peer.store(active_photo_ip);
    relay_region.store(0);
    connected_region.store(0);
    {
      const std::lock_guard lock(status_mutex);
      admin_name.clear();
    }
    trace_memory("tailscale-before-start");
    microlink_config_t config{};
    config.device_name = device_name.empty() ? nullptr : device_name.c_str();
    client = microlink_init(&config);
    if (client) {
      microlink_set_state_callback(client, [](microlink_t *, microlink_state_t, void *task) {
        xTaskNotifyGive(static_cast<TaskHandle_t>(task));
      }, xTaskGetCurrentTaskHandle());
    }
    if (!client || microlink_start(client) != ESP_OK) {
      restart_client = !stop_client();
      retry_start_after = esp_timer_get_time() + 15'000'000;
      return publish({.state = "error", .address = {}, .login_url = {}});
    }
    active_lease = station_lease;
    trace_memory("tailscale-started");
  } else if (station_lease != active_lease && microlink_rebind(client) == ESP_OK) {
    active_lease = station_lease;
  }

  uint32_t next_ipv4{};
  auto next = read_status(next_ipv4);
  const std::lock_guard lock(status_mutex);
  const auto &previous = status;
  if (std::string_view(next.state) != previous.state) {
    const std::string stage = std::string("tailscale-") + next.state;
    trace_memory(stage.c_str());
  }
  if (std::string_view(next.state) == "connected" && station_lease == active_lease && station_lease == station.load()) {
    if (!previous_generation || previous.address != next.address) {
      if (++next_generation == 0)
        ++next_generation;
      previous_generation = next_generation;
    }
    admin_ipv4 = next_ipv4;
    published_lease.store(station_lease, std::memory_order_release);
    generation.store(previous_generation, std::memory_order_release);
  } else {
    generation.store(0, std::memory_order_release);
  }
  next.enabled = enrollment != Enrollment::Off;
  status = std::move(next);
}

void service(void *) {
  while (true) {
    {
      const std::lock_guard lock(client_mutex);
      const auto action = pending.load(std::memory_order_acquire);
      service_tailscale(station.load(std::memory_order_acquire), action);
      if (action)
        pending.store(0, std::memory_order_release);
    }
    if (enrollment == Enrollment::Off) {
      {
        const std::lock_guard lock(worker_mutex);
        if (pending.load())
          continue;
        worker = nullptr;
      }
      vTaskDelete(nullptr);
      return;
    }
    // Callback and station notifications handle normal transitions. Retry failed
    // cleanup promptly and reconcile upstream states without a callback periodically.
    const auto lease = station.load();
    const bool retry = enrollment == Enrollment::Forget || restart_client || (lease && client && active_lease != lease);
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(retry ? 500 : 5000));
  }
}

// Caller holds worker_mutex until the new handle is published.
bool ensure_worker() {
  return worker || xTaskCreate(service, "tailscale", 4096, nullptr, 2, &worker) == pdPASS;
}

void notify_worker() {
  const std::lock_guard lock(worker_mutex);
  if (worker)
    xTaskNotifyGive(worker);
}

}  // namespace

extern "C" void espframe_tailscale_peer_region(microlink_t *instance, uint32_t ip, uint16_t region) {
  if (ip && priority_peer.load() == ip && region && relay_region.exchange(region) != region)
    espframe_tailscale_reconnect_relay(instance);
}

// This hook runs on MicroLink's coordination task before the peer reaches the
// bounded WireGuard table. Inspect the full name before MicroLink truncates it.
extern "C" void espframe_tailscale_map_peer(microlink_t *instance, const char *hostname, uint32_t ip, uint16_t region) {
  if (!is_tailnet_ipv4(ip) || active_photo_host.empty())
    return;
  const bool match = active_photo_ip ? active_photo_ip == ip : hostname && same_dns_name(hostname, active_photo_host);
  if (!match) {
    // An incremental update can rename a peer or reassign its address.
    if (priority_peer.load() == ip)
      priority_peer.store(0);
    return;
  }
  priority_peer.store(ip);
  espframe_tailscale_peer_region(instance, ip, region);
}

// Node.Name comes from the authenticated control-plane netmap.
extern "C" void espframe_tailscale_set_admin_name(const char *name) {
  if (!name)
    return;
  auto hostname = without_dns_root(name);
  const std::lock_guard lock(status_mutex);
  if (hostname.size() <= 253 && hostname.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") ==
                                   std::string_view::npos)
    admin_name = hostname;
  else
    admin_name.clear();
}

extern "C" uint32_t espframe_tailscale_priority_peer() { return priority_peer.load(); }

extern "C" uint16_t espframe_tailscale_relay_region() { return relay_region.load(); }

extern "C" uint16_t espframe_tailscale_advertised_region() { return connected_region.load(); }
extern "C" bool espframe_tailscale_connected_region(uint16_t region) {
  return connected_region.exchange(region) != region;
}

bool start_tailscale(std::string_view hostname, std::string_view immich_url, bool wireguard_active,
                     uint32_t settings_reset_epoch) {
  wireguard.store(wireguard_active, std::memory_order_release);
  device_name = hostname;
  set_tailscale_photo_url(immich_url);
  reset_epoch = settings_reset_epoch;
  const std::lock_guard lock(worker_mutex);
  enrollment = restore_enrollment();
  initialized = true;
  if (wireguard_active || enrollment == Enrollment::Off)
    return false;
  if (ensure_worker())
    return true;
  publish({.state = "error", .address = {}, .login_url = {}});
  return false;
}

void set_tailscale_photo_url(std::string_view url) {
  {
    const std::lock_guard lock(photo_host_mutex);
    const auto host = tailnet_host(url);
    if (photo_ip == host.ipv4 && same_dns_name(photo_host, host.hostname))
      return;
    photo_host = host.hostname;
    photo_ip = host.ipv4;
  }
  notify_worker();
}

bool tailscale_blocked_by_wireguard() {
  return wireguard.load(std::memory_order_acquire);
}

void resume_tailscale_after_wireguard() {
  if (!tailscale_blocked_by_wireguard())
    return;
  const std::lock_guard lock(worker_mutex);
  if (!wireguard.exchange(false, std::memory_order_acq_rel))
    return;
  if (enrollment != Enrollment::Off && !ensure_worker())
    publish({.state = "error", .address = {}, .login_url = {}});
}

void update_tailscale_network(uint32_t station_lease) {
  if (station.exchange(station_lease, std::memory_order_acq_rel) != station_lease) {
    notify_worker();
  }
}

bool request_tailscale(TailscaleAction action) {
  const std::lock_guard lock(worker_mutex);
  if (!initialized || tailscale_blocked_by_wireguard() || pending.load(std::memory_order_acquire) ||
      !ensure_worker())
    return false;
  pending.store(static_cast<unsigned>(action) + 1, std::memory_order_release);
  xTaskNotifyGive(worker);
  return true;
}

uint32_t tailscale_generation() {
  const auto current = generation.load(std::memory_order_acquire);
  return published_lease.load(std::memory_order_acquire) == station.load(std::memory_order_acquire) ? current : 0;
}

bool tailscale_allows_admin(uint32_t local, uint32_t peer, std::string_view host) {
  if (!is_tailnet_ipv4(local) || !is_tailnet_ipv4(peer) || !tailscale_generation())
    return false;
  const std::lock_guard lock(status_mutex);
  return tailscale_generation() && !pending.load(std::memory_order_acquire) &&
         matches_tailnet_admin(local, peer, admin_ipv4, host, status.address, admin_name);
}

bool use_tailscale_for(std::string_view url) {
  return !wireguard.load(std::memory_order_acquire) && !tailnet_host(url).hostname.empty();
}

TailscaleRoute tailscale_route_for(std::string_view url) {
  if (!use_tailscale_for(url))
    return {};
  TailscaleRoute route{.required = true, .generation = 0, .address = {}};
  const auto before = tailscale_generation();
  if (!before)
    return route;
  const std::lock_guard lock(client_mutex);
  if (before != tailscale_generation() || !client || !microlink_is_connected(client))
    return route;
  const auto host = tailnet_host(url);
  auto peer = host.ipv4;
  if (!peer) {
    peer = same_dns_name(host.hostname, active_photo_host)
               ? priority_peer.load()
               : microlink_resolve(client, std::string(without_dns_root(host.hostname)).c_str());
  }
  if (!is_tailnet_ipv4(peer))
    return route;
  if (!espframe_tailscale_prepare_peer(client, peer)) {
    trace_memory("tailscale-peer-wait");
    return route;
  }
  std::array<char, 16> address{};
  microlink_ip_to_str(peer, address.data());
  route.address = address.data();
  route.generation = before;
  return route;
}

TailscaleStatus tailscale_status() {
  const std::lock_guard lock(status_mutex);
  if (pending.load(std::memory_order_acquire))
    return {.state = "changing", .address = {}, .login_url = {}, .enabled = status.enabled};
  return status;
}

}  // namespace espframe::native
