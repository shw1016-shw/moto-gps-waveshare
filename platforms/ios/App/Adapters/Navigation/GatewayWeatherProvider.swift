import Foundation

enum WeatherGatewayError: LocalizedError {
    case invalidEndpoint
    case rejected(code: String, message: String)
    case invalidResponse

    var errorDescription: String? {
        switch self {
        case .invalidEndpoint:
            "天气网关地址无效"
        case let .rejected(code, message):
            "\(message)（\(code)）"
        case .invalidResponse:
            "天气网关返回了无法识别的数据"
        }
    }
}

/// One official China weather alert projected onto the BLE wire enum.
struct GatewayWeatherAlert {
    let severity: UInt8
    let title: String
}

/// Decoded `/v1/weather` payload, ready to be handed to the BLE bridge.
struct GatewayWeatherReport {
    let temperatureC: Double?
    let apparentTemperatureC: Double?
    let humidityPct: UInt8
    let windSpeedKPH: Double?
    let skycon: UInt8
    let aqi: UInt32
    let aqiLevel: UInt8
    let precipitationBuckets: [NSNumber]
    let alerts: [GatewayWeatherAlert]
    let summary: String
}

/// Calls the project's own gateway `/v1/weather` endpoint. The Caiyun token
/// never leaves the gateway; this provider only carries coordinates.
final class GatewayWeatherProvider: @unchecked Sendable {
    private let baseURL: URL
    private let session: URLSession
    private let decoder = JSONDecoder()

    init(baseURL: URL, session: URLSession = .shared) {
        self.baseURL = baseURL
        self.session = session
    }

    func weather(latitudeDeg: Double, longitudeDeg: Double) async throws -> GatewayWeatherReport {
        var components = URLComponents(url: baseURL.appending(path: "v1/weather"),
                                       resolvingAgainstBaseURL: true)
        components?.queryItems = [
            URLQueryItem(name: "lat", value: String(format: "%.4f", latitudeDeg)),
            URLQueryItem(name: "lon", value: String(format: "%.4f", longitudeDeg)),
        ]
        guard let endpoint = components?.url,
              endpoint.scheme == "https" || endpoint.host == "127.0.0.1" || endpoint.host == "localhost"
        else {
            throw WeatherGatewayError.invalidEndpoint
        }

        var urlRequest = URLRequest(url: endpoint)
        urlRequest.timeoutInterval = 15
        urlRequest.setValue("application/json", forHTTPHeaderField: "Accept")

        let (data, response) = try await session.data(for: urlRequest)
        guard let http = response as? HTTPURLResponse else {
            throw WeatherGatewayError.invalidResponse
        }
        guard (200 ..< 300).contains(http.statusCode) else {
            if let failure = try? decoder.decode(GatewayWeatherFailureEnvelope.self, from: data) {
                throw WeatherGatewayError.rejected(
                    code: failure.error.code,
                    message: failure.error.message
                )
            }
            throw WeatherGatewayError.invalidResponse
        }
        let payload = try decoder.decode(GatewayWeatherEnvelope.self, from: data)
        return payload.weather.makeReport()
    }
}

// MARK: - JSON envelope

private struct GatewayWeatherFailureEnvelope: Decodable {
    struct Failure: Decodable {
        let code: String
        let message: String
    }

    let error: Failure
}

private struct GatewayWeatherEnvelope: Decodable {
    let weather: GatewayWeatherPayload
}

private struct GatewayWeatherPayload: Decodable {
    struct Alert: Decodable {
        let title: String
        let severity: UInt8
    }

    let temperature_c: Double?
    let apparent_temperature_c: Double?
    let humidity: UInt8?
    let wind_speed_kmh: Double?
    let skycon: String?
    let aqi: UInt32?
    let aqi_description: String?
    let precipitation_5min: [Int]?
    let precipitation_summary: String?
    let alerts: [Alert]?

    /// The wire Skycon enum keeps the upstream string order; see
    /// moto::ble::Skycon in shared/ble_protocol. Unknown strings fall back to
    /// Cloudy (4), the same least-wrong default the gateway uses.
    static func skyconIndex(_ name: String?) -> UInt8 {
        guard let name else { return 4 }
        let table = [
            "CLEAR_DAY", "CLEAR_NIGHT", "PARTLY_CLOUDY_DAY", "PARTLY_CLOUDY_NIGHT",
            "CLOUDY", "LIGHT_HAZE", "MODERATE_HAZE", "HEAVY_HAZE", "LIGHT_RAIN",
            "MODERATE_RAIN", "HEAVY_RAIN", "STORM", "FOG", "LIGHT_SNOW",
            "MODERATE_SNOW", "HEAVY_SNOW", "DUST", "SANDSTORM",
        ]
        return UInt8(table.firstIndex(of: name) ?? 4)
    }

    /// The gateway already derives the AQI grade, but only the numeric grade
    /// travels the wire. Recover it from the Chinese description so the round
    /// display shows "优/良/轻度污染..." without duplicating the standard.
    static func aqiLevelIndex(_ description: String?) -> UInt8 {
        guard let description else { return 0 }
        let table = ["优", "良", "轻度污染", "中度污染", "重度污染", "严重污染"]
        return UInt8(table.firstIndex(of: description).map { $0 + 1 } ?? 0)
    }

    func makeReport() -> GatewayWeatherReport {
        GatewayWeatherReport(
            temperatureC: temperature_c,
            apparentTemperatureC: apparent_temperature_c,
            humidityPct: humidity.map { UInt8(clamping: $0) } ?? 0,
            windSpeedKPH: wind_speed_kmh,
            skycon: Self.skyconIndex(skycon),
            aqi: aqi.map { min($0, 65_535) } ?? 0,
            aqiLevel: Self.aqiLevelIndex(aqi_description),
            precipitationBuckets: (precipitation_5min ?? [])
                .prefix(24)
                .map { NSNumber(value: max(0, min($0, 255))) },
            alerts: (alerts ?? []).prefix(3).compactMap { alert in
                guard !alert.title.isEmpty else { return nil }
                return GatewayWeatherAlert(
                    severity: min(alert.severity, 4),
                    title: alert.title
                )
            },
            summary: precipitation_summary ?? ""
        )
    }
}

// MARK: - BLE projection

extension GatewayWeatherReport {
    /// Builds the bridge input owned by MotoBLEProtocolBridge; Swift never
    /// touches the 0x15 binary layout itself.
    func makeBLEInput() -> MotoBLEWeatherInput {
        let input = MotoBLEWeatherInput()
        input.hasRealtime = temperatureC != nil
        input.hasMinutely = !precipitationBuckets.isEmpty || !summary.isEmpty
        input.hasAlerts = !alerts.isEmpty
        input.temperatureC = temperatureC ?? 0
        input.apparentTemperatureC = apparentTemperatureC ?? temperatureC ?? 0
        input.humidityPct = humidityPct
        input.windSpeedKPH = windSpeedKPH ?? 0
        input.skycon = skycon
        input.aqi = aqi
        input.aqiLevel = aqiLevel
        input.precipIntensity = precipitationBuckets
        input.summary = summary
        input.alerts = alerts.map { alert in
            let item = MotoBLEWeatherAlertInput()
            item.severity = alert.severity
            item.title = alert.title
            return item
        }
        return input
    }
}
