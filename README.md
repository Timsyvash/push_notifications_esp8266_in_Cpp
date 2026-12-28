push_notifications_esp8266_in_Cpp

Надійна система телеметрії та push-сповіщень для WeMos D1 mini (ESP8266) із модульним Python-бекендом (ThreadingHTTPServer), валідацією JSON через ArduinoJson v7, експоненційним backoff і пріоритетною чергою подій.

Основні можливості

Структурований JSON-протокол: передача телеметрії (schema, device_id, seq, event, severity, title, message, uptime_ms, rssi_dbm, free_heap) та валідація відповідей сервера через ArduinoJson v7.

Клас HttpPoster: інкапсульований HTTP-клієнт із перевіркою Content-Type: application/json, таймаутами та експоненційним backoff (10s → 20s → 40s → 60s).

Черга пріоритетних подій (EventQueue): кільцевий буфер на 4 слоти у main.cpp для позапланової відправки критичних подій:

wifi_lost / wifi_reconnected (пріоритет 2),

rssi_low (<= -75 dBm) / rssi_recovered (>= -70 dBm) із гістерезисом (пріоритет 1),

повернення події назад у чергу у разі тимчасової недоступності сервера.

Python-сервер (server_9080.py):

GET / або GET /health — перевірка стану сервісу (200 OK).

POST /postplain/ — прийом та логування JSON, генерація унікального notification_id (notif-1, notif-2, ...).

Коректний JSON 405 Method Not Allowed для неправильних HTTP-методів і 400 для невалідного JSON.

Безпечна конфігурація: облікові дані Wi-Fi та адреса сервера винесені у include/secrets.h (ігнорується Git), у репозиторії зберігається include/secrets.example.h.

Структура проєкту

push_notifications_esp8266_in_Cpp/
├── include/
│   ├── HttpPoster.h          # Опис PushNotification, PostResult та класу HttpPoster
│   ├── secrets.example.h     # Шаблон конфігурації Wi-Fi і сервера
│   └── secrets.h             # Локальні секрети (не комітити, у .gitignore)
├── src/
│   ├── HttpPoster.cpp        # Реалізація HTTP POST, ArduinoJson і backoff
│   └── main.cpp              # Wi-Fi, EventQueue, моніторинг RSSI та плановий heartbeat
├── server_9080.py            # Python HTTP-сервер (порт 9080)
├── platformio.ini            # Конфігурація PlatformIO та залежності
├── .gitignore
└── README.md

Вимоги та залежності

Апаратне забезпечення: WeMos D1 mini (ESP8266) або сумісна плата.

Прошивка: PlatformIO + Arduino framework, бібліотека bblanchon/ArduinoJson@^7:

lib_deps =
  bblanchon/ArduinoJson@^7

Сервер: Python 3.8+ (використовуються лише стандартні модулі http.server, json, itertools).

Швидкий старт

1. Налаштування секретів

Скопіюйте шаблон і вкажіть власні параметри Wi-Fi та IP-адресу ПК із сервером:

Copy-Item .\include\secrets.example.h .\include\secrets.h

Приклад include/secrets.h:

#pragma once

#define WIFI_SSID "YOUR_WIFI_SSID"
#define WIFI_PASS "YOUR_WIFI_PASSWORD"

#define SERVER_HOST "192.168.0.181"
#define SERVER_PORT 9080
#define SERVER_PATH "/postplain/"

2. Запуск Python-сервера

python .\server_9080.py

Очікуваний вивід:

Listening on http://0.0.0.0:9080 (push_notifications_esp8266_in_Cpp)

3. Прошивка ESP8266 та монітор порту

Зберіть і завантажте прошивку через PlatformIO (Upload), після чого відкрийте Serial Monitor на швидкості 115200:

[HTTP:PRIO] code=200, Content-Type='application/json; charset=utf-8'
[PUSH:PRIO] queued (id=notif-1, next=10000ms)
[HTTP:TELEM] code=200, Content-Type='application/json; charset=utf-8'
[PUSH:TELEM] queued (id=notif-2, next=10000ms)

API сервера

GET /health

Перевірка доступності сервісу.

Відповідь 200 OK:

{
  "service": "push_notifications_esp8266_in_Cpp",
  "status": "ok",
  "endpoint": "POST /postplain/"
}

POST /postplain/

Прийом push-сповіщення від ESP8266.

Приклад запиту:

{
  "schema": 1,
  "device_id": "wemos-d1-mini-01",
  "seq": 25,
  "event": "telemetry_push",
  "severity": "info",
  "title": "WeMos D1 mini",
  "message": "Node is online and reporting",
  "telemetry": {
    "uptime_ms": 264074,
    "rssi_dbm": -65,
    "free_heap": 48496
  }
}

Відповідь 200 OK:

{
  "service": "push_notifications_esp8266_in_Cpp",
  "status": "queued",
  "notification_id": "notif-1",
  "path": "/postplain/"
}

Перевірка та діагностика

Тестування ендпоінтів через curl

# Перевірка стану сервера
curl.exe -i http://192.168.0.181:9080/health

# Перевірка POST /postplain/
curl.exe -i -X POST http://192.168.0.181:9080/postplain/ `
  -H "Content-Type: application/json" `
  -d '{"device_id":"test","seq":1,"event":"telemetry_push","telemetry":{"rssi_dbm":-50}}'

Якщо порт 9080 уже зайнятий

Get-NetTCPConnection -LocalPort 9080 -State Listen | Select-Object LocalAddress,LocalPort,OwningProcess
taskkill /PID <PID> /F

Перевірка експоненційного backoff

Зупиніть server_9080.py (Ctrl+C) — у Serial Monitor інтервал повторних спроб плавно зросте: 10000ms → 20000ms → 40000ms → 60000ms.

Запустіть сервер знову — після першого ж 200 OK зі "status": "queued" інтервал автоматично скинеться на 10000ms.
