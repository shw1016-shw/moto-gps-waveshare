import assert from "node:assert/strict";
import { test } from "node:test";

import {
  aggregatePrecipitation,
  createCaiyunWeatherProvider,
  validateWeatherQuery,
} from "../deploy-scf/src/caiyun-weather.js";
import { createGateway } from "../deploy-scf/src/gateway.js";

function caiyunResponse(overrides = {}) {
  return {
    status: "ok",
    server_time: 1_700_000_000,
    result: {
      realtime: {
        temperature: 21.4,
        apparent_temperature: 19.8,
        humidity: 0.63,
        skycon: "LIGHT_RAIN",
        wind: [{ speed: 12.3, direction: 180 }],
        aqi: { value: 87, description: "良" },
        ...(overrides.realtime ?? {}),
      },
      minutely: {
        description: "未来两小时不会下雨",
        precipitation_2h: Array.from({ length: 120 }, (_, minute) =>
          minute < 10 ? 0.4 : 0),
        ...(overrides.minutely ?? {}),
      },
      alert: { content: overrides.alerts ?? [] },
      ...(overrides.result ?? {}),
    },
  };
}

function providerWith(response, calls = []) {
  return createCaiyunWeatherProvider({
    token: "test-token",
    fetchImpl: async (url) => {
      calls.push(url);
      return { ok: true, json: async () => response };
    },
  });
}

const stubProvider = { planRoute: async () => ({}) };

test("aggregatePrecipitation buckets 120 minutes into 24 x 5-minute values", () => {
  const perMinute = Array.from({ length: 120 }, (_, minute) =>
    minute < 5 ? 1.0 : 0);
  const buckets = aggregatePrecipitation(perMinute);
  assert.equal(buckets.length, 24);
  assert.equal(buckets[0], 10); // 1.0 mm/h -> 10 on the 0.1 mm/h scale
  assert.equal(buckets[1], 0);

  // Values saturate at the u8 wire cap (25.5 mm/h).
  const heavy = aggregatePrecipitation(Array.from({ length: 120 }, () => 99));
  assert.ok(heavy.every((value) => value === 255));

  // Non-finite samples are ignored rather than poisoning the mean.
  // [NaN, 2, 0, 0, 0] -> mean of [2,0,0,0] = 0.5 mm/h -> 5 on the byte scale.
  const gapped = aggregatePrecipitation([NaN, 2, 0, 0, 0, ...Array(115).fill(0)]);
  assert.equal(gapped[0], 5);
});

test("validateWeatherQuery accepts only lat and lon", () => {
  const good = validateWeatherQuery(new URLSearchParams("lat=36.65&lon=117.0"));
  assert.deepEqual(good, { latitude: 36.65, longitude: 117.0 });

  assert.ok(validateWeatherQuery(new URLSearchParams("lat=36.65")).error);
  assert.ok(validateWeatherQuery(new URLSearchParams("lat=36.65&lon=117&extra=1")).error);
  assert.ok(validateWeatherQuery(new URLSearchParams("lat=95&lon=117")).error);
  assert.ok(validateWeatherQuery(new URLSearchParams("lat=36&lon=200")).error);
  assert.ok(validateWeatherQuery(new URLSearchParams("lat=abc&lon=117")).error);
});

test("provider maps realtime, minutely and alerts onto the wire payload", async () => {
  const provider = providerWith(caiyunResponse({
    alerts: [{
      title: "济南市气象台发布暴雨橙色预警信号",
      code: "10jinan-2026",
      status: "active",
    }],
  }));
  const payload = await provider.current({ latitude: 36.65, longitude: 117.0 });

  assert.equal(payload.protocol_version, 1);
  const weather = payload.weather;
  assert.equal(weather.temperature_c, 21.4);
  assert.equal(weather.apparent_temperature_c, 19.8);
  assert.equal(weather.humidity, 63); // 0.63 -> percent integer
  assert.equal(weather.wind_speed_kmh, 12.3);
  assert.equal(weather.skycon, "LIGHT_RAIN");
  assert.equal(weather.skycon_description, "小雨");
  assert.equal(weather.aqi, 87);
  assert.equal(weather.aqi_description, "良");
  assert.equal(weather.precipitation_5min.length, 24);
  assert.equal(weather.precipitation_5min[0], 4);
  assert.equal(weather.precipitation_summary, "未来两小时不会下雨");
  assert.equal(weather.alerts.length, 1);
  assert.equal(weather.alerts[0].severity, 3); // orange
  assert.ok(weather.alerts[0].title.includes("暴雨"));
});

test("provider caches by rounded coordinates for five minutes", async () => {
  const calls = [];
  const provider = createCaiyunWeatherProvider({
    token: "test-token",
    fetchImpl: async (url) => {
      calls.push(url);
      return { ok: true, json: async () => caiyunResponse() };
    },
  });
  await provider.current({ latitude: 36.6512, longitude: 117.0088 });
  await provider.current({ latitude: 36.6518, longitude: 117.0092 });
  assert.equal(calls.length, 1, "nearby queries must share one cache entry");

  // Different rounded coordinates trigger a second upstream call.
  await provider.current({ latitude: 36.67, longitude: 117.02 });
  assert.equal(calls.length, 2);
});

test("provider throws SERVER_MISCONFIGURED without a token", async () => {
  const provider = createCaiyunWeatherProvider({ token: "  " });
  await assert.rejects(
    () => provider.current({ latitude: 36.65, longitude: 117.0 }),
    (error) => error.code === "SERVER_MISCONFIGURED",
  );
  assert.deepEqual(provider.status(), { enabled: false });
});

test("provider surfaces upstream failures as retryable busy errors", async () => {
  const provider = createCaiyunWeatherProvider({
    token: "test-token",
    fetchImpl: async () => ({ ok: false, status: 429 }),
  });
  await assert.rejects(
    () => provider.current({ latitude: 36.65, longitude: 117.0 }),
    (error) => error.code === "PROVIDER_BUSY" && error.retryable === true,
  );
});

test("gateway /v1/weather proxies the provider and enforces query validation", async () => {
  const calls = [];
  const weatherProvider = {
    current: async (query) => {
      calls.push(query);
      return { protocol_version: 1, weather: { temperature_c: 20 } };
    },
    status: () => ({ enabled: true }),
  };
  const gateway = createGateway({ provider: stubProvider, weatherProvider });
  await new Promise((resolve) => gateway.listen(0, "127.0.0.1", resolve));
  const { port } = gateway.address();

  const good = await fetch(`http://127.0.0.1:${port}/v1/weather?lat=36.65&lon=117.0`);
  assert.equal(good.status, 200);
  const goodBody = await good.json();
  assert.equal(goodBody.weather.temperature_c, 20);
  assert.deepEqual(calls[0], { latitude: 36.65, longitude: 117.0 });

  const bad = await fetch(`http://127.0.0.1:${port}/v1/weather?lat=36.65`);
  assert.equal(bad.status, 400);
  assert.equal((await bad.json()).error.code, "INVALID_REQUEST");

  const noProvider = createGateway({ provider: stubProvider });
  await new Promise((resolve) => noProvider.listen(0, "127.0.0.1", resolve));
  const noProviderPort = noProvider.address().port;
  const missing = await fetch(
    `http://127.0.0.1:${noProviderPort}/v1/weather?lat=36.65&lon=117.0`);
  assert.equal(missing.status, 503);
  assert.equal((await missing.json()).error.code, "SERVER_MISCONFIGURED");

  gateway.close();
  noProvider.close();
});

test("gateway /healthz advertises weather capability from the provider", async () => {
  const gateway = createGateway({
    provider: stubProvider,
    weatherProvider: providerWith(caiyunResponse()),
  });
  await new Promise((resolve) => gateway.listen(0, "127.0.0.1", resolve));
  const { port } = gateway.address();
  const body = await (await fetch(`http://127.0.0.1:${port}/healthz`)).json();
  assert.equal(body.capabilities.weather, true);
  assert.deepEqual(body.weather_source, { enabled: true });
  gateway.close();

  const plain = createGateway({ provider: stubProvider });
  await new Promise((resolve) => plain.listen(0, "127.0.0.1", resolve));
  const plainBody = await (await fetch(
    `http://127.0.0.1:${plain.address().port}/healthz`)).json();
  assert.equal(plainBody.capabilities.weather, false);
  plain.close();
});
