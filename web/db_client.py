import json
import os
import socket
import struct

MAX_MESSAGE_SIZE = 256 * 1024 * 1024
DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 8080
DEFAULT_DATABASE = "my_database"
DEFAULT_COLLECTION = "security_events"


class DbError(Exception):
    """Ошибка взаимодействия с MiniDBMS."""


def _read_exactly(sock: socket.socket, size: int) -> bytes:
    chunks = []
    remaining = size
    while remaining:
        chunk = sock.recv(remaining)
        if not chunk:
            raise DbError("Соединение с MiniDBMS закрылось до получения ответа")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def request(operation: str, *, query: dict | None = None, data: list | None = None) -> dict:
    """Отправить один запрос в MiniDBMS и вернуть разобранный ответ."""
    payload_request = {
        "database": os.getenv("SIEM_DB_NAME", DEFAULT_DATABASE),
        "operation": operation,
        "collection": os.getenv("SIEM_DB_COLLECTION", DEFAULT_COLLECTION),
    }
    if operation == "insert":
        payload_request["data"] = data if data is not None else []
    else:
        payload_request["query"] = query if query is not None else {}
        if operation == "update":
            payload_request["data"] = data if data is not None else {}

    try:
        payload = json.dumps(payload_request, ensure_ascii=False).encode("utf-8")
    except (TypeError, ValueError) as exc:
        raise DbError(f"Не удалось сериализовать запрос: {exc}") from exc

    if not 0 < len(payload) <= MAX_MESSAGE_SIZE:
        raise DbError("Запрос слишком большой для протокола MiniDBMS")

    host = os.getenv("SIEM_DB_HOST", DEFAULT_HOST)
    try:
        port = int(os.getenv("SIEM_DB_PORT", str(DEFAULT_PORT)))
    except ValueError as exc:
        raise DbError("SIEM_DB_PORT должен быть числом") from exc

    try:
        with socket.create_connection((host, port), timeout=30) as sock:
            sock.settimeout(30)
            sock.sendall(struct.pack("!I", len(payload)) + payload)
            raw_size = _read_exactly(sock, 4)
            size = struct.unpack("!I", raw_size)[0]
            if not 0 < size <= MAX_MESSAGE_SIZE:
                raise DbError("Некорректный размер ответа MiniDBMS")
            raw_response = _read_exactly(sock, size)
    except OSError as exc:
        raise DbError(f"Не удалось обратиться к MiniDBMS ({host}:{port}): {exc}") from exc

    try:
        response = json.loads(raw_response.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise DbError("MiniDBMS вернул некорректный JSON") from exc

    if not isinstance(response, dict) or response.get("status") != "success":
        if isinstance(response, dict):
            message = response.get("message", "Неизвестная ошибка MiniDBMS")
        else:
            message = "Некорректный ответ"
        raise DbError(str(message))

    return response