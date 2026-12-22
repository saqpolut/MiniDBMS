const PAGE_SIZE = 20;
let offset = 0;
let hasMore = false;
let loading = false;
let lastQuery = '';

function authHeaders() {
  const token = sessionStorage.getItem('siem_auth');
  return token ? { Authorization: `Basic ${token}` } : {};
}

function setStatus(text, isError) {
  const el = document.getElementById('events-status');
  el.textContent = text;
  el.className = isError ? 'status status-error' : 'status';
}

function formParams() {
  const form = document.getElementById('filters-form');
  const data = new FormData(form);
  const params = new URLSearchParams();
  for (const [key, value] of data.entries()) {
    const trimmed = String(value).trim();
    if (trimmed) params.set(key, trimmed);
  }
  return params;
}

function formatTs(value) {
  if (!value) return '—';
  const date = new Date(value);
  if (Number.isNaN(date.getTime())) return String(value);
  return date.toLocaleString('ru-RU');
}

function cell(text) {
  const td = document.createElement('td');
  td.textContent = text == null || text === '' ? '—' : String(text);
  return td;
}

function renderDetails(item) {
  const empty = document.getElementById('event-details-empty');
  const box = document.getElementById('event-details');
  empty.hidden = true;
  box.hidden = false;
  box.textContent = JSON.stringify(item, null, 2);
}

function appendRows(items) {
  const body = document.getElementById('events-body');
  items.forEach((item) => {
    const tr = document.createElement('tr');
    tr.className = 'event-row';
    tr.tabIndex = 0;
    tr.appendChild(cell(formatTs(item.timestamp)));
    tr.appendChild(cell(item.hostname));
    tr.appendChild(cell(item.source));
    tr.appendChild(cell(item.event_type));
    tr.appendChild(cell(item.severity));
    tr.appendChild(cell(item.user));
    tr.appendChild(cell(item.process));
    const select = () => {
      document.querySelectorAll('.event-row.selected').forEach((el) => el.classList.remove('selected'));
      tr.classList.add('selected');
      renderDetails(item);
    };
    tr.addEventListener('click', select);
    tr.addEventListener('keydown', (e) => {
      if (e.key === 'Enter' || e.key === ' ') {
        e.preventDefault();
        select();
      }
    });
    body.appendChild(tr);
  });
}

async function fetchEvents(reset) {
  if (loading) return;
  loading = true;
  const loadMore = document.getElementById('load-more');
  loadMore.disabled = true;
  try {
    if (reset) {
      offset = 0;
      document.getElementById('events-body').innerHTML = '';
      document.getElementById('event-details').hidden = true;
      document.getElementById('event-details').textContent = '';
      document.getElementById('event-details-empty').hidden = false;
    }

    const params = formParams();
    lastQuery = params.toString();
    params.set('limit', String(PAGE_SIZE));
    params.set('offset', String(offset));

    setStatus('Загрузка...', false);
    const response = await fetch('/api/registry/events?' + params.toString(), { headers: authHeaders() });
    if (response.status === 401) {
      window.location.href = '/login';
      return;
    }
    const data = await response.json().catch(() => ({}));
    if (!response.ok) {
      throw new Error(data.detail || 'Ошибка загрузки событий');
    }

    appendRows(data.items || []);
    offset += (data.items || []).length;
    hasMore = Boolean(data.has_more);

    const count = document.getElementById('events-count');
    count.textContent = `Показано ${offset} из ${data.total}`;
    document.getElementById('events-empty').hidden = offset !== 0;
    loadMore.hidden = !hasMore;
    setStatus('Готово.', false);
  } catch (err) {
    setStatus(err.message, true);
    document.getElementById('load-more').hidden = !hasMore;
  } finally {
    loading = false;
    loadMore.disabled = false;
  }
}

async function downloadExport(format) {
  const params = formParams();
  params.set('format', format);
  setStatus('Подготовка экспорта...', false);
  try {
    const response = await fetch('/api/registry/export?' + params.toString(), { headers: authHeaders() });
    if (response.status === 401) {
      window.location.href = '/login';
      return;
    }
    if (!response.ok) {
      const data = await response.json().catch(() => ({}));
      throw new Error(data.detail || 'Ошибка экспорта');
    }
    const blob = await response.blob();
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = format === 'csv' ? 'events_export.csv' : 'events_export.json';
    document.body.appendChild(a);
    a.click();
    a.remove();
    URL.revokeObjectURL(url);
    setStatus('Экспорт завершён.', false);
  } catch (err) {
    setStatus(err.message, true);
  }
}

document.addEventListener('DOMContentLoaded', () => {
  const form = document.getElementById('filters-form');
  form.addEventListener('submit', (e) => {
    e.preventDefault();
    fetchEvents(true);
  });

  document.getElementById('reset-filters').addEventListener('click', () => {
    form.reset();
    fetchEvents(true);
  });

  document.getElementById('load-more').addEventListener('click', () => fetchEvents(false));
  document.getElementById('export-json').addEventListener('click', () => downloadExport('json'));
  document.getElementById('export-csv').addEventListener('click', () => downloadExport('csv'));

  window.addEventListener('scroll', () => {
    if (!hasMore || loading) return;
    const nearBottom = window.innerHeight + window.scrollY >= document.body.offsetHeight - 200;
    if (nearBottom) fetchEvents(false);
  });

  fetchEvents(true);
});