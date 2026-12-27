/**
 * Restaurant Admin Dashboard (admin.html)
 */
const AdminApp = (() => {
  let categories = [];
  let products = [];
  let orders = [];
  let ngos = [];
  let donations = [];
  let donationSummary = null;
  let donationStatusFilter = '';
  let pendingDonationPayload = null;
  let orderStatusFilter = '';
  let knownOrderIds = null;

  function playOrderChime() {
    try {
      const Ctx = window.AudioContext || window.webkitAudioContext;
      if (!Ctx) return;
      const ctx = new Ctx();
      const now = ctx.currentTime;
      [587.33, 880].forEach((freq, idx) => {
        const osc = ctx.createOscillator();
        const gain = ctx.createGain();
        osc.type = 'sine';
        osc.frequency.setValueAtTime(freq, now + idx * 0.14);
        gain.gain.setValueAtTime(0.12, now + idx * 0.14);
        gain.gain.exponentialRampToValueAtTime(0.001, now + idx * 0.14 + 0.28);
        osc.connect(gain);
        gain.connect(ctx.destination);
        osc.start(now + idx * 0.14);
        osc.stop(now + idx * 0.14 + 0.3);
      });
    } catch {}
  }

  function notifyIncomingOrder(orderData) {
    if (!orderData || !orderData.order_code) return;
    const tablePart = orderData.table_or_address ? ` • ${orderData.table_or_address}` : '';
    const msg = `New incoming order: ${orderData.order_code}${tablePart} (${API.formatINR(orderData.total_amount)})`;
    App.showToast(msg, 'info');
    playOrderChime();
    try {
      if ('Notification' in window && Notification.permission === 'granted') {
        new Notification('Spice & Zest Bistro — New Order', { body: msg });
      }
    } catch {}
  }

  function updatePendingIndicators(orderList) {
    const pendingCount = orderList.filter(o => o.status === 'Pending').length;
    const alertEl = document.getElementById('pendingOrdersAlert');
    const alertText = document.getElementById('pendingOrdersAlertText');
    const badgeEl = document.getElementById('liveOrdersBadge');

    if (alertEl && alertText) {
      if (pendingCount > 0) {
        alertText.textContent = `${pendingCount} pending order${pendingCount > 1 ? 's' : ''} awaiting acceptance!`;
        alertEl.classList.remove('d-none');
        alertEl.classList.add('d-flex');
      } else {
        alertEl.classList.add('d-none');
        alertEl.classList.remove('d-flex');
      }
    }
    if (badgeEl) {
      if (pendingCount > 0) {
        badgeEl.textContent = String(pendingCount);
        badgeEl.classList.remove('d-none');
      } else {
        badgeEl.classList.add('d-none');
      }
    }
    document.title = pendingCount > 0
      ? `(${pendingCount}) Restaurant Admin — Spice & Zest Bistro`
      : 'Restaurant Admin — Spice & Zest Bistro';
  }

  function checkAdminAccess() {
    const user = API.getUser();
    const guardEl = document.getElementById('adminAuthGuard');
    const dashEl = document.getElementById('adminDashboardMain');
    if (!user || user.role !== 'admin') {
      if (guardEl) guardEl.classList.remove('d-none');
      if (dashEl) dashEl.classList.add('d-none');
      return false;
    }
    if (guardEl) guardEl.classList.add('d-none');
    if (dashEl) dashEl.classList.remove('d-none');
    return true;
  }

  async function loadStats() {
    const s = await API.request('/api/admin/stats');
    document.getElementById('kpiTotalSales').textContent = API.formatINR(s.total_sales);
    document.getElementById('kpiTodayOrders').textContent = String(s.today_orders);
    document.getElementById('kpiTodaySales').textContent = `Today: ${API.formatINR(s.today_sales)}`;
    document.getElementById('kpiActiveOrders').textContent = String(s.active_orders);
    document.getElementById('kpiPendingPay').textContent = `${s.pending_payments_count} unpaid`;
    document.getElementById('kpiProductsCount').textContent = String(s.total_products);
    document.getElementById('kpiLowStock').textContent = `${s.low_stock_count} low stock`;
  }

  async function loadOrders() {
    const qs = orderStatusFilter ? `?status=${encodeURIComponent(orderStatusFilter)}` : '';
    orders = await API.request(`/api/orders${qs}`);
    if (!orderStatusFilter) {
      if (knownOrderIds === null) {
        knownOrderIds = new Set(orders.map(o => o.id));
      } else {
        orders.forEach(o => {
          if (!knownOrderIds.has(o.id)) {
            knownOrderIds.add(o.id);
            if (o.status === 'Pending') notifyIncomingOrder(o);
          }
        });
      }
      updatePendingIndicators(orders);
    }
    const tbody = document.getElementById('adminOrdersBody');
    if (!tbody) return;

    if (orders.length === 0) {
      tbody.innerHTML = `<tr><td colspan="8" class="text-center py-4 text-muted">No orders found.</td></tr>`;
      return;
    }

    tbody.innerHTML = orders.map(o => {
      const itemsSummary = (o.items || []).map(i => `${API.escapeHtml(i.product_name)} × ${i.quantity}`).join('<br>');
      const stColor = o.status === 'Pending' ? 'warning text-dark'
                    : o.status === 'Accepted' ? 'info text-dark'
                    : o.status === 'Preparing' ? 'primary'
                    : o.status === 'Ready' ? 'success'
                    : o.status === 'Completed' ? 'dark'
                    : 'danger';
      const payColor = o.payment_status === 'Paid' ? 'success' : o.payment_status === 'Failed' ? 'danger' : 'warning text-dark';

      let actionBtns = '';
      if (o.status === 'Pending') {
        actionBtns += `<button class="btn btn-sm btn-success me-1 mb-1 btn-ord-st" data-id="${o.id}" data-st="Accepted">Accept Order</button>`;
        actionBtns += `<button class="btn btn-sm btn-outline-danger me-1 mb-1 btn-ord-st" data-id="${o.id}" data-st="Cancelled">Reject</button>`;
      } else if (o.status === 'Accepted') {
        actionBtns += `<button class="btn btn-sm btn-primary me-1 mb-1 btn-ord-st" data-id="${o.id}" data-st="Preparing">Start Preparing</button>`;
      } else if (o.status === 'Preparing') {
        actionBtns += `<button class="btn btn-sm btn-success me-1 mb-1 btn-ord-st" data-id="${o.id}" data-st="Ready">Mark as Ready</button>`;
      } else if (o.status === 'Ready') {
        actionBtns += `<button class="btn btn-sm btn-dark me-1 mb-1 btn-ord-st" data-id="${o.id}" data-st="Completed">Complete Order</button>`;
      }

      if (o.payment_status !== 'Paid' && o.status !== 'Cancelled') {
        actionBtns += `<button class="btn btn-sm btn-outline-success me-1 mb-1 btn-confirm-pay" data-id="${o.id}">Confirm Offline Payment</button>`;
      }
      actionBtns += `<a href="/bill.html?order=${encodeURIComponent(o.order_code)}" target="_blank" class="btn btn-sm btn-outline-secondary mb-1">Bill</a>`;

      return `
        <tr>
          <td>
            <div class="fw-bold">${API.escapeHtml(o.order_code)}</div>
            <small class="text-muted">${API.escapeHtml(o.order_type)}</small>
            ${o.table_or_address ? `<span class="badge bg-warning-subtle text-dark border ms-1">${API.escapeHtml(o.table_or_address)}</span>` : ''}
          </td>
          <td>
            <div class="fw-semibold">${API.escapeHtml(o.customer_name)}</div>
            <small class="text-muted">${API.escapeHtml(o.customer_mobile)}</small>
          </td>
          <td class="small">${itemsSummary}</td>
          <td class="fw-bold">${API.formatINR(o.total_amount)}</td>
          <td>
            <span class="badge bg-light text-dark border">${API.escapeHtml(o.payment_method)}</span>
            <span class="badge bg-${payColor}">${API.escapeHtml(o.payment_status)}</span>
          </td>
          <td><span class="badge bg-${stColor}">${API.escapeHtml(o.status)}</span></td>
          <td class="small text-muted">${API.escapeHtml(o.created_at)}</td>
          <td>${actionBtns}</td>
        </tr>
      `;
    }).join('');

    tbody.querySelectorAll('.btn-ord-st').forEach(b => {
      b.addEventListener('click', async () => {
        try {
          await API.request(`/api/orders/${b.dataset.id}/status`, {
            method: 'PUT',
            body: JSON.stringify({ status: b.dataset.st })
          });
          App.showToast(`Order marked as ${b.dataset.st}`);
          await Promise.all([loadOrders(), loadStats(), loadProducts(), loadInventory()]);
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    });

    tbody.querySelectorAll('.btn-confirm-pay').forEach(b => {
      b.addEventListener('click', async () => {
        try {
          await API.request('/api/payments/confirm-offline', {
            method: 'POST',
            body: JSON.stringify({ order_id: Number(b.dataset.id), status: 'Paid' })
          });
          App.showToast('Offline payment confirmed as Paid!');
          await Promise.all([loadOrders(), loadStats()]);
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    });
  }

  async function loadCategories() {
    categories = await API.request('/api/categories');
    const sel = document.getElementById('prodCategory');
    const editSel = document.getElementById('editProdCategory');
    const options = categories.map(c => `<option value="${c.id}">${API.escapeHtml(c.name)}</option>`).join('');
    if (sel) sel.innerHTML = options;
    if (editSel) editSel.innerHTML = options;

    const list = document.getElementById('adminCategoryList');
    if (list) {
      list.innerHTML = categories.map(c => `
        <div class="col-md-4 col-lg-3">
          <div class="border rounded-3 p-3 bg-white d-flex justify-content-between align-items-center">
            <div>
              <i class="bi ${API.escapeHtml(c.icon || 'bi-tag')} text-brand me-2"></i>
              <strong>${API.escapeHtml(c.name)}</strong>
              <div class="small text-muted">${c.product_count} item(s) • ${c.is_default ? 'Default' : 'Custom'}</div>
            </div>
          </div>
        </div>
      `).join('');
    }
  }

  async function loadProducts() {
    products = await API.request('/api/products?include_unavailable=1');
    const tbody = document.getElementById('adminProductsBody');
    if (!tbody) return;

    tbody.innerHTML = products.map(p => `
      <tr>
        <td><img src="${API.escapeHtml(p.image_url)}" style="width:48px;height:48px;object-fit:cover;border-radius:8px;"></td>
        <td>
          <div class="fw-bold">${API.escapeHtml(p.name)}</div>
          <small class="text-muted">${p.is_veg ? 'Veg' : 'Non-Veg'} ${p.is_featured ? '• Featured' : ''}</small>
        </td>
        <td>${API.escapeHtml(p.category_name)}</td>
        <td class="fw-bold">${API.formatINR(p.price)}</td>
        <td>${p.stock_qty}</td>
        <td>
          <button class="btn btn-sm ${p.admin_enabled ? 'btn-success' : 'btn-outline-secondary'} rounded-pill btn-toggle-avail"
                  data-id="${p.id}" data-next="${!p.admin_enabled}">
            ${p.admin_enabled ? 'Available' : 'Out of Stock'}
          </button>
        </td>
        <td>
          <button class="btn btn-sm btn-outline-primary me-1 btn-edit-prod" data-id="${p.id}"><i class="bi bi-pencil"></i></button>
          <button class="btn btn-sm btn-outline-danger btn-del-prod" data-id="${p.id}"><i class="bi bi-trash"></i></button>
        </td>
      </tr>
    `).join('');

    tbody.querySelectorAll('.btn-toggle-avail').forEach(b => {
      b.addEventListener('click', async () => {
        await API.request(`/api/products/${b.dataset.id}`, {
          method: 'PUT',
          body: JSON.stringify({ is_available: b.dataset.next === 'true' })
        });
        App.showToast('Availability updated');
        loadProducts();
        loadInventory();
      });
    });

    tbody.querySelectorAll('.btn-edit-prod').forEach(b => {
      b.addEventListener('click', () => openEditModal(Number(b.dataset.id)));
    });

    tbody.querySelectorAll('.btn-del-prod').forEach(b => {
      b.addEventListener('click', async () => {
        if (!confirm('Delete this food product?')) return;
        await API.request(`/api/products/${b.dataset.id}`, { method: 'DELETE' });
        App.showToast('Product deleted', 'info');
        await Promise.all([loadProducts(), loadInventory(), loadStats(), loadCategories()]);
      });
    });
  }

  function openEditModal(pid) {
    const p = products.find(x => x.id === pid);
    if (!p) return;
    document.getElementById('editProdId').value = p.id;
    document.getElementById('editProdName').value = p.name;
    document.getElementById('editProdCategory').value = p.category_id;
    document.getElementById('editProdPrice').value = p.price;
    document.getElementById('editProdStock').value = p.stock_qty;
    document.getElementById('editProdDesc').value = p.description;
    document.getElementById('editProdImageUrl').value = p.image_url;
    document.getElementById('editProdVeg').checked = Boolean(p.is_veg);
    document.getElementById('editProdFeatured').checked = Boolean(p.is_featured);
    document.getElementById('editProdAvail').checked = Boolean(p.admin_enabled);

    const modal = new bootstrap.Modal(document.getElementById('editProductModal'));
    modal.show();
  }

  async function loadInventory() {
    const inv = await API.request('/api/inventory');
    const tbody = document.getElementById('adminInventoryBody');
    if (!tbody) return;
    tbody.innerHTML = inv.map(item => `
      <tr>
        <td class="fw-semibold">${API.escapeHtml(item.product_name)}</td>
        <td>${API.escapeHtml(item.category_name)}</td>
        <td>
          <input type="number" min="0" class="form-control form-control-sm inv-qty-input"
                 style="width:90px;" data-pid="${item.product_id}" value="${item.stock_qty}">
        </td>
        <td>
          ${item.is_low_stock ? '<span class="badge bg-danger">Low Stock</span>' : '<span class="badge bg-success">Healthy</span>'}
        </td>
        <td>
          <button class="btn btn-sm btn-brand rounded-pill btn-save-inv" data-pid="${item.product_id}">Update Stock</button>
        </td>
      </tr>
    `).join('');

    tbody.querySelectorAll('.btn-save-inv').forEach(b => {
      b.addEventListener('click', async () => {
        const pid = Number(b.dataset.pid);
        const inp = tbody.querySelector(`.inv-qty-input[data-pid="${pid}"]`);
        await API.request(`/api/inventory/${pid}`, {
          method: 'PUT',
          body: JSON.stringify({ stock_qty: Number(inp.value) })
        });
        App.showToast('Inventory updated');
        await Promise.all([loadInventory(), loadProducts(), loadStats()]);
      });
    });
  }

  async function loadReports() {
    const rep = await API.request('/api/admin/reports');
    const topEl = document.getElementById('reportTopItems');
    const dailyEl = document.getElementById('reportDailySales');
    if (topEl) {
      topEl.innerHTML = (rep.top_items || []).map(i => `
        <li class="list-group-item d-flex justify-content-between">
          <span>${API.escapeHtml(i.product_name)} <small class="text-muted">(${i.quantity_sold} sold)</small></span>
          <strong>${API.formatINR(i.revenue)}</strong>
        </li>
      `).join('') || '<li class="list-group-item text-muted">No sales yet</li>';
    }
    if (dailyEl) {
      dailyEl.innerHTML = (rep.daily_sales || []).map(d => `
        <tr>
          <td>${API.escapeHtml(d.date)}</td>
          <td>${d.orders}</td>
          <td class="fw-bold">${API.formatINR(d.revenue)}</td>
          <td class="text-success">${API.formatINR(d.paid_revenue)}</td>
        </tr>
      `).join('') || '<tr><td colspan="4" class="text-muted text-center">No sales records yet</td></tr>';
    }
  }

  async function loadRestaurantForm() {
    const r = await API.request('/api/restaurant');
    document.getElementById('restName').value = r.name || '';
    document.getElementById('restTagline').value = r.tagline || '';
    document.getElementById('restPhone').value = r.phone || '';
    document.getElementById('restEmail').value = r.email || '';
    document.getElementById('restAddress').value = r.address || '';
    document.getElementById('restUpi').value = r.upi_id || '';
    document.getElementById('restHours').value = r.opening_hours || '';
    document.getElementById('restLogoUrl').value = r.logo_url || '';
    document.getElementById('restTax').value = r.tax_rate;
    document.getElementById('restDelivery').value = r.delivery_fee;
    document.getElementById('restOfferTitle').value = r.special_offer_title || '';
    document.getElementById('restOfferCode').value = r.special_offer_code || '';
    document.getElementById('restOfferDiscountPct').value = r.special_offer_discount_pct != null ? r.special_offer_discount_pct : 10;
    document.getElementById('restIsOpen').checked = Boolean(r.is_open);
  }

  async function uploadImageFile(fileInput, targetUrlInput) {
    if (!fileInput.files || !fileInput.files[0]) return;
    const fd = new FormData();
    fd.append('image', fileInput.files[0]);
    const res = await API.request('/api/upload', { method: 'POST', body: fd });
    targetUrlInput.value = res.image_url;
    App.showToast('Image uploaded to server!');
  }

  function bindForms() {
    document.getElementById('prodImageFile').addEventListener('change', (e) => {
      uploadImageFile(e.target, document.getElementById('prodImageUrl')).catch(err => App.showToast(err.message, 'danger'));
    });
    document.getElementById('editProdImageFile').addEventListener('change', (e) => {
      uploadImageFile(e.target, document.getElementById('editProdImageUrl')).catch(err => App.showToast(err.message, 'danger'));
    });
    document.getElementById('restLogoFile').addEventListener('change', (e) => {
      uploadImageFile(e.target, document.getElementById('restLogoUrl')).catch(err => App.showToast(err.message, 'danger'));
    });

    document.getElementById('addProductForm').addEventListener('submit', async (e) => {
      e.preventDefault();
      try {
        await API.request('/api/products', {
          method: 'POST',
          body: JSON.stringify({
            name: document.getElementById('prodName').value.trim(),
            category_id: Number(document.getElementById('prodCategory').value),
            price: Number(document.getElementById('prodPrice').value),
            stock_qty: Number(document.getElementById('prodStock').value),
            description: document.getElementById('prodDesc').value.trim(),
            image_url: document.getElementById('prodImageUrl').value.trim(),
            is_veg: document.getElementById('prodVeg').checked,
            is_featured: document.getElementById('prodFeatured').checked,
            is_available: true
          })
        });
        e.target.reset();
        App.showToast('New food item added to menu!');
        await Promise.all([loadProducts(), loadInventory(), loadStats(), loadCategories()]);
      } catch (err) {
        App.showToast(err.message, 'danger');
      }
    });

    document.getElementById('editProductForm').addEventListener('submit', async (e) => {
      e.preventDefault();
      const pid = Number(document.getElementById('editProdId').value);
      try {
        await API.request(`/api/products/${pid}`, {
          method: 'PUT',
          body: JSON.stringify({
            name: document.getElementById('editProdName').value.trim(),
            category_id: Number(document.getElementById('editProdCategory').value),
            price: Number(document.getElementById('editProdPrice').value),
            stock_qty: Number(document.getElementById('editProdStock').value),
            description: document.getElementById('editProdDesc').value.trim(),
            image_url: document.getElementById('editProdImageUrl').value.trim(),
            is_veg: document.getElementById('editProdVeg').checked,
            is_featured: document.getElementById('editProdFeatured').checked,
            is_available: document.getElementById('editProdAvail').checked
          })
        });
        bootstrap.Modal.getInstance(document.getElementById('editProductModal')).hide();
        App.showToast('Product updated!');
        await Promise.all([loadProducts(), loadInventory(), loadStats()]);
      } catch (err) {
        App.showToast(err.message, 'danger');
      }
    });

    document.getElementById('addCategoryForm').addEventListener('submit', async (e) => {
      e.preventDefault();
      try {
        await API.request('/api/categories', {
          method: 'POST',
          body: JSON.stringify({
            name: document.getElementById('newCatName').value.trim(),
            icon: document.getElementById('newCatIcon').value.trim() || 'bi-tag'
          })
        });
        e.target.reset();
        App.showToast('Custom category created!');
        await loadCategories();
      } catch (err) {
        App.showToast(err.message, 'danger');
      }
    });

    document.getElementById('restaurantSettingsForm').addEventListener('submit', async (e) => {
      e.preventDefault();
      try {
        await API.request('/api/admin/restaurant', {
          method: 'PUT',
          body: JSON.stringify({
            name: document.getElementById('restName').value.trim(),
            tagline: document.getElementById('restTagline').value.trim(),
            phone: document.getElementById('restPhone').value.trim(),
            email: document.getElementById('restEmail').value.trim(),
            address: document.getElementById('restAddress').value.trim(),
            upi_id: document.getElementById('restUpi').value.trim(),
            opening_hours: document.getElementById('restHours').value.trim(),
            logo_url: document.getElementById('restLogoUrl').value.trim(),
            tax_rate: Number(document.getElementById('restTax').value),
            delivery_fee: Number(document.getElementById('restDelivery').value),
            special_offer_title: document.getElementById('restOfferTitle').value.trim(),
            special_offer_code: document.getElementById('restOfferCode').value.trim().toUpperCase(),
            special_offer_discount_pct: Number(document.getElementById('restOfferDiscountPct').value || 0),
            is_open: document.getElementById('restIsOpen').checked
          })
        });
        App.showToast('Restaurant settings saved!');
        App.loadRestaurant();
      } catch (err) {
        App.showToast(err.message, 'danger');
      }
    });

    document.getElementById('orderStatusFilter').addEventListener('change', (e) => {
      orderStatusFilter = e.target.value;
      loadOrders();
    });

    document.getElementById('btnExportCsv').addEventListener('click', async () => {
      const res = await fetch('/api/admin/reports?format=csv', {
        headers: { 'Authorization': `Bearer ${API.getToken()}` }
      });
      const blob = await res.blob();
      const url = URL.createObjectURL(blob);
      const a = document.createElement('a');
      a.href = url;
      a.download = 'sales-report.csv';
      a.click();
      URL.revokeObjectURL(url);
    });

    const qrForm = document.getElementById('tableQrForm');
    if (qrForm) {
      qrForm.addEventListener('submit', (e) => {
        e.preventDefault();
        renderTableQrCards();
      });
    }
    const printQrBtn = document.getElementById('btnPrintTableQr');
    if (printQrBtn) {
      printQrBtn.addEventListener('click', () => window.print());
    }

    bindDonationForms();
  }

  function getTzOffsetMin() {
    return -new Date().getTimezoneOffset();
  }

  function formatDatetimeLocalValue(dateObj) {
    const pad = n => String(n).padStart(2, '0');
    return `${dateObj.getFullYear()}-${pad(dateObj.getMonth() + 1)}-${pad(dateObj.getDate())}T${pad(dateObj.getHours())}:${pad(dateObj.getMinutes())}`;
  }

  function resetDonationDefaults() {
    const now = new Date();
    const cooked = new Date(now.getTime() - 20 * 60000);
    const deadline = new Date(now.getTime() + 120 * 60000);
    const cookedEl = document.getElementById('donCookedAt');
    const deadlineEl = document.getElementById('donDeadline');
    if (cookedEl) cookedEl.value = formatDatetimeLocalValue(cooked);
    if (deadlineEl) deadlineEl.value = formatDatetimeLocalValue(deadline);
  }

  function getMatchingOpenVerifiedNgos(maxDistKm) {
    return ngos
      .filter(n => n.is_verified && n.is_open_now && Number(n.distance_km) <= maxDistKm)
      .sort((a, b) => Number(a.distance_km) - Number(b.distance_km));
  }

  function renderMatchingNgosPreview() {
    const previewEl = document.getElementById('matchingNgosPreview');
    const distEl = document.getElementById('donMaxDist');
    if (!previewEl || !distEl) return;

    const maxDist = Number(distEl.value || 15);
    const matches = getMatchingOpenVerifiedNgos(maxDist);

    if (matches.length === 0) {
      previewEl.innerHTML = `
        <div class="text-danger fw-semibold">
          <i class="bi bi-exclamation-triangle me-1"></i>
          No verified NGOs within ${API.escapeHtml(maxDist)} km are currently open for pickup.
        </div>
        <div class="text-muted mt-1">Add a verified NGO or check pickup hours / radius on the right.</div>
      `;
      return;
    }

    const listHtml = matches.map((n, idx) =>
      `<span class="badge bg-white text-dark border me-1 mb-1">${idx + 1}. ${API.escapeHtml(n.name)} (${Number(n.distance_km).toFixed(1)} km)</span>`
    ).join('');
    previewEl.innerHTML = `
      <div class="fw-semibold text-success mb-1">
        <i class="bi bi-check-circle me-1"></i>${matches.length} nearby verified &amp; open NGO${matches.length > 1 ? 's' : ''} will be emailed (nearest first):
      </div>
      <div>${listHtml}</div>
    `;
  }

  async function loadNgos() {
    ngos = await API.request(`/api/admin/ngos?tz_offset_min=${encodeURIComponent(getTzOffsetMin())}`);
    const tbody = document.getElementById('adminNgosBody');
    const openCountEl = document.getElementById('kpiNgosOpenNow');
    const openVerifiedCount = ngos.filter(n => n.is_verified && n.is_open_now).length;
    if (openCountEl) openCountEl.textContent = `${openVerifiedCount} open for pickup now`;

    renderMatchingNgosPreview();
    if (!tbody) return;

    if (ngos.length === 0) {
      tbody.innerHTML = `
        <tr>
          <td colspan="5" class="text-center py-4 text-muted">
            No NGOs or food distributors added yet. Click <strong>"Add NGO / Distributor"</strong> above to add pickup partners.
          </td>
        </tr>
      `;
      return;
    }

    tbody.innerHTML = ngos.map(n => `
      <tr>
        <td>
          <div class="fw-bold">${API.escapeHtml(n.name)}</div>
          <div class="d-flex flex-wrap gap-1 mt-1">
            ${n.is_verified
              ? '<span class="badge bg-success-subtle text-success border">Verified</span>'
              : '<span class="badge bg-secondary-subtle text-secondary border">Unverified</span>'}
          </div>
        </td>
        <td class="small">
          <div class="fw-semibold">${API.escapeHtml(n.contact_person)}</div>
          <div>${API.escapeHtml(n.phone)}</div>
          <div class="text-muted">${API.escapeHtml(n.email)}</div>
        </td>
        <td class="small">
          <div class="fw-semibold">${API.escapeHtml(n.area)}</div>
          <span class="badge bg-light text-dark border">${Number(n.distance_km).toFixed(1)} km</span>
        </td>
        <td class="small">
          <div>${API.escapeHtml(n.pickup_hours)}</div>
          ${n.is_open_now
            ? '<span class="badge bg-success">Open Now</span>'
            : '<span class="badge bg-danger-subtle text-danger">Closed</span>'}
        </td>
        <td>
          <button class="btn btn-sm btn-outline-primary me-1 btn-edit-ngo" data-id="${n.id}" title="Edit"><i class="bi bi-pencil"></i></button>
          <button class="btn btn-sm btn-outline-danger btn-del-ngo" data-id="${n.id}" title="Delete"><i class="bi bi-trash"></i></button>
        </td>
      </tr>
    `).join('');

    tbody.querySelectorAll('.btn-edit-ngo').forEach(b => {
      b.addEventListener('click', () => openNgoModal(Number(b.dataset.id)));
    });
    tbody.querySelectorAll('.btn-del-ngo').forEach(b => {
      b.addEventListener('click', async () => {
        if (!confirm('Delete this NGO / food distributor?')) return;
        try {
          await API.request(`/api/admin/ngos/${b.dataset.id}`, { method: 'DELETE' });
          App.showToast('NGO removed', 'info');
          await Promise.all([loadNgos(), loadDonations()]);
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    });
  }

  function openNgoModal(ngoId = null) {
    const form = document.getElementById('ngoForm');
    if (form) form.reset();
    const titleEl = document.getElementById('ngoModalTitle');
    if (ngoId) {
      const n = ngos.find(x => x.id === ngoId);
      if (!n) return;
      titleEl.textContent = 'Edit NGO / Food Distributor';
      document.getElementById('ngoId').value = n.id;
      document.getElementById('ngoName').value = n.name;
      document.getElementById('ngoContact').value = n.contact_person;
      document.getElementById('ngoPhone').value = n.phone;
      document.getElementById('ngoEmail').value = n.email;
      document.getElementById('ngoArea').value = n.area;
      document.getElementById('ngoDistance').value = n.distance_km;
      document.getElementById('ngoPickupOpen').value = n.pickup_open_time || '08:00';
      document.getElementById('ngoPickupClose').value = n.pickup_close_time || '22:00';
      document.getElementById('ngoVerified').checked = Boolean(n.is_verified);
    } else {
      titleEl.textContent = 'Add NGO / Food Distributor';
      document.getElementById('ngoId').value = '';
      document.getElementById('ngoPickupOpen').value = '08:00';
      document.getElementById('ngoPickupClose').value = '23:00';
      document.getElementById('ngoVerified').checked = true;
    }
    new bootstrap.Modal(document.getElementById('ngoModal')).show();
  }

  async function loadDonations() {
    const qs = donationStatusFilter ? `?status=${encodeURIComponent(donationStatusFilter)}` : '';
    const data = await API.request(`/api/admin/donations${qs}`);
    donationSummary = data.summary || {};
    donations = data.donations || [];

    const s = donationSummary;
    const setTxt = (id, val) => { const el = document.getElementById(id); if (el) el.textContent = String(val); };
    setTxt('kpiMealsDonated', s.total_meals_donated || 0);
    setTxt('kpiMealsSub', `${s.active_meals || 0} meals in Sent/Accepted`);
    setTxt('kpiDonAccepted', s.accepted_count || 0);
    setTxt('kpiDonSent', `${s.sent_count || 0} awaiting NGO response`);
    setTxt('kpiDonPickedUp', s.picked_up_count || 0);
    setTxt('kpiDonExpired', `${s.expired_count || 0} expired`);
    setTxt('kpiNgosVerified', s.verified_ngos_count || 0);
    setTxt('historyTotalMealsBadge', s.total_meals_donated || 0);

    const activeCount = (s.sent_count || 0) + (s.accepted_count || 0);
    const tabBadge = document.getElementById('activeDonationsBadge');
    if (tabBadge) {
      if (activeCount > 0) {
        tabBadge.textContent = String(activeCount);
        tabBadge.classList.remove('d-none');
      } else {
        tabBadge.classList.add('d-none');
      }
    }

    const noticeEl = document.getElementById('donationEmailNotice');
    if (noticeEl) {
      if (s.email_configured) {
        noticeEl.className = 'alert alert-success rounded-4 small mb-4';
        noticeEl.innerHTML = `<i class="bi bi-envelope-check-fill me-2"></i><strong>Live Email Dispatch Active:</strong> Emails are sent securely from the server via <strong>${API.escapeHtml(s.email_provider)}</strong> (API keys remain on the server).`;
      } else {
        noticeEl.className = 'alert alert-warning rounded-4 small mb-4';
        noticeEl.innerHTML = `<i class="bi bi-info-circle-fill me-2"></i><strong>Email Preview Mode:</strong> No server email API key (<code>RESEND_API_KEY</code>, <code>BREVO_API_KEY</code>, <code>SENDGRID_API_KEY</code>, or <code>SMTP_*</code>) is set yet. Alerts still generate real NGO Accept links below so you can test the full workflow.`;
      }
      noticeEl.classList.remove('d-none');
    }

    const tbody = document.getElementById('adminDonationsBody');
    if (!tbody) return;

    if (donations.length === 0) {
      tbody.innerHTML = `<tr><td colspan="6" class="text-center py-4 text-muted">No leftover food donations recorded yet.</td></tr>`;
      return;
    }

    tbody.innerHTML = donations.map(d => {
      const stBadge = d.status === 'Sent' ? 'warning text-dark'
                    : d.status === 'Accepted' ? 'primary'
                    : d.status === 'Picked Up' ? 'success'
                    : 'secondary';
      const dietClass = d.diet_type === 'Veg' ? 'veg' : d.diet_type === 'Non-Veg' ? 'nonveg' : '';
      const dietBadge = d.diet_type === 'Mixed'
        ? '<span class="badge bg-light text-dark border">Veg &amp; Non-Veg</span>'
        : `<span class="badge bg-light text-dark border d-inline-flex align-items-center gap-1"><span class="diet-icon ${dietClass}"></span>${API.escapeHtml(d.diet_type)}</span>`;

      const acceptedBlock = d.accepted_ngo_name
        ? `<div class="p-2 rounded-3 bg-success-subtle border border-success-subtle mb-2 small">
             <div class="fw-bold text-success"><i class="bi bi-check-circle-fill me-1"></i>Claimed by ${API.escapeHtml(d.accepted_ngo_name)}</div>
             ${d.accepted_ngo_contact ? `<div>${API.escapeHtml(d.accepted_ngo_contact)} • ${API.escapeHtml(d.accepted_ngo_phone)}</div>` : ''}
           </div>`
        : '';

      const notifRows = (d.notifications || []).map(n => {
        const rBadge = n.response_status === 'Accepted' ? 'success'
                     : n.response_status === 'Taken' ? 'secondary'
                     : n.response_status === 'Expired' ? 'danger'
                     : 'warning text-dark';
        const eIcon = n.email_status === 'Sent' ? 'bi-envelope-check text-success'
                    : n.email_status === 'Simulated' ? 'bi-envelope-dash text-warning'
                    : 'bi-envelope-x text-danger';
        const previewLink = (n.accept_url && n.email_status !== 'Sent')
          ? ` <a href="${API.escapeHtml(n.accept_url)}" target="_blank" class="ms-1 text-brand fw-semibold">Open Link</a>`
          : '';
        return `
          <div class="d-flex justify-content-between align-items-center gap-2 border-bottom py-1 small">
            <span>
              <i class="bi ${eIcon} me-1" title="${API.escapeHtml(n.email_status)}: ${API.escapeHtml(n.email_detail)}"></i>
              <strong>${API.escapeHtml(n.ngo_name)}</strong> (${Number(n.distance_km).toFixed(1)} km)${previewLink}
            </span>
            <span class="badge bg-${rBadge}">${API.escapeHtml(n.response_status)}</span>
          </div>
        `;
      }).join('');

      let actionBtns = '';
      if (d.status === 'Accepted') {
        actionBtns += `<button class="btn btn-sm btn-success rounded-pill me-1 mb-1 btn-don-status" data-id="${d.id}" data-st="Picked Up"><i class="bi bi-bag-check me-1"></i>Mark Picked Up</button>`;
        actionBtns += `<button class="btn btn-sm btn-outline-secondary rounded-pill mb-1 btn-don-status" data-id="${d.id}" data-st="Expired">Expire</button>`;
      } else if (d.status === 'Sent') {
        actionBtns += `<button class="btn btn-sm btn-outline-secondary rounded-pill mb-1 btn-don-status" data-id="${d.id}" data-st="Expired">Mark Expired</button>`;
      } else {
        actionBtns = '<span class="text-muted small">—</span>';
      }

      return `
        <tr>
          <td>
            <div class="fw-bold">${API.escapeHtml(d.donation_code)}</div>
            <small class="text-muted">Sent to ${d.notified_count} NGO${d.notified_count === 1 ? '' : 's'}</small>
          </td>
          <td>
            <div class="fw-semibold">${API.escapeHtml(d.food_items)}</div>
            <div class="d-flex flex-wrap gap-2 mt-1 align-items-center">
              ${dietBadge}
              <span class="badge bg-warning-subtle text-dark border">Feeds ~${d.servings_count} people</span>
            </div>
          </td>
          <td class="small">
            <div><span class="text-muted">Cooked:</span> ${API.escapeHtml(d.cooked_at)}</div>
            <div><span class="text-muted">Deadline:</span> <strong>${API.escapeHtml(d.pickup_deadline)}</strong></div>
          </td>
          <td><span class="badge bg-${stBadge}">${API.escapeHtml(d.status)}</span></td>
          <td style="min-width:250px;">
            ${acceptedBlock}
            <div>${notifRows}</div>
          </td>
          <td>${actionBtns}</td>
        </tr>
      `;
    }).join('');

    tbody.querySelectorAll('.btn-don-status').forEach(b => {
      b.addEventListener('click', async () => {
        const nextSt = b.dataset.st;
        if (nextSt === 'Expired' && !confirm('Mark this donation as Expired?')) return;
        try {
          await API.request(`/api/admin/donations/${b.dataset.id}/status`, {
            method: 'PUT',
            body: JSON.stringify({ status: nextSt })
          });
          App.showToast(`Donation marked as ${nextSt}`);
          await loadDonations();
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    });
  }

  function bindDonationForms() {
    resetDonationDefaults();

    const addNgoBtn = document.getElementById('btnOpenAddNgo');
    if (addNgoBtn) addNgoBtn.addEventListener('click', () => openNgoModal(null));

    const maxDistInput = document.getElementById('donMaxDist');
    if (maxDistInput) maxDistInput.addEventListener('input', renderMatchingNgosPreview);

    const statusFilterEl = document.getElementById('donationStatusFilter');
    if (statusFilterEl) {
      statusFilterEl.addEventListener('change', (e) => {
        donationStatusFilter = e.target.value;
        loadDonations();
      });
    }

    const ngoForm = document.getElementById('ngoForm');
    if (ngoForm) {
      ngoForm.addEventListener('submit', async (e) => {
        e.preventDefault();
        const nid = document.getElementById('ngoId').value;
        const payload = {
          name: document.getElementById('ngoName').value.trim(),
          contact_person: document.getElementById('ngoContact').value.trim(),
          phone: document.getElementById('ngoPhone').value.trim(),
          email: document.getElementById('ngoEmail').value.trim(),
          area: document.getElementById('ngoArea').value.trim(),
          distance_km: Number(document.getElementById('ngoDistance').value),
          pickup_open_time: document.getElementById('ngoPickupOpen').value,
          pickup_close_time: document.getElementById('ngoPickupClose').value,
          is_verified: document.getElementById('ngoVerified').checked,
          tz_offset_min: getTzOffsetMin()
        };
        try {
          if (nid) {
            await API.request(`/api/admin/ngos/${nid}`, { method: 'PUT', body: JSON.stringify(payload) });
            App.showToast('NGO updated!');
          } else {
            await API.request('/api/admin/ngos', { method: 'POST', body: JSON.stringify(payload) });
            App.showToast('NGO added!');
          }
          bootstrap.Modal.getInstance(document.getElementById('ngoModal')).hide();
          await Promise.all([loadNgos(), loadDonations()]);
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    }

    const donForm = document.getElementById('donateFoodForm');
    if (donForm) {
      donForm.addEventListener('submit', (e) => {
        e.preventDefault();
        const safetyChecked = document.getElementById('donSafetyCheck').checked;
        if (!safetyChecked) {
          App.showToast('Please tick "Food is safe and stored properly" first.', 'danger');
          return;
        }
        const cookedVal = document.getElementById('donCookedAt').value;
        const deadlineVal = document.getElementById('donDeadline').value;
        const cookedMs = new Date(cookedVal).getTime();
        const deadlineMs = new Date(deadlineVal).getTime();
        if (!Number.isFinite(cookedMs) || !Number.isFinite(deadlineMs)) {
          App.showToast('Please enter valid cooked time and pickup deadline.', 'danger');
          return;
        }
        if (deadlineMs <= cookedMs) {
          App.showToast('Pickup deadline must be after the time cooked.', 'danger');
          return;
        }
        if (deadlineMs <= Date.now() + 60000) {
          App.showToast('Pickup deadline must be in the future.', 'danger');
          return;
        }

        const maxDist = Number(document.getElementById('donMaxDist').value || 15);
        const matches = getMatchingOpenVerifiedNgos(maxDist);
        if (matches.length === 0) {
          App.showToast(`No verified NGOs within ${maxDist} km are currently open for pickup.`, 'danger');
          return;
        }

        const dietRadio = document.querySelector('input[name="donDietType"]:checked');
        const dietType = dietRadio ? dietRadio.value : 'Veg';
        const foodItems = document.getElementById('donFoodItems').value.trim();
        const servings = Number(document.getElementById('donServings').value);

        pendingDonationPayload = {
          food_items: foodItems,
          servings_count: servings,
          diet_type: dietType,
          cooked_ts: Math.floor(cookedMs / 1000),
          deadline_ts: Math.floor(deadlineMs / 1000),
          max_distance_km: maxDist,
          safety_confirmed: true,
          tz_offset_min: getTzOffsetMin()
        };

        const confirmBody = document.getElementById('confirmDonationBody');
        confirmBody.innerHTML = `
          <p class="mb-2">You are about to send a <strong>Donation Pickup Alert</strong> to <strong>${matches.length}</strong> nearby verified NGO${matches.length > 1 ? 's' : ''} (nearest first):</p>
          <div class="border rounded-3 p-3 bg-light small mb-3">
            <div><strong>Items:</strong> ${API.escapeHtml(foodItems)}</div>
            <div><strong>Quantity:</strong> Feeds ~${servings} people (${API.escapeHtml(dietType)})</div>
            <div><strong>Cooked:</strong> ${API.escapeHtml(new Date(cookedMs).toLocaleString())}</div>
            <div><strong>Pickup Deadline:</strong> ${API.escapeHtml(new Date(deadlineMs).toLocaleString())}</div>
            <div class="text-success fw-semibold mt-1"><i class="bi bi-check-circle-fill me-1"></i>Food is safe and stored properly</div>
          </div>
          <div class="small fw-semibold mb-1">Recipients (nearest first):</div>
          <ul class="list-group list-group-flush small border rounded-3">
            ${matches.map((n, i) => `
              <li class="list-group-item d-flex justify-content-between align-items-center">
                <span>${i + 1}. <strong>${API.escapeHtml(n.name)}</strong> (${API.escapeHtml(n.email)})</span>
                <span class="badge bg-light text-dark border">${Number(n.distance_km).toFixed(1)} km</span>
              </li>
            `).join('')}
          </ul>
        `;
        new bootstrap.Modal(document.getElementById('confirmDonationModal')).show();
      });
    }

    const confirmBtn = document.getElementById('btnConfirmSendDonation');
    if (confirmBtn) {
      confirmBtn.addEventListener('click', async () => {
        if (!pendingDonationPayload) return;
        const origHtml = confirmBtn.innerHTML;
        confirmBtn.disabled = true;
        confirmBtn.innerHTML = '<span class="spinner-border spinner-border-sm me-1"></span>Sending...';
        try {
          const created = await API.request('/api/admin/donations', {
            method: 'POST',
            body: JSON.stringify(pendingDonationPayload)
          });
          bootstrap.Modal.getInstance(document.getElementById('confirmDonationModal')).hide();
          document.getElementById('donateFoodForm').reset();
          document.getElementById('donMaxDist').value = '15';
          resetDonationDefaults();
          pendingDonationPayload = null;
          const modeMsg = created.email_mode === 'live'
            ? `Donation alert emailed to ${created.emailed_count}/${created.notified_count} NGOs!`
            : `Donation alert created (${created.notified_count} NGO links ready in preview mode)!`;
          App.showToast(modeMsg);
          await loadDonations();
        } catch (err) {
          App.showToast(err.message, 'danger');
        } finally {
          confirmBtn.disabled = false;
          confirmBtn.innerHTML = origHtml;
        }
      });
    }
  }

  function renderTableQrCards() {
    const grid = document.getElementById('tableQrGrid');
    const baseInput = document.getElementById('qrBaseUrl');
    const startInput = document.getElementById('qrStartTable');
    const endInput = document.getElementById('qrEndTable');
    if (!grid || !baseInput || !startInput || !endInput) return;

    const baseUrl = baseInput.value.trim().replace(/\/+$/, '');
    const startNum = Math.max(1, parseInt(startInput.value || '1', 10));
    const endNum = Math.min(200, Math.max(startNum, parseInt(endInput.value || String(startNum), 10)));
    const restInfo = App.getRestaurantInfo ? App.getRestaurantInfo() : null;
    const restName = (restInfo && restInfo.name) ? restInfo.name : 'Spice & Zest Bistro';

    const cards = [];
    for (let t = startNum; t <= endNum && cards.length < 50; t++) {
      const tableLabel = `Table ${t}`;
      const targetUrl = `${baseUrl}/index.html?table=${encodeURIComponent(tableLabel)}`;
      const qrImgUrl = `/api/qr?text=${encodeURIComponent(targetUrl)}`;
      cards.push(`
        <div class="col-12 col-sm-6 col-md-4 col-lg-3">
          <div class="card border rounded-4 p-3 text-center h-100 qr-table-card shadow-sm">
            <div class="small text-uppercase fw-bold text-brand mb-1">${API.escapeHtml(restName)}</div>
            <h4 class="fw-extrabold mb-2">${API.escapeHtml(tableLabel)}</h4>
            <div class="bg-white border rounded-3 p-2 d-inline-block mx-auto mb-2">
              <img src="${qrImgUrl}" alt="QR Code for ${API.escapeHtml(tableLabel)}" width="170" height="170">
            </div>
            <div class="small fw-semibold">Scan to Open Menu &amp; Order</div>
            <a href="${API.escapeHtml(targetUrl)}" target="_blank" class="small text-muted text-truncate d-block mt-1 no-print">${API.escapeHtml(targetUrl)}</a>
          </div>
        </div>
      `);
    }
    grid.innerHTML = cards.join('');
  }

  async function initTableQrGenerator() {
    const baseInput = document.getElementById('qrBaseUrl');
    if (!baseInput) return;
    let defaultBase = window.location.origin;
    try {
      const net = await API.request('/api/admin/network');
      if (net && net.base_url && net.lan_ip && net.lan_ip !== '127.0.0.1') {
        defaultBase = net.base_url;
      }
    } catch {}
    if (!baseInput.value) baseInput.value = defaultBase;
    renderTableQrCards();
  }

  async function init() {
    await App.initCommon();
    if (!checkAdminAccess()) return;

    bindForms();
    await Promise.all([
      loadStats(),
      loadOrders(),
      loadCategories(),
      loadProducts(),
      loadInventory(),
      loadReports(),
      loadRestaurantForm(),
      initTableQrGenerator(),
      loadNgos(),
      loadDonations()
    ]);

    const alertBtn = document.getElementById('btnEnableDesktopAlerts');
    if (alertBtn) {
      if (!('Notification' in window) || Notification.permission === 'granted') {
        alertBtn.classList.add('d-none');
      } else {
        alertBtn.addEventListener('click', async () => {
          try {
            const perm = await Notification.requestPermission();
            if (perm === 'granted') {
              alertBtn.classList.add('d-none');
              App.showToast('Browser desktop alerts enabled!');
            }
          } catch {}
        });
      }
    }

    App.onWsEvent((msg) => {
      if (msg.event === 'new_order') {
        if (msg.data && msg.data.id) {
          if (!knownOrderIds) knownOrderIds = new Set();
          if (!knownOrderIds.has(msg.data.id)) {
            knownOrderIds.add(msg.data.id);
            notifyIncomingOrder(msg.data);
          }
        } else {
          notifyIncomingOrder(msg.data);
        }
        loadOrders();
        loadStats();
        loadReports();
        loadInventory();
        loadProducts();
      } else if (msg.event === 'order_updated' || msg.event === 'payment_updated') {
        loadOrders();
        loadStats();
        loadReports();
      } else if (msg.event === 'donation_updated') {
        loadDonations();
      }
    });

    setInterval(() => {
      loadOrders();
      loadStats();
      loadDonations();
    }, 10000);
  }

  return { init };
})();
