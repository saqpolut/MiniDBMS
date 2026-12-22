# SIEM Web (Practice 4)

Краткая инструкция запуска веб-приложения этапов 1-5 (FastAPI + HTML/CSS/JS) поверх существующей MiniDBMS (C++).

Все команды ниже выполняются из корня проекта `MiniDBMS`.

## Зависимости

- Python 3 (проверено с Python 3.12).
- Пакеты Python из `web/requirements.txt`:
  - `fastapi>=0.110,<1.0`
  - `uvicorn>=0.27,<1.0`
  - `jinja2>=3.1,<4.0`
- Собранный сервер MiniDBMS (`db_server`) в корне проекта; исходники — в `src/`, заголовки — в `include/`.

Установка Python-зависимостей (из корня проекта):

```bash
python3 -m venv .venv
.venv/bin/pip install -r web/requirements.txt
```

## Сборка MiniDBMS

Из корня проекта, с заголовками из `include/` и исходниками из `src/`:

```bash
g++ -std=c++17 -Wall -Wextra -O2 -pthread -Iinclude -o db_server \
  src/server.cpp src/TcpServer.cpp src/TcpProtocol.cpp \
  src/dbService.cpp src/hashTable.cpp src/query.cpp

g++ -std=c++17 -Wall -Wextra -O2 -pthread -Iinclude -o db_client \
  src/client.cpp src/TcpProtocol.cpp

g++ -std=c++17 -Wall -Wextra -O2 -pthread -Iinclude -o no_sql_dbms \
  src/main.cpp src/TcpProtocol.cpp src/dbService.cpp \
  src/hashTable.cpp src/query.cpp
```

## Запуск MiniDBMS

Запускать из корня проекта (чтобы путь базы `my_database` разрешался корректно):

```bash
./db_server --port 8080
```

Параметры `db_server` (по коду `src/server.cpp`): `[port]` или `--port <1-65535>`, опционально `--daemon`, `--log <file>`, `--pid <file>`. По умолчанию порт `8080`.

Пример команды клиента из корня проекта:

```bash
./db_client --host 127.0.0.1 --port 8080 --database my_database \
  --command "FIND security_events {}"
```

## Запуск FastAPI

В отдельном терминале, из корня проекта (замените логин и пароль на свои):

```bash
SIEM_WEB_USER=admin SIEM_WEB_PASSWORD='secret' \
SIEM_DB_HOST=127.0.0.1 SIEM_DB_PORT=8080 \
SIEM_DB_NAME=my_database SIEM_DB_COLLECTION=security_events \
.venv/bin/uvicorn app:app --app-dir web --host 127.0.0.1 --port 8000
```

Если нужен другой порт (например, `8001`), измените `--port 8000` на `--port 8001`.
Если пакеты установлены не в `.venv`, используйте `uvicorn` из активного окружения вместо `.venv/bin/uvicorn`.

## Обязательные переменные окружения

Для веб-приложения:

- `SIEM_WEB_USER` — логин для Basic Authentication (обязательно).
- `SIEM_WEB_PASSWORD` — пароль для Basic Authentication (обязательно).

Если `SIEM_WEB_USER` или `SIEM_WEB_PASSWORD` не заданы, защищённые маршруты вернут ошибку 500.

Для подключения к MiniDBMS (опционально, есть значения по умолчанию в `web/db_client.py`):

- `SIEM_DB_HOST` (по умолчанию `127.0.0.1`)
- `SIEM_DB_PORT` (по умолчанию `8080`)
- `SIEM_DB_NAME` (по умолчанию `my_database`)
- `SIEM_DB_COLLECTION` (по умолчанию `security_events`)

## Адреса страниц

- `http://127.0.0.1:8000/login` — вход (форма логина/пароля, Basic Auth).
- `http://127.0.0.1:8000/dashboard` — дашборд (требует Basic Auth).
- `http://127.0.0.1:8000/events` — реестр событий (требует Basic Auth).
- `http://127.0.0.1:8000/` — редирект на `/login`.
- `http://127.0.0.1:8000/logout` — выход/сообщение об ограничении Basic Auth (возвращает 401).

## Безопасные проверки API

Проверки чтения можно выполнять против основной БД. Операции записи/удаления (`POST /api/events`, `PUT /api/events/{id}`, `DELETE /api/events/{id}`) при проверках выполнять **только на временной БД**.

### Проверки чтения (без изменения данных)

```bash
curl -i http://127.0.0.1:8000/login

curl -i -u admin:secret http://127.0.0.1:8000/api/events
curl -i -u admin:secret http://127.0.0.1:8000/api/dashboard
curl -i -u admin:secret "http://127.0.0.1:8000/api/registry/events?limit=5&offset=0"

# некорректный regex -> ожидается 400
curl -i -u admin:secret --get --data-urlencode "q=[" \
  "http://127.0.0.1:8000/api/registry/events"
```

### Безопасная проверка записи/удаления (только временная БД)

```bash
set -e
TMP=/tmp/siem-check
mkdir -p "$TMP/testdb"
printf '[]' > "$TMP/testdb/security_events.json"

./db_server --port 18094 > "$TMP/db.log" 2>&1 & echo $! > "$TMP/db.pid"
sleep 1

SIEM_WEB_USER=admin SIEM_WEB_PASSWORD=secret \
SIEM_DB_HOST=127.0.0.1 SIEM_DB_PORT=18094 \
SIEM_DB_NAME="$TMP/testdb" SIEM_DB_COLLECTION=security_events \
.venv/bin/uvicorn app:app --app-dir web --host 127.0.0.1 --port 18095 \
> "$TMP/web.log" 2>&1 & echo $! > "$TMP/web.pid"
sleep 2

# создание (временная БД)
curl -s -u admin:secret -H 'Content-Type: application/json' \
  -d '{"agent_id":"test-agent","timestamp":"2026-01-01T00:00:00Z","events":[{"event_type":"test","severity":"low","source":"syslog","hostname":"test-host","timestamp":"2026-01-01T00:00:00Z","user":null,"process":"test","command":null,"raw_log":"test event"}]}' \
  http://127.0.0.1:18095/api/events

# чтение / фильтр / экспорт
curl -s -u admin:secret "http://127.0.0.1:18095/api/registry/events?limit=10&offset=0"
curl -s -u admin:secret --get --data-urlencode "q=test" "http://127.0.0.1:18095/api/registry/events"
curl -s -u admin:secret -OJ --get --data-urlencode "format=json" "http://127.0.0.1:18095/api/registry/export"

# удаление (временная БД)
curl -s -u admin:secret -X DELETE http://127.0.0.1:18095/api/events/doc_001

kill "$(cat "$TMP/db.pid")" "$(cat "$TMP/web.pid")"
```

Перед записью/удалением убедитесь, что `SIEM_DB_NAME` указывает на временный каталог/БД, а не на `my_database`.

## Агент

Сборка и запуск агента описаны в корневом `README.md`. Из корня проекта:

```bash
g++ -std=c++17 -Wall -Wextra -O2 -pthread -Iinclude \
  -o /tmp/siem_agent_systemd.new agent/*.cpp src/TcpProtocol.cpp -lyaml-cpp
```

Запуск установленного агента вручную (если служба остановлена):

```bash
./agent/siem_agent_systemd ./agent/agent.yaml
```
