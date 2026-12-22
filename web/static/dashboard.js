const REFRESH_MS = 60000;
const charts = {};

function authHeaders() {
  const token = sessionStorage.getItem('siem_auth');
  return token ? { Authorization: `Basic ${token}` } : {};
}

async function loadData() {
  const response = await fetch('/api/dashboard', { headers: authHeaders() });
  if (response.status === 401) {
    window.location.href = '/login';
    return null;
  }
  if (!response.ok) {
    let message = 'Не удалось загрузить данные дашборда';
    try {
      const body = await response.json();
      if (body && body.detail) message = body.detail;
    } catch (_) {}
    throw new Error(message);
  }
  return response.json();
}

function setText(id, value) {
  const el = document.getElementById(id);
  if (el) el.textContent = value;
}

function showEmpty(id, show) {
  const el = document.getElementById(id);
  if (el) el.hidden = !show;
}

function clearBody(id) {
  const body = document.getElementById(id);
  body.innerHTML = '';
  return body;
}

function fillTable(bodyId, emptyId, rows, renderRow) {
  const body = clearBody(bodyId);
  showEmpty(emptyId, rows.length === 0);
  rows.forEach((row) => {
    const tr = document.createElement('tr');
    renderRow(tr, row);
    body.appendChild(tr);
  });
}

function cell(text, className) {
  const td = document.createElement('td');
  td.textContent = text == null || text === '' ? '—' : String(text);
  if (className) td.className = className;
  return td;
}

function outcomeBadge(outcome) {
  const span = document.createElement('span');
  span.className = 'badge badge-' + (outcome || 'unknown');
  if (outcome === 'success') span.textContent = 'успех';
  else if (outcome === 'failure') span.textContent = 'неуспех';
  else span.textContent = 'неизвестно';
  return span;
}

function formatTs(value) {
  if (!value) return '—';
  const date = new Date(value);
  if (Number.isNaN(date.getTime())) return String(value);
  return date.toLocaleString('ru-RU');
}

function upsertChart(id, config, hasData) {
  const canvas = document.getElementById(id);
  const empty = document.getElementById(id.replace('-chart', '-empty'));
  if (empty) empty.hidden = hasData;
  canvas.style.display = hasData ? 'block' : 'none';
  if (!hasData) {
    if (charts[id]) {
      charts[id].destroy();
      delete charts[id];
    }
    return;
  }
  if (charts[id]) {
    charts[id].data = config.data;
    charts[id].options = config.options;
    charts[id].update();
  } else {
    charts[id] = new Chart(canvas, config);
  }
}

function barConfig(labels, data, label, horizontal) {
  return {
    type: 'bar',
    data: {
      labels,
      datasets: [{
        label,
        data,
        backgroundColor: '#4f8edb',
        borderRadius: 4
      }]
    },
    options: {
      responsive: true,
      maintainAspectRatio: false,
      indexAxis: horizontal ? 'y' : 'x',
      plugins: { legend: { display: false } },
      scales: {
        x: { ticks: { precision: 0 } },
        y: { ticks: { precision: 0 }, beginAtZero: true }
      }
    }
  };
}

function pieConfig(labels, data) {
  return {
    type: 'doughnut',
    data: {
      labels,
      datasets: [{
        data,
        backgroundColor: ['#4f8edb', '#7fb069', '#e6a23c', '#d95f5f', '#7a7f87', '#8e7cc3', '#4bb3b1']
      }]
    },
    options: {
      responsive: true,
      maintainAspectRatio: false,
      plugins: { legend: { position: 'bottom' } }
    }
  };
}

function render(data) {
  fillTable('agents-body', 'agents-empty', data.active_agents || [], (tr, row) => {
    tr.appendChild(cell(row.agent_id));
    tr.appendChild(cell(formatTs(row.last_activity)));
  });

  fillTable('logins-body', 'logins-empty', data.recent_logins || [], (tr, row) => {
    tr.appendChild(cell(formatTs(row.timestamp)));
    tr.appendChild(cell(row.user));
    tr.appendChild(cell(row.hostname));
    const outcomeTd = document.createElement('td');
    outcomeTd.appendChild(outcomeBadge(row.outcome));
    tr.appendChild(outcomeTd);
    tr.appendChild(cell(row.event_type));
  });

  fillTable('hosts-body', 'hosts-empty', data.hosts || [], (tr, row) => {
    tr.appendChild(cell(row.hostname));
    tr.appendChild(cell(row.count));
  });

  const types = data.top_event_types || [];
  upsertChart('types-chart', pieConfig(types.map((r) => r.event_type), types.map((r) => r.count)), types.length > 0);

  const sev = data.severity_distribution || [];
  upsertChart('severity-chart', barConfig(sev.map((r) => r.severity), sev.map((r) => r.count), 'События', false), sev.length > 0);

  const users = data.top_users || [];
  upsertChart('users-chart', barConfig(users.map((r) => r.user), users.map((r) => r.count), 'События', true), users.length > 0);

  const procs = data.top_processes || [];
  upsertChart('processes-chart', barConfig(procs.map((r) => r.process), procs.map((r) => r.count), 'События', true), procs.length > 0);

  const tl = data.events_over_time || [];
  const hasTimeline = tl.some((r) => r.count > 0);
  upsertChart('timeline-chart', barConfig(tl.map((r) => r.hour), tl.map((r) => r.count), 'События', false), hasTimeline);

  setText('dashboard-status', 'Данные загружены.');
  const updated = data.generated_at ? formatTs(data.generated_at) : formatTs(new Date().toISOString());
  setText('dashboard-updated', 'Обновлено: ' + updated + '. Автообновление: каждую минуту.');
}

async function refresh() {
  const status = document.getElementById('dashboard-status');
  try {
    const data = await loadData();
    if (data) render(data);
  } catch (err) {
    status.textContent = 'Ошибка: ' + err.message;
    status.className = 'status status-error';
  }
}

document.addEventListener('DOMContentLoaded', () => {
  refresh();
  setInterval(refresh, REFRESH_MS);
});