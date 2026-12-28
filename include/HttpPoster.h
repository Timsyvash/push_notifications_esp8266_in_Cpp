#pragma once

#include <Arduino.h>

struct PushNotification
{
    const char *deviceId = "wemos-d1-mini-01";
    const char *event = "heartbeat";
    const char *title = "ESP8266 Status";
    const char *message = "Periodic push notification";
    const char *severity = "info"; // info | warning | critical
    uint32_t seq = 0;
    unsigned long uptimeMs = 0;
    int8_t rssiDbm = 0;
};

struct PostResult
{
    bool transportOk = false; // true, якщо отримали HTTP-відповідь (> 0)
    bool isJson = false;      // true, якщо Content-Type містить application/json
    bool jsonValid = false;   // true, якщо ArduinoJson успішно розпарсив відповідь
    bool hasStatus = false;   // true, якщо є непорожнє поле "status"
    int httpCode = 0;         // HTTP-код або код помилки HTTPClient
    String status;            // наприклад, "queued"
    String notificationId;    // опціональний ID з відповіді сервера
    String contentType;       // заголовок Content-Type
    String payload;           // сире тіло відповіді
    String error;             // текстовий опис помилки
};

class HttpPoster
{
public:
    HttpPoster(const char *host,
               uint16_t port,
               const char *path,
               unsigned long baseIntervalMs = 10000UL,
               unsigned long maxBackoffMs = 60000UL,
               uint16_t timeoutMs = 5000);

    bool shouldAttempt(unsigned long nowMs) const;
    PostResult postNotification(const PushNotification &notification, unsigned long nowMs);
    void resetBackoff(unsigned long nowMs, bool attemptImmediately = true);

    unsigned long currentIntervalMs() const { return currentIntervalMs_; }
    uint8_t consecutiveFailures() const { return consecutiveFailures_; }

private:
    const char *host_;
    uint16_t port_;
    const char *path_;
    unsigned long baseIntervalMs_;
    unsigned long maxBackoffMs_;
    unsigned long currentIntervalMs_;
    unsigned long lastAttemptMs_ = 0;
    uint16_t timeoutMs_;
    uint8_t consecutiveFailures_ = 0;
    bool forceNextAttempt_ = true;

    void recordSuccess(unsigned long nowMs);
    void recordFailure(unsigned long nowMs);
};
