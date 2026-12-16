/**
 * Shared App Utilities: Navbar State, Restaurant Info, Toast Notifications, WebSocket
 */
const App = (() => {
  const TABLE_STORAGE_KEY = 'sz_table_number';
  let restaurantInfo = null;
  let ws = null;
  let wsPingTimer = null;
  const wsListeners = new Set();

  function normalizeTableLabel(raw) {
    const t = String(raw || '').trim().slice(0, 40);
    if (!t) return '';
    return /^\d+$/.test(t) ? `Table ${t}` : t;
  }

  function getTableNumber() {
    return localStorage.getItem(TABLE_STORAGE_KEY) || '';
  }

  function clearTableNumber() {
    localStorage.removeItem(TABLE_STORAGE_KEY);
    renderTableBanner();
  }

  function captureTableFromUrl() {
    if (window.location.pathname.endsWith('/admin.html')) return;
    const params = new URLSearchParams(window.location.search);
    const raw = params.get('table');
    if (raw && raw.trim()) {
      const label = normalizeTableLabel(raw);
      if (label) {
        localStorage.setItem(TABLE_STORAGE_KEY, label);
        localStorage.setItem('sz_order_type', 'Dine-In');
      }
    }
  }

  function renderTableBanner() {
    if (window.location.pathname.endsWith('/admin.html')) return;
    const existing = document.getElementById('szTableBanner');
    const tableLabel = getTableNumber();
    if (!tableLabel) {
      if (existing) existing.remove();
      return;
    }
    let bar = existing;
    if (!bar) {
      const nav = document.querySelector('nav.navbar');
      if (!nav) return;
      bar = document.createElement('div');
      bar.id = 'szTableBanner';
      bar.className = 'bg-warning-subtle border-bottom border-warning py-2 px-3 small';
      nav.insertAdjacentElement('afterend', bar);
    }
    bar.innerHTML = `
      <div class="container d-flex justify-content-between align-items-center flex-wrap gap-2">
        <div class="fw-semibold text-dark">
          <i class="bi bi-qr-code-scan me-2 text-brand"></i>
          Seated at <span class="badge bg-dark rounded-pill px-2 py-1 ms-1">${API.escapeHtml(tableLabel)}</span>
          <span class="text-muted fw-normal ms-2 d-none d-sm-inline">Orders placed here go straight to the kitchen for your table.</span>
        </div>
        <button id="btnClearTableTag" type="button" class="btn btn-sm btn-link text-dark text-decoration-none p-0 small">Not at this table? Clear</button>
      </div>
    `;
    const clearBtn = document.getElementById('btnClearTableTag');
    if (clearBtn) clearBtn.onclick = () => clearTableNumber();
  }

  function showToast(message, type = 'success') {
    let container = document.getElementById('szToastContainer');
    if (!container) {
      container = document.createElement('div');
      container.id = 'szToastContainer';
      container.className = 'toast-container position-fixed end-0 p-3';
      container.style.top = '72px';
      container.style.zIndex = '1090';
      document.body.appendChild(container);
    }

    const bgClass = type === 'danger' ? 'text-bg-danger'
                  : type === 'warning' ? 'text-bg-warning'
                  : type === 'info' ? 'text-bg-dark'
                  : 'text-bg-success';

    const el = document.createElement('div');
    el.className = `toast align-items-center ${bgClass} border-0 show mb-2`;
    el.setAttribute('role', 'alert');
    el.innerHTML = `
      <div class="d-flex">
        <div class="toast-body fw-medium">${API.escapeHtml(message)}</div>
        <button type="button" class="btn-close btn-close-white me-2 m-auto" aria-label="Close"></button>
      </div>
    `;
    el.querySelector('.btn-close').onclick = () => el.remove();
    container.appendChild(el);
    setTimeout(() => el.remove(), 4200);
  }

  async function loadRestaurant() {
    try {
      restaurantInfo = await API.request('/api/restaurant');
      applyRestaurantBranding(restaurantInfo);
      return restaurantInfo;
    } catch (err) {
      console.warn('Could not load restaurant info:', err);
      return null;
    }
  }

  function applyRestaurantBranding(info) {
    if (!info) return;
    document.querySelectorAll('[data-rest-name]').forEach(el => {
      el.textContent = info.name || 'Spice & Zest Bistro';
    });
    document.querySelectorAll('[data-rest-logo]').forEach(el => {
      el.src = info.logo_url || '/images/logo.svg';
    });
    document.querySelectorAll('[data-rest-tagline]').forEach(el => {
      el.textContent = info.tagline || '';
    });
    document.querySelectorAll('[data-rest-hours]').forEach(el => {
      el.textContent = info.opening_hours || '';
    });
    document.querySelectorAll('[data-rest-status]').forEach(el => {
      el.className = `status-pill ${info.is_open ? 'open' : 'closed'}`;
      el.innerHTML = `<span class="status-dot"></span>${info.is_open ? 'Open Now' : 'Closed'}`;
    });
    const offerEl = document.getElementById('heroOfferBanner');
    if (offerEl && info.special_offer_title) {
      offerEl.innerHTML = `<i class="bi bi-stars"></i> ${API.escapeHtml(info.special_offer_title)}`;
      offerEl.classList.remove('d-none');
    }
  }

  function renderNavAuth() {
    const slot = document.getElementById('navAuthSlot');
    if (!slot) return;
    const user = API.getUser();
    const adminUser = API.getAdminUser ? API.getAdminUser() : null;
    const adminLink = adminUser
      ? `<a href="/admin.html" class="btn btn-dark btn-sm rounded-pill px-3"><i class="bi bi-speedometer2 me-1"></i>Admin</a>`
      : '';
    if (!user) {
      slot.innerHTML = `
        ${adminLink}
        <a href="/login.html" class="btn btn-outline-secondary btn-sm rounded-pill px-3">Login</a>
        <a href="/register.html" class="btn btn-brand btn-sm rounded-pill px-3">Register</a>
      `;
    } else {
      slot.innerHTML = `
        ${adminLink}
        <span class="badge bg-light text-dark border rounded-pill px-3 py-2">
          <i class="bi bi-person-circle me-1 text-warning"></i>${API.escapeHtml(user.name)}
        </span>
        <button id="btnLogout" class="btn btn-outline-danger btn-sm rounded-pill px-3">Logout</button>
      `;
      document.getElementById('btnLogout').addEventListener('click', async () => {
        try { await API.request('/api/logout', { method: 'POST' }); } catch {}
        API.clearAuth();
        showToast('Logged out successfully', 'info');
        setTimeout(() => window.location.href = '/index.html', 400);
      });
    }
  }

  function updateNavCartCount(count) {
    document.querySelectorAll('[data-cart-badge]').forEach(el => {
      el.textContent = String(count || 0);
    });
  }

  function connectWebSocket() {
    if (ws && (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING)) return;
    const proto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
    const url = `${proto}//${window.location.host}/ws`;
    try {
      ws = new WebSocket(url);
      ws.onopen = () => {
        if (wsPingTimer) clearInterval(wsPingTimer);
        wsPingTimer = setInterval(() => {
          if (ws && ws.readyState === WebSocket.OPEN) {
            try { ws.send('ping'); } catch {}
          }
        }, 20000);
      };
      ws.onmessage = (ev) => {
        if (ev.data === 'pong') return;
        try {
          const msg = JSON.parse(ev.data);
          wsListeners.forEach(fn => fn(msg));
        } catch {}
      };
      ws.onclose = () => {
        if (wsPingTimer) { clearInterval(wsPingTimer); wsPingTimer = null; }
        setTimeout(connectWebSocket, 4000);
      };
    } catch {}
  }

  function onWsEvent(fn) {
    wsListeners.add(fn);
    return () => wsListeners.delete(fn);
  }

  async function initCommon() {
    captureTableFromUrl();
    renderTableBanner();
    renderNavAuth();
    await loadRestaurant();
    connectWebSocket();
    onWsEvent((msg) => {
      if (msg.event === 'restaurant_updated') {
        loadRestaurant();
      }
    });
  }

  return {
    showToast,
    loadRestaurant,
    renderNavAuth,
    updateNavCartCount,
    getTableNumber,
    clearTableNumber,
    onWsEvent,
    initCommon,
    getRestaurantInfo: () => restaurantInfo
  };
})();
