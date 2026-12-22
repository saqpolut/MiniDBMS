# Практика 5: Docker Compose для MiniDBMS + SIEM Web

Все команды выполняются из корня проекта `MiniDBMS`.

## Состав

- `db` — образ MiniDBMS (`Dockerfile`), порт хоста `8080 -> 8080` контейнера.
- `backend` — FastAPI-приложение (`web/Dockerfile`), доступно только внутри сети Compose на `backend:8000`.
- `nginx` — обратный прокси (`nginx/nginx.conf`), порт хоста `80 -> 80` контейнера.
- Сеть: `siem-net` (bridge).
- Тома: `db_data` (`/data` в контейнере `db`), `web_data` (`/var/lib/siem-web` в `backend`), `nginx_cache` (`/var/cache/nginx` в `nginx`).

База в контейнере: `SIEM_DB_NAME=/data/my_database` поверх тома `db_data:/data`. Рабочая директория `db_server` — `/data`, поэтому агент с `database: my_database` и веб-приложение обращаются к одному каталогу `/data/my_database` внутри тома. Папка `my_database/` с хоста не монтируется и не изменяется.

## Проверка портов перед запуском

```bash
ss -ltnp | grep -E ':(8080|80)\b' || echo "порты 8080 и 80 свободны"
```

Если `8080` занят — не останавливайте чужой процесс: освободите порт или укажите другой published-порт (например `18080:8080`), но тогда агент на хосте сможет подключиться только через проброс/изменение адреса. Настройки агента и systemd не меняются. Если занят `80`, замените проброс nginx на `8081:80` и открывайте `http://127.0.0.1:8081`.

## Сборка образов

```bash
sudo docker compose config
sudo docker compose build
```

## Запуск

```bash
sudo docker compose up -d
```

По умолчанию веб-логин/пароль: `admin` / `secret` (переменные `SIEM_WEB_USER`/`SIEM_WEB_PASSWORD`). Для своих значений создайте файл `.env` рядом с `docker-compose.yml`:

```dotenv
SIEM_WEB_USER=admin
SIEM_WEB_PASSWORD=secret
```

## Проверка

```bash
sudo docker compose ps
sudo docker compose logs --tail=50 db backend nginx

# Nginx как обратный прокси (ожидается 200)
curl -i http://127.0.0.1/login

# API через Nginx (Basic Auth)
curl -s -u admin:secret http://127.0.0.1/api/dashboard
curl -s -u admin:secret "http://127.0.0.1/api/registry/events?limit=5&offset=0"

# MiniDBMS опубликован на 8080 для хостового агента (только чтение)
./db_client --host 127.0.0.1 --port 8080 --database my_database \
  --command "FIND security_events {}"
```

В браузере: `http://127.0.0.1/login` (или `http://localhost/login`).

Проверка сохраняемости данных: после появления событий выполнить `sudo docker compose down` и снова `sudo docker compose up -d` — данные в томе `db_data` сохраняются. `sudo docker compose down -v` удаляет тома и данные — использовать только при намеренной очистке.

## Остановка

```bash
sudo docker compose stop
# или полностью остановить и удалить контейнеры/сеть, сохранив тома:
sudo docker compose down
```

## Логи

```bash
sudo docker compose logs -f nginx
sudo docker compose logs -f backend
sudo docker compose logs -f db
```
