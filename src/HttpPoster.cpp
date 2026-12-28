#include "HttpPoster.h"

#include <ArduinoJson.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WiFi.h>

HttpPoster::HttpPoster(const char *host,
                       uint16_t port,
                       const char *path,
                       unsigned long baseIntervalMs,
                       unsigned long maxBackoffMs,
                       uint16_t timeoutMs)
    : host_(host),
      port_(port),
      path_(path),
      baseIntervalMs_(baseIntervalMs),
      maxBackoffMs_(maxBackoffMs),
      currentIntervalMs_(baseIntervalMs),
      timeoutMs_(timeoutMs)
{
}

bool HttpPoster::shouldAttempt(unsigned long nowMs) const
{
    if (forceNextAttempt_)
    {
        return true;
    }
    return (nowMs - lastAttemptMs_) >= currentIntervalMs_;
}

void HttpPoster::resetBackoff(unsigned long nowMs, bool attemptImmediately)
{
    consecutiveFailures_ = 0;
    currentIntervalMs_ = baseIntervalMs_;
    lastAttemptMs_ = nowMs;
    forceNextAttempt_ = attemptImmediately;
}

void HttpPoster::recordSuccess(unsigned long nowMs)
{
    consecutiveFailures_ = 0;
    currentIntervalMs_ = baseIntervalMs_;
    lastAttemptMs_ = nowMs;
    forceNextAttempt_ = false;
}

void HttpPoster::recordFailure(unsigned long nowMs)
{
    if (consecutiveFailures_ < 255)
    {
        ++consecutiveFailures_;
    }

    if (currentIntervalMs_ >= maxBackoffMs_)
    {
        currentIntervalMs_ = maxBackoffMs_;
    }
    else
    {
        const unsigned long doubled = currentIntervalMs_ * 2UL;
        currentIntervalMs_ = (doubled < currentIntervalMs_ || doubled > maxBackoffMs_)
                                 ? maxBackoffMs_
                                 : doubled;
    }

    lastAttemptMs_ = nowMs;
    forceNextAttempt_ = false;
}

PostResult HttpPoster::postNotification(const PushNotification &notification, unsigned long nowMs)
{
    PostResult result;

    // 1. Формуємо JSON payload сповіщення
    JsonDocument reqDoc;
    reqDoc["schema"] = 1;
    reqDoc["device_id"] = notification.deviceId;
    reqDoc["seq"] = notification.seq;
    reqDoc["event"] = notification.event;
    reqDoc["severity"] = notification.severity;
    reqDoc["title"] = notification.title;
    reqDoc["message"] = notification.message;

    JsonObject telemetry = reqDoc["telemetry"].to<JsonObject>();
    telemetry["uptime_ms"] = notification.uptimeMs;
    telemetry["rssi_dbm"] = notification.rssiDbm;
    telemetry["free_heap"] = ESP.getFreeHeap();

    String requestBody;
    serializeJson(reqDoc, requestBody);

    // 2. Виконуємо HTTP POST
    WiFiClient client;
    HTTPClient http;

    http.setReuse(false);
    http.setTimeout(timeoutMs_);

    if (!http.begin(client, host_, port_, path_))
    {
        result.error = F("begin() failed");
        recordFailure(nowMs);
        return result;
    }

    const char *headerKeys[] = {"Content-Type"};
    http.collectHeaders(headerKeys, 1);
    http.addHeader(F("Content-Type"), F("application/json"));

    result.httpCode = http.POST(requestBody);

    if (result.httpCode <= 0)
    {
        result.error = http.errorToString(result.httpCode);
        http.end();
        recordFailure(nowMs);
        return result;
    }

    result.transportOk = true;
    result.contentType = http.header("Content-Type");
    String contentTypeLower = result.contentType;
    contentTypeLower.toLowerCase();
    result.isJson = contentTypeLower.indexOf(F("application/json")) >= 0;

    result.payload = http.getString();
    http.end();

    if (result.httpCode != HTTP_CODE_OK)
    {
        result.error = F("Unexpected HTTP status");
        recordFailure(nowMs);
        return result;
    }

    if (!result.isJson)
    {
        result.error = F("Unexpected Content-Type");
        recordFailure(nowMs);
        return result;
    }

    // 3. Парсимо JSON-відповідь через ArduinoJson
    JsonDocument respDoc;
    const DeserializationError parseErr = deserializeJson(respDoc, result.payload);
    if (parseErr)
    {
        result.error = String(F("JSON parse error: ")) + parseErr.c_str();
        recordFailure(nowMs);
        return result;
    }

    result.jsonValid = true;

    if (respDoc["status"].is<const char *>())
    {
        result.status = respDoc["status"].as<const char *>();
        result.hasStatus = result.status.length() > 0;
    }

    if (respDoc["notification_id"].is<const char *>())
    {
        result.notificationId = respDoc["notification_id"].as<const char *>();
    }

    if (result.hasStatus && result.status == F("queued"))
    {
        recordSuccess(nowMs);
        return result;
    }

    result.error = result.hasStatus
                       ? (F("Unexpected status: ") + result.status)
                       : F("Missing 'status' field in JSON");
    recordFailure(nowMs);
    return result;
}
