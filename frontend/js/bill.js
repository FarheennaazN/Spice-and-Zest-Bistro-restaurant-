/**
 * Itemized Restaurant Bill Viewer, Print & PDF Download (bill.html)
 */
const BillPage = (() => {
  async function loadBill(orderRef) {
    const container = document.getElementById('billContainer');
    try {
      const b = await API.request(`/api/bills/${encodeURIComponent(orderRef)}`);
      const payBadge = b.payment_status === 'Paid' ? 'bg-success' : 'bg-warning text-dark';

      container.innerHTML = `
        <div class="d-flex flex-wrap justify-content-between align-items-center gap-2 mb-4 no-print">
          <a href="/checkout.html?order=${encodeURIComponent(b.order_code)}" class="btn btn-outline-secondary rounded-pill">
            <i class="bi bi-arrow-left me-1"></i>Back to Order
          </a>
          <div class="d-flex gap-2">
            <button id="btnPrintBill" class="btn btn-outline-dark rounded-pill px-4">
              <i class="bi bi-printer me-1"></i>Print Bill
            </button>
            <a href="/api/bills/${encodeURIComponent(b.order_code)}/pdf" class="btn btn-brand rounded-pill px-4">
              <i class="bi bi-file-earmark-pdf me-1"></i>Download Bill as PDF
            </a>
          </div>
        </div>

        <div class="bill-sheet">
          <div class="d-flex flex-wrap justify-content-between align-items-start border-bottom pb-4 mb-4">
            <div class="d-flex align-items-center gap-3">
              <img src="${API.escapeHtml(b.restaurant_logo)}" alt="Logo" style="width:64px;height:64px;border-radius:14px;object-fit:cover;">
              <div>
                <h3 class="fw-bold mb-1">${API.escapeHtml(b.restaurant_name)}</h3>
                <div class="text-muted small">${API.escapeHtml(b.restaurant_address)}</div>
                <div class="text-muted small">${API.escapeHtml(b.restaurant_phone)} • ${API.escapeHtml(b.restaurant_email)}</div>
              </div>
            </div>
            <div class="text-md-end mt-3 mt-md-0">
              <div class="text-uppercase text-muted small fw-bold">Tax Invoice / Bill</div>
              <div class="fs-5 fw-bold">${API.escapeHtml(b.bill_number)}</div>
              <div class="small text-muted">Date: ${API.escapeHtml(b.generated_at)}</div>
            </div>
          </div>

          <div class="row g-3 mb-4 bg-light rounded-3 p-3">
            <div class="col-sm-6">
              <div class="text-muted small">Billed To</div>
              <div class="fw-bold">${API.escapeHtml(b.customer_name)}</div>
              <div class="small">${API.escapeHtml(b.customer_mobile)}</div>
              ${b.table_or_address ? `<div class="small text-muted">${API.escapeHtml(b.table_or_address)}</div>` : ''}
            </div>
            <div class="col-sm-6 text-sm-end">
              <div class="text-muted small">Order Details</div>
              <div class="fw-bold">Order ID: ${API.escapeHtml(b.order_code)}</div>
              <div class="small">Mode: <strong>${API.escapeHtml(b.order_type)}</strong> • Status: <strong>${API.escapeHtml(b.order_status)}</strong></div>
              <div class="mt-1">
                <span class="badge ${payBadge} rounded-pill px-3">${API.escapeHtml(b.payment_method)} — ${API.escapeHtml(b.payment_status)}</span>
              </div>
            </div>
          </div>

          <div class="table-responsive mb-4">
            <table class="table align-middle">
              <thead class="table-light">
                <tr>
                  <th>#</th>
                  <th>Food Item</th>
                  <th class="text-end">Unit Price</th>
                  <th class="text-center">Qty</th>
                  <th class="text-end">Amount</th>
                </tr>
              </thead>
              <tbody>
                ${(b.items || []).map((it, i) => `
                  <tr>
                    <td>${i + 1}</td>
                    <td class="fw-semibold">${API.escapeHtml(it.product_name)}</td>
                    <td class="text-end">${API.formatINR(it.unit_price)}</td>
                    <td class="text-center">${it.quantity}</td>
                    <td class="text-end fw-semibold">${API.formatINR(it.line_total)}</td>
                  </tr>
                `).join('')}
              </tbody>
            </table>
          </div>

          <div class="row justify-content-end">
            <div class="col-md-6">
              <div class="d-flex justify-content-between mb-2">
                <span class="text-muted">Subtotal</span>
                <span>${API.formatINR(b.subtotal)}</span>
              </div>
              ${b.discount_amount > 0 ? `
                <div class="d-flex justify-content-between mb-2 text-success">
                  <span>Discount</span>
                  <span>− ${API.formatINR(b.discount_amount)}</span>
                </div>` : ''}
              <div class="d-flex justify-content-between mb-2">
                <span class="text-muted">Applicable Taxes (GST)</span>
                <span>${API.formatINR(b.tax_amount)}</span>
              </div>
              ${b.delivery_charge > 0 ? `
                <div class="d-flex justify-content-between mb-2">
                  <span class="text-muted">Delivery Charge</span>
                  <span>${API.formatINR(b.delivery_charge)}</span>
                </div>` : ''}
              <hr>
              <div class="d-flex justify-content-between fs-4 fw-bold">
                <span>Final Payable</span>
                <span class="text-brand">${API.formatINR(b.final_amount)}</span>
              </div>
            </div>
          </div>

          <div class="text-center text-muted small border-top mt-4 pt-3">
            Thank you for ordering from ${API.escapeHtml(b.restaurant_name)}! This is a computer-generated invoice.
          </div>
        </div>
      `;

      document.getElementById('btnPrintBill').addEventListener('click', () => window.print());
    } catch (err) {
      container.innerHTML = `<div class="alert alert-danger">${API.escapeHtml(err.message)}</div>`;
    }
  }

  async function init() {
    await App.initCommon();
    const params = new URLSearchParams(window.location.search);
    const ord = params.get('order') || localStorage.getItem('sz_last_order_code');
    if (!ord) {
      document.getElementById('billContainer').innerHTML = `
        <div class="alert alert-info">
          No order selected. <a href="/checkout.html">Track an order</a> to view or download its bill.
        </div>
      `;
      return;
    }
    await loadBill(ord);
  }

  return { init };
})();
