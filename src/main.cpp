#include <ESP8266WiFi.h>

#include "HttpPoster.h"
#include "secrets.h"

constexpr unsigned long WIFI_RETRY_INTERVAL_MS = 5000UL;
constexpr unsigned long WIFI_DOT_INTERVAL_MS = 500UL;
constexpr unsigned long POST_BASE_INTERVAL_MS = 10000UL;
constexpr unsigned long POST_MAX_BACKOFF_MS = 60000UL;
constexpr uint16_t HTTP_TIMEOUT_MS = 5000;

// Поріг RSSI з гістерезисом, щоб не спамити на межі сигналу
constexpr int8_t RSSI_WARN_THRESHOLD_DBM = -75;
constexpr int8_t RSSI_RECOVER_THRESHOLD_DBM = -70;

constexpr size_t EVENT_QUEUE_CAPACITY = 4;

struct QueuedEvent
{
  bool used = false;
  uint8_t priority = 1; // вище число = вищий пріоритет (1 = warning, 2 = critical)
  String event;
  String severity;
  String title;
  String message;
};

class EventQueue
{
public:
  bool enqueue(const char *event,
               const char *severity,
               const char *title,
               const char *message,
               uint8_t priority = 1)
  {
    // Шукаємо вільний слот
    for (size_t i = 0; i < EVENT_QUEUE_CAPACITY; ++i)
    {
      if (!slots_[i].used)
      {
        writeSlot(slots_[i], event, severity, title, message, priority);
        return true;
      }
    }

    // Якщо черга повна — витісняємо найменш пріоритетну подію (або найстарішу при рівному пріоритеті)
    size_t victimIdx = 0;
    for (size_t i = 1; i < EVENT_QUEUE_CAPACITY; ++i)
    {
      if (slots_[i].priority < slots_[victimIdx].priority)
      {
        victimIdx = i;
      }
    }

    if (priority < slots_[victimIdx].priority)
    {
      return false; // нова подія менш важлива за всі наявні
    }

    writeSlot(slots_[victimIdx], event, severity, title, message, priority);
    return true;
  }

  bool hasEvents() const
  {
    for (size_t i = 0; i < EVENT_QUEUE_CAPACITY; ++i)
    {
      if (slots_[i].used)
      {
        return true;
      }
    }
    return false;
  }

  bool popHighest(QueuedEvent &out)
  {
    int bestIdx = -1;
    for (size_t i = 0; i < EVENT_QUEUE_CAPACITY; ++i)
    {
      if (!slots_[i].used)
      {
        continue;
      }
      if (bestIdx < 0 || slots_[i].priority > slots_[bestIdx].priority)
      {
        bestIdx = static_cast<int>(i);
      }
    }

    if (bestIdx < 0)
    {
      return false;
    }

    out = slots_[bestIdx];
    slots_[bestIdx].used = false;
    return true;
  }

private:
  QueuedEvent slots_[EVENT_QUEUE_CAPACITY];

  static void writeSlot(QueuedEvent &slot,
                        const char *event,
                        const char *severity,
                        const char *title,
                        const char *message,
                        uint8_t priority)
  {
    slot.used = true;
    slot.priority = priority;
    slot.event = event;
    slot.severity = severity;
    slot.title = title;
    slot.message = message;
  }
};

unsigned long lastWifiAttemptMs = 0;
unsigned long lastWifiDotMs = 0;
bool wasWifiConnected = false;
bool rssiLowActive = false;
uint32_t notificationSeq = 0;

EventQueue priorityQueue;

HttpPoster poster(SERVER_HOST,
                  SERVER_PORT,
                  SERVER_PATH,
                  POST_BASE_INTERVAL_MS,
                  POST_MAX_BACKOFF_MS,
                  HTTP_TIMEOUT_MS);

static void startWifi()
{
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  lastWifiAttemptMs = millis();
  lastWifiDotMs = lastWifiAttemptMs;
  Serial.printf("Connecting to %s", WIFI_SSID);
}

static void logPostResult(const PostResult &res, const char *kind)
{
  if (!res.transportOk)
  {
    Serial.printf("[HTTP:%s] POST failed: %s (failures=%u, next=%lums)\n",
                  kind,
                  res.error.c_str(),
                  poster.consecutiveFailures(),
                  poster.currentIntervalMs());
    return;
  }

  Serial.printf("[HTTP:%s] code=%d, Content-Type='%s'\n",
                kind,
                res.httpCode,
                res.contentType.c_str());

  if (res.jsonValid && res.hasStatus && res.status == F("queued"))
  {
    Serial.printf("[PUSH:%s] queued (id=%s, next=%lums)\n",
                  kind,
                  res.notificationId.length() ? res.notificationId.c_str() : "n/a",
                  poster.currentIntervalMs());
  }
  else
  {
    Serial.printf("[PUSH:%s] rejected: %s (failures=%u, next=%lums)\n",
                  kind,
                  res.error.c_str(),
                  poster.consecutiveFailures(),
                  poster.currentIntervalMs());
  }
}

static void monitorTelemetryTriggers(unsigned long now, int8_t rssi)
{
  if (rssi == 0)
  {
    return; // некоректне значення RSSI до стабілізації з'єднання
  }

  if (!rssiLowActive && rssi <= RSSI_WARN_THRESHOLD_DBM)
  {
    rssiLowActive = true;
    char msg[64];
    snprintf(msg, sizeof(msg), "Signal dropped to %d dBm at %lu ms", rssi, now);
    priorityQueue.enqueue("rssi_low", "warning", "Weak Wi-Fi signal", msg, 1);
  }
  else if (rssiLowActive && rssi >= RSSI_RECOVER_THRESHOLD_DBM)
  {
    rssiLowActive = false;
    char msg[64];
    snprintf(msg, sizeof(msg), "Signal recovered to %d dBm", rssi);
    priorityQueue.enqueue("rssi_recovered", "info", "Wi-Fi signal OK", msg, 1);
  }
}

static bool sendNotification(const char *event,
                             const char *severity,
                             const char *title,
                             const char *message,
                             unsigned long now,
                             int8_t rssi,
                             const char *kind)
{
  PushNotification notif;
  notif.deviceId = "wemos-d1-mini-01";
  notif.seq = ++notificationSeq;
  notif.event = event;
  notif.severity = severity;
  notif.title = title;
  notif.message = message;
  notif.uptimeMs = now;
  notif.rssiDbm = rssi;

  const PostResult res = poster.postNotification(notif, now);
  logPostResult(res, kind);
  return res.transportOk && res.jsonValid && res.hasStatus && res.status == F("queued");
}

void setup()
{
  Serial.begin(115200);
  Serial.println();
  startWifi();
}

void loop()
{
  const unsigned long now = millis();
  const bool isConnected = (WiFi.status() == WL_CONNECTED);

  if (!isConnected)
  {
    if (wasWifiConnected)
    {
      wasWifiConnected = false;
      Serial.println();
      Serial.println(F("[WIFI] Disconnected"));
      priorityQueue.enqueue("wifi_lost", "critical", "Wi-Fi lost", "STA disconnected", 2);
    }

    if (now - lastWifiDotMs >= WIFI_DOT_INTERVAL_MS)
    {
      lastWifiDotMs = now;
      Serial.print('.');
    }

    if (now - lastWifiAttemptMs >= WIFI_RETRY_INTERVAL_MS)
    {
      Serial.println();
      startWifi();
    }
    return;
  }

  if (!wasWifiConnected)
  {
    wasWifiConnected = true;
    Serial.println();
    Serial.print(F("Connected! IP address: "));
    Serial.println(WiFi.localIP());
    poster.resetBackoff(now, true);
    priorityQueue.enqueue("wifi_reconnected", "info", "Wi-Fi restored", "STA connected to AP", 2);
  }

  const int8_t rssi = WiFi.RSSI();
  monitorTelemetryTriggers(now, rssi);

  // 1. Позапланова відправка пріоритетних подій (не чекає 10s heartbeat, але поважає backoff)
  if (priorityQueue.hasEvents() && poster.shouldAttempt(now))
  {
    QueuedEvent ev;
    if (priorityQueue.popHighest(ev))
    {
      const bool ok = sendNotification(ev.event.c_str(),
                                       ev.severity.c_str(),
                                       ev.title.c_str(),
                                       ev.message.c_str(),
                                       now,
                                       rssi,
                                       "PRIO");
      if (!ok)
      {
        // Повертаємо подію назад у чергу, щоб не загубити при збої сервера
        priorityQueue.enqueue(ev.event.c_str(),
                              ev.severity.c_str(),
                              ev.title.c_str(),
                              ev.message.c_str(),
                              ev.priority);
      }
      return;
    }
  }

  // 2. Планова телеметрія
  if (poster.shouldAttempt(now))
  {
    sendNotification("telemetry_push",
                     "info",
                     "WeMos D1 mini",
                     "Node is online and reporting",
                     now,
                     rssi,
                     "TELEM");
  }
}
