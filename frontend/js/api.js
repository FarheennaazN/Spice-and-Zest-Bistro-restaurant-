/**
 * API & Session Client for Spice & Zest Bistro (C + SQLite Backend)
 */
const API = (() => {
  const TOKEN_KEY = 'sz_auth_token';
  const USER_KEY = 'sz_auth_user';
  const ADMIN_TOKEN_KEY = 'sz_admin_token';
  const ADMIN_USER_KEY = 'sz_admin_user';
  const CART_KEY_STORAGE = 'sz_guest_cart_key';

  function isAdminPage() {
    return window.location.pathname.endsWith('/admin.html');
  }

  function readStoredUser(key) {
    try {
      const raw = localStorage.getItem(key);
      return raw ? JSON.parse(raw) : null;
    } catch {
      return null;
    }
  }

  function getCartKey() {
    let key = localStorage.getItem(CART_KEY_STORAGE);
    if (!key) {
      key = 'g_' + Math.random().toString(36).slice(2, 10) + Date.now().toString(36);
      localStorage.setItem(CART_KEY_STORAGE, key);
    }
    return key;
  }

  function getToken() {
    if (isAdminPage()) {
      const admTok = localStorage.getItem(ADMIN_TOKEN_KEY);
      if (admTok) return admTok;
      const legacyUser = readStoredUser(USER_KEY);
      return legacyUser && legacyUser.role === 'admin' ? (localStorage.getItem(TOKEN_KEY) || '') : '';
    }
    return localStorage.getItem(TOKEN_KEY) || '';
  }

  function getUser() {
    if (isAdminPage()) {
      const admUser = readStoredUser(ADMIN_USER_KEY);
      if (admUser) return admUser;
      const legacyUser = readStoredUser(USER_KEY);
      return legacyUser && legacyUser.role === 'admin' ? legacyUser : null;
    }
    return readStoredUser(USER_KEY);
  }

  function getAdminUser() {
    const admUser = readStoredUser(ADMIN_USER_KEY);
    if (admUser) return admUser;
    const legacyUser = readStoredUser(USER_KEY);
    return legacyUser && legacyUser.role === 'admin' ? legacyUser : null;
  }

  function setAuth(token, user) {
    if (user && user.role === 'admin') {
      if (token) localStorage.setItem(ADMIN_TOKEN_KEY, token);
      else localStorage.removeItem(ADMIN_TOKEN_KEY);
      localStorage.setItem(ADMIN_USER_KEY, JSON.stringify(user));
      return;
    }

    if (token) localStorage.setItem(TOKEN_KEY, token);
    else localStorage.removeItem(TOKEN_KEY);

    if (user) localStorage.setItem(USER_KEY, JSON.stringify(user));
    else localStorage.removeItem(USER_KEY);
  }

  function clearAuth() {
    if (isAdminPage()) {
      localStorage.removeItem(ADMIN_TOKEN_KEY);
      localStorage.removeItem(ADMIN_USER_KEY);
      const legacyUser = readStoredUser(USER_KEY);
      if (legacyUser && legacyUser.role === 'admin') {
        localStorage.removeItem(TOKEN_KEY);
        localStorage.removeItem(USER_KEY);
      }
      return;
    }
    localStorage.removeItem(TOKEN_KEY);
    localStorage.removeItem(USER_KEY);
  }

  async function request(path, options = {}) {
    const headers = Object.assign({}, options.headers || {});
    const token = getToken();
    if (token) {
      headers['Authorization'] = `Bearer ${token}`;
    }
    headers['X-Cart-Key'] = getCartKey();

    if (options.body && !(options.body instanceof FormData) && !headers['Content-Type']) {
      headers['Content-Type'] = 'application/json';
    }

    const res = await fetch(path, Object.assign({}, options, { headers }));
    let payload = null;
    const ct = res.headers.get('content-type') || '';
    if (ct.includes('application/json')) {
      payload = await res.json();
    } else {
      const text = await res.text();
      payload = { ok: res.ok, error: text || res.statusText };
    }

    if (!res.ok || (payload && payload.ok === false)) {
      const err = new Error((payload && payload.error) || `HTTP ${res.status}`);
      err.status = res.status;
      throw err;
    }
    return payload.data !== undefined ? payload.data : payload;
  }

  function formatINR(amount) {
    const n = Number(amount || 0);
    return '₹' + n.toFixed(2).replace(/\.00$/, '');
  }

  function escapeHtml(str) {
    return String(str || '')
      .replace(/&/g, '&amp;')
      .replace(/</g, '&lt;')
      .replace(/>/g, '&gt;')
      .replace(/"/g, '&quot;')
      .replace(/'/g, '&#39;');
  }

  return {
    getCartKey,
    getToken,
    getUser,
    getAdminUser,
    setAuth,
    clearAuth,
    request,
    formatINR,
    escapeHtml
  };
})();
