const API = '/api/todos';
let currentFilter = 'all';
let items = [];

const $ = (sel) => document.querySelector(sel);
const listEl = $('#list');
const statusEl = $('#status');
const titleEl = $('#title');
const addBtn = $('#addBtn');

function setStatus(msg, isError = false) {
  statusEl.textContent = msg || '';
  statusEl.className = 'status' + (isError ? ' error' : '');
}

async function api(method, url, body) {
  const opts = { method, headers: {} };
  if (body !== undefined) {
    opts.headers['Content-Type'] = 'application/json';
    opts.body = JSON.stringify(body);
  }
  const res = await fetch(url, opts);
  const data = await res.json().catch(() => ({}));
  if (!res.ok) {
    throw new Error(data.msg || `HTTP ${res.status}`);
  }
  return data;
}

async function load() {
  try {
    let url = API;
    if (currentFilter === 'done') url += '?done=true';
    else if (currentFilter === 'active') url += '?done=false';
    const data = await api('GET', url);
    items = data.data || [];
    render();
    setStatus(`共 ${items.length} 条`);
  } catch (e) {
    setStatus('加载失败: ' + e.message, true);
  }
}

function render() {
  listEl.innerHTML = '';
  for (const it of items) {
    const li = document.createElement('li');
    if (it.done) li.classList.add('done');

    const cb = document.createElement('input');
    cb.type = 'checkbox';
    cb.checked = it.done;
    cb.addEventListener('change', () => toggle(it.id, cb.checked));

    const span = document.createElement('span');
    span.className = 'title';
    span.textContent = it.title;

    const del = document.createElement('button');
    del.className = 'del';
    del.textContent = '删除';
    del.addEventListener('click', () => remove(it.id));

    li.append(cb, span, del);
    listEl.appendChild(li);
  }
}

async function add() {
  const title = titleEl.value.trim();
  if (!title) return;
  try {
    await api('POST', API, { title });
    titleEl.value = '';
    await load();
  } catch (e) {
    setStatus('添加失败: ' + e.message, true);
  }
}

async function toggle(id, done) {
  try {
    await api('PUT', `${API}/${id}`, { done });
    await load();
  } catch (e) {
    setStatus('更新失败: ' + e.message, true);
  }
}

async function remove(id) {
  try {
    await api('DELETE', `${API}/${id}`);
    await load();
  } catch (e) {
    setStatus('删除失败: ' + e.message, true);
  }
}

addBtn.addEventListener('click', add);
titleEl.addEventListener('keydown', (e) => {
  if (e.key === 'Enter') add();
});

document.querySelectorAll('.filters button').forEach((btn) => {
  btn.addEventListener('click', () => {
    document.querySelectorAll('.filters button').forEach((b) => b.classList.remove('active'));
    btn.classList.add('active');
    currentFilter = btn.dataset.filter;
    load();
  });
});

load();