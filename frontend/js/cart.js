/**
 * Full Shopping Cart Page Logic (cart.html)
 */
const CartPage = (() => {
  let orderType = 'Dine-In';
  let couponCode = localStorage.getItem('sz_coupon_code') || '';

  async function loadCart() {
    const params = new URLSearchParams({ order_type: orderType });
    if (couponCode) params.set('coupon', couponCode);

    const cart = await API.request(`/api/cart?${params.toString()}`);
    App.updateNavCartCount(cart.item_count);
    renderCart(cart);
  }

  function renderCart(cart) {
    const listEl = document.getElementById('cartItemsContainer');
    const summaryEl = document.getElementById('cartSummaryContainer');
    if (!listEl || !summaryEl) return;

    if (!cart.items || cart.items.length === 0) {
      listEl.innerHTML = `
        <div class="text-center py-5 bg-white border rounded-4">
          <i class="bi bi-cart-x display-3 text-muted d-block mb-3"></i>
          <h4 class="fw-bold">Your cart is empty</h4>
          <p class="text-muted mb-4">Add delicious food & fresh juices from our menu.</p>
          <a href="/index.html#menuSection" class="btn btn-brand rounded-pill px-4">
            <i class="bi bi-arrow-left me-1"></i>Browse Menu
          </a>
        </div>
      `;
      summaryEl.innerHTML = '';
      return;
    }

    listEl.innerHTML = `
      <div class="card border rounded-4 overflow-hidden">
        <div class="card-header bg-white py-3 d-flex justify-content-between align-items-center">
          <h5 class="mb-0 fw-bold">Cart Items (${cart.item_count})</h5>
          <button id="btnClearCart" class="btn btn-outline-danger btn-sm rounded-pill">
            <i class="bi bi-trash me-1"></i>Clear Cart
          </button>
        </div>
        <div class="list-group list-group-flush">
          ${cart.items.map(it => `
            <div class="list-group-item py-3">
              <div class="row align-items-center g-3">
                <div class="col-auto">
                  <img src="${API.escapeHtml(it.image_url)}" alt="${API.escapeHtml(it.name)}"
                       style="width:72px;height:72px;object-fit:cover;border-radius:12px;">
                </div>
                <div class="col">
                  <div class="d-flex align-items-center gap-2 mb-1">
                    <span class="diet-icon ${it.is_veg ? 'veg' : 'nonveg'}"></span>
                    <h6 class="mb-0 fw-bold">${API.escapeHtml(it.name)}</h6>
                  </div>
                  <div class="text-muted small">${API.escapeHtml(it.category_name)} • Unit price: ${API.formatINR(it.price)}</div>
                  <div class="text-muted small">Stock available: ${it.stock_qty}</div>
                </div>
                <div class="col-auto">
                  <div class="input-group input-group-sm" style="width:110px;">
                    <button class="btn btn-outline-secondary btn-qty" data-pid="${it.product_id}" data-qty="${it.quantity - 1}">−</button>
                    <span class="form-control text-center fw-bold bg-white">${it.quantity}</span>
                    <button class="btn btn-outline-secondary btn-qty" data-pid="${it.product_id}" data-qty="${it.quantity + 1}">+</button>
                  </div>
                </div>
                <div class="col-auto text-end" style="min-width:95px;">
                  <div class="fw-bold fs-6">${API.formatINR(it.line_total)}</div>
                  <button class="btn btn-link text-danger btn-sm p-0 text-decoration-none btn-rem" data-pid="${it.product_id}">
                    Remove
                  </button>
                </div>
              </div>
            </div>
          `).join('')}
        </div>
      </div>
    `;

    document.getElementById('btnClearCart').addEventListener('click', async () => {
      await API.request('/api/cart', { method: 'DELETE' });
      App.showToast('Cart cleared', 'info');
      loadCart();
    });

    listEl.querySelectorAll('.btn-qty').forEach(btn => {
      btn.addEventListener('click', async () => {
        try {
          await API.request('/api/cart/update', {
            method: 'PUT',
            body: JSON.stringify({
              product_id: Number(btn.dataset.pid),
              quantity: Number(btn.dataset.qty),
              order_type: orderType,
              coupon: couponCode
            })
          });
          loadCart();
        } catch (err) {
          App.showToast(err.message, 'danger');
        }
      });
    });

    listEl.querySelectorAll('.btn-rem').forEach(btn => {
      btn.addEventListener('click', async () => {
        await API.request(`/api/cart/remove?product_id=${btn.dataset.pid}`, { method: 'DELETE' });
        loadCart();
      });
    });

    const offerHint = cart.active_offer_code
      ? `<small class="text-muted d-block mt-1">Use <strong>${API.escapeHtml(cart.active_offer_code)}</strong> for 10% off orders ₹299+</small>`
      : '';

    summaryEl.innerHTML = `
      <div class="card border rounded-4 p-4">
        <h5 class="fw-bold mb-3">Order Summary</h5>

        <label class="form-label small fw-semibold">Service Mode (for delivery calculation)</label>
        <div class="btn-group w-100 mb-3" role="group">
          ${['Dine-In', 'Takeaway', 'Delivery'].map(m => `
            <button type="button" class="btn btn-sm ${orderType === m ? 'btn-brand' : 'btn-outline-secondary'} btn-mode" data-mode="${m}">${m}</button>
          `).join('')}
        </div>

        <label class="form-label small fw-semibold">Promo / Offer Code</label>
        <div class="input-group mb-1">
          <input type="text" id="couponInput" class="form-control" placeholder="e.g. WELCOME10" value="${API.escapeHtml(couponCode)}">
          <button class="btn btn-outline-dark" id="btnApplyCoupon">Apply</button>
        </div>
        ${offerHint}
        ${cart.coupon_applied ? '<div class="text-success small fw-semibold mt-1"><i class="bi bi-check-circle-fill me-1"></i>Coupon applied!</div>' : ''}

        <hr>
        <div class="d-flex justify-content-between mb-2">
          <span class="text-muted">Item Subtotal</span>
          <span class="fw-semibold">${API.formatINR(cart.subtotal)}</span>
        </div>
        <div class="d-flex justify-content-between mb-2">
          <span class="text-muted">Discount</span>
          <span class="text-success fw-semibold">− ${API.formatINR(cart.discount_amount)}</span>
        </div>
        <div class="d-flex justify-content-between mb-2">
          <span class="text-muted">GST (${cart.tax_rate}%)</span>
          <span class="fw-semibold">${API.formatINR(cart.tax_amount)}</span>
        </div>
        <div class="d-flex justify-content-between mb-2">
          <span class="text-muted">Delivery Charge</span>
          <span class="fw-semibold">${cart.delivery_charge > 0 ? API.formatINR(cart.delivery_charge) : 'Free'}</span>
        </div>
        <hr>
        <div class="d-flex justify-content-between fs-4 fw-bold mb-4">
          <span>Grand Total</span>
          <span class="text-brand">${API.formatINR(cart.grand_total)}</span>
        </div>

        <a href="/checkout.html" class="btn btn-brand btn-lg w-100 rounded-pill">
          Proceed to Order & Payment <i class="bi bi-arrow-right ms-1"></i>
        </a>
      </div>
    `;

    summaryEl.querySelectorAll('.btn-mode').forEach(b => {
      b.addEventListener('click', () => {
        orderType = b.dataset.mode;
        localStorage.setItem('sz_order_type', orderType);
        loadCart();
      });
    });

    document.getElementById('btnApplyCoupon').addEventListener('click', () => {
      couponCode = document.getElementById('couponInput').value.trim().toUpperCase();
      localStorage.setItem('sz_coupon_code', couponCode);
      loadCart();
    });
  }

  async function init() {
    await App.initCommon();
    orderType = localStorage.getItem('sz_order_type') || 'Dine-In';
    await loadCart();
  }

  return { init };
})();
