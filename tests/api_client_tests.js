const assert = require("assert/strict");
const vm = require("vm");
const fs = require("fs");
const { transformSync } = require("esbuild");

const source = fs.readFileSync("docs/webserver/src/api_client.ts", "utf8");
const context = { module: { exports: {} }, exports: {}, fetch, AbortController, URLSearchParams, setTimeout, clearTimeout, Promise };
vm.runInNewContext(transformSync(source, { loader: "ts", format: "cjs", target: "es2018" }).code, context);
const { EspframeApiClient, EspframeApiError } = context.module.exports;
const contract = {
  contract_version: 2, api_version: 1, base_path: "/espframe/api/v1",
  capabilities_path: "/espframe/api/v1/capabilities", configuration_path: "/espframe/api/v1/configuration",
  reset_path: "/espframe/api/v1/reset", reset_modes: ["customization", "factory"],
  update_mode: "atomic", configuration_available: true, configuration_read: true,
  configuration_write: true, configuration_encoding: "application/x-www-form-urlencoded",
  configuration_parameter: "configuration", legacy_entity_api: true, backup_versions: [1], setting_count: 1,
};

function response(body, status = 200) {
  return { ok: status >= 200 && status < 300, status, async json() { return body; } };
}

async function main() {
  const calls = [];
  const fakeFetch = async (url, init) => {
    calls.push([url, init && init.method]);
    if (url.endsWith("/capabilities")) return response(contract);
    if (url.endsWith("/configuration") && init && init.method === "POST") return response({ api_version: 1, status: "accepted" });
    if (url.endsWith("/configuration")) return response({ api_version: 1, reset_epoch: 0, values: { amount: 2 }, unavailable: [] });
    if (url.endsWith("/reset") && init && init.method === "POST") return response({ status: "accepted" });
    return response({});
  };
  context.fetch = fakeFetch;
  const client = new EspframeApiClient(contract.capabilities_path, 1000);
  await Promise.all([
    client.updateSettings({ amount: 2 }, [{ key: "amount", domain: "number", url: "/number/Amount", value: 2 }]),
    client.updateSettings({ amount: 3 }, [{ key: "amount", domain: "number", url: "/number/Amount", value: 3 }]),
  ]);
  assert.deepEqual(calls.map(call => call[0]), [
    "/espframe/api/v1/capabilities", "/espframe/api/v1/configuration", "/espframe/api/v1/configuration", "/espframe/api/v1/configuration",
  ], "versioned writes should negotiate once and serialize");

  const reset = client.reset("customization");
  await Promise.all([
    reset,
    assert.rejects(client.post("/button/restart"), error => error.code === "reset_pending"),
    assert.rejects(client.postText("/text/name/set", "Old name"), error => error.code === "reset_pending"),
  ]);
  assert.equal(calls.at(-1)[0], contract.reset_path, "commands queued behind a reset must never reach the device");

  const retry = new EspframeApiClient(contract.capabilities_path);
  context.fetch = async (url, init) => url === contract.reset_path ? response({}, 500) : fakeFetch(url, init);
  await Promise.all([assert.rejects(retry.reset("factory")), retry.post("/button/restart")]);
  assert.equal(calls.at(-1)[0], "/button/restart", "a rejected reset leaves the queue usable");
  await assert.rejects(client.updateSettings({ amount: 4 }, []), error => error.code === "reset_pending");

  const oldCapabilities = { ...contract, reset_path: undefined, reset_modes: undefined };
  const oldFirmware = new EspframeApiClient(oldCapabilities.capabilities_path, 1000);
  context.fetch = async (url, init) => {
    if (url.endsWith("/capabilities")) return response(oldCapabilities);
    if (url.endsWith("/configuration")) return response({ api_version: 1, values: { amount: 2 }, unavailable: [] });
    if (url.endsWith("/configuration") && init && init.method === "POST") return response({ api_version: 1, status: "accepted" });
    return response({});
  };
  const oldSnapshot = await oldFirmware.getConfigurationSnapshot();
  assert.equal(oldSnapshot.reset_epoch, 0, "older firmware snapshots should default to epoch zero");
  assert.equal(oldSnapshot.secrets_configured, undefined, "older firmware lists no write-only secrets");

  const secretsClient = new EspframeApiClient(contract.capabilities_path, 1000);
  context.fetch = async (url) => {
    if (url.endsWith("/capabilities")) return response(contract);
    if (url.endsWith("/configuration")) {
      return response({
        api_version: 1, reset_epoch: 0, api_key_configured: true,
        secrets_configured: { api_key: true, wireguard_private_key: false },
        values: { amount: 2 }, unavailable: [],
      });
    }
    return response({});
  };
  const secretsSnapshot = await secretsClient.getConfigurationSnapshot();
  // The client runs in a separate vm realm, so compare structure rather than prototypes.
  assert.equal(JSON.stringify(secretsSnapshot.secrets_configured), JSON.stringify({ api_key: true, wireguard_private_key: false }));
  assert.equal(secretsSnapshot.api_key_configured, true);
  assert.equal(secretsSnapshot.values.wireguard_private_key, undefined, "secret values are never part of the snapshot");

  const pollingClient = new EspframeApiClient(contract.capabilities_path, 1000);
  let nextEpoch = 3;
  let writeEpoch;
  context.fetch = async (url, init) => {
    if (url.endsWith("/capabilities")) return response(contract);
    if (init?.method === "POST") {
      writeEpoch = JSON.parse(new URLSearchParams(init.body).get("configuration")).reset_epoch;
      return response({ api_version: 1, status: "accepted" });
    }
    if (init?.headers?.["If-None-Match"] === 'W/"3"') return { status: 304 };
    return {
      ...response({ api_version: 1, reset_epoch: nextEpoch, values: { amount: 2 }, unavailable: [] }),
      headers: { get: name => name === "ETag" ? 'W/"' + nextEpoch + '"' : null },
    };
  };
  await pollingClient.getConfigurationSnapshot();
  assert.equal(await pollingClient.pollConfiguration('W/"3"'), null, "an unchanged response has no JSON body");
  nextEpoch = 4;
  const observed = await pollingClient.pollConfiguration();
  assert.equal(observed.etag, 'W/"4"');
  await pollingClient.updateSettings({ amount: 5 }, []);
  assert.equal(writeEpoch, 3, "an unaccepted background snapshot must not retag a local draft after a reset");
  pollingClient.useConfigurationSnapshot(observed.snapshot);
  await pollingClient.updateSettings({ amount: 5 }, []);
  assert.equal(writeEpoch, 4, "accepting refreshed settings adopts the new reset epoch");

  for (const secrets of [true, [], { wireguard_private_key: "yes" }]) {
    const invalidClient = new EspframeApiClient(contract.capabilities_path, 1000);
    context.fetch = async (url) => {
      if (url.endsWith("/capabilities")) return response(contract);
      return response({ api_version: 1, reset_epoch: 0, secrets_configured: secrets, values: {}, unavailable: [] });
    };
    await assert.rejects(
      invalidClient.getConfigurationSnapshot(),
      error => error instanceof EspframeApiError && error.message === "invalid_configuration_snapshot",
      "a malformed secrets_configured map must be rejected",
    );
  }

  for (const firmwarePolicy of [undefined, true]) {
    const capabilities = { ...contract, firmware_rotation_policy: firmwarePolicy };
    const rotationClient = new EspframeApiClient(contract.capabilities_path, 1000);
    let sent;
    context.fetch = async (url, init) => {
      if (url.endsWith("/capabilities")) return response(capabilities);
      if (init && init.method === "POST") {
        sent = JSON.parse(new URLSearchParams(init.body).get("configuration")).values;
        return response({ api_version: 1, status: "accepted" });
      }
      return response({ api_version: 1, reset_epoch: 0, values: {}, unavailable: [] });
    };
    const requested = { screen_rotation: "90", portrait_pairing: true };
    const compatible = { ...requested, portrait_pairing: false };
    await rotationClient.updateSettings(requested, [], compatible);
    assert.deepEqual(sent, firmwarePolicy ? requested : compatible);

    const disableDeveloperMode = { developer_features_enabled: false };
    const disableWithRotation = { ...disableDeveloperMode, screen_rotation: "0" };
    await rotationClient.updateSettings(disableDeveloperMode, [], disableWithRotation);
    assert.deepEqual(sent, firmwarePolicy ? disableDeveloperMode : disableWithRotation);
  }

  const offline = new EspframeApiClient(contract.capabilities_path, 1000);
  context.fetch = async () => { throw new TypeError("network"); };
  await assert.rejects(offline.getConfigurationSnapshot(), error => error instanceof EspframeApiError && error.kind === "offline");
  context.fetch = fakeFetch;
  console.log("API client tests passed");
}
main().catch(error => { console.error(error); process.exitCode = 1; });
