import csv
import io
import json
import os
import re
import secrets
from collections import Counter
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any, Optional

from fastapi import Body, Depends, FastAPI, HTTPException, Query, Request, status
from fastapi.responses import HTMLResponse, RedirectResponse, Response
from fastapi.security import HTTPBasic, HTTPBasicCredentials
from fastapi.staticfiles import StaticFiles
from fastapi.templating import Jinja2Templates

try:
    from .db_client import DbError, request as db_request
except ImportError:
    from db_client import DbError, request as db_request

BASE_DIR = Path(__file__).resolve().parent

app = FastAPI()
basic_auth = HTTPBasic(realm="SIEM", auto_error=False)
app.mount("/static", StaticFiles(directory=BASE_DIR / "static"), name="static")
templates = Jinja2Templates(directory=str(BASE_DIR / "templates"))

EVENT_SEARCH_FIELDS = [
    "timestamp",
    "hostname",
    "source",
    "event_type",
    "severity",
    "user",
    "process",
    "command",
    "raw_log",
    "agent_id",
]


def event_record(event: dict) -> dict:
    ts = event.get("_event_ts")
    return {
        "id": event.get("_record_id"),
        "packet_id": event.get("_packet_id"),
        "agent_id": event.get("_agent_id"),
        "timestamp": ts.isoformat().replace("+00:00", "Z") if ts else normalize_text(event.get("timestamp")),
        "hostname": normalize_text(event.get("hostname")),
        "source": normalize_text(event.get("source")),
        "event_type": normalize_text(event.get("event_type")),
        "severity": normalize_text(event.get("severity")),
        "user": normalize_text(event.get("user")),
        "process": normalize_text(event.get("process")),
        "command": normalize_text(event.get("command")),
        "raw_log": normalize_text(event.get("raw_log")),
    }


def field_value(record: dict, field: str) -> str:
    value = record.get(field)
    if value is None:
        return ""
    return str(value)


def compile_search(pattern: str) -> re.Pattern[str]:
    try:
        return re.compile(pattern, re.IGNORECASE)
    except re.error as exc:
        raise HTTPException(
            status_code=status.HTTP_400_BAD_REQUEST,
            detail=f"Некорректное регулярное выражение: {exc}",
        ) from exc


def matches_filters(record: dict, *, search: Optional[re.Pattern[str]], search_field: Optional[str],
                    filters: dict[str, Optional[str]], date_from: Optional[datetime], date_to: Optional[datetime],) -> bool:
    for name, expected in filters.items():
        if not expected:
            continue
        actual = field_value(record, name).lower()
        if actual != expected.lower():
            return False

    if date_from or date_to:
        ts = parse_timestamp(record.get("timestamp"))
        if ts is None:
            return False
        if date_from and ts < date_from:
            return False
        if date_to and ts > date_to:
            return False

    if search is None:
        return True

    if search_field:
        return bool(search.search(field_value(record, search_field)))

    return any(search.search(field_value(record, name)) for name in EVENT_SEARCH_FIELDS)


def filtered_event_records(*, search: Optional[str], search_field: Optional[str], filters: dict[str, Optional[str]], 
                           date_from: Optional[str], date_to: Optional[str],) -> list[dict]:
    if search_field and search_field not in EVENT_SEARCH_FIELDS:
        raise HTTPException(
            status_code=status.HTTP_400_BAD_REQUEST,
            detail="Недопустимое поле для поиска",
        )

    compiled = compile_search(search) if search else None
    parsed_from = parse_timestamp(date_from) if date_from else None
    parsed_to = parse_timestamp(date_to) if date_to else None
    if date_from and parsed_from is None:
        raise HTTPException(status_code=status.HTTP_400_BAD_REQUEST, detail="Некорректная дата date_from")
    if date_to and parsed_to is None:
        raise HTTPException(status_code=status.HTTP_400_BAD_REQUEST, detail="Некорректная дата date_to")
    if parsed_to is not None:
        if len(date_to.strip()) == 10:
            parsed_to = parsed_to + timedelta(days=1) - timedelta(microseconds=1)

    response = call_db("find", query={})
    packets = response.get("data", [])
    records = [event_record(event) for event in flatten_events(packets)]
    records.sort(key=lambda item: (item.get("timestamp") or "", item.get("id") or ""), reverse=True)

    return [
        record
        for record in records
        if matches_filters(
            record,
            search=compiled,
            search_field=search_field,
            filters=filters,
            date_from=parsed_from,
            date_to=parsed_to,
        )
    ]


def parse_timestamp(value: Any) -> Optional[datetime]:
    if not isinstance(value, str) or not value.strip():
        return None
    text = value.strip()
    if text.endswith("Z"):
        text = text[:-1] + "+00:00"
    try:
        parsed = datetime.fromisoformat(text)
    except ValueError:
        return None
    if parsed.tzinfo is None:
        parsed = parsed.replace(tzinfo=timezone.utc)
    return parsed.astimezone(timezone.utc)


def normalize_text(value: Any) -> Optional[str]:
    if not isinstance(value, str):
        return None
    text = value.strip()
    return text or None


def event_timestamp(event: dict) -> Optional[datetime]:
    ts = parse_timestamp(event.get("timestamp"))
    if ts is not None:
        return ts
    raw = normalize_text(event.get("raw_log"))
    if raw:
        token = raw.split(" ", 1)[0]
        return parse_timestamp(token)
    return None


def is_success_login(raw: str) -> bool:
    lowered = raw.lower()
    success_markers = [
        "res=success",
        "authentication succeeded",
        "session opened",
        "accepted ",
        "logged in",
        "login successful",
    ]
    return any(marker in lowered for marker in success_markers)


def is_failure_login(raw: str) -> bool:
    lowered = raw.lower()
    failure_markers = [
        "res=failed",
        "failed password",
        "authentication failure",
        "invalid user",
        "access denied",
        "login failed",
        "auth_failure",
        "failed",
    ]
    return any(marker in lowered for marker in failure_markers)


def classify_login_outcome(event: dict) -> str:
    event_type = (normalize_text(event.get("event_type")) or "").lower()
    raw = normalize_text(event.get("raw_log")) or ""
    raw_lower = raw.lower()

    if event_type == "auth_failure":
        return "failure"
    if event_type == "user_login":
        return "success"

    if event_type in {"user_auth", "login"}:
        if "res=success" in raw_lower or "result=success" in raw_lower:
            return "success"
        if "res=failed" in raw_lower or "result=failed" in raw_lower or "fail" in raw_lower:
            return "failure"
        return "unknown"

    if event_type == "session_open":
        if "sudo" in (normalize_text(event.get("process")) or "").lower() or "sudo" in raw_lower:
            return "unknown"
        if "session opened for user" in raw_lower:
            return "success"
        return "unknown"

    if is_failure_login(raw_lower):
        return "failure"
    if is_success_login(raw_lower):
        return "success"
    return "unknown"


def is_login_candidate(event: dict) -> bool:
    event_type = (normalize_text(event.get("event_type")) or "").lower()
    source = (normalize_text(event.get("source")) or "").lower()
    raw = (normalize_text(event.get("raw_log")) or "").lower()
    login_types = {"user_login", "login", "user_auth", "auth_failure", "session_open"}
    if event_type not in login_types:
        if source == "auth" and ("accepted " in raw or "failed password" in raw or "authentication failure" in raw):
            return True
        return False
    if event_type == "session_open":
        process = (normalize_text(event.get("process")) or "").lower()
        if "pam_unix(sudo:session)" in raw or "pam_unix(cron:session)" in raw:
            return False
        if process in {"sudo", "cron"}:
            return False
        return source in {"auth", "auditd"} or "session opened" in raw
    return source in {"auth", "auditd"} or event_type in {"user_login", "login", "auth_failure", "user_auth"}


def flatten_events(packets: list[Any]) -> list[dict]:
    flat: list[dict] = []
    for packet in packets:
        if not isinstance(packet, dict):
            continue
        agent_id = normalize_text(packet.get("agent_id"))
        packet_ts = parse_timestamp(packet.get("timestamp"))
        packet_id = normalize_text(packet.get("_id"))
        events = packet.get("events")
        if not isinstance(events, list):
            continue
        for index, event in enumerate(events):
            if not isinstance(event, dict):
                continue
            item = dict(event)
            item["_agent_id"] = agent_id
            item["_packet_id"] = packet_id
            item["_packet_timestamp"] = packet_ts
            item["_event_index"] = index
            item["_event_ts"] = event_timestamp(item)
            item["_record_id"] = f"{packet_id or 'packet'}:{index}"
            flat.append(item)
    return flat


def dashboard_payload() -> dict:
    response = call_db("find", query={})
    packets = response.get("data", [])
    now = datetime.now(timezone.utc)
    window_start = now - timedelta(hours=24)

    agents: dict[str, Optional[datetime]] = {}

    for packet in packets:
        if not isinstance(packet, dict):
            continue
        agent_id = normalize_text(packet.get("agent_id")) or "unknown"
        packet_ts = parse_timestamp(packet.get("timestamp"))
        current = agents.get(agent_id)
        if current is None or (packet_ts is not None and packet_ts > current):
            agents[agent_id] = packet_ts

    active_agents = [
        {
            "agent_id": agent_id,
            "last_activity": ts.isoformat().replace("+00:00", "Z") if ts else None,
        }
        for agent_id, ts in sorted(
            agents.items(),
            key=lambda kv: (kv[1] or datetime.min.replace(tzinfo=timezone.utc), kv[0]),
            reverse=True,
        )
    ]
    flat_events = flatten_events(packets)
    recent = [e for e in flat_events if e.get("_event_ts") is not None]
    recent.sort(key=lambda e: e["_event_ts"], reverse=True)

    login_events = []
    for event in recent:
        if not is_login_candidate(event):
            continue
        login_events.append(
            {
                "timestamp": event["_event_ts"].isoformat().replace("+00:00", "Z"),
                "user": normalize_text(event.get("user")) or "—",
                "hostname": normalize_text(event.get("hostname")) or "—",
                "outcome": classify_login_outcome(event),
                "event_type": normalize_text(event.get("event_type")) or "—",
                "source": normalize_text(event.get("source")) or "—",
            }
        )
        if len(login_events) == 10:
            break

    recent_24h = [e for e in recent if e["_event_ts"] >= window_start]

    host_counter: Counter[str] = Counter()
    type_counter: Counter[str] = Counter()
    severity_counter: Counter[str] = Counter()
    user_counter: Counter[str] = Counter()
    process_counter: Counter[str] = Counter()
    hour_counter: Counter[datetime] = Counter()

    for event in recent_24h:
        hostname = normalize_text(event.get("hostname")) or "unknown"
        host_counter[hostname] += 1

        event_type = normalize_text(event.get("event_type")) or "unknown"
        type_counter[event_type] += 1

        severity = (normalize_text(event.get("severity")) or "unknown").lower()
        severity_counter[severity] += 1

        user = normalize_text(event.get("user"))
        if user:
            user_counter[user] += 1

        process = normalize_text(event.get("process"))
        if process:
            process_counter[process] += 1

        ts = event["_event_ts"]
        hour_counter[ts.replace(minute=0, second=0, microsecond=0)] += 1

    hours = []
    hour_cursor = window_start.replace(minute=0, second=0, microsecond=0) + timedelta(hours=1)
    end_hour = now.replace(minute=0, second=0, microsecond=0)
    while hour_cursor <= end_hour:
        hours.append(
            {
                "hour": hour_cursor.strftime("%d.%m %H:00"),
                "count": hour_counter.get(hour_cursor, 0),
            }
        )
        hour_cursor += timedelta(hours=1)

    def top_items(counter: Counter[str], key_name: str, limit: int = 8):
        return [
            {key_name: name, "count": count}
            for name, count in counter.most_common(limit)
        ]

    return {
        "generated_at": now.isoformat().replace("+00:00", "Z"),
        "window_hours": 24,
        "active_agents": active_agents,
        "recent_logins": login_events,
        "login_outcome_note": "Успех/неуспех показаны только при явных признаках в event_type/raw_log; иначе результат отмечен как неизвестный.",
        "hosts": top_items(host_counter, "hostname", limit=20),
        "top_event_types": top_items(type_counter, "event_type", limit=8),
        "severity_distribution": top_items(severity_counter, "severity", limit=10),
        "top_users": top_items(user_counter, "user", limit=8),
        "top_processes": top_items(process_counter, "process", limit=8),
        "events_over_time": hours,
    }



def check_credentials(credentials: Optional[HTTPBasicCredentials] = Depends(basic_auth)):
    login = os.getenv("SIEM_WEB_USER")
    password = os.getenv("SIEM_WEB_PASSWORD")

    if not login or not password:
        raise HTTPException(
            status_code=status.HTTP_500_INTERNAL_SERVER_ERROR,
            detail="Не заданы SIEM_WEB_USER и SIEM_WEB_PASSWORD",
        )

    valid = (
        credentials is not None
        and secrets.compare_digest(credentials.username, login)
        and secrets.compare_digest(credentials.password, password)
    )

    if not valid:
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Неверный логин или пароль",
            headers={"WWW-Authenticate": 'Basic realm="SIEM"'},
        )


@app.get("/", include_in_schema=False)
def root():
    return RedirectResponse(url="/login", status_code=status.HTTP_302_FOUND)


@app.get("/login", response_class=HTMLResponse)
def login_page(request: Request):
    return templates.TemplateResponse(request, "login.html")


@app.post("/login")
def login(_=Depends(check_credentials)):
    return {"status": "ok"}


@app.get("/dashboard", response_class=HTMLResponse)
def dashboard_page(request: Request, _=Depends(check_credentials)):
    return templates.TemplateResponse(
        request,
        "dashboard.html",
        {
            "title": "Дашборд",
            "subtitle": "Сводка по событиям безопасности из MiniDBMS. Данные обновляются автоматически каждую минуту.",
            "active": "dashboard",
        },
    )


@app.get("/api/dashboard")
def dashboard_data(_=Depends(check_credentials)):
    return dashboard_payload()


@app.get("/events", response_class=HTMLResponse)
def events_page(request: Request, _=Depends(check_credentials)):
    return templates.TemplateResponse(
        request,
        "events.html",
        {
            "title": "Реестр событий",
            "subtitle": "Поиск и просмотр отдельных событий безопасности из MiniDBMS.",
            "active": "events",
        },
    )


@app.get("/api/registry/events")
def registry_events(
    q: Optional[str] = None,
    field: Optional[str] = None,
    source: Optional[str] = None,
    event_type: Optional[str] = None,
    severity: Optional[str] = None,
    hostname: Optional[str] = None,
    user: Optional[str] = None,
    process: Optional[str] = None,
    agent_id: Optional[str] = None,
    date_from: Optional[str] = None,
    date_to: Optional[str] = None,
    limit: int = Query(20, ge=1, le=200),
    offset: int = Query(0, ge=0),
    _=Depends(check_credentials),
):
    records = filtered_event_records(
        search=q,
        search_field=field,
        filters={
            "source": source,
            "event_type": event_type,
            "severity": severity,
            "hostname": hostname,
            "user": user,
            "process": process,
            "agent_id": agent_id,
        },
        date_from=date_from,
        date_to=date_to,
    )
    total = len(records)
    items = records[offset : offset + limit]
    return {
        "total": total,
        "limit": limit,
        "offset": offset,
        "items": items,
        "has_more": offset + len(items) < total,
    }


@app.get("/api/registry/export")
def registry_export(
    format: str = "json",
    q: Optional[str] = None,
    field: Optional[str] = None,
    source: Optional[str] = None,
    event_type: Optional[str] = None,
    severity: Optional[str] = None,
    hostname: Optional[str] = None,
    user: Optional[str] = None,
    process: Optional[str] = None,
    agent_id: Optional[str] = None,
    date_from: Optional[str] = None,
    date_to: Optional[str] = None,
    _=Depends(check_credentials),
):
    records = filtered_event_records(
        search=q,
        search_field=field,
        filters={
            "source": source,
            "event_type": event_type,
            "severity": severity,
            "hostname": hostname,
            "user": user,
            "process": process,
            "agent_id": agent_id,
        },
        date_from=date_from,
        date_to=date_to,
    )

    if format == "json":
        payload = json.dumps(records, ensure_ascii=False, indent=2)
        return Response(
            content=payload,
            media_type="application/json; charset=utf-8",
            headers={"Content-Disposition": 'attachment; filename="events_export.json"'},
        )

    if format == "csv":
        output = io.StringIO()
        fieldnames = [
            "id",
            "timestamp",
            "hostname",
            "source",
            "event_type",
            "severity",
            "user",
            "process",
            "agent_id",
            "packet_id",
            "command",
            "raw_log",
        ]
        writer = csv.DictWriter(output, fieldnames=fieldnames, extrasaction="ignore")
        writer.writeheader()
        for record in records:
            writer.writerow({name: record.get(name) for name in fieldnames})
        return Response(
            content=output.getvalue(),
            media_type="text/csv; charset=utf-8",
            headers={"Content-Disposition": 'attachment; filename="events_export.csv"'},
        )

    raise HTTPException(status_code=status.HTTP_400_BAD_REQUEST, detail="Поддерживаются форматы json и csv")


@app.get("/logout")
def logout():
    return Response(
        content=(
            "Basic Authentication не имеет серверного выхода: браузер может продолжать "
            "отправлять сохранённые учётные данные. Закройте вкладку или удалите их "
            "в настройках браузера."
        ),
        status_code=status.HTTP_401_UNAUTHORIZED,
        headers={"WWW-Authenticate": 'Basic realm="SIEM"'},
        media_type="text/plain; charset=utf-8",
    )


def call_db(operation: str, *, query: Optional[dict] = None, data: Optional[list] = None) -> dict:
    try:
        return db_request(operation, query=query, data=data)
    except DbError as exc:
        raise HTTPException(status_code=status.HTTP_502_BAD_GATEWAY, detail=str(exc)) from exc


@app.get("/api/events")
def list_events(query: Optional[str] = None, _=Depends(check_credentials)):
    criteria: dict = {}
    if query is not None:
        try:
            criteria = json.loads(query)
        except json.JSONDecodeError as exc:
            raise HTTPException(
                status_code=status.HTTP_400_BAD_REQUEST,
                detail="Параметр query должен быть JSON-объектом",
            ) from exc
        if not isinstance(criteria, dict):
            raise HTTPException(
                status_code=status.HTTP_400_BAD_REQUEST,
                detail="Параметр query должен быть JSON-объектом",
            )

    response = call_db("find", query=criteria)
    return {"count": response["count"], "items": response["data"]}


@app.get("/api/events/{event_id}")
def get_event(event_id: str, _=Depends(check_credentials)):
    response = call_db("find", query={"_id": {"$eq": event_id}})
    if not response["data"]:
        raise HTTPException(status_code=status.HTTP_404_NOT_FOUND, detail="Событие не найдено")
    return response["data"][0]


@app.post("/api/events", status_code=status.HTTP_201_CREATED)
def create_events(documents: Any = Body(...), _=Depends(check_credentials)):
    items = documents if isinstance(documents, list) else [documents]
    if not items or any(
        not isinstance(item, dict) or "_id" in item for item in items
    ):
        raise HTTPException(
            status_code=status.HTTP_400_BAD_REQUEST,
            detail="Ожидается объект или массив объектов без поля _id",
        )

    response = call_db("insert", data=items)
    return {"inserted": response["count"]}


@app.put("/api/events/{event_id}")
def update_event(event_id: str, changes: Any = Body(...), _=Depends(check_credentials)):
    if not isinstance(changes, dict) or "_id" in changes:
        raise HTTPException(
            status_code=status.HTTP_400_BAD_REQUEST,
            detail="Ожидается объект полей без поля _id",
        )

    response = call_db("update", query={"_id": {"$eq": event_id}}, data=changes)
    if not response["count"]:
        raise HTTPException(status_code=status.HTTP_404_NOT_FOUND, detail="Событие не найдено")
    return {"updated": response["count"]}


@app.delete("/api/events/{event_id}")
def delete_event(event_id: str, _=Depends(check_credentials)):
    response = call_db("delete", query={"_id": {"$eq": event_id}})
    if not response["count"]:
        raise HTTPException(status_code=status.HTTP_404_NOT_FOUND, detail="Событие не найдено")
    return {"deleted": response["count"]}