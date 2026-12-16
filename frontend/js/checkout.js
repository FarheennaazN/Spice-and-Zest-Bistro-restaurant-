/**
 * Checkout, Live Order Tracking, REQUEST BILL, Online UPI & Offline Payments
 */
const CheckoutPage = (() => {
  let currentOrder = null;
  let currentTx = null;
  let selectedType = localStorage.getItem('sz_order_type') || 'Dine-In';
  let couponCode = localStorage.getItem('sz_coupon_code') || '';
  let pollTimer = null;

  async function refreshCheckoutCart() {
    const params = new URLSearchParams({ order_type: selectedType });
    if (couponCode) params.set('coupon', couponCode);
    const cart = await API.request(`/api/cart?${params.toString()}`);
    App.updateNavCartCount(cart.item_count);

    const reviewEl = document.getElementById('checkoutCartReview');
    const placeBtn = document.getElementById('btnConfirmOrder');
    if (!reviewEl) return;

    if (!cart.items || cart.items.length === 0) {
      reviewEl.innerHTML = `<div class="alert alert-warning mb-0">Your cart is empty. <a href="/index.html">Add dishes first</a>.</div>`;
      if (placeBtn) placeBtn.disabled = true;
      return;
    }

    if (placeBtn) placeBtn.disabled = false;
    reviewEl.innerHTML = `
      <ul class="list-group list-group-flush mb-3">
        ${cart.items.map(it => `
          <li class="list-group-item px-0 d-flex justify-content-between align-items-center">
            <div>
              <div class="fw-semibold">${API.escapeHtml(it.name)} × ${it.quantity}</div>
              <small class="text-muted">${API.formatINR(it.price)} each</small>
            </div>
            <strong>${API.formatINR(it.line_total)}</strong>
          </li>
        `).join('')}
      </ul>
      <div class="small d-flex justify-content-between mb-1"><span class="text-muted">Subtotal</span><span>${API.formatINR(cart.subtotal)}</span></div>
      <div class="small d-flex justify-content-between mb-1"><span class="text-muted">Discount</span><span class="text-success">− ${API.formatINR(cart.discount_amount)}</span></div>
      <div class="small d-flex justify-content-between mb-1"><span class="text-muted">GST (${cart.tax_rate}%)</span><span>${API.formatINR(cart.tax_amount)}</span></div>
      <div class="small d-flex justify-content-between mb-2"><span class="text-muted">Delivery Charge</span><span>${cart.delivery_charge > 0 ? API.formatINR(cart.delivery_charge) : 'Free'}</span></div>
      <div class="d-flex justify-content-between fs-5 fw-bold border-top pt-2">
        <span>Total Payable</span><span class="text-brand">${API.formatINR(cart.grand_total)}</span>
      </div>
    `;
  }

  function renderOrderTracker(order) {
    currentOrder = order;
    const trackerSec = document.getElementById('orderTrackingSection');
    const checkoutSec = document.getElementById('checkoutFormSection');
    if (!trackerSec) return;

    trackerSec.classList.remove('d-none');
    if (checkoutSec) checkoutSec.classList.add('d-none');

    const steps = ['Pending', 'Accepted', 'Preparing', 'Ready', 'Completed'];
    const curIdx = steps.indexOf(order.status);
    const isCancelled = order.status === 'Cancelled';

    const stepperHtml = isCancelled
      ? `<div class="alert alert-danger fw-bold text-center"><i class="bi bi-x-circle me-2"></i>This order has been Cancelled.</div>`
      : `
        <div class="order-stepper">
          ${steps.map((s, idx) => {
            const cls = idx < curIdx ? 'done' : idx === curIdx ? 'current' : '';
            const icon = idx < curIdx ? '<i class="bi bi-check-lg"></i>' : (idx + 1);
            return `
              <div class="order-step ${cls}">
                <div class="order-step-dot">${icon}</div>
                <div class="small fw-semibold">${s}</div>
              </div>
            `;
          }).join('')}
        </div>
      `;

    const payBadgeCls = order.payment_status === 'Paid' ? 'bg-success'
                      : order.payment_status === 'Failed' ? 'bg-danger'
                      : 'bg-warning text-dark';

    document.getElementById('orderStatusCard').innerHTML = `
      <div class="d-flex flex-wrap justify-content-between align-items-center gap-2 mb-3">
        <div>
          <span class="text-muted small d-block">Unique Order ID</span>
          <h4 class="fw-bold mb-0">${API.escapeHtml(order.order_code)}</h4>
        </div>
        <div class="text-end">
          <span class="badge bg-dark rounded-pill px-3 py-2 me-1">${API.escapeHtml(order.order_type)}</span>
          <span class="badge ${payBadgeCls} rounded-pill px-3 py-2">Payment: ${API.escapeHtml(order.payment_status)}</span>
        </div>
      </div>

      ${stepperHtml}

      <div class="row g-3 bg-light rounded-3 p-3 mb-3 small">
        <div class="col-md-4"><strong>Customer:</strong> ${API.escapeHtml(order.customer_name)}</div>
        <div class="col-md-4"><strong>Mobile:</strong> ${API.escapeHtml(order.customer_mobile)}</div>
        <div class="col-md-4"><strong>Placed:</strong> ${API.escapeHtml(order.created_at)}</div>
        ${order.table_or_address ? `<div class="col-12"><strong>Table / Address:</strong> ${API.escapeHtml(order.table_or_address)}</div>` : ''}
      </div>

      <table class="table table-sm mb-3">
        <thead><tr><th>Item</th><th class="text-center">Qty</th><th class="text-end">Price</th><th class="text-end">Total</th></tr></thead>
        <tbody>
          ${(order.items || []).map(it => `
            <tr>
              <td>${API.escapeHtml(it.product_name)}</td>
              <td class="text-center">${it.quantity}</td>
              <td class="text-end">${API.formatINR(it.unit_price)}</td>
              <td class="text-end fw-semibold">${API.formatINR(it.line_total)}</td>
            </tr>
          `).join('')}
        </tbody>
        <tfoot>
          <tr><td colspan="3" class="text-end text-muted">Subtotal</td><td class="text-end">${API.formatINR(order.subtotal)}</td></tr>
          ${order.discount_amount > 0 ? `<tr><td colspan="3" class="text-end text-success">Discount</td><td class="text-end text-success">− ${API.formatINR(order.discount_amount)}</td></tr>` : ''}
          <tr><td colspan="3" class="text-end text-muted">GST / Taxes</td><td class="text-end">${API.formatINR(order.tax_amount)}</td></tr>
          ${order.delivery_charge > 0 ? `<tr><td colspan="3" class="text-end text-muted">Delivery Charge</td><td class="text-end">${API.formatINR(order.delivery_charge)}</td></tr>` : ''}
          <tr class="fs-5 fw-bold"><td colspan="3" class="text-end">Grand Total</td><td class="text-end text-brand">${API.formatINR(order.total_amount)}</td></tr>
        </tfoot>
      </table>

      <div class="d-flex flex-wrap gap-2 justify-content-between align-items-center">
        <a href="/bill.html?order=${encodeURIComponent(order.order_code)}" class="btn btn-dark btn-lg rounded-pill px-4">
          <i class="bi bi-receipt-cutoff me-2"></i>REQUEST BILL
        </a>
        <div class="d-flex gap-2">
          <a href="/api/bills/${encodeURIComponent(order.order_code)}/pdf" class="btn btn-outline-secondary rounded-pill">
            <i class="bi bi-file-earmark-pdf me-1"></i>Download PDF
          </a>
          <button id="btnPlaceAnother" class="btn btn-outline-brand rounded-pill">
            <i class="bi bi-plus-circle me-1"></i>New Order
          </button>
        </div>
      </div>
    `;

    document.getElementById('btnPlaceAnother').addEventListener('click', () => {
      window.location.href = '/index.html';
    });

    renderPaymentPanel(order);
  }

  async function renderPaymentPanel(order) {
    const payEl = document.getElementById('paymentPanelCard');
    if (!payEl) return;

    if (order.payment_status === 'Paid') {
      let payInfo = null;
      try { payInfo = await API.request(`/api/payments/${encodeURIComponent(order.order_code)}`); } catch {}
      const latest = payInfo && payInfo.transactions && payInfo.transactions[0];
      payEl.innerHTML = `
        <div class="text-center py-3">
          <i class="bi bi-patch-check-fill text-success display-4 mb-2 d-block"></i>
          <h5 class="fw-bold text-success">Payment Confirmed & Receipt Generated</h5>
          <p class="text-muted mb-2">
            Method: <strong>${API.escapeHtml(order.payment_method)}</strong> • Amount Paid: <strong>${API.formatINR(order.total_amount)}</strong>
          </p>
          ${latest ? `<div class="small text-muted">Transaction Ref: <code>${API.escapeHtml(latest.transaction_ref)}</code> ${latest.gateway_payment_id ? `• Gateway Payment ID: <code>${API.escapeHtml(latest.gateway_payment_id)}</code>` : ''}</div>` : ''}
          <a href="/bill.html?order=${encodeURIComponent(order.order_code)}" class="btn btn-success rounded-pill mt-3 px-4">
            View Paid Receipt / Bill
          </a>
        </div>
      `;
      return;
    }

    if (order.status === 'Cancelled') {
      payEl.innerHTML = `<div class="text-muted text-center py-3">Order cancelled — no payment required.</div>`;
      return;
    }

    payEl.innerHTML = `
      <h5 class="fw-bold mb-3"><i class="bi bi-credit-card-2-front me-2 text-brand"></i>Complete Payment (${API.formatINR(order.total_amount)})</h5>
      <div class="row g-3 mb-3">
        <div class="col-md-6">
          <button id="btnInitUpi" class="btn btn-brand w-100 py-3 rounded-4 text-start">
            <div class="fw-bold fs-6"><i class="bi bi-qr-code-scan me-2"></i>Online UPI Payment</div>
            <small class="opacity-75">Scan QR or pay via GPay / PhonePe / Paytm</small>
          </button>
        </div>
        <div class="col-md-6">
          <button id="btnInitOffline" class="btn btn-outline-dark w-100 py-3 rounded-4 text-start">
            <div class="fw-bold fs-6"><i class="bi bi-cash-coin me-2"></i>Offline / Cash at Counter</div>
            <small class="text-muted">Pay at restaurant counter or on collection</small>
          </button>
        </div>
      </div>
      <div id="paymentActionBody"></div>
    `;

    document.getElementById('btnInitUpi').addEventListener('click', () => startUpiPayment(order));
    document.getElementById('btnInitOffline').addEventListener('click', () => startOfflinePayment(order));
  }

  async function startUpiPayment(order) {
    const bodyEl = document.getElementById('paymentActionBody');
    bodyEl.innerHTML = `<div class="text-center py-3"><div class="spinner-border text-warning"></div><div class="small mt-2">Creating UPI gateway order & QR code...</div></div>`;
    try {
      const tx = await API.request('/api/payments/create', {
        method: 'POST',
        body: JSON.stringify({ order_id: order.order_code, payment_method: 'UPI' })
      });
      currentTx = tx;

      bodyEl.innerHTML = `
        <div class="border rounded-4 p-4 bg-light">
          <div class="row align-items-center g-4">
            <div class="col-md-5 text-center">
              <div class="bg-white p-3 rounded-4 d-inline-block border shadow-sm">
                <img src="${API.escapeHtml(tx.qr_svg_url)}" alt="UPI QR Code" style="width:190px;height:190px;">
              </div>
              <div class="small text-muted mt-2">Scan with any UPI App</div>
            </div>
            <div class="col-md-7">
              <span class="badge bg-info-subtle text-info-emphasis mb-2">${API.escapeHtml(tx.gateway_provider)}</span>
              <h5 class="fw-bold">Pay ${API.formatINR(tx.amount)}</h5>
              <p class="small text-muted mb-2">
                UPI ID: <strong>${API.escapeHtml(tx.upi_id)}</strong><br>
                Ref: <code>${API.escapeHtml(tx.transaction_ref)}</code>
              </p>
              <div class="d-flex flex-wrap gap-2 mb-3">
                <a href="${API.escapeHtml(tx.upi_uri)}" class="btn btn-outline-dark btn-sm rounded-pill">
                  <i class="bi bi-phone me-1"></i>Open UPI App (GPay / PhonePe / Paytm)
                </a>
              </div>
              <div class="alert alert-warning small py-2 mb-3">
                <i class="bi bi-shield-lock me-1"></i>
                Payment status updates only after cryptographic gateway signature verification (<code>POST /api/payments/verify</code>).
              </div>
              <div class="d-flex flex-wrap gap-2">
                <button id="btnGatewayVerify" class="btn btn-success rounded-pill px-4">
                  <i class="bi bi-check2-circle me-1"></i>${tx.sandbox_mode ? 'Complete & Verify UPI Sandbox Payment' : 'Pay with Razorpay & Verify'}
                </button>
                <button id="btnGatewayFail" class="btn btn-outline-danger btn-sm rounded-pill">
                  Simulate Failed Payment
                </button>
              </div>
            </div>
          </div>
        </div>
      `;

      document.getElementById('btnGatewayVerify').addEventListener('click', async () => {
        try {
          // Step 1: Gateway produces signed callback (sandbox simulator on server)
          const cb = await API.request('/api/payments/sandbox-gateway-approve', {
            method: 'POST',
            body: JSON.stringify({ transaction_ref: tx.transaction_ref, action: 'approve' })
          });
          // Step 2: C backend verifies HMAC-SHA256 signature before marking Paid
          await API.request('/api/payments/verify', {
            method: 'POST',
            body: JSON.stringify(cb)
          });
          App.showToast('UPI Payment cryptographically verified & confirmed!');
          await loadOrderByCode(order.order_code);
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });

      document.getElementById('btnGatewayFail').addEventListener('click', async () => {
        try {
          await API.request('/api/payments/sandbox-gateway-approve', {
            method: 'POST',
            body: JSON.stringify({ transaction_ref: tx.transaction_ref, action: 'fail' })
          });
          App.showToast('Gateway reported payment failure', 'danger');
          await loadOrderByCode(order.order_code);
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    } catch (err) {
      bodyEl.innerHTML = `<div class="alert alert-danger">${API.escapeHtml(err.message)}</div>`;
    }
  }

  async function startOfflinePayment(order) {
    const bodyEl = document.getElementById('paymentActionBody');
    try {
      const tx = await API.request('/api/payments/create', {
        method: 'POST',
        body: JSON.stringify({ order_id: order.order_code, payment_method: 'Offline' })
      });
      bodyEl.innerHTML = `
        <div class="alert alert-info rounded-4 mb-0">
          <h6 class="fw-bold"><i class="bi bi-shop me-2"></i>Offline Counter Payment Selected</h6>
          <p class="mb-1 small">${API.escapeHtml(tx.instructions)}</p>
          <div class="small">Reference: <code>${API.escapeHtml(tx.transaction_ref)}</code> • Status: <span class="badge bg-warning text-dark">Pending Admin Confirmation</span></div>
        </div>
      `;
      App.showToast('Offline payment recorded. Please pay at the counter.', 'info');
    } catch (err) {
      App.showToast(err.message, 'danger');
    }
  }

  async function loadOrderByCode(code) {
    try {
      const order = await API.request(`/api/orders/${encodeURIComponent(code)}`);
      localStorage.setItem('sz_last_order_code', order.order_code);
      renderOrderTracker(order);
    } catch (err) {
      App.showToast(err.message, 'danger');
    }
  }

  async function loadMyOrders() {
    const box = document.getElementById('myOrdersList');
    if (!box) return;
    const user = API.getUser();
    if (!user) {
      box.innerHTML = `<p class="text-muted small mb-0">Log in to see all your past orders, or search any Order ID above.</p>`;
      return;
    }
    try {
      const orders = await API.request('/api/orders');
      if (orders.length === 0) {
        box.innerHTML = `<p class="text-muted small mb-0">No previous orders yet.</p>`;
        return;
      }
      box.innerHTML = orders.slice(0, 8).map(o => `
        <div class="d-flex justify-content-between align-items-center border-bottom py-2">
          <div>
            <strong>${API.escapeHtml(o.order_code)}</strong>
            <span class="badge bg-light text-dark border ms-1">${API.escapeHtml(o.status)}</span>
            <span class="badge ${o.payment_status === 'Paid' ? 'bg-success' : 'bg-warning text-dark'} ms-1">${API.escapeHtml(o.payment_status)}</span>
            <div class="small text-muted">${API.escapeHtml(o.created_at)} • ${API.formatINR(o.total_amount)}</div>
          </div>
          <div class="d-flex gap-2">
            <button class="btn btn-sm btn-outline-brand rounded-pill btn-track-ord" data-code="${API.escapeHtml(o.order_code)}">Track</button>
            <a href="/bill.html?order=${encodeURIComponent(o.order_code)}" class="btn btn-sm btn-outline-dark rounded-pill">Bill</a>
          </div>
        </div>
      `).join('');
      box.querySelectorAll('.btn-track-ord').forEach(b => {
        b.addEventListener('click', () => loadOrderByCode(b.dataset.code));
      });
    } catch {}
  }

  async function init() {
    await App.initCommon();

    const user = API.getUser();
    const nameInput = document.getElementById('custName');
    const mobInput = document.getElementById('custMobile');
    if (user) {
      if (nameInput && !nameInput.value) nameInput.value = user.name || '';
      if (mobInput && !mobInput.value) mobInput.value = user.mobile || '';
    }

    const couponInput = document.getElementById('checkoutCoupon');
    if (couponInput) couponInput.value = couponCode;

    const tableInput = document.getElementById('tableOrAddress');
    const qrTable = App.getTableNumber ? App.getTableNumber() : '';
    if (qrTable) {
      selectedType = 'Dine-In';
      localStorage.setItem('sz_order_type', 'Dine-In');
      if (tableInput && !tableInput.value) tableInput.value = qrTable;
    }

    document.querySelectorAll('input[name="orderType"]').forEach(r => {
      if (r.value === selectedType) r.checked = true;
      r.addEventListener('change', () => {
        selectedType = r.value;
        localStorage.setItem('sz_order_type', selectedType);
        const lbl = document.getElementById('tableAddrLabel');
        if (lbl) lbl.textContent = selectedType === 'Delivery' ? 'Full Delivery Address *' : selectedType === 'Dine-In' ? 'Table Number (optional)' : 'Pickup Note (optional)';
        if (selectedType === 'Dine-In' && tableInput && !tableInput.value && App.getTableNumber) {
          tableInput.value = App.getTableNumber();
        }
        refreshCheckoutCart();
      });
    });

    const applyBtn = document.getElementById('btnCheckoutCoupon');
    if (applyBtn) {
      applyBtn.addEventListener('click', () => {
        couponCode = (document.getElementById('checkoutCoupon').value || '').trim().toUpperCase();
        localStorage.setItem('sz_coupon_code', couponCode);
        refreshCheckoutCart();
      });
    }

    const form = document.getElementById('checkoutOrderForm');
    if (form) {
      form.addEventListener('submit', async (e) => {
        e.preventDefault();
        try {
          const order = await API.request('/api/orders', {
            method: 'POST',
            body: JSON.stringify({
              customer_name: document.getElementById('custName').value.trim(),
              customer_mobile: document.getElementById('custMobile').value.trim(),
              order_type: selectedType,
              table_or_address: document.getElementById('tableOrAddress').value.trim(),
              notes: document.getElementById('orderNotes').value.trim(),
              coupon_code: couponCode
            })
          });
          localStorage.removeItem('sz_coupon_code');
          App.updateNavCartCount(0);
          App.showToast(`Order ${order.order_code} placed successfully!`);
          renderOrderTracker(order);
          loadMyOrders();
          window.history.replaceState({}, '', `/checkout.html?order=${encodeURIComponent(order.order_code)}`);
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    }

    const trackBtn = document.getElementById('btnSearchOrder');
    if (trackBtn) {
      trackBtn.addEventListener('click', () => {
        const code = document.getElementById('trackOrderInput').value.trim();
        if (code) loadOrderByCode(code);
      });
    }

    const urlParams = new URLSearchParams(window.location.search);
    const ordParam = urlParams.get('order');
    if (ordParam) {
      await loadOrderByCode(ordParam);
    } else {
      await refreshCheckoutCart();
    }
    await loadMyOrders();

    App.onWsEvent((msg) => {
      if ((msg.event === 'order_updated' || msg.event === 'payment_updated') && currentOrder) {
        if (!msg.data || msg.data.order_code === currentOrder.order_code || msg.data.id === currentOrder.id || msg.data.order_id === currentOrder.id) {
          loadOrderByCode(currentOrder.order_code);
        }
      }
    });

    pollTimer = setInterval(() => {
      if (currentOrder && currentOrder.status !== 'Completed' && currentOrder.status !== 'Cancelled') {
        loadOrderByCode(currentOrder.order_code);
      }
    }, 8000);
  }

  return { init };
})();
