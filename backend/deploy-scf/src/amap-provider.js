import { anySignal } from "./compat.js";
import {
  transformAmapRouteOptionsV2,
  transformAmapRouteV2,
} from "./amap-transformer.js";
import { wgs84ToGcj02 } from "./coordinates.js";
import { fetchLightsAlongRoute } from "./route-lights.js";
import {
  fetchGetWithTransientRetry,
  isTransientUpstreamStatus,
} from "./upstream-retry.js";

const DEFAULT_ENDPOINT = "https://restapi.amap.com/v5/direction/driving";

export class AmapProviderError extends Error {
  constructor(code, message, { retryable = true } = {}) {
    super(message);
    this.name = "AmapProviderError";
    this.code = code;
    this.retryable = retryable;
  }
}

function formatProviderPoint(point) {
  return `${Number(point.longitude_deg).toFixed(6)},${Number(point.latitude_deg).toFixed(6)}`;
}

export function buildAmapDrivingUrl(request, { key, endpoint = DEFAULT_ENDPOINT }) {
  if (typeof key !== "string" || key.trim() === "") {
    throw new AmapProviderError("SERVER_MISCONFIGURED", "AMap server key is not configured", {
      retryable: false,
    });
  }

  const origin = wgs84ToGcj02(request.origin);
  const destination = wgs84ToGcj02(request.destination);
  const url = new URL(endpoint);
  if (url.protocol !== "https:") {
    throw new AmapProviderError("SERVER_MISCONFIGURED", "AMap endpoint must use HTTPS", {
      retryable: false,
    });
  }
  url.searchParams.set("key", key);
  url.searchParams.set("origin", formatProviderPoint(origin));
  url.searchParams.set("destination", formatProviderPoint(destination));
  url.searchParams.set("strategy", "32");
  url.searchParams.set("show_fields", "cost,polyline,navi,tmcs");
  if (request.destination_poi_id) {
    url.searchParams.set("destination_id", request.destination_poi_id);
  }
  return url;
}

export function createAmapProvider({
  key,
  fetchImpl = globalThis.fetch,
  endpoint = DEFAULT_ENDPOINT,
  timeoutMs = 8000,
  maxAttempts = 3,
  retryDelayMs = 100,
  clock = Date.now,
} = {}) {
  if (typeof fetchImpl !== "function") {
    throw new TypeError("fetchImpl must be a function");
  }

  async function fetchRoutePayload(request, { signal } = {}) {
      const url = buildAmapDrivingUrl(request, { key, endpoint });
      const deadlineSignal = AbortSignal.timeout(timeoutMs);
      const signals = [deadlineSignal];
      if (signal) signals.push(signal);
      const requestSignal = anySignal(signals);

      let response;
      try {
        response = await fetchGetWithTransientRetry(fetchImpl, url, {
          headers: { Accept: "application/json" },
          signal: requestSignal,
          maxAttempts,
          retryDelayMs,
        });
      } catch (error) {
        console.error("[amap-dbg] fetch failed:", error?.name, error?.message,
          "cause:", error?.cause?.message ?? error?.cause,
          "code:", error?.code);
        const code =
          deadlineSignal.aborted || error?.name === "TimeoutError"
            ? "PROVIDER_TIMEOUT"
            : "PROVIDER_UNAVAILABLE";
        throw new AmapProviderError(code, "AMap route service is unavailable");
      }

      if (!response.ok) {
        throw new AmapProviderError(
          "PROVIDER_HTTP_ERROR",
          `AMap returned HTTP ${response.status}`,
          {
            retryable:
              isTransientUpstreamStatus(response.status) || response.status === 429,
          },
        );
      }

      let payload;
      try {
        payload = await response.json();
      } catch {
        throw new AmapProviderError("PROVIDER_INVALID_JSON", "AMap returned invalid JSON");
      }
      return payload;
  }

  return {
    async planRoute(request, options = {}) {
      const payload = await fetchRoutePayload(request, options);
      const route = transformAmapRouteV2(payload, { generatedAtMs: clock() });
      // Selected-route bundles carry the along-route traffic-light offsets so
      // the device can show "distance to next signal". Preview/option lists
      // skip the lookup to keep the multi-route response cheap. The lookup is
      // best-effort: on failure lights stays empty and downstream consumers
      // treat the route as having no light data.
      route.lights = await fetchLightsAlongRoute(route.polyline, {
        fetchImpl,
      });
      return route;
    },

    async planRouteOptions(request, options = {}) {
      const payload = await fetchRoutePayload(request, options);
      const routes = transformAmapRouteOptionsV2(payload, { generatedAtMs: clock() });
      return routes.map((route) => ({ ...route, lights: [] }));
    },
  };
}
